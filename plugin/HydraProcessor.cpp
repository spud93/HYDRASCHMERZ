#include "HydraProcessor.h"

#include <cmath>
#include <cstdlib>

#include "HydraEditor.h"

namespace {
constexpr int kStateVersion = 1;
// The saved state keeps its old root name ("Sydrahynth"): renaming it would stop projects saved so far from loading.

juce::PropertiesFile::Options settingsOptions() {
    juce::PropertiesFile::Options options;
    options.applicationName = "HYDRASCHMERZ";
    options.folderName = ".config/HYDRASCHMERZ";  // on Linux relative to the home directory; on macOS under Application Support
    options.filenameSuffix = "settings";
    options.osxLibrarySubFolder = "Application Support";
    return options;
}

// System settings for a fresh instrument: program change reception on, so the
// host's program changes select patches.
std::map<std::pair<int, int>, std::int16_t> initialSystemSettings() { return {{{5, 7}, 1}}; }
}  // namespace

HydraProcessor::HydraProcessor()
    : AudioProcessor(BusesProperties().withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      library_(hydra::PatchLibrary::defaultRoot()) {
    settings_.setStorageParameters(settingsOptions());
    for (std::size_t i = 0; i < ccmap::kEntries.size(); ++i) {
        const auto& entry = ccmap::kEntries[i];
        auto* parameter = new juce::AudioParameterInt(juce::ParameterID{"cc" + juce::String(entry.cc), 1},
                                                      juce::String(entry.name) + " (CC " + juce::String(entry.cc) + ")", 0, 127, 0);
        ccParameters_[i] = parameter;
        addParameter(parameter);
        parameter->addListener(this);
    }
    outputGain_ = new juce::AudioParameterFloat(juce::ParameterID{"outputGainDb", 1}, "Output Gain",
                                                juce::NormalisableRange<float>(-24.0f, 24.0f, 0.1f), 0.0f,
                                                juce::AudioParameterFloatAttributes().withLabel("dB"));
    addParameter(outputGain_);
    loadTimer_.tick = [this] { loadTick(); };
    loadTimer_.startTimer(100);
}

HydraProcessor::~HydraProcessor() {
    loadTimer_.stopTimer();
    const std::lock_guard life(lifeMutex_);
    std::unique_ptr<hydra::Emulator> emulator;
    {
        const juce::SpinLock::ScopedLockType lock(emulatorLock_);
        emulator = std::move(emulator_);
    }
}

bool HydraProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
    return layouts.getMainOutputChannelSet() == juce::AudioChannelSet::stereo();
}

juce::File HydraProcessor::firmwareFile() const {
    auto& self = const_cast<HydraProcessor&>(*this);
    const juce::String stored = self.settings_.getUserSettings()->getValue("firmware");
    if (stored.isNotEmpty())
        return juce::File(stored);
    if (const char* fromEnvironment = std::getenv("HYDRA_FIRMWARE"))
        return juce::File(juce::String(fromEnvironment));
    const juce::File folder =
        juce::File::getSpecialLocation(juce::File::userHomeDirectory).getChildFile(".local/share/HYDRASCHMERZ");
    const auto found = folder.findChildFiles(juce::File::findFiles, false, "*.dat");
    return found.isEmpty() ? juce::File() : found.getFirst();
}

void HydraProcessor::setFirmwareFile(const juce::File& file) {
    const std::lock_guard life(lifeMutex_);
    settings_.getUserSettings()->setValue("firmware", file.getFullPathName());
    settings_.saveIfNeeded();
    std::vector<hydra::Machine::Config::FlashBlock> flash;
    if (emulator_ && emulator_->state() == hydra::Emulator::State::Running)
        flash = emulator_->captureFlash();
    restartEmulator(flash.empty() ? pendingFlash_ : std::move(flash));
}

