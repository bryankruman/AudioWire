// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "core/Types.h"
#include <functional>
#include <memory>
namespace aw {
using AudioCallback = std::function<void(const float* const*, float* const*, int)>;
struct AudioOptions {
    Mode mode = Mode::speakerphone;
    bool mix = false, aec = true, background = true, force44100 = false, mirror = false,
         feedMicrophone = true;
    std::string captureDevice;
};
class AudioPlatform {
  public:
    virtual ~AudioPlatform() = default;
    virtual void start(const AudioOptions&, AudioCallback) = 0;
    virtual void stop() = 0;
    virtual double sampleRate() const {
        return 48000;
    }
    virtual int maxFrames() const {
        return 4096;
    }
    virtual bool captureReady() const {
        return false;
    }
    virtual bool microphoneAvailable() const = 0;
    virtual std::string status() const = 0;
    virtual std::string route() const = 0;
    virtual bool interrupted() const {
        return false;
    }
    virtual bool canStart(bool /*allowBackground*/) const {
        return true;
    }
    virtual void resume() {}
    virtual bool needsRestart() {
        return false;
    }
    virtual bool lowPower() const {
        return false;
    }
    virtual double battery() const {
        return -1;
    }
    virtual std::vector<Device> captureDevices() const {
        return {};
    }
    virtual bool useAsDefault(bool) = 0;
};
enum class MicPermission { undetermined, granted, denied };
std::unique_ptr<AudioPlatform> makeAudioPlatform();
int runAudioTest();
// Asks Wi-Fi to send this socket's packets to the address ahead of ordinary traffic. Ends when the result is
// released. Null when the system refuses; sound then travels as ordinary traffic.
std::shared_ptr<void> prioritizeVoice(int socket, const std::string& host, std::uint16_t port);
std::string defaultDeviceName();
void setAutostart(bool);
void openSoundSettings();
void openPermissionSettings();
MicPermission microphonePermissionStatus();
void requestMicrophonePermission(std::function<void(bool)> completion);
// Phone only. Opens the camera over the app and returns the pairing link from the PC's QR code. It handles
// camera permission itself and does not call back when the user closes it.
void scanPairingCode(void* nativeView, std::function<void(std::string)> found);
struct ScreenInsets {
    int top = 0, left = 0, bottom = 0, right = 0;
};
// Space taken by the notch, status bar and home indicator.
ScreenInsets screenInsets(void* nativeView);
} // namespace aw
