// Headless timing tests for the plugin: how MIDI notes and the host's clock reach the emulated synth.
//
//   synctest probe          does the arpeggiator follow raw MIDI clock (F8) fed to the plugin?
//
// Runs the plugin's processor in this process with a real-time audio thread (the emulator only
// keeps up in real time), records what comes out and finds the note onsets.

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <functional>
#include <thread>
#include <vector>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_graphics/juce_graphics.h>

#include "HostClock.h"
#include "HydraProcessor.h"

namespace {

// Runs blocks in real time and keeps the output.
struct Rig {
    HydraProcessor& plugin;
    double rate;
    int block;
    std::vector<float> out;  // |L|+|R|, one entry per host frame
    std::vector<float> left;  // L
    std::atomic<std::int64_t> position{0};

    using Fill = std::function<void(std::int64_t blockStart, int frames, juce::MidiBuffer&)>;

    // The blocks run on a thread of their own, as in a host; this thread serves the plugin's timers
    // (the starting sound is chosen from one).
    double jitterMs = 0;  // each callback is late by up to this much (the schedule itself keeps its pace)
    bool fast = false;    // no pacing: blocks are taken as fast as they can be made, as in an offline render
    std::function<void()> poll;  // called every few ms on this thread while blocks run

    void run(double seconds, const Fill& fill = {}) {
        std::atomic<bool> done{false};
        std::thread audio([&] { blocks(seconds, fill); done = true; });
        while (!done) {
            juce::MessageManager::getInstance()->runDispatchLoopUntil(2);
            if (poll)
                poll();
        }
        audio.join();
    }

private:
    void blocks(double seconds, const Fill& fill) {
        juce::AudioBuffer<float> buffer(2, block);
        juce::MidiBuffer midi;
        auto next = std::chrono::steady_clock::now();
        std::uint32_t seed = 12345;
        const std::int64_t end = position + static_cast<std::int64_t>(seconds * rate);
        while (position < end) {
            next += std::chrono::microseconds(static_cast<long>(1e6 * block / rate));
            if (!fast)
                std::this_thread::sleep_until(next);
            if (jitterMs > 0) {
                seed = seed * 1664525u + 1013904223u;
                std::this_thread::sleep_for(std::chrono::microseconds(static_cast<long>(jitterMs * 1000.0 * (seed >> 8) / 16777216.0)));
            }
            buffer.clear();
            midi.clear();
            if (fill)
                fill(position, block, midi);
            plugin.processBlock(buffer, midi);
            for (int i = 0; i < block; ++i)
                out.push_back(std::abs(buffer.getSample(0, i)) + std::abs(buffer.getSample(1, i))), left.push_back(buffer.getSample(0, i));
            position += block;
        }
    }
};

// Frame positions where the (1 ms smoothed) level rises through `high` after having been below `low`.
std::vector<std::int64_t> onsets(const std::vector<float>& signal, std::int64_t from, std::int64_t to, double rate, float low, float high) {
    std::vector<std::int64_t> result;
    const float k = 1.0f / static_cast<float>(rate * 0.001);
    float level = 0;
    bool armed = true;
    for (std::int64_t i = from; i < to && i < static_cast<std::int64_t>(signal.size()); ++i) {
        level += (signal[static_cast<std::size_t>(i)] - level) * k;
        if (armed && level > high) {
            result.push_back(i);
            armed = false;
        } else if (!armed && level < low)
            armed = true;
    }
    return result;
}


// Zero crossings of the left channel per window: a held chord that the arpeggiator walks through shows up as steps.
std::vector<int> crossings(const std::vector<float>& left, std::int64_t from, std::int64_t to, int window) {
    std::vector<int> result;
    for (std::int64_t i = from; i + window <= to; i += window) {
        int n = 0;
        for (int j = 1; j < window; ++j)
            n += (left[static_cast<std::size_t>(i + j - 1)] < 0) != (left[static_cast<std::size_t>(i + j)] < 0);
        result.push_back(n);
    }
    return result;
}

// Where the arpeggiator moves to its next note. The held chord is four notes, so the pitch (zero
// crossings per 10 ms, medianed over 3) falls into four classes; a step is where a run of at least
// 30 ms of one class begins.
std::vector<std::int64_t> steps(const std::vector<float>& left, std::int64_t from, std::int64_t to, double rate) {
    const int window = static_cast<int>(rate * 0.01);
    const auto z = crossings(left, from, to, window);
    const auto classOf = [](int v) { return v < 2 ? 0 : v <= 5 ? 1 : v <= 7 ? 2 : v <= 9 ? 3 : 4; };
    std::vector<int> c(z.size(), 0);
    for (std::size_t i = 1; i + 1 < z.size(); ++i) {
        int m[3] = {z[i - 1], z[i], z[i + 1]};
        std::sort(m, m + 3);
        c[i] = classOf(m[1]);
    }
    std::vector<std::int64_t> result;
    int last = 0;
    for (std::size_t i = 0; i < c.size();) {
        std::size_t j = i;
        while (j < c.size() && c[j] == c[i])
            ++j;
        if (c[i] != 0 && j - i >= 3 && c[i] != last)
            result.push_back(from + static_cast<std::int64_t>(i) * window);
        if (c[i] != 0 && j - i >= 3)
            last = c[i];
        else if (c[i] == 0 && j - i >= 3)
            last = 0;
        i = j;
    }
    return result;
}

// The period of a repeating pattern in `values` (windows of `ms` each): the lag, in ms, with the best autocorrelation.
double period(const std::vector<int>& values, double ms, double minMs, double maxMs) {
    double mean = 0;
    for (int v : values)
        mean += v;
    mean /= static_cast<double>(values.size());
    double best = -1e30, bestLag = 0;
    for (int lag = static_cast<int>(minMs / ms); lag <= static_cast<int>(maxMs / ms) && lag < static_cast<int>(values.size()) / 2; ++lag) {
        double sum = 0;
        for (std::size_t i = 0; i + static_cast<std::size_t>(lag) < values.size(); ++i)
            sum += (values[i] - mean) * (values[i + static_cast<std::size_t>(lag)] - mean);
        sum /= static_cast<double>(values.size() - static_cast<std::size_t>(lag));
        if (sum > best)
            best = sum, bestLag = lag * ms;
    }
    return bestLag;
}

void report(const char* what, const std::vector<std::int64_t>& at, double rate) {
    std::printf("%s: %zu onsets", what, at.size());
    if (at.size() > 1) {
        std::vector<double> gaps;
        for (std::size_t i = 1; i < at.size(); ++i)
            gaps.push_back(1000.0 * static_cast<double>(at[i] - at[i - 1]) / rate);
        std::sort(gaps.begin(), gaps.end());
        std::printf(", gap ms: min %.1f median %.1f max %.1f", gaps.front(), gaps[gaps.size() / 2], gaps.back());
    }
    std::printf("\n");
}


// A host transport for the tests, advanced one block at a time by the test.
struct FakeHead : juce::AudioPlayHead {
    double bpm = 120, ppq = 0, loopStart = 0, loopEnd = 0;
    bool playing = true, looping = false;
    juce::Optional<PositionInfo> getPosition() const override {
        PositionInfo info;
        info.setBpm(bpm);
        info.setPpqPosition(ppq);
        info.setIsPlaying(playing);
        info.setIsLooping(looping);
        if (looping)
            info.setLoopPoints(LoopPoints{loopStart, loopEnd});
        return info;
    }
    void advance(int frames, double rate) {
        if (!playing)
            return;
        ppq += frames * bpm / 60.0 / rate;
        if (looping && ppq >= loopEnd)
            ppq -= loopEnd - loopStart;
    }
};

// HostClock on its own: the messages it makes for a scripted transport.
struct Sent {
    std::int64_t frame;  // since the first block
    int byte;
};
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("  %s: %s\n", ok ? "ok  " : "FAIL", what);
    failures += !ok;
}
std::vector<std::int64_t> framesOf(const std::vector<Sent>& sent, int byte, std::int64_t from = 0, std::int64_t to = INT64_MAX) {
    std::vector<std::int64_t> r;
    for (const auto& s : sent)
        if (s.byte == byte && s.frame >= from && s.frame < to)
            r.push_back(s.frame);
    return r;
}
bool evenly(const std::vector<std::int64_t>& at, double every) {
    for (std::size_t i = 1; i < at.size(); ++i)
        if (std::abs(static_cast<double>(at[i] - at[i - 1]) - every) > 1.0)
            return false;
    return at.size() > 1;
}

