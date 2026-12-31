// SPDX-License-Identifier: GPL-3.0-or-later
#include "platform/AudioPlatform.h"
#include "core/AudioRing.h"
#include "core/PhoneAudioRecovery.h"
#import <AVFoundation/AVFoundation.h>
#import <AudioToolbox/AudioToolbox.h>
#import <UIKit/UIKit.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>
#include <mutex>
#include <stdexcept>
namespace aw {
class VoiceProcessingAudioIODevice final : public AudioPlatform {
  public:
    // Keep observers installed across failed starts so the next lifecycle
    // event is still observed while waiting to retry on the main thread.
    VoiceProcessingAudioIODevice() {
        AVAudioSession* session = [AVAudioSession sharedInstance];
        auto* self = this;
#if __IPHONE_OS_VERSION_MAX_ALLOWED >= 270000
        if (@available(iOS 27.0, *)) {
            // Unlike the old interruption-end signal, this recommendation
            // does not depend on the interrupting app sending an end event.
            interruption_ = [[NSNotificationCenter defaultCenter]
                addObserverForName:AVAudioSessionDidBecomeInactiveNotification
                            object:session
                             queue:[NSOperationQueue mainQueue]
                        usingBlock:^(NSNotification* notification) {
                          AVAudioSessionDeactivationContext* context =
                              notification.userInfo[AVAudioSessionDeactivationContextKey];
                          if (context && context.source == AVAudioSessionDeactivationSourceSystem) {
                              ++self->interruptions_;
                              self->active_ = false;
                              self->recovery_.systemDeactivated();
                              self->pauseUnit();
                          }
                        }];
            resumption_ = [[NSNotificationCenter defaultCenter]
                addObserverForName:AVAudioSessionResumptionRecommendationNotification
                            object:session
                             queue:[NSOperationQueue mainQueue]
                        usingBlock:^(NSNotification* notification) {
                          AVAudioSessionResumptionContext* context =
                              notification.userInfo[AVAudioSessionResumptionContextKey];
                          if (context)
                              self->recovery_.ended(context.recommendation ==
                                                    AVAudioSessionResumptionRecommendationShouldResume);
                        }];
        } else
#endif
        {
            interruption_ = [[NSNotificationCenter defaultCenter]
                addObserverForName:AVAudioSessionInterruptionNotification
                            object:session
                             queue:[NSOperationQueue mainQueue]
                        usingBlock:^(NSNotification* notification) {
                          auto type =
                              [notification.userInfo[AVAudioSessionInterruptionTypeKey] unsignedIntegerValue];
                          if (type == AVAudioSessionInterruptionTypeBegan) {
                              ++self->interruptions_;
                              self->active_ = false;
                              const bool suspended =
                                  [notification.userInfo[AVAudioSessionInterruptionWasSuspendedKey] boolValue];
                              const auto state = [UIApplication sharedApplication].applicationState;
                              self->recovery_.legacyInterruption(suspended, state == UIApplicationStateActive);
                              self->pauseUnit();
                          } else if (type == AVAudioSessionInterruptionTypeEnded) {
                              auto flags = [notification.userInfo[AVAudioSessionInterruptionOptionKey]
                                  unsignedIntegerValue];
                              self->recovery_.ended((flags & AVAudioSessionInterruptionOptionShouldResume) != 0);
                          }
                        }];
        }
        routeObserver_ =
            [[NSNotificationCenter defaultCenter] addObserverForName:AVAudioSessionRouteChangeNotification
                                                              object:session
                                                               queue:[NSOperationQueue mainQueue]
                                                          usingBlock:^(NSNotification*) {
                                                            self->updateRoute();
                                                            const double liveRate =
                                                                [AVAudioSession sharedInstance].sampleRate;
                                                            if (self->running_ && liveRate > 0 &&
                                                                std::abs(liveRate - self->rate_) > 1.0)
                                                                self->needsRestart_ = true;
                                                          }];
        mediaReset_ = [[NSNotificationCenter defaultCenter]
            addObserverForName:AVAudioSessionMediaServicesWereResetNotification
                        object:session
                         queue:[NSOperationQueue mainQueue]
                    usingBlock:^(NSNotification*) {
                      self->recovery_.requireUser();
                      self->stop();
                    }];
        lifecycle_ = [[NSNotificationCenter defaultCenter]
            addObserverForName:UIApplicationDidEnterBackgroundNotification
                        object:nil
                         queue:[NSOperationQueue mainQueue]
                    usingBlock:^(NSNotification*) {
                      if (!self->options_.background)
                          self->stop();
                    }];
        foreground_ = [[NSNotificationCenter defaultCenter]
            addObserverForName:UIApplicationDidBecomeActiveNotification
                        object:nil
                         queue:[NSOperationQueue mainQueue]
                    usingBlock:^(NSNotification*) {
                      self->recovery_.becameActive();
                    }];
    }
    ~VoiceProcessingAudioIODevice() override {
        for (id observer in @[
                 interruption_ ?: [NSNull null], resumption_ ?: [NSNull null], routeObserver_ ?: [NSNull null],
                 mediaReset_ ?: [NSNull null], lifecycle_ ?: [NSNull null], foreground_ ?: [NSNull null]
             ])
            if (observer != [NSNull null])
                [[NSNotificationCenter defaultCenter] removeObserver:observer];
        stop();
    }
    void start(const AudioOptions& options, AudioCallback callback) override {
        stop();
        needsRestart_ = false;
        inputErrors_ = 0;
        missing_ = discarded_ = overflow_ = 0;
        micRing_.discard(micRing_.available());
        options_ = options;
        callback_ = std::move(callback);
        AVAudioSession* session = [AVAudioSession sharedInstance];
        NSError* error = nil;
        hasMic_ = records(options.mode) && microphonePermissionStatus() == MicPermission::granted;
        const bool voice = options.mode == Mode::speakerphone && options.aec && hasMic_;
        AVAudioSessionCategoryOptions category =
            AVAudioSessionCategoryOptionDefaultToSpeaker | AVAudioSessionCategoryOptionAllowBluetooth;
        if (options.mix)
            category |= AVAudioSessionCategoryOptionMixWithOthers;
        if (!voice)
            category |= AVAudioSessionCategoryOptionAllowBluetoothA2DP;
        if (![session
                setCategory:hasMic_ ? AVAudioSessionCategoryPlayAndRecord : AVAudioSessionCategoryPlayback
                       mode:voice ? AVAudioSessionModeVoiceChat : AVAudioSessionModeDefault
                    options:hasMic_ ? category
                                    : (options.mix ? AVAudioSessionCategoryOptionMixWithOthers : 0)error
                           :&error])
            throw std::runtime_error(
                "iPhone audio could not start. Check microphone permission in Settings.");
        [session setPreferredSampleRate:options.force44100 ? 44100 : 48000 error:nil];
        [session setPreferredIOBufferDuration:0.01 error:nil];
        if (![session setActive:YES error:&error])
            throw std::runtime_error("iPhone audio is busy. AudioWire will try again.");
        active_ = true;
        rate_ = session.sampleRate > 0 ? session.sampleRate : 48000.0;
        const double duration = session.IOBufferDuration > 0 ? session.IOBufferDuration : 0.01;
        maxFrames_ = std::clamp(static_cast<int>(std::lround(rate_ * duration)), 128, 4096);
        AudioComponentDescription description{};
        description.componentType = kAudioUnitType_Output;
        description.componentSubType =
            voice ? kAudioUnitSubType_VoiceProcessingIO : kAudioUnitSubType_RemoteIO;
        description.componentManufacturer = kAudioUnitManufacturer_Apple;
        auto component = AudioComponentFindNext(nullptr, &description);
        if (!component || AudioComponentInstanceNew(component, &unit_) != noErr)
            throw std::runtime_error("iPhone speaker could not start.");
        auto require = [&](OSStatus status) {
            if (status != noErr) {
                stop();
                throw std::runtime_error("iPhone audio setup failed. Try reconnecting.");
            }
        };
        UInt32 one = 1, zero = 0, maximum = 4096;
        require(AudioUnitSetProperty(unit_, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Output, 0,
                                     &one, sizeof(one)));
        require(AudioUnitSetProperty(unit_, kAudioOutputUnitProperty_EnableIO, kAudioUnitScope_Input, 1,
                                     hasMic_ ? &one : &zero, sizeof(one)));
        AudioStreamBasicDescription output{};
        output.mSampleRate = rate_;
        output.mFormatID = kAudioFormatLinearPCM;
        output.mFormatFlags = kAudioFormatFlagsNativeFloatPacked | kAudioFormatFlagIsNonInterleaved;
        output.mBytesPerPacket = output.mBytesPerFrame = 4;
        output.mFramesPerPacket = 1;
        output.mChannelsPerFrame = 2;
        output.mBitsPerChannel = 32;
        require(AudioUnitSetProperty(unit_, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0,
                                     &output, sizeof(output)));
        if (hasMic_) {
            auto input = output;
            input.mChannelsPerFrame = 1;
            require(AudioUnitSetProperty(unit_, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, 1,
                                         &input, sizeof(input)));
            require(AudioUnitSetProperty(unit_, kAudioUnitProperty_ShouldAllocateBuffer,
                                         kAudioUnitScope_Output, 1, &zero, sizeof(zero)));
        }
        require(AudioUnitSetProperty(unit_, kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global,
                                     0, &maximum, sizeof(maximum)));
        if (hasMic_) {
            AURenderCallbackStruct inputCb{inputCallback, this};
            require(AudioUnitSetProperty(unit_, kAudioOutputUnitProperty_SetInputCallback,
                                         kAudioUnitScope_Global, 0, &inputCb, sizeof(inputCb)));
        }
        AURenderCallbackStruct render{renderCallback, this};
        require(AudioUnitSetProperty(unit_, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0,
                                     &render, sizeof(render)));
        require(AudioUnitInitialize(unit_));
        if (voice) {
            require(AudioUnitSetProperty(unit_, kAUVoiceIOProperty_BypassVoiceProcessing,
                                         kAudioUnitScope_Global, 0, &zero, sizeof(zero)));
            require(AudioUnitSetProperty(unit_, kAUVoiceIOProperty_VoiceProcessingEnableAGC,
                                         kAudioUnitScope_Global, 0, &one, sizeof(one)));
        }
        running_ = true;
        require(AudioOutputUnitStart(unit_));
        updateRoute();
        recovery_.started(PhoneAudioRecovery::Clock::now(), renders_, inputs_);
        ++starts_;
        [UIDevice currentDevice].batteryMonitoringEnabled = YES;
    }
    void stop() override {
        running_ = false;
        if (unit_) {
            AudioOutputUnitStop(unit_);
            AudioUnitUninitialize(unit_);
            AudioComponentInstanceDispose(unit_);
            unit_ = nullptr;
        }
        if (active_) {
            active_ = false;
            [[AVAudioSession sharedInstance] setActive:NO
                                           withOptions:AVAudioSessionSetActiveOptionNotifyOthersOnDeactivation
                                                 error:nil];
        }
    }
    double sampleRate() const override {
        return rate_;
    }
    int maxFrames() const override {
        return maxFrames_.load();
    }
    bool microphoneAvailable() const override {
        return hasMic_;
    }
    bool interrupted() const override {
        return recovery_.paused();
    }
    bool canStart(bool allowBackground) const override {
        return recovery_.canStart([UIApplication sharedApplication].applicationState == UIApplicationStateBackground,
                                  allowBackground);
    }
    void resume() override {
        recovery_.resume();
    }
    bool needsRestart() override {
        if (!running_ || needsRestart_)
            return true;
        const auto stall = recovery_.poll(PhoneAudioRecovery::Clock::now(), renders_, inputs_, hasMic_);
        if (stall == PhoneAudioRecovery::Stall::none)
            return false;
        if (stall == PhoneAudioRecovery::Stall::render)
            ++renderStalls_;
        else
            ++micStalls_;
        return true;
    }
    bool lowPower() const override {
        return [NSProcessInfo processInfo].lowPowerModeEnabled ||
               [NSProcessInfo processInfo].thermalState >= NSProcessInfoThermalStateSerious;
    }
    double battery() const override {
        const float level = [UIDevice currentDevice].batteryLevel;
        return level < 0 ? -1 : level * 100;
    }
    std::string status() const override {
        const std::string capture =
            hasMic_ ? "iPhone microphone: " + std::to_string(inputErrors_.load()) + " input errors, " +
                          std::to_string(missing_.load()) + " missing frames, " +
                          std::to_string(discarded_.load()) + " discarded frames, " +
                          std::to_string(overflow_.load()) + " overflow frames"
                    : "Speaker mode. Microphone off.";
        return capture + "\nSince launch: " + std::to_string(starts_) + " audio starts, " +
               std::to_string(interruptions_) + " interruptions, " + std::to_string(renderStalls_) +
               " render stalls, " + std::to_string(micStalls_) + " input stalls" +
               (interrupted() ? " (paused)" : "");
    }
    std::string route() const override {
        std::lock_guard<std::mutex> l(mutex_);
        return route_;
    }
    bool useAsDefault(bool) override {
        return false;
    }

