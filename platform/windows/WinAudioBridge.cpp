// SPDX-License-Identifier: GPL-3.0-or-later
#include <windows.h>
#include "WindowsIntegration.h"
#include "DriverQueue.h"
#include "core/AudioStats.h"
#include "driver/shared/AwProtocol.h"
#include "platform/AudioPlatform.h"
#include <audioclient.h>
#include <avrt.h>
#include <cmath>
#include <mmsystem.h>
#include <propkeydef.h>
#include <functiondiscoverykeys_devpkey.h>
#include <iostream>
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_core/juce_core.h>
#include <mmdeviceapi.h>
#include <mutex>
#include <thread>
#include <wrl/client.h>
namespace aw {
using Microsoft::WRL::ComPtr;
namespace {
const GUID floatSubtype = {3, 0, 0x10, {0x80, 0, 0, 0xaa, 0, 0x38, 0x9b, 0x71}};
std::string name(IMMDevice* device) {
    ComPtr<IPropertyStore> store;
    PROPVARIANT value;
    PropVariantInit(&value);
    std::string result;
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &store)) &&
        SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName, &value)) && value.vt == VT_LPWSTR)
        result = juce::String(value.pwszVal).toStdString();
    PropVariantClear(&value);
    return result;
}
std::wstring identity(IMMDevice* device) {
    LPWSTR p = nullptr;
    device->GetId(&p);
    std::wstring result = p ? p : L"";
    CoTaskMemFree(p);
    return result;
}
ComPtr<IMMDevice> find(IMMDeviceEnumerator* enumerator, EDataFlow flow, const std::string& query) {
    ComPtr<IMMDeviceCollection> devices;
    ComPtr<IMMDevice> result;
    if (SUCCEEDED(enumerator->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, &devices))) {
        UINT count = 0;
        devices->GetCount(&count);
        for (UINT i = 0; i < count; ++i) {
            ComPtr<IMMDevice> d;
            devices->Item(i, &d);
            if (name(d.Get()).find(query) != std::string::npos) {
                result = d;
                break;
            }
        }
    }
    return result;
}
ComPtr<IMMDevice> findAudioWire(IMMDeviceEnumerator* enumerator, EDataFlow flow) {
    if (flow == eRender) {
        for (const char* pattern : {"AudioWire Speaker", "Speakers (AudioWire)", "AudioWire"})
            if (auto d = find(enumerator, eRender, pattern))
                return d;
        return {};
    }
    for (const char* pattern : {"AudioWire Microphone", "Microphone Array (AudioWire)", "AudioWire"})
        if (auto d = find(enumerator, eCapture, pattern))
            return d;
    return {};
}
struct TimerResolution {
    bool active = false;
    TimerResolution() : active(timeBeginPeriod(1) == TIMERR_NOERROR) {}
    ~TimerResolution() {
        if (active)
            timeEndPeriod(1);
    }
};
bool isVbCableEndpoint(const std::string& deviceName) {
    return deviceName.find("CABLE Input") != std::string::npos ||
           deviceName.find("VB-Audio Virtual Cable") != std::string::npos ||
           deviceName.find("CABLE In ") != std::string::npos;
}
ComPtr<IMMDevice> findVbCable(IMMDeviceEnumerator* enumerator) {
    for (const char* pattern : {"CABLE Input", "Speakers (VB-Audio Virtual Cable)", "VB-Audio Virtual Cable"}) {
        if (auto d = find(enumerator, eRender, pattern))
            return d;
    }
    return {};
}
WAVEFORMATEXTENSIBLE floatFormat(int channels) {
    WAVEFORMATEXTENSIBLE f{};
    f.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    f.Format.nChannels = static_cast<WORD>(channels);
    f.Format.nSamplesPerSec = 48000;
    f.Format.wBitsPerSample = 32;
    f.Format.nBlockAlign = static_cast<WORD>(channels * 4);
    f.Format.nAvgBytesPerSec = 48000 * f.Format.nBlockAlign;
    f.Format.cbSize = 22;
    f.Samples.wValidBitsPerSample = 32;
    f.dwChannelMask = channels == 1 ? SPEAKER_FRONT_CENTER : SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    f.SubFormat = floatSubtype;
    return f;
}
float sample(const BYTE* p, int bits, bool floating) {
    if (floating && bits == 32) {
        float v;
        std::memcpy(&v, p, 4);
        return std::isfinite(v) ? v : 0;
    }
    if (bits == 16) {
        short v;
        std::memcpy(&v, p, 2);
        return v / 32768.0f;
    }
    if (bits == 24) {
        int v = static_cast<int>(p[0] | (p[1] << 8) | (p[2] << 16));
        if (v & 0x800000)
            v |= static_cast<int>(0xff000000);
        return v / 8388608.0f;
    }
    if (bits == 32) {
        int32_t v;
        std::memcpy(&v, p, 4);
        return static_cast<float>(v / 2147483648.0);
    }
    return 0;
}
// WASAPI packets need not represent a whole number of 48 kHz samples.
// Keep the unconsumed tail for the next packet instead of rounding down
// independently at every boundary.
struct CaptureConverter {
    juce::LagrangeInterpolator interpolator[2];
    std::array<float, 16384> raw[2], converted[2];
    int pending = 0;

