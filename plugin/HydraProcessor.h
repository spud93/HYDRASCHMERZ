#pragma once

#include <array>
#include <atomic>
#include <memory>
#include <mutex>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>

#include <functional>
#include <optional>

#include "cc_map.h"
#include "HostClock.h"
#include "emulator.h"
#include "patch_library.h"

// The plugin: an emulated Hydrasynth Desktop (hydra::Emulator) as an instrument.
// MIDI goes to the instrument's MIDI input, the host parameters are its MIDI
// CCs (sent when the host or the editor changes them), and the 44.1 kHz output
// is resampled to the host rate. The plugin state holds the parameters and the
// instrument's flash (settings, banks); the firmware file is a global setting.
class HydraProcessor : public juce::AudioProcessor, private juce::AudioProcessorParameter::Listener {
public:
    HydraProcessor();
    ~HydraProcessor() override;

    // juce::AudioProcessor
    void prepareToPlay(double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
    void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
    using AudioProcessor::processBlock;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }

    const juce::String getName() const override { return JucePlugin_Name; }
    bool acceptsMidi() const override { return true; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }

    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram(int) override {}
    const juce::String getProgramName(int) override { return {}; }
    void changeProgramName(int, const juce::String&) override {}

    void getStateInformation(juce::MemoryBlock& destData) override;
    void setStateInformation(const void* data, int sizeInBytes) override;

    // For the editor.
    juce::File firmwareFile() const;
    void setFirmwareFile(const juce::File& file);
    juce::String statusText() const;
    // Emulator pacing figures for diagnostics: slow 1 ms chunks, the slowest one, overruns.
    juce::String pacingText() const;
    // Latency: how far the emulator runs ahead of the host (a global setting).
    static constexpr int kOfflineWaitMs = 10000;  // the longest an offline render waits for one block
    static constexpr std::array<int, 4> kLatencyFrames = {256, 512, 1024, 2048};  // at 44.1 kHz
    int latencyChoice() const;
    void setLatencyChoice(int choice);
    // Whether the editor shows the patch browser (a global setting).
    bool browserVisible() const;
    void setBrowserVisible(bool visible);
    juce::AudioParameterFloat& outputGain() { return *outputGain_; }
    // The patch library: data sources (folders and .hydra banks) that are browsed and
    // searched; see hydra::PatchLibrary. Message thread only.
    hydra::PatchLibrary& library() { return library_; }
    // Loads a library patch as the instrument's current sound. The firmware only
    // plays a stored patch, so it is stored in a reserved scratch slot (bank E, slot
    // 128) and that slot is selected; this takes about two seconds, muted while the
    // patch is sent. Requests that arrive meanwhile are coalesced to the latest.
    // Returns an error message, or an empty string.
    juce::String loadLibraryPatch(const hydra::PatchLibrary::Entry& entry);
    static constexpr int kScratchBank = 4, kScratchSlot = 127;  // E128
    // The emulated front panel (no-ops while no emulator runs).
    void panelInput(const hydra::Emulator::PanelInput& input);
    bool readPanel(hydra::FrontPanel::Lights& out, std::uint64_t& generation) const;
    juce::MidiKeyboardState& midiKeyboardState() { return midiKeyboardState_; }

private:
    void parameterValueChanged(int index, float newValue) override;
    void parameterGestureChanged(int, bool) override {}

    // Starts (or restarts) the emulator with the current firmware and `flash`.
    void restartEmulator(std::vector<hydra::Machine::Config::FlashBlock> flash);
    void pullAudio(juce::AudioBuffer<float>& buffer, hydra::Emulator& emulator);
    void sendHostClock(hydra::Emulator& emulator, int frames, double behind);
    // Emulator frames to keep buffered: the chosen latency, but at least a host
    // block plus some margin.
    std::size_t targetFill() const;
    void applyLatency();

    // Sends the requested library patch to the scratch slot and selects it (100 ms timer).
    void loadTick();
    struct LoadTimer : juce::Timer {
        std::function<void()> tick;
        void timerCallback() override {
            if (tick)
                tick();
        }
    };

    juce::ApplicationProperties settings_;
    juce::MidiKeyboardState midiKeyboardState_;
    hydra::PatchLibrary library_;
    std::optional<hydra::Patch> wanted_;  // the latest patch asked for, not yet sent
    std::optional<hydra::Patch> lastLoaded_;  // the last library patch loaded; saved with the project and sent again after boot
    bool startSoundDecided_ = false;       // the sound to start on has been chosen (see loadTick)
    int loadStage_ = 0;                   // 0 idle, 1 uploading, 2 waiting for the store to finish
    int waitTicks_ = 0;
    LoadTimer loadTimer_;

    std::array<juce::AudioParameterInt*, ccmap::kEntries.size()> ccParameters_{};
    std::array<std::atomic<bool>, ccmap::kEntries.size()> ccDirty_{};
    juce::AudioParameterFloat* outputGain_ = nullptr;
    std::atomic<bool> restoringState_{false};

    // The audio thread only try-locks emulatorLock_, which is held just for swapping
    // the emulator. Other threads (restart, state, status) serialise on lifeMutex_,
    // so they can wait for the emulator without stalling the audio thread.
    juce::SpinLock emulatorLock_;
    mutable std::recursive_mutex lifeMutex_;
    std::unique_ptr<hydra::Emulator> emulator_;
    std::vector<hydra::Machine::Config::FlashBlock> pendingFlash_;
    bool started_ = false;

    // Resampling from 44.1 kHz to the host rate.
    double ratio_ = 1.0;  // emulator samples per host sample
    int blockSize_ = 512;  // host samples
    std::array<juce::LagrangeInterpolator, 2> resamplers_;
    std::array<std::vector<float>, 2> fifo_;
    int fifoCount_ = 0;
    std::atomic<bool> offline_{false};  // the host is rendering offline (shown in the status line)
    bool untimed_ = false;
    HostClock hostClock_;  // the host's transport as MIDI clock (audio thread)
    std::vector<float> scratchLeft_, scratchRight_;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(HydraProcessor)
};