int unitTests() {
    constexpr double rate = 48000.0;
    constexpr int block = 512;
    const auto run = [&](HostClock& clock, std::vector<Sent>& sent, std::int64_t& frame, HostClock::Position p, int blocks, double ppqPerBlock) {
        for (int b = 0; b < blocks; ++b) {
            const std::int64_t base = frame;
            clock.process(p, block, rate, [&](int offset, int byte) { sent.push_back({base + offset, byte}); });
            frame += block;
            p.ppq += ppqPerBlock;
        }
    };
    const double qpb = 120.0 / 60.0 * block / rate;  // quarters per block at 120 bpm
    std::printf("HostClock\n");
    {
        HostClock clock;
        std::vector<Sent> sent;
        std::int64_t frame = 0;
        run(clock, sent, frame, {true, true, 120, 0.0}, 375, qpb);  // 4 s = 8 quarters
        const auto ticks = framesOf(sent, 0xF8), starts = framesOf(sent, 0xFA);
        check(starts.size() == 1 && starts[0] == 0, "Start goes out once, at the first frame");
        check(ticks.size() >= 191 && ticks.size() <= 193, "192 ticks in 8 quarters");
        check(!ticks.empty() && ticks[0] == 0, "the first tick is on the downbeat, with the Start");
        check(evenly(ticks, 1000.0), "ticks every 1000 frames (120 bpm at 48 kHz), none late or early by more than a frame");
    }
    {
        HostClock clock;
        std::vector<Sent> sent;
        std::int64_t frame = 0;
        run(clock, sent, frame, {true, true, 120, 0.5}, 40, qpb);  // starts half a quarter in
        const auto ticks = framesOf(sent, 0xF8);
        check(!ticks.empty() && std::abs(static_cast<double>(ticks[0]) - 12000.0) <= 1.0, "a start half a quarter in waits 12 ticks for the next quarter");
    }
    {
        HostClock clock;
        std::vector<Sent> sent;
        std::int64_t frame = 0;
        run(clock, sent, frame, {true, true, 120, 0.0}, 40, qpb);
        const std::int64_t stopAt = frame;
        run(clock, sent, frame, {true, false, 120, 4.0}, 40, 0.0);  // stopped: the position stands
        check(framesOf(sent, 0xFC).size() == 1 && framesOf(sent, 0xFC)[0] == stopAt, "Stop goes out once, when the transport stops");
        check(framesOf(sent, 0xF8, stopAt).size() >= 19, "ticks go on while the transport is stopped");
        run(clock, sent, frame, {true, true, 120, 4.0}, 4, qpb);
        check(framesOf(sent, 0xFA).size() == 2, "Start again when it plays");
    }
    {
        HostClock clock;
        std::vector<Sent> sent;
        std::int64_t frame = 0;
        run(clock, sent, frame, {true, true, 120, 8.0}, 20, qpb);
        const std::int64_t jumpAt = frame;
        run(clock, sent, frame, {true, true, 120, 2.0}, 20, qpb);  // the host seeks back to 2
        const auto stops = framesOf(sent, 0xFC), starts = framesOf(sent, 0xFA);
        check(stops.size() == 1 && stops[0] == jumpAt && starts.size() == 2 && starts[1] == jumpAt, "a seek is a Stop and a Start at the new position");
        check(evenly(framesOf(sent, 0xF8, jumpAt), 1000.0), "ticks are on the grid after it");
    }
    {
        HostClock clock;
        std::vector<Sent> sent;
        std::int64_t frame = 0;
        // loop 0..4: the host wraps at 4.0, in the middle of a block. 4 quarters = 96000 frames.
        HostClock::Position p{true, true, 120, 0.0, true, 0.0, 4.0};
        for (int b = 0; b < 400; ++b) {
            clock.process(p, block, rate, [&, base = frame](int offset, int byte) { sent.push_back({base + offset, byte}); });
            frame += block;
            p.ppq += qpb;
            if (p.ppq >= 4.0)
                p.ppq -= 4.0;
        }
        const auto stops = framesOf(sent, 0xFC), starts = framesOf(sent, 0xFA);
        check(starts.size() >= 3 && stops.size() >= 2, "each loop wrap is a Stop and a Start");
        bool at = true;
        for (std::size_t i = 0; i < stops.size(); ++i)
            at = at && std::abs(static_cast<double>(stops[i]) - 96000.0 * static_cast<double>(i + 1)) <= 1.0 && starts[i + 1] == stops[i];
        check(at, "at the exact frame the loop ends (every 96000 frames)");
        const auto ticks = framesOf(sent, 0xF8);
        bool grid = true;
        for (const auto t : ticks)
            grid = grid && std::fmod(static_cast<double>(t), 1000.0) < 1.5 + 0.0 || std::fmod(static_cast<double>(t), 1000.0) > 998.5;
        check(grid, "every tick, across the wraps, is on the 1000-frame grid");
    }
    {
        HostClock clock;
        std::vector<Sent> sent;
        std::int64_t frame = 0;
        run(clock, sent, frame, {false, false, 0, 0}, 10, 0.0);
        check(sent.empty(), "nothing is sent when the host gives no tempo");
    }
    return failures;
}

}  // namespace