void HydraProcessor::restartEmulator(std::vector<hydra::Machine::Config::FlashBlock> flash) {
    const std::lock_guard life(lifeMutex_);
    startSoundDecided_ = false;  // the new instrument chooses its starting sound again (see loadTick)
    loadStage_ = 0;
    pendingFlash_ = flash;
    hydra::Emulator::Config config;
    config.firmwarePath = firmwareFile().getFullPathName().toStdString();
    config.flash = std::move(flash);
    config.systemSettings = initialSystemSettings();
    config.targetFill = targetFill();
    auto next = std::make_unique<hydra::Emulator>();
    next->start(config);  // without a firmware file it fails, with a status saying so
    std::unique_ptr<hydra::Emulator> previous;
    {
        const juce::SpinLock::ScopedLockType lock(emulatorLock_);
        previous = std::move(emulator_);
        emulator_ = std::move(next);
    }
    previous.reset();  // stops its threads, outside the lock
}

void HydraProcessor::prepareToPlay(double sampleRate, int samplesPerBlock) {
    ratio_ = hydra::Emulator::kSampleRate / sampleRate;
    for (auto& resampler : resamplers_)
        resampler.reset();
    const auto capacity = static_cast<std::size_t>(std::ceil(4 * samplesPerBlock * ratio_) + 64);
    for (auto& fifo : fifo_)
        fifo.assign(capacity, 0.0f);
    fifoCount_ = 0;
    hostClock_.reset();
    untimed_ = std::getenv("HYDRA_UNTIMED") != nullptr;  // for tests: the old way, a message goes in as the block arrives
    scratchLeft_.assign(capacity, 0.0f);
    scratchRight_.assign(capacity, 0.0f);
    blockSize_ = samplesPerBlock;
    {
        const std::lock_guard life(lifeMutex_);
        if (!started_) {
            started_ = true;
            restartEmulator(pendingFlash_);
        }
    }
    applyLatency();
}

int HydraProcessor::latencyChoice() const {
    if (const char* forced = std::getenv("HYDRA_LATENCY"))  // for tests: 0-3
        return juce::jlimit(0, static_cast<int>(kLatencyFrames.size()) - 1, std::atoi(forced));
    auto& self = const_cast<HydraProcessor&>(*this);
    return juce::jlimit(0, static_cast<int>(kLatencyFrames.size()) - 1, self.settings_.getUserSettings()->getIntValue("latency", 1));
}

bool HydraProcessor::browserVisible() const {
    auto& self = const_cast<HydraProcessor&>(*this);
    return self.settings_.getUserSettings()->getBoolValue("browserVisible", true);
}

void HydraProcessor::setBrowserVisible(bool visible) {
    const std::lock_guard life(lifeMutex_);
    settings_.getUserSettings()->setValue("browserVisible", visible);
    settings_.saveIfNeeded();
}

void HydraProcessor::setLatencyChoice(int choice) {
    {
        const std::lock_guard life(lifeMutex_);
        settings_.getUserSettings()->setValue("latency", choice);
        settings_.saveIfNeeded();
    }
    applyLatency();
}

std::size_t HydraProcessor::targetFill() const {
    const int block = static_cast<int>(std::ceil(blockSize_ * ratio_));
    return static_cast<std::size_t>(std::max(kLatencyFrames[static_cast<std::size_t>(latencyChoice())], block + 128));
}

void HydraProcessor::applyLatency() {
    const std::size_t fill = targetFill();
    {
        const std::lock_guard life(lifeMutex_);
        if (emulator_)
            emulator_->setTargetFill(fill);
    }
    setLatencySamples(static_cast<int>(std::lround(static_cast<double>(fill) / ratio_)));
}

void HydraProcessor::parameterValueChanged(int index, float) {
    if (!restoringState_ && index >= 0 && static_cast<std::size_t>(index) < ccDirty_.size())
        ccDirty_[static_cast<std::size_t>(index)] = true;
}

void HydraProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) {
    juce::ScopedNoDenormals noDenormals;
    buffer.clear();
    const juce::SpinLock::ScopedTryLockType lock(emulatorLock_);
    if (!lock.isLocked() || !emulator_)
        return;
    hydra::Emulator& emulator = *emulator_;

    // Merge notes played on the editor's virtual keyboard with host MIDI.
    midiKeyboardState_.processNextMidiBuffer(midi, 0, buffer.getNumSamples(), true);

    // The frames the emulator has read ahead and the host has not yet taken (resampling): block frame 0 is
    // that far behind the emulator's read position. A message goes in at its place in the block.
    const double behind = -static_cast<double>(fifoCount_);
    for (const auto metadata : midi) {
        const juce::MidiMessage message = metadata.getMessage();
        const auto size = static_cast<std::size_t>(message.getRawDataSize());
        if (size <= 3 && !untimed_)
            emulator.sendMidiAt(message.getRawData(), size, metadata.samplePosition * ratio_ + behind);
        else
            emulator.sendMidi(message.getRawData(), size);
    }
    sendHostClock(emulator, buffer.getNumSamples(), behind);
    for (std::size_t i = 0; i < ccParameters_.size(); ++i)
        if (ccDirty_[i].exchange(false)) {
            const std::uint8_t cc[3] = {0xB0, ccmap::kEntries[i].cc, static_cast<std::uint8_t>(ccParameters_[i]->get())};
            emulator.sendMidi(cc, 3);
        }

    pullAudio(buffer, emulator);
    buffer.applyGain(juce::Decibels::decibelsToGain(outputGain_->get()));
}

// The host's tempo and transport as MIDI clock (the synth follows it when its Clk Sync is MIDI IN).
void HydraProcessor::sendHostClock(hydra::Emulator& emulator, int frames, double behind) {
    HostClock::Position host;
    if (auto* playHead = getPlayHead())
        if (const auto position = playHead->getPosition())
            if (position->getBpm() && position->getPpqPosition()) {
                host.known = true;
                host.playing = position->getIsPlaying();
                host.bpm = *position->getBpm();
                host.ppq = *position->getPpqPosition();
                if (const auto loop = position->getLoopPoints(); loop && position->getIsLooping()) {
                    host.looping = true;
                    host.loopStart = loop->ppqStart;
                    host.loopEnd = loop->ppqEnd;
                }
            }
    hostClock_.process(host, frames, getSampleRate(), [&](int offset, int byte) {
        const auto message = static_cast<std::uint8_t>(byte);
        emulator.sendMidiAt(&message, 1, offset * ratio_ + behind);
    });
}

void HydraProcessor::pullAudio(juce::AudioBuffer<float>& buffer, hydra::Emulator& emulator) {
    const int frames = buffer.getNumSamples();
    // An offline render (bounce, export, freeze) asks for audio faster than the emulator makes it, so it waits for
    // the audio rather than taking silence for what has not been made yet. Live, a late block is silence.
    const bool offline = isNonRealtime();
    offline_.store(offline, std::memory_order_relaxed);
    const auto read = [&](float* l, float* r, std::size_t n) {
        return offline ? emulator.readAudioWaiting(l, r, n, kOfflineWaitMs) : emulator.readAudio(l, r, n);
    };
    float* left = buffer.getWritePointer(0);
    float* right = buffer.getNumChannels() > 1 ? buffer.getWritePointer(1) : scratchRight_.data();
    if (std::abs(ratio_ - 1.0) < 1e-9) {  // 44.1 kHz host: no resampling
        read(left, right, static_cast<std::size_t>(frames));
        return;
    }
    const int needed = static_cast<int>(std::ceil(frames * ratio_)) + 2;
    if (needed > static_cast<int>(fifo_[0].size()))
        return;  // a block far larger than announced: skip rather than allocate here
    if (fifoCount_ < needed) {
        read(fifo_[0].data() + fifoCount_, fifo_[1].data() + fifoCount_, static_cast<std::size_t>(needed - fifoCount_));
        fifoCount_ = needed;
    }
    const int used = resamplers_[0].process(ratio_, fifo_[0].data(), left, frames);
    resamplers_[1].process(ratio_, fifo_[1].data(), right, frames);
    const int remaining = std::max(0, fifoCount_ - used);
    for (auto& fifo : fifo_)
        std::memmove(fifo.data(), fifo.data() + used, static_cast<std::size_t>(remaining) * sizeof(float));
    fifoCount_ = remaining;
}

