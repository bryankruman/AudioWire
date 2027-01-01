// SPDX-License-Identifier: GPL-3.0-or-later
// Plays a tone from a PC Transport to a phone Transport over a simulated link and
// counts what a listener would hear go wrong. Time is simulated, so ten minutes of
// audio take a few seconds and every run gives the same result.
//
//   audio_stress [--minutes N] [--buffer MS] [--only TEXT] [--check] [--trace NAME ping.csv]...
//   audio_stress --timing [busy threads]      (Windows, real time, 20 seconds)
//
// --check fails when a scenario has more trouble than it is allowed.
// A trace is lines of "sent_ms,round_trip_ms" (-1 = lost), as scripts/measure-link.ps1 writes.
#include "core/Transport.h"
#include "core/AudioStats.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <fstream>
#include <functional>
#include <future>
#include <random>
#include <string>
#include <vector>
#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <avrt.h>
#include <mmsystem.h>
#include <atomic>
#include <chrono>
#include <thread>
#endif
using namespace aw;
namespace {
constexpr double pi = 3.14159265358979323846;
constexpr double rate = 48000;
// The tone climbs from 400 to 600 Hz every second, so its pitch tells how old it is.
constexpr double lowHz = 400, spanHz = 200;
using Random = std::mt19937;
struct Link {
    // One-way delay in ms for a packet sent at `ms`; negative = lost.
    std::function<double(double ms, Random&)> delay;
};
struct Scenario {
    std::string name;
    int allowed; // Gaps and skips a five-minute run may have.
    Link link;
    int phoneFrames = 480;
    double phoneClockPpm = 0;
    // Extra lateness of the PC's 10 ms audio tick and of its network loop, in ms.
    std::function<double(double ms, Random&)> pcAudioLate, pcNetworkBusy;
    bool changeSlice = false;
    float amplitude = 0.3f;
    Quality quality = Quality::balanced;
    int phoneRate = 48000;
};
struct Result {
    int gaps = 0, skips = 0, resizes = 0, finalBuffer = 0, maxBuffer = 0;
    double silentMs = 0, delayMs = 0;
    std::uint64_t lost = 0, micStops = 0, interruptions = 0, over = 0, micOver = 0;
    int micSilentBlocks = 0, longestWait = 0;
    float peak = 0, micPeak = 0, outputPeak = 0, micOutputPeak = 0;
    std::uint64_t outputOver = 0;
};
// The tone is a sine on the left and a cosine on the right, so its loudness is
// constant and its phase moves evenly: silence and skipped audio both stand out.
class Listener {
  public:
    explicit Listener(int hz) : sampleRate(hz) {}
    void hear(float l, float r, double nowMs) {
        ++sample_;
        const double level = std::hypot(l, r);
        const bool silent = level < 0.05;
        if (!heard_) {
            heard_ = !silent;
            return;
        }
        if (sample_ < sampleRate * 3) // Let the connection settle first.
            return;
        if (silent) {
            ++silentSamples;
            event(gaps);
        }
        const double phase = std::atan2(l, r);
        const bool loud = level > 0.15;
        if (loud && wasLoud_) {
            double step = phase - lastPhase_;
            step -= 2 * pi * std::round(step / (2 * pi));
            if (std::abs(step - 2 * pi * 500 / sampleRate) > 0.35)
                event(skips);
            turned_ += step;
            if (++turns_ == sampleRate / 100) {
                const double age = std::fmod(
                    nowMs - 5 - (turned_ / turns_ * sampleRate / (2 * pi) - lowHz) / spanHz * 1000 + 2000, 1000);
                delays.push_back(age);
                turned_ = 0;
                turns_ = 0;
            }
        } else {
            turned_ = 0;
            turns_ = 0;
        }
        wasLoud_ = loud;
        lastPhase_ = phase;
    }
    int gaps = 0, skips = 0;
    std::int64_t silentSamples = 0;
    std::vector<double> delays;