  private:
    void pauseUnit() {
        if (running_.exchange(false) && unit_)
            AudioOutputUnitStop(unit_);
    }
    void updateRoute() {
        auto port = [AVAudioSession sharedInstance].currentRoute.outputs.firstObject;
        std::lock_guard<std::mutex> l(mutex_);
        route_ = port.portName ? port.portName.UTF8String : "iPhone Speaker";
    }
    static OSStatus inputCallback(void* context, AudioUnitRenderActionFlags* flags,
                                  const AudioTimeStamp* time, UInt32, UInt32 frames, AudioBufferList*) {
        auto* self = static_cast<VoiceProcessingAudioIODevice*>(context);
        if (!self->running_ || !self->hasMic_ || frames == 0 || frames > 4096)
            return noErr;
        AudioBufferList mic{};
        mic.mNumberBuffers = 1;
        mic.mBuffers[0] = {1, frames * static_cast<UInt32>(sizeof(float)), self->inputScratch_.data()};
        if (AudioUnitRender(self->unit_, flags, time, 1, frames, &mic) == noErr) {
            self->overflow_ += frames - self->micRing_.write(self->inputScratch_.data(), frames);
            self->inputs_.fetch_add(1, std::memory_order_relaxed);
        } else
            self->inputErrors_.fetch_add(1, std::memory_order_relaxed);
        return noErr;
    }
    static OSStatus renderCallback(void* context, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32,
                                   UInt32 frames, AudioBufferList* data) {
        auto* self = static_cast<VoiceProcessingAudioIODevice*>(context);
        for (UInt32 i = 0; i < data->mNumberBuffers; ++i)
            if (data->mBuffers[i].mData)
                std::memset(data->mBuffers[i].mData, 0, data->mBuffers[i].mDataByteSize);
        if (!self->running_ || frames == 0 || frames > 4096)
            return noErr;
        std::fill_n(self->mic_.data(), frames, 0.0f);
        if (self->hasMic_) {
            const auto avail = self->micRing_.available();
            const auto limit = static_cast<std::size_t>(frames) * 3;
            if (avail > limit) {
                self->discarded_ += avail - frames;
                self->micRing_.discard(avail - frames);
            }
            self->missing_ += frames - self->micRing_.read(self->mic_.data(), frames);
        }
        const float* input[] = {self->mic_.data()};
        float* output[] = {self->left_.data(), self->right_.data()};
        self->callback_(input, output, static_cast<int>(frames));
        self->renders_.fetch_add(1, std::memory_order_relaxed);
        for (UInt32 b = 0; b < data->mNumberBuffers; ++b) {
            auto& buffer = data->mBuffers[b];
            auto* out = static_cast<float*>(buffer.mData);
            if (!out)
                continue;
            const UInt32 capacity = buffer.mDataByteSize / (4 * std::max(1u, buffer.mNumberChannels)),
                         count = std::min(frames, capacity);
            for (UInt32 i = 0; i < count; ++i)
                for (UInt32 ch = 0; ch < buffer.mNumberChannels; ++ch)
                    out[i * buffer.mNumberChannels + ch] = (b + ch) == 0 ? self->left_[i] : self->right_[i];
        }
        return noErr;
    }
    AudioOptions options_;
    AudioCallback callback_;
    AudioUnit unit_ = nullptr;
    AudioRing<16384> micRing_;
    std::array<float, 4096> inputScratch_{}, mic_{}, left_{}, right_{};
    std::atomic<bool> running_{false};
    std::atomic<unsigned> renders_{0}, inputs_{0};
    PhoneAudioRecovery recovery_;
    unsigned starts_ = 0, interruptions_ = 0, renderStalls_ = 0, micStalls_ = 0;
    bool active_ = false, needsRestart_ = false;
    std::atomic<int> maxFrames_{480};
    std::atomic<std::uint64_t> inputErrors_{0}, missing_{0}, discarded_{0}, overflow_{0};
    bool hasMic_ = false;
    double rate_ = 48000;
    mutable std::mutex mutex_;
    std::string route_ = "iPhone Speaker";
    id interruption_ = nil, resumption_ = nil, routeObserver_ = nil, mediaReset_ = nil, lifecycle_ = nil,
       foreground_ = nil;
};
std::unique_ptr<AudioPlatform> makeAudioPlatform() {
    return std::make_unique<VoiceProcessingAudioIODevice>();
}
std::string defaultDeviceName() {
    NSString* name = [UIDevice currentDevice].name;
    const auto trimmed = name ? juce::String::fromUTF8([name UTF8String]).trim() : juce::String();
    if (trimmed.isEmpty() || trimmed.equalsIgnoreCase("localhost") ||
        trimmed.equalsIgnoreCase("localhost.localdomain"))
        return "iPhone";
    return trimmed.toStdString();
}
void setAutostart(bool) {}
void openSoundSettings() {
    openPermissionSettings();
}
void openPermissionSettings() {
    [[UIApplication sharedApplication] openURL:[NSURL URLWithString:UIApplicationOpenSettingsURLString]
                                       options:@{}
                             completionHandler:nil];
}
MicPermission microphonePermissionStatus() {
    if (@available(iOS 17.0, *)) {
        switch ([AVAudioApplication sharedInstance].recordPermission) {
        case AVAudioApplicationRecordPermissionGranted:
            return MicPermission::granted;
        case AVAudioApplicationRecordPermissionDenied:
            return MicPermission::denied;
        default:
            return MicPermission::undetermined;
        }
    }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    switch ([AVAudioSession sharedInstance].recordPermission) {
    case AVAudioSessionRecordPermissionGranted:
        return MicPermission::granted;
    case AVAudioSessionRecordPermissionDenied:
        return MicPermission::denied;
    default:
        return MicPermission::undetermined;
    }
#pragma clang diagnostic pop
}
void requestMicrophonePermission(std::function<void(bool)> completion) {
    auto shared = std::make_shared<std::function<void(bool)>>(std::move(completion));
    auto dispatch = [shared](BOOL granted) {
        const bool ok = granted != NO;
        juce::MessageManager::callAsync([shared, ok] {
            if (*shared)
                (*shared)(ok);
        });
    };
    if (@available(iOS 17.0, *)) {
        [AVAudioApplication requestRecordPermissionWithCompletionHandler:^(BOOL granted) {
          dispatch(granted);
        }];
        return;
    }
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
    [[AVAudioSession sharedInstance] requestRecordPermission:^(BOOL granted) {
      dispatch(granted);
    }];
#pragma clang diagnostic pop
}
} // namespace aw