void HydraProcessor::getStateInformation(juce::MemoryBlock& destData) {
    juce::ValueTree state("Sydrahynth");
    state.setProperty("version", kStateVersion, nullptr);
    for (std::size_t i = 0; i < ccParameters_.size(); ++i)
        state.setProperty("cc" + juce::String(ccmap::kEntries[i].cc), ccParameters_[i]->get(), nullptr);
    state.setProperty("outputGainDb", outputGain_->get(), nullptr);

    if (lastLoaded_) {
        // The patch itself, not the flash copy: a patch restored from flash loses part of its
        // 2.x extension, so after the next boot it is sent again like any library load.
        juce::ValueTree child("lastPatch");
        child.setProperty("name", juce::String::fromUTF8(lastLoaded_->name.c_str()), nullptr);
        child.setProperty("data", juce::MemoryBlock(lastLoaded_->body.data(), lastLoaded_->body.size()).toBase64Encoding(), nullptr);
        state.appendChild(child, nullptr);
    }

    const std::lock_guard life(lifeMutex_);
    std::vector<hydra::Machine::Config::FlashBlock> flash;
    if (emulator_ && emulator_->state() == hydra::Emulator::State::Running)
        flash = emulator_->captureFlash();
    if (flash.empty())
        flash = pendingFlash_;
    for (const auto& block : flash) {
        juce::MemoryOutputStream compressed;
        {
            juce::GZIPCompressorOutputStream gzip(compressed, 9);
            gzip.write(block.bytes.data(), block.bytes.size());
        }
        juce::ValueTree child("flash");
        child.setProperty("offset", static_cast<juce::int64>(block.offset), nullptr);
        child.setProperty("size", static_cast<juce::int64>(block.bytes.size()), nullptr);
        child.setProperty("data", compressed.getMemoryBlock().toBase64Encoding(), nullptr);
        state.appendChild(child, nullptr);
    }
    if (const auto xml = state.createXml())
        copyXmlToBinary(*xml, destData);
}

void HydraProcessor::setStateInformation(const void* data, int sizeInBytes) {
    const auto xml = getXmlFromBinary(data, sizeInBytes);
    if (!xml)
        return;
    const juce::ValueTree state = juce::ValueTree::fromXml(*xml);
    if (!state.hasType("Sydrahynth"))
        return;

    restoringState_ = true;
    for (std::size_t i = 0; i < ccParameters_.size(); ++i) {
        const juce::var value = state.getProperty("cc" + juce::String(ccmap::kEntries[i].cc));
        if (!value.isVoid())
            *ccParameters_[i] = static_cast<int>(value);
    }
    if (const juce::var gain = state.getProperty("outputGainDb"); !gain.isVoid())
        *outputGain_ = static_cast<float>(gain);
    restoringState_ = false;

    std::vector<hydra::Machine::Config::FlashBlock> flash;
    lastLoaded_.reset();
    for (const auto& child : state) {
        if (child.hasType("lastPatch")) {
            juce::MemoryBlock body;
            if (body.fromBase64Encoding(child.getProperty("data").toString()) && (body.getSize() == 1762 || body.getSize() == 2786)) {
                hydra::Patch patch;
                patch.slot = kScratchSlot;
                patch.name = child.getProperty("name").toString().toStdString();
                patch.body.assign(static_cast<const std::uint8_t*>(body.getData()), static_cast<const std::uint8_t*>(body.getData()) + body.getSize());
                lastLoaded_ = patch;
                wanted_ = std::move(patch);  // sent once the instrument is running
            }
            continue;
        }
        if (!child.hasType("flash"))
            continue;
        juce::MemoryBlock compressed;
        if (!compressed.fromBase64Encoding(child.getProperty("data").toString()))
            continue;
        juce::MemoryInputStream input(compressed, false);
        juce::GZIPDecompressorInputStream gzip(input);
        hydra::Machine::Config::FlashBlock block;
        block.offset = static_cast<std::uint32_t>(static_cast<juce::int64>(child.getProperty("offset")));
        block.bytes.resize(static_cast<std::size_t>(static_cast<juce::int64>(child.getProperty("size"))));
        if (gzip.read(block.bytes.data(), static_cast<int>(block.bytes.size())) != static_cast<int>(block.bytes.size()))
            continue;
        flash.push_back(std::move(block));
    }
    const std::lock_guard life(lifeMutex_);
    if (started_)
        restartEmulator(std::move(flash));
    else
        pendingFlash_ = std::move(flash);
}

