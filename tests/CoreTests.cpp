// SPDX-License-Identifier: GPL-3.0-or-later
#include "core/AudioStats.h"
#include "core/Control.h"
#include "core/Pairing.h"
#include "core/PhoneAudioRecovery.h"
#include "core/Probe.h"
#include "core/RevertGrace.h"
#include "core/SecureTransport.h"
#include "core/Session.h"
#include "core/Transport.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <iostream>
#include <sodium.h>
#include <stdexcept>
#include <thread>
using namespace aw;
static int checks = 0;
void check(bool value, const char* name) {
    ++checks;
    if (!value)
        throw std::runtime_error(name);
}
template <class F> void rejects(F f, const char* name) {
    bool rejected = false;
    try {
        f();
    } catch (const std::exception&) {
        rejected = true;
    }
    check(rejected, name);
}
void pairingTests() {
    Pairing pc(Role::pc, "012345", "pc", "phone"), phone(Role::phone, "012345", "pc", "phone");
    auto a = pc.finish(phone.message()), b = phone.finish(pc.message());
    check(a == b, "matching PAKE key");
    check(pc.verifyConfirmation(a, phone.confirmation(b, Role::phone), Role::phone), "mutual confirmation");
    check(!pc.verifyConfirmation(a, phone.confirmation(b, Role::pc), Role::phone),
          "confirmation role binding");
    rejects([&] { pc.finish(phone.message()); }, "exchange cannot be reused");
    Pairing wrong(Role::phone, "012346", "pc", "phone"), server(Role::pc, "012345", "pc", "phone");
    auto c = server.finish(wrong.message()), d = wrong.finish(server.message());
    check(c != d, "wrong code derives different keys");
    check(!server.verifyConfirmation(c, wrong.confirmation(d, Role::phone), Role::phone),
          "wrong code cannot confirm");
    Pairing id1(Role::pc, "012345", "pc", "phone"), id2(Role::phone, "012345", "other-pc", "phone");
    check(id1.finish(id2.message()) != id2.finish(id1.message()), "identity transcript binding");
    Pairing invalid(Role::pc, "012345", "pc", "phone");
    Key garbage{};
    garbage.fill(255);
    rejects([&] { invalid.finish(garbage); }, "invalid curve point");
    rejects([] { Pairing p(Role::pc, "12345", "pc", "phone"); }, "short code");
    rejects([] { Pairing p(Role::pc, "12345x", "pc", "phone"); }, "nonnumeric code");
    rejects([] { unhex("abcdef"); }, "short encoded key");
    rejects([] { unhex(std::string(64, 'z')); }, "invalid encoded key");
    check(unhex(hex(a)) == a, "hex round trip");
    PairingGate gate;
    auto now = PairingGate::Clock::now();
    check(!gate.available(now), "pairing closed by default");
    gate.open(now);
    check(gate.available(now), "pairing window opens");
    check(!gate.available(now + std::chrono::seconds(120)), "pairing window expires");
    for (int i = 0; i < 5; ++i)
        gate.failure();
    check(!gate.available(now) && gate.triesLeft() == 0, "five attempts lock pairing");
}
void secureTests() {
    auto key = randomKey(), a = randomKey(), b = randomKey();
    auto p = deriveSessionKeys(key, a, b, Role::pc), q = deriveSessionKeys(key, a, b, Role::phone);
    check(p.transmit == q.receive && p.receive == q.transmit && p.transmit != p.receive, "directional keys");
    check(deriveSessionKeys(key, a, randomKey(), Role::pc).transmit != p.transmit, "fresh session nonces");
    SecureTransport tx(p), rx(q), reflection(p);
    Bytes plain = {1, 2, 3, 4};
    auto packet = tx.seal(PacketKind::audio, plain.data(), plain.size());
    check(!reflection.open(packet.data(), packet.size()), "reflection rejected");
    auto opened = rx.open(packet.data(), packet.size());
    check(opened && opened->body == plain, "authenticated encryption round trip");
    check(!rx.open(packet.data(), packet.size()), "replay rejected");
    auto n1 = tx.seal(PacketKind::audio, plain.data(), plain.size()),
         n2 = tx.seal(PacketKind::control, plain.data(), plain.size());
    auto corrupt = n2;
    corrupt.back() ^= 1;
    check(!rx.open(corrupt.data(), corrupt.size()), "ciphertext tampering rejected");
    corrupt = n2;
    corrupt[6] = 255;
    check(!rx.open(corrupt.data(), corrupt.size()), "unauthenticated counter cannot advance window");
    check(rx.open(n2.data(), n2.size()).has_value(), "receive after forgery");
    check(rx.open(n1.data(), n1.size()).has_value(), "out of order within replay window");
    check(!rx.open(n1.data(), n1.size()), "out of order replay rejected");
    for (int i = 0; i < 70; ++i) {
        auto n = tx.seal(PacketKind::audio, plain.data(), plain.size());
        check(rx.open(n.data(), n.size()).has_value(), "window advance");
    }
    check(!rx.open(packet.data(), packet.size()), "old replay rejected");
    check(!rx.open(packet.data(), 7), "truncated header");
    auto empty = tx.seal(PacketKind::control, nullptr, 0);
    auto e = rx.open(empty.data(), empty.size());
    check(e && e->body.empty(), "empty payload");
}
void sessionTests() {
    Session s;
    auto t = Session::Clock::now();
    s.discover();
    check(s.state() == State::discovering, "discover state");
    s.beginPairing();
    s.connected(t);
    check(s.state() == State::connected, "connected state");
    rejects([&] { s.beginPairing(); }, "cannot replace connected peer");
    check(!s.timedOut(t + std::chrono::seconds(2)), "heartbeat healthy");
    check(s.timedOut(t + std::chrono::seconds(4)), "heartbeat timeout");
    s.received(t + std::chrono::seconds(3));
    check(!s.timedOut(t + std::chrono::seconds(4)) && s.audioStalled(t + std::chrono::seconds(4)),
          "live controls do not hide a stalled audio stream");
    s.receivedAudio(t + std::chrono::seconds(7));
    check(s.timedOut(t + std::chrono::seconds(7)) && !s.audioStalled(t + std::chrono::seconds(7)),
          "audio does not hide lost controls");
    s.audioSent(false, t + std::chrono::seconds(7));
    s.receivedAudio(t + std::chrono::seconds(10));
    check(!s.audioStalled(t + std::chrono::seconds(10)), "one failed write then pause is not a stall");
    s.audioSent(false, t + std::chrono::seconds(10));
    check(s.audioStalled(t + std::chrono::seconds(10)), "sustained UDP write failure");
    s.audioSent(true, t + std::chrono::seconds(10));
    check(!s.audioStalled(t + std::chrono::seconds(10)), "successful write clears transient error");
    s.lost(t);
    check(!s.retryDue(t) && s.retryDue(t + std::chrono::seconds(1)), "first reconnect one second");
    s.retryFailed(t);
    check(!s.retryDue(t + std::chrono::seconds(1)) && s.retryDue(t + std::chrono::seconds(2)),
          "backoff doubles");
    for (int i = 0; i < 10; ++i)
        s.retryFailed(t);
    check(!s.retryDue(t + std::chrono::seconds(14)) && s.retryDue(t + std::chrono::seconds(15)),
          "backoff caps at fifteen seconds");
    s.networkAvailable(t);
    check(s.retryDue(t), "network return retries immediately");
    s.connected(t);
    check(s.attempts() == 0, "successful reconnect resets retries");
    s.disconnect();
    s.networkAvailable(t);
    check(s.state() == State::idle && !s.retryDue(t), "explicit disconnect stops retries");
}
void recoveryTests() {
    using namespace std::chrono_literals;
    using Stall = PhoneAudioRecovery::Stall;
    PhoneAudioRecovery recovery;
    const auto t = PhoneAudioRecovery::Clock::now();
    recovery.started(t, 0, 0);
    check(recovery.canStart(true, true) && !recovery.canStart(true, false), "respect background preference");
    check(recovery.poll(t + 1s, 0, 0, true) == Stall::none, "startup grace");
    check(recovery.poll(t + 1500ms, 0, 10, true) == Stall::render, "missing render callbacks");
    recovery.started(t + 2s, 0, 10);
    check(recovery.poll(t + 5s, 50, 10, true) == Stall::microphone, "input alone stopped");
    check(recovery.poll(t + 6s, 60, 10, false) == Stall::none, "speaker only needs no input");
    check(recovery.poll(t + 30s, 100, 100, true) == Stall::none, "healthy callbacks after timer pause");
    recovery.legacyInterruption(false, false);
    check(!recovery.canStart(false, true) && recovery.poll(t + 60s, 100, 100, true) == Stall::none,
          "no watchdog restart during a call");
    recovery.ended(true);
    check(recovery.canStart(true, true) && !recovery.canStart(true, false), "resume in background only if enabled");
    recovery.legacyInterruption(false, false);
    recovery.becameActive();
    check(recovery.canStart(false, false), "foreground recovers missing end notification");
    recovery.legacyInterruption(true, true);
    check(recovery.canStart(false, false), "late suspension notice does not strand foreground audio");
    recovery.systemDeactivated();
    recovery.becameActive();
    check(recovery.paused(), "app activation cannot override system deactivation");
    recovery.ended(true);
    check(recovery.canStart(false, true), "system recommended resumption");
    recovery.legacyInterruption(false, true);
    recovery.ended(false);
    recovery.becameActive();
    check(recovery.paused(), "no automatic start without resume hint");
    recovery.resume();
    check(recovery.canStart(false, true), "manual resume available");
    recovery.requireUser();
    recovery.ended(true);
    recovery.becameActive();
    check(recovery.paused(), "media reset needs user action");
}
void revertGraceTests() {
    using namespace std::chrono_literals;
    const auto t = RevertGrace::Clock::now();
    // Never connected: never reverts.
    {
        RevertGrace grace(8s);
        check(!grace.update(State::idle, true, t) && !grace.pending(), "idle never reverts");
        check(!grace.update(State::reconnecting, true, t + 1s) && !grace.pending(),
              "reconnecting without prior connection does not arm grace");
        check(!grace.update(State::reconnecting, true, t + 20s), "expired without prior connection");
        check(!grace.update(State::idle, true, t + 21s), "idle after unconnected reconnect");
    }
    // Brief reconnect preserves defaults; subsequent deliberate disconnect reverts immediately.
    {
        RevertGrace grace(8s);
        check(!grace.update(State::connected, true, t), "connected holds defaults");
        check(!grace.update(State::reconnecting, true, t + 1s) && grace.pending(),
              "link loss starts grace period instead of immediate revert");
        check(!grace.update(State::reconnecting, true, t + 8s) && grace.pending(),
              "still inside grace before deadline");
        check(!grace.update(State::connected, true, t + 8500ms) && !grace.pending(),
              "reconnect cancels grace without reverting");
        check(grace.update(State::idle, true, t + 9s) && !grace.pending(),
              "deliberate disconnect reverts immediately");
        check(!grace.update(State::idle, true, t + 10s), "deliberate disconnect reverts only once");
    }
    // Real outage reverts once when grace expires.
    {
        RevertGrace grace(8s);
        check(!grace.update(State::connected, true, t), "connected before outage");
        check(!grace.update(State::reconnecting, true, t + 1s) && grace.pending(), "outage arms grace");
        check(!grace.update(State::reconnecting, true, t + 8999ms) && grace.pending(),
              "no early revert before grace elapses");
        check(grace.update(State::reconnecting, true, t + 9s) && !grace.pending(),
              "outage reverts once grace expires");
        check(!grace.update(State::reconnecting, true, t + 20s) && !grace.pending(),
              "outage does not repeat revert");
        check(!grace.update(State::idle, true, t + 21s), "idle after already-reverted outage");
    }
    // Stopping reconnect mid-grace reverts immediately.
    {
        RevertGrace grace(8s);
        grace.update(State::connected, true, t);
        check(!grace.update(State::reconnecting, true, t + 1s) && grace.pending(), "mid-grace armed");
        check(grace.update(State::idle, true, t + 3s) && !grace.pending(),
              "cancelled reconnect reverts immediately");
        check(!grace.update(State::idle, true, t + 4s), "cancelled reconnect reverts only once");
    }
    // Disabling auto-revert suppresses restoration and cancelling mid-grace disarms deadline.
    {
        RevertGrace grace(8s);
        grace.update(State::connected, true, t);
        check(!grace.update(State::reconnecting, true, t + 1s) && grace.pending(), "armed before opt-out");
        check(!grace.update(State::reconnecting, false, t + 2s) && !grace.pending(),
              "turning off auto-revert cancels grace");
        check(!grace.update(State::reconnecting, true, t + 20s),
              "re-enabling auto-revert while disconnected does not spuriously revert");
        grace.update(State::connected, true, t + 21s);
        grace.update(State::reconnecting, true, t + 22s);
        grace.cancel();
        check(!grace.pending() && !grace.update(State::reconnecting, true, t + 40s),
              "manual disable cancels pending revert");
    }
}
void controlTests() {
    for (auto c : {Control{ControlKind::mute, 1, {}}, Control{ControlKind::volume, 0.5, {}},
                   Control{ControlKind::mode, 2, {}}, Control{ControlKind::quality, 3, {}},
                   Control{ControlKind::ping, 12345, {}}, Control{ControlKind::rename, 0, "My PC"},
                   Control{ControlKind::battery, 80, {}}, Control{ControlKind::bye, 0, {}}}) {
        auto d = decodeControl(encodeControl(c));
        check(d && d->kind == c.kind && d->value == c.value && d->text == c.text, "control round trip");
    }
    Control report{ControlKind::diagnostics, 42, std::string(maxDiagnosticsBytes, 'a')};
    auto encoded = encodeControl(report);
    const auto decoded = decodeControl(encoded);
    check(decoded && decoded->text == report.text && decoded->value == 42, "large diagnostic report");
    encoded.push_back(0);
    check(!decodeControl(encoded), "oversize diagnostic report");
    report.text += 'a';
    rejects([&] { encodeControl(report); }, "diagnostics limit");
    rejects([] { encodeControl({ControlKind::diagnosticsAck, 1, "unexpected"}); }, "receipt has no text");
    rejects([] { encodeControl({ControlKind::diagnostics, 0, "test"}); }, "invalid report ID");
    rejects([] { encodeControl({ControlKind::rename, 0, std::string(129, 'a')}); }, "short control limit");
    rejects([] { encodeControl({ControlKind::volume, 2, {}}); }, "volume bounds");
    rejects([] { encodeControl({ControlKind::mode, 0.5, {}}); }, "mode integer");
    rejects([] { encodeControl({ControlKind::volume, NAN, {}}); }, "NaN rejected");
    auto b = encodeControl({ControlKind::mute, 1, {}});
    b[0] = 255;
    check(!decodeControl(b), "unknown control");
    b = encodeControl({ControlKind::mute, 1, {}});
    b.push_back(0);
    check(!decodeControl(b), "trailing control bytes");
    check(!decodeControl({}), "empty control");
}
void captureTests() {
    auto capture = std::make_unique<SpeakerCapture>();
    std::array<float, 3000> samples{};
    samples.fill(0.3f);
    std::array<float, 480> left{}, right{};
    auto read = [&] { capture->read(left.data(), right.data()); };
    auto write = [&](int n) { capture->write(samples.data(), samples.data(), n); };
    read();
    check(!capture->empty, "ignore startup silence");
    write(960);
    read();
    read();
    check(left.back() == 0.3f && right.back() == 0.3f, "capture stereo");
    read();
    check(capture->empty == 1 && left.front() == 0 && right.back() == 0, "count fully empty tick");
    write(120);
    read();
    check(capture->partial == 1 && left.front() > 0 && left[119] == 0 && left[120] == 0, "partial fade");
    write(3000);
    read();
    check(capture->trims == 1 && capture->droppedFrames == 2040, "capture drift trim");
    capture->reset();
    for (int i = 0; i < 17; ++i)
        write(3000);
    check(capture->droppedFrames == 3000 && capture->available() == 48000, "capture overflow");
    PeakStats peak;
    float a[] = {0, 1, -1.01f}, b[] = {1.25f, -1, .2f};
    const float* stereo[] = {a, b};
    peak.observe(stereo, 2, 3);
    check(peak.peak == 1.25f && peak.aboveFullScale == 2, "count signed overshoots on both channels");
    peak.reset();
    check(peak.peak == 0 && peak.aboveFullScale == 0, "session peak reset");
    OutputLimiter limiter;
    float* channels[] = {a, b};
    limiter.process(channels, 2, 3, .5f, 48000);
    check(a[1] == .5f && b[0] == .625f, "volume applied before limiting");
    a[0] = -2.f;
    b[0] = 1.f;
    limiter.process(channels, 2, 3, 1.f, 48000);
    check(a[0] < -.99f && a[0] >= -1.f && a[0] == -2 * b[0], "first-frame stereo peak");
    limiter.reset();
    a[0] = .5f;
    a[1] = 1.6f;
    a[2] = -2.f;
    limiter.process(channels, 2, 3, 1.f, 24000);
    check(a[0] > .25f && a[0] < .5f && a[1] <= 1.f && a[2] >= -1.f, "ramp before peaks");
    limiter.process(channels, 2, 3, 0.f, 24000);
    check(a[0] == 0 && b[0] == 0, "immediate mute while limiting");
    for (int i = 0; i < 100; ++i) {
        left.fill(.5f);
        float* mono[] = {left.data()};
        limiter.process(mono, 1, 480, 1.f, 48000);
    }
    check(left.back() > .499f, "release gain on quiet microphone audio");

    // Windows capture and the PC timer have independent clocks. At 100 ppm,
    // the producer gains or loses one sample roughly every 21 audio ticks.
    for (int drift : {-1, 1}) {
        capture->reset();
        write(480);
        for (int tick = 1; tick <= 36000; ++tick) {
            write(480 + (tick % 21 == 0 ? drift : 0));
            read();
        }
        check(!capture->empty && !capture->partial && !capture->trims, "capture clock drift");
    }
}
void ringTests() {
    AudioRing<8> ring;
    float in[10] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9}, out[10];
    check(ring.write(in, 10) == 8, "ring bounds overflow");
    check(ring.read(out, 5) == 5 && out[4] == 4, "ring read ordered");
    check(ring.write(in + 5, 5) == 5, "ring wrap write");
    check(ring.read(out, 10) == 8 && out[0] == 5 && out[7] == 9 && out[8] == 0, "ring wrap and silence");
    check(ring.available() == 0, "ring empty available");
    check(ring.write(in, 6) == 6 && ring.available() == 6, "ring available after write");
    ring.discard(4);
    check(ring.available() == 2 && ring.read(out, 2) == 2 && out[0] == 4 && out[1] == 5, "ring discard");
    ring.discard(99);
    check(ring.available() == 0, "ring discard clamp");
    AudioRing<1024> concurrent;
    std::atomic<bool> good{true};
    std::thread producer([&] {
        for (int i = 1; i <= 100000; ++i) {
            float f = static_cast<float>(i);
            while (!concurrent.write(&f, 1))
                std::this_thread::yield();
        }
    });
    for (int i = 1; i <= 100000; ++i) {
        float f = 0;
        while (!concurrent.read(&f, 1))
            std::this_thread::yield();
        if (f != i)
            good = false;
    }
    producer.join();
    check(good, "ring acquire/release concurrency");
}
void audioTests(int phoneRate = 48000) {
    int phoneFrames = phoneRate / 100;
    // A real AOO encoder/decoder test: packets traverse two encrypted sessions.
    auto key = randomKey(), n1 = randomKey(), n2 = randomKey();
    SecureTransport s1(deriveSessionKeys(key, n1, n2, Role::pc)),
        s2(deriveSessionKeys(key, n1, n2, Role::phone));
    std::vector<Bytes> pcPackets, phonePackets;
    Transport* pc = nullptr;
    Transport* phone = nullptr;
    Transport p(Role::pc, Quality::balanced, 48000, 480, [&](const char* b, int n) {
        pcPackets.push_back(s1.seal(PacketKind::audio, reinterpret_cast<const uint8_t*>(b), n));
    });
    Transport f(Role::phone, Quality::balanced, phoneRate, phoneFrames, [&](const char* b, int n) {
        phonePackets.push_back(s2.seal(PacketKind::audio, reinterpret_cast<const uint8_t*>(b), n));
    });
    pc = &p;
    phone = &f;
    p.start();
    f.start();
    float l[480], r[480], mic[480], toPc[480], toPhoneL[480], toPhoneR[480];
    bool speaker = false, microphone = false;
    const float* pi[] = {l, r};
    float* po[] = {toPc};
    const float* fi[] = {mic};
    float* fo[] = {toPhoneL, toPhoneR};
    for (int block = 0; block < 100; ++block) {
        if (block == 50) {
            check(speaker && microphone, "two-way audio before route change");
            speaker = microphone = false;
            phoneFrames = phoneFrames == 480 ? 441 : 480;
            f.resetPhoneAudio(phoneFrames * 100);
        }
        for (int i = 0; i < 480; ++i) {
            l[i] = r[i] = 0.1f * std::sin((block * 480 + i) * 0.05f);
            mic[i] = 0.1f * std::sin((block * 480 + i) * 0.04f);
        }
        p.process(pi, po, 480);
        f.process(fi, fo, phoneFrames);
        p.sendPending();
        f.sendPending();
        for (auto& packet : pcPackets) {
            auto data = s2.open(packet.data(), packet.size());
            check(data.has_value(), "PC encrypted AOO packet");
            phone->receive(reinterpret_cast<const char*>(data->body.data()),
                           static_cast<int>(data->body.size()));
        }
        for (auto& packet : phonePackets) {
            auto data = s1.open(packet.data(), packet.size());
            check(data.has_value(), "phone encrypted AOO packet");
            pc->receive(reinterpret_cast<const char*>(data->body.data()),
                        static_cast<int>(data->body.size()));
        }
        pcPackets.clear();
        phonePackets.clear();
        for (int i = 0; i < 480; ++i)
            if (std::abs(toPc[i]) > 0.005f)
                microphone = true;
        for (int i = 0; i < phoneFrames; ++i)
            if (std::abs(toPhoneL[i]) > 0.005f)
                speaker = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    check(speaker, "real encrypted Opus speaker direction");
    check(microphone, "real encrypted Opus microphone direction");
    // Saving settings applies the quality again; that must not restart the stream.
    pcPackets.clear();
    p.setQuality(Quality::balanced);
    p.sendPending();
    check(pcPackets.empty(), "unchanged quality does not restart the stream");
    p.setQuality(Quality::high);
    f.setQuality(Quality::maximum);
    // Oversized callbacks (e.g. iOS lock-screen 1024-frame slices) must chunk safely without overflowing AOO.
    std::array<float, 1024> bigMic{}, bigL{}, bigR{};
    const float* bigIn[] = {bigMic.data()};
    float* bigOut[] = {bigL.data(), bigR.data()};
    for (int i = 0; i < 1024; ++i)
        bigMic[i] = 0.05f * std::sin(i * 0.03f);
    f.process(bigIn, bigOut, 1024);
    f.sendPending();
    p.stop();
    f.stop();
}
void probeTests() {
    const auto nonce = randomId();
    const auto question = makeProbe(nonce);
    check(question.size() == probeSize && readProbe(question.data(), question.size()) == nonce,
          "discovery question round trip");
    check(!readProbe(question.data(), question.size() - 1), "short discovery question rejected");
    auto altered = question;
    altered[0] ^= 1;
    check(!readProbe(altered.data(), altered.size()), "altered discovery question rejected");
    const Device pc{randomId(), "Living room PC", "", 47821};
    const auto answer = makeProbeReply(nonce, pc);
    const auto found = readProbeReply(answer.data(), answer.size(), nonce);
    check(found && found->id == pc.id && found->name == pc.name && found->port == pc.port &&
              found->host.empty(),
          "discovery answer round trip");
    check(!readProbeReply(answer.data(), answer.size(), randomId()), "answer to another question rejected");
    check(!readProbeReply(answer.data(), 40, nonce), "short discovery answer rejected");
    const auto longest = makeProbeReply(nonce, {pc.id, std::string(200, 'x'), "", 65535});
    check(longest.size() <= probeSize, "discovery answer never longer than the question");
    auto badPort = makeProbeReply(nonce, {pc.id, "PC", "", 0});
    check(!readProbeReply(badPort.data(), badPort.size(), nonce), "discovery answer port range");
    check(parseIpv4("192.168.1.20") && formatIpv4(*parseIpv4("192.168.1.20")) == "192.168.1.20",
          "IPv4 round trip");
    for (const char* bad : {"", "1.2.3", "1.2.3.256", "1.2.3.4.5", "1.2.3.4 ", "fe80::1", "pc.local"})
        check(!parseIpv4(bad), "malformed IPv4 rejected");
    check(privateIpv4(*parseIpv4("172.31.0.1")) && !privateIpv4(*parseIpv4("172.32.0.1")) &&
              !privateIpv4(*parseIpv4("100.64.0.1")),
          "private address ranges");
    auto has = [](const std::vector<std::uint32_t>& list, const char* network) {
        return std::count(list.begin(), list.end(), *parseIpv4(network)) == 1;
    };
    // Phone on a Wi-Fi network, PC on a separate wired one.
    auto plan = planSearch({"10.0.7.20"}, {});
    check(has(plan.nearby, "10.0.7.0") && has(plan.nearby, "192.168.1.0") && has(plan.nearby, "192.168.0.0"),
          "search covers own and common networks");
    check(!has(plan.wide, "10.0.7.0") && has(plan.wide, "10.0.1.0") && has(plan.wide, "192.168.86.0"),
          "wide search adds networks once");
    plan = planSearch({"192.168.1.5"}, {"172.16.9.4", "192.168.1.20", "8.8.8.8", "pc.local"});
    check(plan.nearby.front() == *parseIpv4("172.16.9.0") && has(plan.nearby, "192.168.1.0") &&
              !std::count(plan.nearby.begin(), plan.nearby.end(), *parseIpv4("8.8.8.0")),
          "paired PC network first, public addresses never");
    check(planSearch({}, {"192.168.1.20"}).nearby.empty() && planSearch({"8.8.8.8"}, {}).nearby.empty(),
          "no search away from a private network");
}
int main() {
    try {
        initializeCrypto();
        check(displayName(std::string(63, 'a') + "\xc3\xa9") == std::string(63, 'a'), "UTF-8 name boundary");
        pairingTests();
        probeTests();
        secureTests();
        sessionTests();
        recoveryTests();
        revertGraceTests();
        controlTests();
        ringTests();
        captureTests();
        audioTests();
        audioTests(44100);
        std::cout
            << "PASS: " << checks
            << " checks (pairing, discovery, encryption, replay, state, control, concurrent ring, bidirectional Opus)\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "FAIL: " << e.what() << " (after " << checks << " checks)\n";
        return 1;
    }
}
