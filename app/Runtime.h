// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Finder.h"
#include "Settings.h"
#include "core/AudioStats.h"
#include "core/Control.h"
#include "core/Discovery.h"
#include "core/KeyStore.h"
#include "core/Pairing.h"
#include "core/SecureTransport.h"
#include "core/Session.h"
#include "core/Transport.h"
#include <deque>
#include <juce_events/juce_events.h>
#include <map>
#include <mutex>
#include <thread>
namespace aw {
struct Snapshot {
    State state = State::idle;
    std::string peer, error, driver, route;
    // The PC a connection attempt is in progress with; empty when there is none.
    std::string connectingTo;
    bool bonjourBlocked = false;
    std::vector<Device> devices;
    double latencyMs = 0, battery = -1;
    uint64_t packets = 0, rejected = 0, lost = 0, dropouts = 0, remoteLost = 0;
    int bufferMs = 40, longestWaitMs = 0, longestNetworkLoopMs = 0;
    uint64_t slowNetworkLoops = 0;
    bool voicePriority = false, canSendDiagnostics = false, sendingDiagnostics = false;
    std::string reportStatus, receivedAt;
    uint64_t sendFailures = 0, longInterruptions = 0;
    bool micAvailable = false, muted = false;
    float input = 0, output = 0, volume = 0.8f;
    int triesLeft = 5, pairSeconds = 0;
};
class Runtime {
  public:
    Runtime(Role, Settings, bool persist = true);
    ~Runtime();
    void start();
    void pairNew();
    void connect(Device, const std::string& code);
    void disconnect();
    // Looks for PCs again from the start, for example after the app returns to the foreground.
    void searchAgain();
    void foregrounded();
    void forget(const std::string& id);
    void setControl(Control);
    void updateSettings(const Settings&);
    Settings settings() const;
    Snapshot snapshot() const;
    std::string pairingCode() const;
    std::string pairingUrl() const;
    uint16_t tcpPort() const {
        return tcpPort_;
    }
    uint16_t udpPort() const {
        return udpPort_.load();
    }
    uint16_t probePort() const {
        return probePort_;
    }
    std::string diagnostics() const;
    void sendDiagnostics();
    std::string receivedDiagnostics() const;
    void process(const float* const*, float* const*, int);
    void beginPhoneAudioStart() {
        phoneAudioStarting_ = true;
    }
    void attachAudioInfo(double rate, int frames, bool microphone, std::string status, std::string route,
                         bool started = false);
    void reportError(std::string error) {
        std::lock_guard<std::mutex> l(mutex_);
        snapshot_.error = std::move(error);
    }
    void gateMicrophone() {
        gateFrames_ = static_cast<int>(rate_.load() / 2);
    }

  private:
    friend int runNetworkTest();
    void run();
    void openAudioSocket();
    void detachAudio();
    void notify() {
        wake_.signal();
    }
    std::thread network_;
    std::atomic<bool> stopping_{false};
#ifdef __APPLE__
    std::atomic<bool> networkQoS_{false};
#endif
    juce::WaitableEvent wake_;
    void serverHandshake(std::unique_ptr<juce::StreamingSocket>);
    void clientHandshake(const Device&, const std::string&);
    void establish(std::unique_ptr<juce::StreamingSocket>, const Device&, uint16_t, SessionKeys);
    void teardown(bool retry);
    void handleControl(const Control&);
    void publish();
    void deviceFound(const Device&, bool byBonjour);
    void answerProbes();
    void remember(Device);
    void sendJson(juce::StreamingSocket&, const juce::var&);
    juce::var readJson(juce::StreamingSocket&);
    Bytes readFrame(juce::StreamingSocket&);
    void writeFrame(juce::StreamingSocket&, const Bytes&);
    void exactRead(juce::StreamingSocket&, void*, int);
    void sendControl(const Control&);
    void pumpControl();
    void flushControl();
    void applyPriority(bool);
    void finishReport(const std::string& status);
    Role role_;
    bool persist_;
    mutable std::mutex mutex_;
    Settings settings_;
    Snapshot snapshot_;
    Session session_;
    PairingGate gate_;
    std::string code_;
    uint64_t pairingGeneration_ = 0;
    PairingGate::Clock::time_point codeExpires_{};
    std::unique_ptr<KeyStore> keys_;
    std::unique_ptr<Discovery> discovery_;
    std::unique_ptr<juce::StreamingSocket> listener_, control_;
    std::unique_ptr<juce::DatagramSocket> udp_, probe_;
    std::shared_ptr<void> voicePriority_;
    Bytes incoming_, outgoing_;
    std::size_t incomingSize_ = 4, outgoingOffset_ = 0;
    double readDeadline_ = 0, writeDeadline_ = 0;
    std::string receivedDiagnostics_, remoteReportOwner_;
    std::uint64_t connection_ = 0;
    std::uint32_t reportId_ = 0;
    double reportDeadline_ = 0;
    std::unique_ptr<Finder> finder_;
    struct Sighting {
        std::optional<Device> bonjour, routed;
    };
    std::map<std::string, Sighting> sightings_;
    uint16_t tcpPort_ = 0, probePort_ = 0, remotePort_ = 0;
    std::atomic<uint16_t> udpPort_{0};
    Device remote_;
    std::unique_ptr<Transport> transport_;
    std::unique_ptr<SecureTransport> audioSecure_, controlSecure_;
    std::atomic<Transport*> realtime_{nullptr};
    std::atomic<bool> phoneAudioStarting_{false};
    std::atomic<unsigned> callbacks_{0};
    std::atomic<int> mode_{0}, quality_{0};
    std::atomic<bool> mute_{false}, micAvailable_{false};
    std::atomic<float> volume_{0.8f}, inputMeter_{0}, outputMeter_{0};
    std::atomic<double> rate_{48000};
    std::atomic<int> frames_{4096};
    std::atomic<int> gateFrames_{24000};
    std::deque<std::function<void()>> commands_;
    bool disconnectRequested_ = false;
    double disconnectDeadline_ = 0;
    double lastPing_ = 0, lastBattery_ = -2;
    uint64_t packets_ = 0, rejected_ = 0, sendFailures_ = 0;
    std::atomic<unsigned> mediaReconnects_{0};
    Session::Clock::time_point nextMediaRecovery_{};
    PeakStats sentLevels_, decodedLevels_, outputLevels_;
    OutputLimiter limiter_;
    std::atomic<int> actualFrames_{0}, frameChanges_{0}, maxCallbackDelayMs_{0};
    std::int64_t lastCallbackUs_ = 0;
    double lastNetworkLoop_ = 0;
    int longestNetworkLoopMs_ = 0;
    uint64_t slowNetworkLoops_ = 0;
    double latencyMs_ = 0;
    std::array<float, 4096> silence_{};
    std::array<float, 4096> micScratch_{};
};
std::string lanAddress();
int runNetworkTest();
} // namespace aw