juce::String HydraProcessor::pacingText() const {
    const std::lock_guard life(lifeMutex_);
    if (!emulator_)
        return {};
    return "slow chunks " + juce::String(static_cast<juce::int64>(emulator_->slowChunks())) + ", slowest " +
           juce::String(static_cast<juce::int64>(emulator_->slowestChunkMicros())) + " us";
}

juce::String HydraProcessor::statusText() const {
    const std::lock_guard life(lifeMutex_);
    if (!emulator_)
        return "not started";
    const hydra::Emulator& emulator = *emulator_;
    if (emulator.uploading()) {
        const auto [done, total] = emulator.uploadProgress();
        return "loading patches: " + juce::String(static_cast<int>(done)) + " of " + juce::String(static_cast<int>(total));
    }
    return juce::String(emulator.status()) + (offline_.load(std::memory_order_relaxed) ? " | offline render" : "") + " | latency " +
           juce::String(1000.0 * static_cast<double>(emulator.targetFill()) / hydra::Emulator::kSampleRate, 1) +
           " ms | underruns " + juce::String(static_cast<juce::int64>(emulator.underruns()));
}

juce::String HydraProcessor::loadLibraryPatch(const hydra::PatchLibrary::Entry& entry) {
    try {
        hydra::Patch patch = library_.load(entry);
        patch.slot = kScratchSlot;
        lastLoaded_ = patch;
        wanted_ = std::move(patch);
    } catch (const std::exception& e) {
        return "Cannot load " + juce::String(entry.name) + ": " + e.what();
    }
    return {};
}

void HydraProcessor::loadTick() {
    const std::lock_guard life(lifeMutex_);
    if (!emulator_ || emulator_->state() != hydra::Emulator::State::Running)
        return;
    if (!startSoundDecided_) {
        // A fresh instrument has no sound; a project that loaded a library patch has asked for
        // it again (wanted_). Otherwise start on the firmware's own Init patch.
        startSoundDecided_ = true;
        hydra::Patch init;
        if (!wanted_ && !lastLoaded_ && emulator_->initPatch(init)) {
            init.slot = kScratchSlot;
            wanted_ = std::move(init);
        }
    }
    if (emulator_->uploading()) {
        loadStage_ = 1;
        return;
    }
    if (loadStage_ == 1) {  // the upload has finished; give the firmware time to finish storing
        loadStage_ = 2;
        waitTicks_ = 15;
        return;
    }
    if (loadStage_ == 2) {
        if (wanted_)
            loadStage_ = 0;  // a newer request arrived: start over with it
        else if (--waitTicks_ > 0)
            return;
        else {
            emulator_->selectPatch(kScratchBank, kScratchSlot);
            loadStage_ = 0;
            return;
        }
    }
    if (wanted_ && emulator_->uploadPatches({*wanted_}, kScratchBank, true)) {
        wanted_.reset();
        loadStage_ = 1;
    }
}

void HydraProcessor::panelInput(const hydra::Emulator::PanelInput& input) {
    const std::lock_guard life(lifeMutex_);
    if (emulator_)
        emulator_->panelInput(input);
}

bool HydraProcessor::readPanel(hydra::FrontPanel::Lights& out, std::uint64_t& generation) const {
    const std::lock_guard life(lifeMutex_);
    return emulator_ && emulator_->readPanel(out, generation);
}

juce::AudioProcessorEditor* HydraProcessor::createEditor() { return new HydraEditor(*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new HydraProcessor(); }