  private:
    // Trouble within 100 ms of earlier trouble is heard as one glitch.
    void event(int& counter) {
        if (sample_ - lastEvent_ > sampleRate / 10)
            ++counter;
        lastEvent_ = sample_;
    }
    bool heard_ = false, wasLoud_ = false;
    const int sampleRate;
    double lastPhase_ = 0, turned_ = 0;
    int turns_ = 0;
    std::int64_t sample_ = 0, lastEvent_ = -1000000;
};
std::uint64_t oscTime(double ms) {
    const double s = 3900000000.0 + ms / 1000, whole = std::floor(s);
    return (static_cast<std::uint64_t>(whole) << 32) | static_cast<std::uint64_t>((s - whole) * 4294967296.0);
}
struct Packet {
    double at;
    std::vector<char> data;
};
Result run(const Scenario& sc, double minutes, int bufferMs) {
    Random random(12345);
    std::deque<Packet> toPhone, toPc;
    double now = 0, lastToPhone = 0, lastToPc = 0;
    // Wi-Fi delivers in order, so a stall releases everything it held in one burst.
    auto post = [&](std::deque<Packet>& queue, double& last, const char* b, int n) {
        const double d = sc.link.delay(now, random);
        if (d < 0)
            return;
        last = std::max(last, now + d);
        queue.push_back({last, std::vector<char>(b, b + n)});
    };
    Transport pc(Role::pc, sc.quality, rate, 480,
                 [&](const char* b, int n) { post(toPhone, lastToPhone, b, n); });
    Transport phone(Role::phone, sc.quality, sc.phoneRate, sc.phoneFrames,
                    [&](const char* b, int n) { post(toPc, lastToPc, b, n); });
    pc.setBufferMs(bufferMs);
    phone.setBufferMs(bufferMs);
    pc.start();
    phone.start();
    Listener ear(sc.phoneRate);
    Result result;
    int pf = sc.phoneFrames;
    PeakStats decoded, micDecoded, output, micOutput;
    OutputLimiter speakerLimit, micLimit;
    std::int64_t recorded = 0;
    std::vector<float> l(480), r(480), toPcAudio(480), mic(pf), outL(pf), outR(pf);
    const float *pcIn[] = {l.data(), r.data()}, *phoneIn[] = {mic.data()};
    float *pcOut[] = {toPcAudio.data()}, *phoneOut[] = {outL.data(), outR.data()};
    double pcDue = 0, pcAt = 0, phoneAt = 3.3, pcNetworkAt = 0, phoneNetworkAt = 0.5;

    std::int64_t played = 0;
    double toneTurns = 0;
    int buffer = phone.bufferMs();
    auto deliver = [&](std::deque<Packet>& queue, Transport& to) {
        while (!queue.empty() && queue.front().at <= now) {
            to.receiveAt(queue.front().data.data(), static_cast<int>(queue.front().data.size()),
                         static_cast<std::int64_t>(now));
            queue.pop_front();
        }
    };
    while (now < minutes * 60000) {
        now = std::min({pcAt, phoneAt, pcNetworkAt, phoneNetworkAt});
        if (now == pcAt) {
            for (int i = 0; i < 480; ++i, ++played) {
                toneTurns += (lowHz + spanHz * static_cast<double>(played % 48000) / rate) / rate;
                toneTurns -= std::floor(toneTurns);
                const double p = 2 * pi * toneTurns;
                l[i] = sc.amplitude * static_cast<float>(std::sin(p));
                r[i] = sc.amplitude * static_cast<float>(std::cos(p));
            }
            pc.process(pcIn, pcOut, 480, oscTime(now));
            if (now > 3000 && (sc.changeSlice || sc.amplitude > .3f)) {
                micDecoded.observe(pcOut, 1, 480);
                micLimit.process(pcOut, 1, 480, 1.f, rate);
                micOutput.observe(pcOut, 1, 480);
                if (std::none_of(toPcAudio.begin(), toPcAudio.end(), [](float v) { return std::abs(v) > .05f; }))
                    ++result.micSilentBlocks;
            }
            pcDue += 10;
            pcAt = std::max(now + 0.01, pcDue + (sc.pcAudioLate ? sc.pcAudioLate(now, random) : 0));
        } else if (now == phoneAt) {
            if (sc.changeSlice && now >= 10000)
                pf = 480;
            if (sc.changeSlice || sc.amplitude > .3f)
                for (int i = 0; i < pf; ++i, ++recorded)
                    mic[i] = sc.amplitude * static_cast<float>(std::sin(2 * pi * 440 * recorded / sc.phoneRate));
            phone.process(phoneIn, phoneOut, pf, oscTime(now));
            if (sc.amplitude > .3f && now > 3000) {
                decoded.observe(phoneOut, 2, pf);
                speakerLimit.process(phoneOut, 2, pf, 1.f, sc.phoneRate);
                output.observe(phoneOut, 2, pf);
            }
            for (int i = 0; i < pf; ++i)
                ear.hear(outL[i], outR[i], now + i * 1000.0 / sc.phoneRate);
            phoneAt += pf * 1000.0 / sc.phoneRate / (1 + sc.phoneClockPpm / 1e6);
        } else if (now == pcNetworkAt) {
            deliver(toPc, pc);
            pc.sendPending();
            pcNetworkAt = now + 1 + (sc.pcNetworkBusy ? sc.pcNetworkBusy(now, random) : 0);
        } else {
            deliver(toPhone, phone);
            phone.sendPending();
            phoneNetworkAt = now + 1;
            if (phone.bufferMs() != buffer) {
                result.maxBuffer = std::max({result.maxBuffer, buffer, phone.bufferMs()});
                buffer = phone.bufferMs();
                ++result.resizes;
            }
        }
    }
    result.gaps = ear.gaps;
    result.skips = ear.skips;
    result.silentMs = static_cast<double>(ear.silentSamples) / sc.phoneRate * 1000;
    result.lost = phone.lostBlocks();
    result.micStops = pc.dropouts();
    result.longestWait = phone.longestWaitMs();
    result.interruptions = phone.longInterruptions();
    result.peak = decoded.peak;
    result.micPeak = micDecoded.peak;
    result.over = decoded.aboveFullScale;
    result.micOver = micDecoded.aboveFullScale;
    result.outputPeak = output.peak;
    result.micOutputPeak = micOutput.peak;
    result.outputOver = output.aboveFullScale + micOutput.aboveFullScale;
    if (!ear.delays.empty()) {
        auto middle = ear.delays.begin() + static_cast<std::ptrdiff_t>(ear.delays.size() / 2);
        std::nth_element(ear.delays.begin(), middle, ear.delays.end());
        result.delayMs = *middle;
    }
    result.finalBuffer = buffer;
    result.maxBuffer = std::max(result.maxBuffer, buffer);
    return result;
}
double between(Random& g, double a, double b) {
    return std::uniform_real_distribution<double>(a, b)(g);
}
// Everything sent during a stall waits for the stall to end, as on sleeping Wi-Fi.
double stalled(double phase, double length, double base) {
    return phase < length ? length - phase + base : base;
}
Link stalls(double everyMs, double lengthMs, double firstMs = 5000) {
    return {[=](double ms, Random& g) {
        return stalled(std::fmod(ms - firstMs + everyMs, everyMs), lengthMs, between(g, 1, 3));
    }};
}
// What an iPhone looking for other Wi-Fi networks was measured doing: away for
// 140 ms and back for 30 ms, for three seconds.
Link scans(double everyMs) {
    return {[=](double ms, Random& g) {
        const double phase = std::fmod(ms + everyMs / 2, everyMs), base = between(g, 1, 3);
        return phase < 3060 ? stalled(std::fmod(phase, 170), 140, base) : base;
    }};
}
Link noise(double lossPercent, double jitterMs) {
    return {[=](double, Random& g) {
        return between(g, 0, 100) < lossPercent ? -1.0 : between(g, 1, 1 + jitterMs);
    }};
}
Link distant(double lossPercent) {
    return {[=](double, Random& g) {
        return between(g, 0, 100) < lossPercent ? -1.0 : between(g, 25, 27);
    }};
}
Link trace(const std::string& file) {
    std::vector<std::pair<double, double>> rows;
    std::ifstream in(file);
    double at = 0, rtt = 0;
    char comma = 0;
    while (in >> at >> comma >> rtt)
        rows.emplace_back(at, rtt);
    if (rows.empty()) {
        std::fprintf(stderr, "No measurements in %s\n", file.c_str());
        std::exit(2);
    }
    // The wait is nearly all on the way to the phone, so charge it all to one direction.
    return {[rows](double ms, Random&) {
        const double t = std::fmod(ms, rows.back().first + 1);
        const auto row = std::lower_bound(rows.begin(), rows.end(), t,
                                          [](const auto& a, double v) { return a.first < v; });
        return row == rows.end() ? rows.back().second : row->second;
    }};
}
#ifdef _WIN32
// Runs the PC's two time-critical loops as the app does and reports how late they get.
int timing(int busy) {
    using Clock = std::chrono::steady_clock;
    constexpr int seconds = 20;
    std::atomic<bool> run{true};
    std::vector<std::thread> load;
    for (int i = 0; i < busy; ++i)
        load.emplace_back([&] {
            volatile double x = 1;
            while (run)
                x = std::sqrt(x + 1);
        });
    auto report = [&](const char* name, std::vector<double> late) {
        std::sort(late.begin(), late.end());
        auto at = [&](double q) { return late[static_cast<size_t>(q * static_cast<double>(late.size() - 1))]; };
        std::printf("%-28s %6zu turns  late by p50 %.2f  p99 %.2f  p99.9 %.2f  most %.2f ms\n", name,
                    late.size(), at(.5), at(.99), at(.999), late.back());
    };
    timeBeginPeriod(1);
    std::vector<double> audioLate, networkLate;
    std::thread audio([&] {
        DWORD task = 0;
        const HANDLE scheduling = AvSetMmThreadCharacteristicsW(L"Pro Audio", &task);
        const HANDLE timer =
            CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
        auto due = Clock::now();
        while (run) {
            due += std::chrono::milliseconds(10);
            LARGE_INTEGER wait;
            wait.QuadPart = -std::max<LONGLONG>(
                1, std::chrono::duration_cast<std::chrono::nanoseconds>(due - Clock::now()).count() / 100);
            SetWaitableTimer(timer, &wait, 0, nullptr, nullptr, FALSE);
            WaitForSingleObject(timer, INFINITE);
            audioLate.push_back(std::chrono::duration<double, std::milli>(Clock::now() - due).count());
        }
        CloseHandle(timer);
        if (scheduling)
            AvRevertMmThreadCharacteristics(scheduling);
    });
    std::thread network([&] {
        const HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        while (run) {
            const auto start = Clock::now();
            WaitForSingleObject(event, 1);
            networkLate.push_back(std::chrono::duration<double, std::milli>(Clock::now() - start).count() - 1);
        }
        CloseHandle(event);
    });
    std::this_thread::sleep_for(std::chrono::seconds(seconds));
    run = false;
    audio.join();
    network.join();
    for (auto& t : load)
        t.join();
    timeEndPeriod(1);
    std::printf("%d busy threads added, %d s\n", busy, seconds);
    report("audio tick (10 ms)", audioLate);
    report("network loop (1 ms)", networkLate);
    return 0;
}
#endif
} // namespace
int main(int argc, char** argv) {
    double minutes = 10;
    int buffer = 0;
    std::string only;
    bool check = false;
    const Link clean = noise(0, 2);
    std::vector<Scenario> list{
        {"clean network", 0, clean},
        {"network: jitter up to 15 ms", 0, noise(0, 15)},
        {"network: jitter up to 30 ms", 0, noise(0, 30)},
        {"network: 30 ms stall every 10 s", 2, stalls(10000, 30)},
        {"network: 60 ms stall every 10 s", 3, stalls(10000, 60)},
        {"network: 60 ms stall every 60 s", 2, stalls(60000, 60)},
        // Once in a run: an app that never settles again shows up here.
        {"network: a single 60 ms stall", 1, stalls(3600000, 60, 60000)},
        {"network: 120 ms stall every 60 s", 2, stalls(60000, 120)},
        {"network: single 1030 ms stall", 1, stalls(3600000, 1030)},
        {"network: 140 ms stall every 10 s", 6, stalls(10000, 140)},
        {"network: 250 ms stall every 60 s", 5, stalls(60000, 250)},
        {"network: phone Wi-Fi scan every 60 s", 3, scans(60000)},
        {"network: 0.5% loss", 3, noise(0.5, 2)},
        {"network: 2% loss", 4, noise(2, 2)},
        {"network: 2% loss, 25 ms away", 20, distant(2)},
        {"clocks: phone 100 ppm fast", 0, clean, 480, 100},
        {"clocks: phone 100 ppm slow", 0, clean, 480, -100},
        {"phone: change from 512 to 480", 0, clean, 512, 0, {}, {}, true},
        {"levels: full scale", 0, clean, 480, 0, {}, {}, false, 1.f},
        {"levels: high", 0, clean, 480, 0, {}, {}, false, 1.f, Quality::high},
        {"levels: maximum", 0, clean, 480, 0, {}, {}, false, 1.f, Quality::maximum},
        {"levels: voice", 0, clean, 480, 0, {}, {}, false, 1.f, Quality::voice},
        {"levels: voice 24 kHz", 0, clean, 240, 0, {}, {}, false, 1.f, Quality::voice, 24000},
        {"levels: 44.1 kHz, 512 frames", 0, clean, 512, 0, {}, {}, false, 1.f, Quality::balanced, 44100},
        {"phone: 24 kHz, jitter and drift", 0, noise(0, 15), 240, 100, {}, {}, false, .3f, Quality::balanced, 24000},
        {"phone: 44.1 kHz, jitter and drift", 0, noise(0, 15), 512, -100, {}, {}, false, .3f, Quality::balanced, 44100},
        {"phone: 512-sample callbacks", 0, clean, 512},
        {"phone: 1024-sample callbacks", 0, clean, 1024},
        {"PC: audio tick up to 5 ms late", 0, clean, 480, 0,
         [](double, Random& g) { return between(g, 0, 5); }},
        {"PC: audio tick 25 ms late every 10 s", 1, clean, 480, 0,
         [](double ms, Random&) { return std::fmod(ms, 10000) < 10 ? 25.0 : 0.0; }},
        {"PC: network loop 15 ms busy at random", 0, clean, 480, 0, {},
         [](double, Random& g) { return between(g, 0, 100) < 1 ? 15.0 : 0.0; }},
        {"PC: network loop 50 ms busy every 10 s", 2, clean, 480, 0, {},
         [](double ms, Random&) { return std::fmod(ms, 10000) < 1.5 ? 50.0 : 0.0; }},
    };
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--minutes" && i + 1 < argc)
            minutes = std::atof(argv[++i]);
        else if (a == "--buffer" && i + 1 < argc)
            buffer = std::atoi(argv[++i]);
        else if (a == "--only" && i + 1 < argc)
            only = argv[++i];
        else if (a == "--check")
            check = true;
#ifdef _WIN32
        else if (a == "--timing")
            return timing(i + 1 < argc ? std::atoi(argv[i + 1]) : 0);
#endif
        else if (a == "--trace" && i + 2 < argc) {
            const std::string name = argv[++i];
            list.push_back({"measured: " + name, 1000000, trace(argv[++i])});
        } else {
            std::fprintf(stderr, "Unknown option %s\n", a.c_str());
            return 2;
        }
    }
    std::vector<std::pair<const Scenario*, std::future<Result>>> jobs;
    for (const auto& s : list)
        if (s.name.find(only) != std::string::npos)
            jobs.emplace_back(&s, std::async(std::launch::async, run, s, minutes, buffer));
    std::printf("%.0f simulated minutes each, PC to phone, buffer %s\n", minutes,
                buffer ? (std::to_string(buffer) + " ms").c_str() : "automatic");
    std::printf("%-40s %6s %6s %9s %8s %8s %6s %6s %6s\n", "scenario", "gaps", "skips", "silent ms", "app-lost",
                "resizes", "max ms", "end ms", "delay");
    int failures = 0;
    for (auto& [scenario, job] : jobs) {
        const auto r = job.get();
        bool failed = check && r.gaps + r.skips > scenario->allowed;
        if (scenario->changeSlice) {
            std::printf("  microphone: %llu stops, %d silent 10 ms blocks after startup\n",
                        static_cast<unsigned long long>(r.micStops), r.micSilentBlocks);
            failed |= check && (r.micStops || r.micSilentBlocks);
        }
        if (scenario->amplitude > .3f) {
            std::printf("  decoded mic %.3f (%llu over), speaker %.3f (%llu over); output mic %.3f, speaker %.3f (%llu over)\n",
                        r.micPeak, static_cast<unsigned long long>(r.micOver), r.peak,
                        static_cast<unsigned long long>(r.over), r.micOutputPeak, r.outputPeak,
                        static_cast<unsigned long long>(r.outputOver));
            failed |= check && minutes > .1 && (r.outputPeak < .9f || r.micOutputPeak < .9f ||
                                                r.outputOver != 0 || r.micSilentBlocks != 0);
        }
        if (scenario->name == "network: single 1030 ms stall" && minutes > .12)
            failed |= check && (r.longestWait < 1000 || !r.interruptions);
        std::printf("%-40s %6d %6d %9.0f %8llu %8d %6d %6d %6.0f%s\n", scenario->name.c_str(), r.gaps, r.skips, r.silentMs,
                    static_cast<unsigned long long>(r.lost), r.resizes, r.maxBuffer, r.finalBuffer,
                    r.delayMs, failed ? "  FAIL" : "");
        failures += failed;
    }
    if (check)
        std::printf("%s: %zu scenarios, %d failed\n", failures ? "FAIL" : "PASS", jobs.size(), failures);
    return failures ? 1 : 0;
}
