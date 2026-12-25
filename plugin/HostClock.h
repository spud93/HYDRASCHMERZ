#pragma once

#include <cmath>

// Turns the host's transport into the MIDI timing messages the synth's firmware follows when its
// "Clk Sync" is MIDI IN: Start (0xFA), Stop (0xFC), and 24 clock ticks (0xF8) per quarter note.
//
// Written from the MIDI specification. The decisions:
//  - Ticks flow whenever the host gives a tempo, playing or not, so a held arpeggio keeps going with the
//    transport stopped. Start and Stop follow the transport.
//  - On Start the first tick goes out on the next quarter note (or at once on one), because that tick is
//    the downbeat for the arpeggiator.
//  - A jump of the play position (a seek, a loop wrap) is a Stop and a Start at the new position, so the
//    firmware's count of ticks stays on the host's grid. A loop's end inside a block is found from its
//    loop points; any other jump is seen at the start of the next block, by comparing positions.
class HostClock {
public:
    struct Position {
        bool known = false;  // the host gave a tempo
        bool playing = false;
        double bpm = 0;
        double ppq = 0;  // quarter notes at the start of the block
        bool looping = false;
        double loopStart = 0, loopEnd = 0;
    };

    void reset() { *this = HostClock(); }

    // emit(frameOffsetInBlock, midiByte) is called in order for each message of the block.
    template <class Emit>
    void process(const Position& host, int frames, double sampleRate, Emit&& emit) {
        if (!host.known || host.bpm < 1.0 || sampleRate <= 0) {
            if (running_)
                emit(0, kStop);
            running_ = false;
            return;
        }
        const double quartersPerFrame = host.bpm / 60.0 / sampleRate, ticksPerFrame = 24.0 * quartersPerFrame;
        double ppq = host.ppq;
        if (host.playing && running_ && std::abs(ppq - expectedPpq_) > 0.05) {  // jumped since the last block
            emit(0, kStop);
            running_ = false;
        }
        if (host.playing && !running_)
            start(ppq, 0, emit);
        else if (!host.playing && running_) {
            emit(0, kStop);
            running_ = false;
        }

        int from = 0;
        if (host.playing && host.looping && host.loopEnd > host.loopStart && ppq < host.loopEnd) {
            const double toEnd = (host.loopEnd - ppq) / quartersPerFrame;
            if (toEnd < frames) {  // the loop wraps inside this block
                const int at = static_cast<int>(std::ceil(toEnd));
                ticks(from, at, ticksPerFrame, emit);
                emit(at, kStop);
                ppq = host.loopStart - at * quartersPerFrame;  // the position the block would have started at
                start(host.loopStart, at, emit);
                from = at;
            }
        }
        ticks(from, frames, ticksPerFrame, emit);
        expectedPpq_ = ppq + frames * quartersPerFrame;
    }

private:
    static constexpr int kTick = 0xF8, kStart = 0xFA, kStop = 0xFC;

    template <class Emit>
    void start(double ppq, int at, Emit& emit) {
        running_ = true;
        emit(at, kStart);
        // Ticks to wait for the next quarter note: none on a quarter (a hair past one counts as on it).
        phase_ = (ppq - std::ceil(ppq - 1e-4)) * 24.0;
    }

    // One tick whenever the phase reaches zero, one frame of ticks at a time.
    template <class Emit>
    void ticks(int from, int to, double ticksPerFrame, Emit& emit) {
        for (int i = from; i < to; ++i) {
            phase_ += ticksPerFrame;
            if (phase_ >= 0.0) {
                phase_ -= 1.0;
                emit(i, kTick);
            }
        }
    }

    bool running_ = false;
    double phase_ = 0.0;  // ticks since the last one, minus one: a tick is due at zero
    double expectedPpq_ = 0.0;
};