int main(int argc, char** argv) {
    const juce::String mode = argc > 1 ? argv[1] : "probe";
    if (mode == "unit")
        return unitTests() ? 1 : 0;
    const double rate = std::getenv("RATE") ? std::atof(std::getenv("RATE")) : 48000.0;
    const int block = std::getenv("BLOCK") ? std::atoi(std::getenv("BLOCK")) : 256;

    juce::ScopedJuceInitialiser_GUI juce;
    HydraProcessor plugin;
    plugin.setPlayConfigDetails(0, 2, rate, block);
    plugin.prepareToPlay(rate, block);
    Rig rig{plugin, rate, block};
    rig.run(20.0);  // boot
    std::printf("status: %s\n", plugin.statusText().toRawUTF8());

    if (mode == "timing") {  // notes at varied offsets in the block: how steady is the time from the note to its sound?
        rig.jitterMs = std::getenv("JITTER") ? std::atof(std::getenv("JITTER")) : 0.0;
        const int trials = 40;
        const std::int64_t period = static_cast<std::int64_t>(rate * 0.5), first = rig.position + static_cast<std::int64_t>(rate);
        std::vector<std::int64_t> at;
        std::uint32_t seed = 777;
        for (int i = 0; i < trials; ++i) {
            seed = seed * 1664525u + 1013904223u;
            at.push_back(first + i * period + static_cast<std::int64_t>((seed >> 8) % static_cast<std::uint32_t>(block)));
        }
        std::vector<std::pair<std::int64_t, int>> underruns;  // host position, count so far
        rig.poll = [&] {
            const juce::String status = plugin.statusText();
            underruns.emplace_back(rig.position.load(), status.fromLastOccurrenceOf("underruns ", false, false).getIntValue());
        };
        rig.run(1.0 + trials * 0.5 + 1.0, [&](std::int64_t blockStart, int frames, juce::MidiBuffer& midi) {
            for (const auto t : at) {
                if (t >= blockStart && t < blockStart + frames)
                    midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), static_cast<int>(t - blockStart));
                const std::int64_t off = t + static_cast<std::int64_t>(rate * 0.15);
                if (off >= blockStart && off < blockStart + frames)
                    midi.addEvent(juce::MidiMessage::noteOff(1, 60), static_cast<int>(off - blockStart));
            }
        });
        const auto found = onsets(rig.out, first - static_cast<std::int64_t>(rate * 0.2), rig.position, rate, 0.004f, 0.03f);
        int clean = 0;
        std::vector<double> delay;  // ms from the note's frame to the sound, minus the latency the plugin reports
        const double reported = 1000.0 * plugin.getLatencySamples() / rate;
        for (const auto t : at) {
            const auto countAt = [&](std::int64_t p) {
                int n = 0;
                for (const auto& u : underruns)
                    if (u.first <= p)
                        n = u.second;
                return n;
            };
            if (countAt(t + static_cast<std::int64_t>(rate * 0.3)) != countAt(t - static_cast<std::int64_t>(rate * 0.1)))
                continue;  // the audio broke up around this note
            ++clean;
            const auto o = std::find_if(found.begin(), found.end(), [&](std::int64_t f) { return f >= t; });
            if (o != found.end() && *o < t + period)
                delay.push_back(1000.0 * static_cast<double>(*o - t) / rate - reported);
        }
        double mean = 0, var = 0, lo = 1e9, hi = -1e9;
        for (double d : delay)
            mean += d, lo = std::min(lo, d), hi = std::max(hi, d);
        mean /= std::max<std::size_t>(1, delay.size());
        for (double d : delay)
            var += (d - mean) * (d - mean);
        std::printf("%s, block %d at %.0f Hz, host callbacks late by up to %.0f ms: %zu heard of %d clean notes (of %d); sound minus note minus reported latency (%.1f ms): mean %.2f ms, std dev %.2f ms, range %.2f to %.2f ms (underruns: %s)\n",
                    std::getenv("HYDRA_UNTIMED") ? "immediate delivery" : "timestamped    ", block, rate, rig.jitterMs, delay.size(), clean, trials, reported, mean,
                    std::sqrt(var / std::max<std::size_t>(1, delay.size())), lo, hi, plugin.statusText().fromLastOccurrenceOf("underruns ", false, false).toRawUTF8());
    }

    if (mode == "follow") {  // the arpeggiator on the host's transport; the TAP TEMPO light blinks on the beat
        FakeHead transport;
        plugin.setPlayHead(&transport);
        const auto key = [&](int id) {
            plugin.panelInput({hydra::Emulator::PanelInput::Kind::Button, id, 1, 0, 0});
            plugin.panelInput({hydra::Emulator::PanelInput::Kind::Button, id, 0, 0, 150});
            rig.run(1.0, [&](std::int64_t, int frames, juce::MidiBuffer&) { transport.advance(frames, rate); });
        };
        // SYSTEM page 4: Clk Sync (the first encoder) to MIDI IN.
        key(27);
        for (int i = 0; i < 3; ++i)
            key(61);
        plugin.panelInput({hydra::Emulator::PanelInput::Kind::Encoder, 0, std::getenv("CLK") ? std::atoi(std::getenv("CLK")) : 30, 0, 0});
        rig.run(1.2, [&](std::int64_t, int frames, juce::MidiBuffer&) { transport.advance(frames, rate); });
        key(7);
        key(26);  // arpeggiator on
        bool held = false;
        std::vector<double> beats;
        bool was = false;
        rig.poll = [&] {
            hydra::FrontPanel::Lights lights;
            std::uint64_t generation = 0;
            plugin.readPanel(lights, generation);
            const bool on = lights.buttons[33] > 0.5f;
            if (on && !was)
                beats.push_back(juce::Time::getMillisecondCounterHiRes() / 1000.0);
            was = on;
        };
        const auto phase = [&](const char* name, double bpm, bool playing, bool looping, double seconds) {
            transport.bpm = bpm;
            transport.playing = playing;
            transport.looping = looping;
            transport.loopStart = 0;
            transport.loopEnd = 4;
            if (looping)
                transport.ppq = 0;
            beats.clear();
            rig.run(seconds, [&](std::int64_t, int frames, juce::MidiBuffer& midi) {
                if (!held) {
                    for (int n : {60, 64, 67, 72})
                        midi.addEvent(juce::MidiMessage::noteOn(1, n, (juce::uint8)100), 0);
                    held = true;
                }
                transport.advance(frames, rate);
            });
            std::vector<double> gaps;
            for (std::size_t i = 2; i < beats.size(); ++i)  // the first blinks are the tempo settling
                gaps.push_back(beats[i] - beats[i - 1]);
            std::sort(gaps.begin(), gaps.end());
            if (gaps.empty())
                std::printf("%-34s expected %.0f bpm: no blinks\n", name, bpm);
            else
                std::printf("%-34s expected %.1f bpm: light blinks %zu times, median %.1f bpm (gaps %.0f to %.0f ms)\n", name, bpm, beats.size(), 60.0 / gaps[gaps.size() / 2],
                            1000 * gaps.front(), 1000 * gaps.back());
        };
        phase("playing at 100 bpm", 100, true, false, 8);
        phase("tempo change to 160 bpm", 160, true, false, 8);
        phase("transport stopped, 160 bpm", 160, false, false, 6);
        phase("playing a 4-quarter loop at 120 bpm", 120, true, true, 10);
    }

    if (mode == "offline") {  // blocks taken as fast as possible: with the host's offline flag the audio must all be there
        for (const bool offline : {false, true}) {
            plugin.setNonRealtime(offline);
            rig.fast = true;
            rig.out.clear();
            const std::int64_t start = rig.position;
            const auto t0 = std::chrono::steady_clock::now();
            rig.run(6.0, [&](std::int64_t blockStart, int frames, juce::MidiBuffer& midi) {
                const auto at = [&](double seconds) { return blockStart <= start + static_cast<std::int64_t>(seconds * rate) && start + static_cast<std::int64_t>(seconds * rate) < blockStart + frames; };
                const auto off = [&](double seconds) { return static_cast<int>(start + static_cast<std::int64_t>(seconds * rate) - blockStart); };
                if (at(0.5))
                    midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), off(0.5));
                if (at(5.5))
                    midi.addEvent(juce::MidiMessage::noteOff(1, 60), off(5.5));
            });
            const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            // A held note should sound from shortly after 0.5 s until 5.5 s: count the frames of 1.0-5.0 s that are silent.
            std::int64_t silent = 0, total = 0;
            for (auto i = static_cast<std::int64_t>(1.0 * rate); i < static_cast<std::int64_t>(5.0 * rate) && i < static_cast<std::int64_t>(rig.out.size()); ++i, ++total)
                silent += rig.out[static_cast<std::size_t>(i)] < 1e-5f;
            std::printf("host offline flag %s: 6 s rendered in %.2f s; silent frames while the note is held: %.1f%%\n  %s\n", offline ? "ON " : "off", took,
                        total ? 100.0 * static_cast<double>(silent) / static_cast<double>(total) : 100.0, plugin.statusText().toRawUTF8());
        }
    }

    if (mode == "pedal") {  // a sustain pedal on the keyboard arrives as CC 64: a released note should go on sounding while it is down
        const auto level = [&](double from, double to) {
            float peak = 0;
            for (auto i = static_cast<std::int64_t>(from * rate); i < static_cast<std::int64_t>(to * rate) && i < static_cast<std::int64_t>(rig.out.size()); ++i)
                peak = std::max(peak, rig.out[static_cast<std::size_t>(i)]);
            return static_cast<double>(peak);
        };
        for (const bool pedal : {false, true}) {
            const std::int64_t start = rig.position;
            const double t0 = static_cast<double>(start) / rate;
            rig.run(4.0, [&](std::int64_t blockStart, int frames, juce::MidiBuffer& midi) {
                const auto at = [&](double seconds) { return blockStart <= start + static_cast<std::int64_t>(seconds * rate) && start + static_cast<std::int64_t>(seconds * rate) < blockStart + frames; };
                const auto off = [&](double seconds) { return static_cast<int>(start + static_cast<std::int64_t>(seconds * rate) - blockStart); };
                if (pedal && at(0.2))
                    midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 127), off(0.2));
                if (at(0.5))
                    midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), off(0.5));
                if (at(1.5))
                    midi.addEvent(juce::MidiMessage::noteOff(1, 60), off(1.5));
                if (pedal && at(3.0))
                    midi.addEvent(juce::MidiMessage::controllerEvent(1, 64, 0), off(3.0));
            });
            std::printf("%s: level while the key is down (1.0-1.4 s) %.3f; 1 s after the key is let go (2.5-2.9 s) %.3f; after the pedal is let go (3.6-3.9 s) %.3f\n",
                        pedal ? "with the pedal down  " : "without the pedal   ", level(t0 + 1.0, t0 + 1.4), level(t0 + 2.5, t0 + 2.9), level(t0 + 3.6, t0 + 3.9));
        }
    }

    if (mode == "menu") {  // MENU="b27,e1,e1,b44": press button 27, turn the data encoder, ...; a picture of the main display after each
        const juce::File folder(std::getenv("OUT") ? std::getenv("OUT") : "/tmp");
        int n = 0;
        const auto shot = [&](const juce::String& what) {
            hydra::FrontPanel::Lights lights;
            std::uint64_t generation = 0;
            plugin.readPanel(lights, generation);
            // the main display, and the four small ones under it
            juce::Image image(juce::Image::RGB, 1024, 256 + 128, true);
            const auto draw = [&](int display, int scale, int ox, int oy) {
                for (int y = 0; y < hydra::Oled::kHeight * scale; ++y)
                    for (int x = 0; x < hydra::Oled::kWidth * scale; ++x) {
                        const auto v = lights.displays[static_cast<std::size_t>(display)][static_cast<std::size_t>((y / scale) * hydra::Oled::kWidth + x / scale)];
                        image.setPixelAt(ox + x, oy + y, juce::Colour(v, v, v));
                    }
            };
            draw(0, 4, 256, 0);
            for (int d = 1; d <= 4; ++d)
                draw(d, 2, (d - 1) * 256, 256);
            const juce::File file = folder.getChildFile("menu-" + juce::String(n++) + ".png");
            file.deleteFile();
            juce::FileOutputStream stream(file);
            juce::PNGImageFormat().writeImageToStream(image, stream);
            std::printf("%s -> %s\n", what.toRawUTF8(), file.getFullPathName().toRawUTF8());
        };
        shot("start");
        for (const juce::String& step : juce::StringArray::fromTokens(std::getenv("MENU"), ",", "")) {
            const int value = step.substring(1).getIntValue();
            if (step[0] == 'b') {
                plugin.panelInput({hydra::Emulator::PanelInput::Kind::Button, value, 1, 0, 0});
                plugin.panelInput({hydra::Emulator::PanelInput::Kind::Button, value, 0, 0, 150});
            } else if (step[0] == 'a') {  // a<input>: drive that panel ADC input (channel * 8 + mux) to full for a moment
                plugin.panelInput({hydra::Emulator::PanelInput::Kind::Analog, value, 4000, 0, 0});
                rig.run(1.0);
                shot("a" + juce::String(value) + " at 4000");
                plugin.panelInput({hydra::Emulator::PanelInput::Kind::Analog, value, 2048, 0, 0});
                rig.run(0.5);
                continue;
            } else if (step[0] == 'k') {  // k<encoder>:<detents>
                plugin.panelInput({hydra::Emulator::PanelInput::Kind::Encoder, step.substring(1).upToFirstOccurrenceOf(":", false, false).getIntValue(), step.fromFirstOccurrenceOf(":", false, false).getIntValue(), 0, 0});
            } else
                plugin.panelInput({hydra::Emulator::PanelInput::Kind::DataEncoder, 0, value, 0, 0});
            rig.run(1.2);
            shot(step);
        }
    }

    if (mode == "probe" || mode == "clock") {
        if (std::getenv("CLK")) {  // SYSTEM page 4 (MIDI): "Clk Sync" is the first encoder; about 30 detents move it to MIDI IN
            const auto key = [&](int id) {
                plugin.panelInput({hydra::Emulator::PanelInput::Kind::Button, id, 1, 0, 0});
                plugin.panelInput({hydra::Emulator::PanelInput::Kind::Button, id, 0, 0, 150});
                rig.run(1.2);
            };
            key(27);
            for (int i = 0; i < 3; ++i)
                key(61);
            plugin.panelInput({hydra::Emulator::PanelInput::Kind::Encoder, 0, std::atoi(std::getenv("CLK")), 0, 0});
            rig.run(1.2);
            key(7);  // EXIT
        }

        // Arpeggiator on, one held note; first with no clock, then with MIDI clock at two tempos.
        const auto press = [&](int id) {
            plugin.panelInput({hydra::Emulator::PanelInput::Kind::Button, id, 1, 0, 0});
            plugin.panelInput({hydra::Emulator::PanelInput::Kind::Button, id, 0, 0, 150});
            rig.run(1.0);
        };
        {  // is there any sound at all?
            const std::int64_t start = rig.position;
            bool on = false;
            rig.run(2.0, [&](std::int64_t, int, juce::MidiBuffer& midi) {
                if (!on)
                    midi.addEvent(juce::MidiMessage::noteOn(1, 60, (juce::uint8)100), 0);
                on = true;
            });
            float peak = 0;
            for (auto i = start; i < rig.position; ++i)
                peak = std::max(peak, rig.out[static_cast<std::size_t>(i)]);
            std::printf("sound check: held note peak %.4f\n", static_cast<double>(peak));
            juce::MidiBuffer off;
            off.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
            rig.run(0.5, [&](std::int64_t, int, juce::MidiBuffer& midi) { static bool once = false; if (!once) midi.addEvents(off, 0, -1, 0); once = true; });
        }
        const auto leds = [&](const char* when) {
            hydra::FrontPanel::Lights lights;
            std::uint64_t generation = 0;
            plugin.readPanel(lights, generation);
            std::printf("%s lit LEDs:", when);
            for (std::size_t i = 0; i < lights.buttons.size(); ++i)
                if (lights.buttons[i] > 0.5f)
                    std::printf(" %zu", i);
            std::printf("\n");
        };
        leds("before arp");
        press(26);
        leds("after pressing 26");
        rig.run(1.0, [&](std::int64_t, int, juce::MidiBuffer& midi) {
            static bool sent = false;
            if (!sent) {
                for (int n : {60, 64, 67, 72})
                    midi.addEvent(juce::MidiMessage::noteOn(1, n, (juce::uint8)100), 0);
                sent = true;
            }
        });
        // The TAP TEMPO key's light blinks on the beat: its rising edges, in seconds of wall time.
        std::vector<double> beats;
        std::array<float, 96> lo{}, hi{};
        lo.fill(9);
        hi.fill(-9);
        {
            static bool was = false;
            rig.poll = [&] {
                hydra::FrontPanel::Lights lights;
                std::uint64_t generation = 0;
                plugin.readPanel(lights, generation);
                for (std::size_t i = 0; i < lights.buttons.size(); ++i) {
                    lo[i] = std::min(lo[i], lights.buttons[i]);
                    hi[i] = std::max(hi[i], lights.buttons[i]);
                }
                const bool on = lights.buttons[33] > 0.5f;
                if (on && !was)
                    beats.push_back(juce::Time::getMillisecondCounterHiRes() / 1000.0);
                was = on;
            };
        }
        const auto phase = [&](const char* name, double bpm, double seconds) {
            beats.clear();
            lo.fill(9);
            hi.fill(-9);
            const std::int64_t start = rig.position;
            double tick = 0;  // clock ticks owed, in frames
            const double framesPerTick = bpm > 0 ? rate * 60.0 / (bpm * 24.0) : 0;
            double untilTick = 0;
            rig.run(seconds, [&](std::int64_t, int frames, juce::MidiBuffer& midi) {
                if (bpm <= 0)
                    return;
                for (int i = 0; i < frames; ++i) {
                    if (untilTick <= 0) {
                        midi.addEvent(juce::MidiMessage(0xF8), i);
                        untilTick += framesPerTick;
                    }
                    untilTick -= 1;
                }
            });
            (void)tick;
            const auto found = onsets(rig.out, start + static_cast<std::int64_t>(rate), rig.position, rate, 0.02f, 0.08f);
            report(name, found, rate);
            float peak = 0;
            for (auto i = start; i < rig.position; ++i)
                peak = std::max(peak, rig.out[static_cast<std::size_t>(i)]);
            std::printf("   peak level %.4f; 100 ms envelope:", static_cast<double>(peak));
            for (auto i = start; i < start + static_cast<std::int64_t>(rate * 3); i += static_cast<std::int64_t>(rate * 0.1)) {
                float m = 0;
                for (auto j = i; j < i + static_cast<std::int64_t>(rate * 0.1); ++j)
                    m = std::max(m, rig.out[static_cast<std::size_t>(j)]);
                std::printf(" %.2f", static_cast<double>(m));
            }
            std::printf("\n");
            {
                std::vector<double> gaps;
                for (std::size_t i = 1; i < beats.size(); ++i)
                    gaps.push_back(beats[i] - beats[i - 1]);
                std::sort(gaps.begin(), gaps.end());
                if (!gaps.empty())
                    std::printf("   beat light: %zu blinks, median gap %.0f ms = %.1f bpm\n", beats.size(), 1000 * gaps[gaps.size() / 2], 60.0 / gaps[gaps.size() / 2]);
                else
                    std::printf("   beat light: no blinks\n");
            }
            std::printf("   LEDs that changed:");
            for (std::size_t i = 0; i < 96; ++i)
                if (hi[i] - lo[i] > 0.3f)
                    std::printf(" %zu", i);
            std::printf("\n");
            const auto found2 = steps(rig.left, start + static_cast<std::int64_t>(rate * 2), rig.position, rate);
            report("   arp steps", found2, rate);
        };
        phase("no clock       ", 0, 6);
        phase("clock 100 bpm  ", 100, 12);
        phase("clock 160 bpm  ", 160, 12);
        phase("clock stopped  ", 0, 6);
    }
    std::fflush(stdout);
    std::_Exit(0);  // a test tool: skip the teardown
}