    template <typename Write>
    void push(double ratio, int frames, Write write) {
        pending += frames;
        int offset = 0;
        // Leave one input sample for fractional phase at the next boundary.
        while (pending > 1) {
            const int out = std::min(16384, static_cast<int>((pending - 1) / ratio));
            if (!out)
                break;
            int used = 0;
            for (int ch = 0; ch < 2; ++ch)
                used = interpolator[ch].process(ratio, raw[ch].data() + offset, converted[ch].data(), out);
            write(converted[0].data(), converted[1].data(), out);
            offset += used;
            pending -= used;
        }
        for (auto& channel : raw)
            std::memmove(channel.data(), channel.data() + offset, pending * sizeof(float));
    }
};
} // namespace
class WinAudioBridge final : public AudioPlatform {
  public:
    ~WinAudioBridge() override {
        stop();
    }
    void start(const AudioOptions& options, AudioCallback cb) override {
        stop();
        captureReady_ = false;
        captureError_.clear();
        hasMic_ = false;
        speaker_.reset();
        driverQueued_ = 0;
        driverUnderruns_ = 0;
        driverOverruns_ = 0;
        driverActive_ = false;
        options_ = options;
        callback_ = std::move(cb);
        running_ = true;
        captureThread_ = std::thread([this] { capture(); });
        clockThread_ = std::thread([this] { clock(); });
    }
    void stop() override {
        running_ = false;
        if (captureThread_.joinable())
            captureThread_.join();
        if (clockThread_.joinable())
            clockThread_.join();
        useAsDefault(false);
    }
    int maxFrames() const override {
        return 480;
    }
    bool captureReady() const override {
        return captureReady_;
    }
    bool microphoneAvailable() const override {
        return hasMic_;
    }
    std::string status() const override {
        std::lock_guard<std::mutex> l(mutex_);
        if (!captureError_.empty())
            return captureError_;

        const auto spkMs = static_cast<unsigned>((speaker_.available() * 1000) / 48000);
        const auto micMs = static_cast<unsigned>((driverQueued_.load() * 1000) / AW_SAMPLE_RATE);
        return status_ + " (speaker ring: " + std::to_string(spkMs) + " ms, " +
               std::to_string(speaker_.empty.load()) + " empty ticks, " +
               std::to_string(speaker_.partial.load()) + " partial ticks, " +
               std::to_string(speaker_.trims.load()) + " trims, " +
               std::to_string(speaker_.corrections.load()) + " single-frame clock corrections, " +
               std::to_string(speaker_.droppedFrames.load()) + " dropped frames, " +
               std::to_string(speaker_.discontinuities.load()) + " WASAPI discontinuities)" +
               (driverActive_.load() ? " (mic driver: " + std::to_string(micMs) +
               " ms queued, " + std::to_string(driverUnderruns_.load()) + " underruns, " +
               std::to_string(driverOverruns_.load()) + " overruns)" : "");
    }
    std::string route() const override {
        return "Your connected iPhone";
    }
    std::vector<Device> captureDevices() const override {
        std::vector<Device> result;
        const auto initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ComPtr<IMMDeviceEnumerator> enumerator;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                       IID_PPV_ARGS(&enumerator)))) {
            ComPtr<IMMDeviceCollection> devices;
            if (SUCCEEDED(enumerator->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &devices))) {
                UINT count = 0;
                devices->GetCount(&count);
                for (UINT i = 0; i < count; ++i) {
                    ComPtr<IMMDevice> d;
                    devices->Item(i, &d);
                    auto n = name(d.Get());
                    if (isVbCableEndpoint(n))
                        continue;
                    result.push_back({n, n, "", 0});
                }
            }
        }
        if (SUCCEEDED(initialized))
            CoUninitialize();
        return result;
    }
    bool useAsDefault(bool enabled) override {
        std::lock_guard<std::mutex> l(mutex_);
        const auto initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (enabled && (speakerId_.empty() || micId_.empty())) {
            ComPtr<IMMDeviceEnumerator> enumerator;
            if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                           IID_PPV_ARGS(&enumerator)))) {
                if (auto spk = findAudioWire(enumerator.Get(), eRender))
                    speakerId_ = identity(spk.Get());
                if (auto mic = findAudioWire(enumerator.Get(), eCapture))
                    micId_ = identity(mic.Get());
            }
        }
        if (enabled && speakerId_.empty()) {
            if (SUCCEEDED(initialized))
                CoUninitialize();
            status_ = "Install the AudioWire audio driver before selecting it for all PC sound.";
            return false;
        }
        std::string error;
        const bool ok = switchDefaultAudio(speakerId_, micId_, !enabled, error);
        if (SUCCEEDED(initialized))
            CoUninitialize();
        if (!error.empty())
            status_ = error;
        return ok;
    }

  private:
    void report(std::string s) {
        std::lock_guard<std::mutex> l(mutex_);
        status_ = std::move(s);
    }
    void captureReport(std::string s) {
        std::lock_guard<std::mutex> l(mutex_);
        captureError_ = std::move(s);
    }
    void capture() {
        DWORD task = 0;
        HANDLE scheduling = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
        const auto initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        while (running_) {
            ComPtr<IMMDeviceEnumerator> enumerator;
            ComPtr<IMMDevice> device;
            ComPtr<IAudioClient> client;
            ComPtr<IAudioCaptureClient> reader;
            if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                        IID_PPV_ARGS(&enumerator)))) {
                captureReport("Windows audio is unavailable. Open Windows Sound settings.");
                juce::Thread::sleep(1000);
                continue;
            }
            if (auto awSpeaker = findAudioWire(enumerator.Get(), eRender)) {
                std::lock_guard<std::mutex> l(mutex_);
                speakerId_ = identity(awSpeaker.Get());
            }
            bool followingDefault = false;
            if (options_.captureDevice.empty()) {
                device = findAudioWire(enumerator.Get(), eRender);
                if (!device) {
                    enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
                    followingDefault = true;
                }
            } else {
                device = find(enumerator.Get(), eRender, options_.captureDevice);
                if (!device) {
                    enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
                    followingDefault = true;
                }
            }
            if (!device) {
                captureReport("No PC speakers found. Open Windows Sound settings.");
                juce::Thread::sleep(1000);
                continue;
            }
            if (options_.feedMicrophone && cableActive_.load() && isVbCableEndpoint(name(device.Get()))) {
                captureReport("Windows playback is set to VB-Audio Virtual Cable (used for your iPhone mic). "
                              "Select your speakers or Virtual Speakers in Windows Sound settings.");
                juce::Thread::sleep(1000);
                continue;
            }
            const std::wstring activeCaptureId = identity(device.Get());
            if (FAILED(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                        reinterpret_cast<void**>(client.GetAddressOf())))) {
                juce::Thread::sleep(500);
                continue;
            }
            WAVEFORMATEX* format = nullptr;
            if (FAILED(client->GetMixFormat(&format))) {
                juce::Thread::sleep(500);
                continue;
            }
            bool floating =
                format->wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
                (format->wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
                 IsEqualGUID(reinterpret_cast<WAVEFORMATEXTENSIBLE*>(format)->SubFormat, floatSubtype));
            const auto bits = format->wBitsPerSample, channels = format->nChannels;
            const double ratio = format->nSamplesPerSec / 48000.0;
            HANDLE wakeEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            bool eventDriven = false;
            HRESULT hr = E_FAIL;
            if (wakeEvent) {
                hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                        AUDCLNT_STREAMFLAGS_LOOPBACK | AUDCLNT_STREAMFLAGS_EVENTCALLBACK, 200000,
                                        0, format, nullptr);
                if (SUCCEEDED(hr) && SUCCEEDED(client->SetEventHandle(wakeEvent)))
                    eventDriven = true;
                else {
                    CloseHandle(wakeEvent);
                    wakeEvent = nullptr;
                    client.Reset();
                    // Retain a failed reactivation result. The initial Initialize
                    // can succeed even when SetEventHandle failed.
                    hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                          reinterpret_cast<void**>(client.GetAddressOf()));
                    if (SUCCEEDED(hr))
                        hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 200000, 0,
                                                format, nullptr);
                }
            } else {
                hr = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_LOOPBACK, 200000, 0, format,
                                        nullptr);
            }
            CoTaskMemFree(format);
            if (FAILED(hr) || FAILED(client->GetService(IID_PPV_ARGS(&reader))) || FAILED(client->Start())) {
                if (wakeEvent)
                    CloseHandle(wakeEvent);
                captureReport("PC sound could not start. Check Windows Sound settings.");
                juce::Thread::sleep(500);
                continue;
            }
            captureReport("");
            captureReady_ = true;
            CaptureConverter converter;
            bool healthy = true;
            auto lastDefaultCheck = std::chrono::steady_clock::now();
            while (running_ && healthy) {
                const auto now = std::chrono::steady_clock::now();
                if (followingDefault && now - lastDefaultCheck >= std::chrono::seconds(1)) {
                    lastDefaultCheck = now;
                    ComPtr<IMMDevice> currentDefault;
                    if (SUCCEEDED(enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &currentDefault)) &&
                        currentDefault && identity(currentDefault.Get()) != activeCaptureId) {
                        healthy = false;
                        break;
                    }
                }
                if (options_.feedMicrophone && cableActive_.load() &&
                    isVbCableEndpoint(name(device.Get()))) {
                    healthy = false;
                    break;
                }
                UINT frames = 0;
                hr = reader->GetNextPacketSize(&frames);
                if (FAILED(hr)) {
                    healthy = false;
                    break;
                }
                while (frames && running_) {
                    BYTE* data = nullptr;
                    DWORD flags = 0;
                    UINT count = 0;
                    hr = reader->GetBuffer(&data, &count, &flags, nullptr, nullptr);
                    if (FAILED(hr)) {
                        healthy = false;
                        break;
                    }
                    if (flags & AUDCLNT_BUFFERFLAGS_DATA_DISCONTINUITY)
                        ++speaker_.discontinuities;
                    if (count <= 8192 && channels > 0 && ratio > 0 &&
                        count + converter.pending <= converter.raw[0].size()) {
                        for (UINT i = 0; i < count; ++i)
                            for (int ch = 0; ch < 2; ++ch)
                                converter.raw[ch][converter.pending + i] =
                                    (flags & AUDCLNT_BUFFERFLAGS_SILENT)
                                        ? 0
                                        : sample(data + (i * channels +
                                                         std::min(ch, static_cast<int>(channels) - 1)) *
                                                            (bits / 8),
                                                 bits, floating);
                        if (std::abs(ratio - 1.0) < 0.0001) {
                            speaker_.write(converter.raw[0].data(), converter.raw[1].data(), count);
                        } else {
                            converter.push(ratio, count, [this](const float* l, const float* r, int n) {
                                speaker_.write(l, r, n);
                            });
                        }
                    } else
                        speaker_.droppedFrames += count;
                    if (FAILED(reader->ReleaseBuffer(count)) || FAILED(reader->GetNextPacketSize(&frames))) {
                        healthy = false;
                        break;
                    }
                }
                if (eventDriven && wakeEvent)
                    WaitForSingleObject(wakeEvent, 10);
                else
                    Sleep(2);
            }
            captureReady_ = false;
            client->Stop();
            if (wakeEvent)
                CloseHandle(wakeEvent);
        }
        if (scheduling)
            AvRevertMmThreadCharacteristics(scheduling);
        if (SUCCEEDED(initialized))
            CoUninitialize();
    }
    void clock() {
        TimerResolution timerRes;
        DWORD task = 0;
        HANDLE scheduling = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
        HANDLE timer =
            CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        const auto initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        HANDLE driver = INVALID_HANDLE_VALUE;
        ComPtr<IMMDeviceEnumerator> enumerator;
        ComPtr<IMMDevice> cable, realSpeaker;
        ComPtr<IAudioClient> cableClient, mirrorClient;
        ComPtr<IAudioRenderClient> cableWriter, mirrorWriter;
        auto openOutput = [&](IMMDevice* d, ComPtr<IAudioClient>& client,
                              ComPtr<IAudioRenderClient>& writer) {
            if (!d)
                return false;
            auto f = floatFormat(2);
            return SUCCEEDED(d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                                         reinterpret_cast<void**>(client.GetAddressOf()))) &&
                   SUCCEEDED(client->Initialize(AUDCLNT_SHAREMODE_SHARED,
                                                AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                                    AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                                400000, 0, &f.Format, nullptr)) &&
                   SUCCEEDED(client->GetService(IID_PPV_ARGS(&writer))) && SUCCEEDED(client->Start());
        };
        auto writeOutput = [&](ComPtr<IAudioClient>& client, ComPtr<IAudioRenderClient>& writer,
                               const float* mono, const float* l, const float* r) {
            if (!client || !writer)
                return;
            UINT size = 0, padding = 0;
            client->GetBufferSize(&size);
            if (FAILED(client->GetCurrentPadding(&padding)) || size - padding < 480)
                return;
            BYTE* data = nullptr;
            if (SUCCEEDED(writer->GetBuffer(480, &data))) {
                auto* out = reinterpret_cast<float*>(data);
                for (int i = 0; i < 480; ++i) {
                    out[i * 2] = mono ? mono[i] : l[i];
                    out[i * 2 + 1] = mono ? mono[i] : r[i];
                }
                writer->ReleaseBuffer(480, 0);
            }
        };
        CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator));
        if (enumerator) {
            cable = findVbCable(enumerator.Get());
            if (auto spk = findAudioWire(enumerator.Get(), eRender)) {
                std::lock_guard<std::mutex> l(mutex_);
                speakerId_ = identity(spk.Get());
            }
            if (auto mic = findAudioWire(enumerator.Get(), eCapture)) {
                std::lock_guard<std::mutex> l(mutex_);
                micId_ = identity(mic.Get());
            }
            if (options_.feedMicrophone && cable)
                openOutput(cable.Get(), cableClient, cableWriter);
            cableActive_.store(cableWriter != nullptr);
            enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &realSpeaker);
            if (options_.mirror && realSpeaker &&
                name(realSpeaker.Get()).find("AudioWire") == std::string::npos)
                openOutput(realSpeaker.Get(), mirrorClient, mirrorWriter);
        }
        std::array<float, 480> l{}, r{}, mic{};
        const float* input[] = {l.data(), r.data()};
        float* output[] = {mic.data()};
        auto deadline = std::chrono::steady_clock::now();
        int retry = 0;
        DriverQueue driverQueue;
        std::array<short, AW_BLOCK_SAMPLES> leftOut{};
        bool skipped = false;
        while (running_) {
            if (options_.feedMicrophone && driver == INVALID_HANDLE_VALUE && retry++ % 100 == 0) {
                driver = CreateFileW(AW_DEVICE_PATH, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                     0, nullptr);
                if (driver == INVALID_HANDLE_VALUE && !cableWriter && enumerator) {
                    cable = findVbCable(enumerator.Get());
                    if (cable)
                        openOutput(cable.Get(), cableClient, cableWriter);
                }
                driverActive_.store(driver != INVALID_HANDLE_VALUE);
                cableActive_.store(driver == INVALID_HANDLE_VALUE && cableWriter != nullptr);
                hasMic_ = driver != INVALID_HANDLE_VALUE || cableWriter != nullptr;
                report(driver != INVALID_HANDLE_VALUE ? "AudioWire audio devices ready"
                       : cableWriter ? "Using your existing microphone audio connection"
                                     : "Speaker mode works. Install the AudioWire audio driver to use your "
                                       "iPhone microphone.");
            }
            speaker_.read(l.data(), r.data());
            callback_(input, output, 480);
            if (driver != INVALID_HANDLE_VALUE) {
                AW_AUDIO_BLOCK block{};
                block.version = AW_ABI_VERSION;
                block.count = 480;
                for (int i = 0; i < 480; ++i)
                    block.samples[i] = static_cast<short>(std::clamp(mic[i], -1.0f, 1.0f) * 32767);
                DWORD done = 0;
                AW_STATS stats{};
                auto step = DriverQueue::Step::write;
                if (DeviceIoControl(driver, IOCTL_AUDIOWIRE_STATS, nullptr, 0, &stats, sizeof(stats), &done,
                                    nullptr) &&
                    done == sizeof(stats)) {
                    driverQueued_.store(stats.queued, std::memory_order_relaxed);
                    driverUnderruns_.store(stats.underruns, std::memory_order_relaxed);
                    driverOverruns_.store(stats.overruns, std::memory_order_relaxed);
                    step = driverQueue.next(stats.queued);
                }
                auto write = [&](AW_AUDIO_BLOCK& b) {
                    return DeviceIoControl(driver, IOCTL_AUDIOWIRE_WRITE, &b, sizeof(b), nullptr, 0, &done,
                                           nullptr) != FALSE;
                };
                bool written = true;
                if (step == DriverQueue::Step::skip) {
                    if (!skipped)
                        std::copy_n(block.samples, leftOut.size(), leftOut.begin());
                    skipped = true;
                } else {
                    if (step == DriverQueue::Step::restart) {
                        AW_AUDIO_BLOCK silence{};
                        silence.version = AW_ABI_VERSION;
                        silence.count = AW_BLOCK_SAMPLES;
                        DeviceIoControl(driver, IOCTL_AUDIOWIRE_RESET, nullptr, 0, nullptr, 0, &done, nullptr);
                        written = write(silence) && write(silence);
                    } else if (skipped)
                        joinBlocks(leftOut.data(), block.samples, static_cast<int>(leftOut.size()));
                    skipped = false;
                    written = written && write(block);
                }
                if (!written) {
                    CloseHandle(driver);
                    driver = INVALID_HANDLE_VALUE;
                    driverActive_.store(false);
                    hasMic_ = cableWriter != nullptr;
                }
            } else
                writeOutput(cableClient, cableWriter, mic.data(), nullptr, nullptr);
            writeOutput(mirrorClient, mirrorWriter, nullptr, l.data(), r.data());
            deadline += std::chrono::milliseconds(10);
            if (deadline < std::chrono::steady_clock::now() - std::chrono::milliseconds(30))
                deadline = std::chrono::steady_clock::now();
            if (timer) {
                auto remaining = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                     deadline - std::chrono::steady_clock::now())
                                     .count();
                if (remaining > 0) {
                    LARGE_INTEGER due;
                    due.QuadPart = -std::max<LONGLONG>(1, remaining / 100);
                    if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
                        WaitForSingleObject(timer, INFINITE);
                    else
                        std::this_thread::sleep_until(deadline);
                }
            } else
                std::this_thread::sleep_until(deadline);
        }
        if (timer)
            CloseHandle(timer);
        if (scheduling)
            AvRevertMmThreadCharacteristics(scheduling);
        if (driver != INVALID_HANDLE_VALUE)
            CloseHandle(driver);
        if (cableClient)
            cableClient->Stop();
        cableActive_.store(false);
        if (mirrorClient)
            mirrorClient->Stop();
        if (SUCCEEDED(initialized))
            CoUninitialize();
    }
    AudioOptions options_;
    AudioCallback callback_;
    std::atomic<bool> running_{false}, hasMic_{false}, captureReady_{false}, cableActive_{false},
        driverActive_{false};
    std::atomic<std::uint64_t> driverUnderruns_{0}, driverOverruns_{0};
    std::atomic<std::uint32_t> driverQueued_{0};
    std::thread captureThread_, clockThread_;
    SpeakerCapture speaker_;
    mutable std::mutex mutex_;
    std::string captureError_;
    std::string status_ = "Checking Windows audio...";
    std::wstring speakerId_, micId_;
};
int runAudioTest() {
    for (int hz : {8000, 24000, 44100, 88200, 96000, 192000}) {
        auto converter = std::make_unique<CaptureConverter>();
        const double ratio = hz / 48000.;
        int received = 0, sent = 0, packet = 0;
        bool continuous = true;
        while (sent < hz * 3) {
            const int n = std::min(hz * 3 - sent, packet++ % 2 ? 512 : 137);
            for (int i = 0; i < n; ++i) {
                const float v = static_cast<float>(std::sin((sent + i) * 440 * 6.283185307179586 / hz));
                converter->raw[0][converter->pending + i] = v;
                converter->raw[1][converter->pending + i] = -v;
            }
            converter->push(ratio, n, [&](const float* l, const float* r, int count) {
                for (int i = 0; i < count; ++i, ++received) {
                    const double expected = std::sin((received * ratio - 2) * 440 * 6.283185307179586 / hz);
                    if (received > 30 && (std::abs(l[i] - expected) > .002 || l[i] != -r[i]))
                        continuous = false;
                }
            });
            sent += n;
        }
        if (!continuous || std::abs(received - 144000) > 12) {
            std::cerr << "FAIL: capture conversion at " << hz << " Hz produced " << received << " frames\n";
            return 1;
        }
    }
    auto audio = std::make_unique<WinAudioBridge>();
    AudioOptions options;
    options.feedMicrophone = false;
    options.mode = Mode::speaker;
    std::atomic<int> blocks{0};
    audio->start(options, [&](const float* const* input, float* const* output, int frames) {
        if (frames == 480 && input && input[0] && input[1])
            ++blocks;
        std::fill_n(output[0], frames, 0.0f);
    });
    for (int i = 0; i < 100 && (!audio->captureReady() || blocks < 100); ++i)
        juce::Thread::sleep(20);
    const bool ok = audio->captureReady() && blocks >= 100;
    const auto status = audio->status();
    audio->stop();
    if (ok) {
        std::cout << "PASS: WASAPI loopback capture opened and 10 ms audio callbacks ran; microphone "
                     "injection disabled\n";
        return 0;
    }
    std::cerr << "FAIL: Windows audio smoke check: " << status << " (" << blocks.load() << " callbacks)\n";
    return 1;
}
std::unique_ptr<AudioPlatform> makeAudioPlatform() {
    return std::make_unique<WinAudioBridge>();
}
} // namespace aw
