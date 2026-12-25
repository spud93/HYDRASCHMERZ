#include "HydraEditor.h"

#include "BuildInfo.h"

#include <algorithm>
#include <cmath>

#include "HydraProcessor.h"

HydraEditor::HydraEditor(HydraProcessor& owner)
    : AudioProcessorEditor(owner), processor_(owner), browser_(owner), panel_(owner),
      keyboard_(owner.midiKeyboardState(), juce::MidiKeyboardComponent::horizontalKeyboard) {
    for (juce::Label* label : {&firmware_, &status_})
        addAndMakeVisible(*label);
    firmware_.setFont(juce::Font(art::font(12)));
    firmware_.setColour(juce::Label::textColourId, art::kOrange);
    // The version, dim, at the left of the status: "v0.2.0" and, as the tooltip, the build (git describe).
    version_.setText("v" HYDRA_VERSION, juce::dontSendNotification);
    version_.setFont(juce::Font(art::font(11, 1, 0.04f)));
    version_.setColour(juce::Label::textColourId, art::kFaint);
    version_.setJustificationType(juce::Justification::centredRight);
    version_.setTooltip("HYDRASCHMERZ " HYDRA_VERSION " (build " HYDRA_BUILD ")");
    addAndMakeVisible(version_);
    status_.setFont(juce::Font(art::font(12, 1, 0.02f)));
    status_.setColour(juce::Label::textColourId, art::kDim);
    status_.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(chooseFirmware_);
    chooseFirmware_.draw = [](juce::Graphics& g, juce::Rectangle<float> r, bool over, bool, bool) {
        art::drawPillButton(g, r, "FIRMWARE", art::font(10.5f, 2, 0.14f), over, false);
    };
    chooseFirmware_.onClick = [this] { chooseFirmware(); };
    latency_.draw = [this](juce::Graphics& g, juce::Rectangle<float> r, bool over, bool, bool) {
        art::drawPillButton(g, r, "Latency " + juce::String(std::lround(1000.0 * HydraProcessor::kLatencyFrames[static_cast<std::size_t>(processor_.latencyChoice())] / 44100.0)) + " ms",
                            art::font(12.5f, 1, 0.02f), over, false, juce::Justification::centredLeft, 12);
        art::chevron(g, {r.getRight() - 14, r.getCentreY() - 1}, art::kSoft);
    };
    latency_.setTooltip("How far the emulator runs ahead of the host. Lower is more direct; raise it if the audio crackles.");
    latency_.onClick = [this] { showLatencyMenu(); };
    addAndMakeVisible(latency_);
    togglePatches_.draw = [](juce::Graphics& g, juce::Rectangle<float> r, bool over, bool, bool on) {
        art::drawPillButton(g, r, "LIBRARY", art::font(10.5f, 2, 0.14f), over, on, juce::Justification::centredLeft, 7 + 22 + 7);
        art::patchMark(g, {r.getX() + 5, r.getCentreY() - 11}, art::kOrange);
    };
    toggleKeyboard_.draw = [](juce::Graphics& g, juce::Rectangle<float> r, bool over, bool, bool on) {
        art::drawPillButton(g, r, "KEYBOARD", art::font(10.5f, 2, 0.14f), over, on);
    };
    togglePatches_.setClickingTogglesState(true);
    togglePatches_.setTooltip("Show or hide the patch library");
    togglePatches_.onClick = [this] { showBrowser(togglePatches_.getToggleState(), true); };
    addAndMakeVisible(togglePatches_);
    toggleKeyboard_.setClickingTogglesState(true);
    toggleKeyboard_.setTooltip("Show a playable piano. Click the keys or use A W S E D F T G Y H U J K O L P ; on your computer keyboard.");
    toggleKeyboard_.onClick = [this] { showKeyboard(toggleKeyboard_.getToggleState(), true); };
    addAndMakeVisible(toggleKeyboard_);
    addChildComponent(browser_);
    addAndMakeVisible(panel_);
    panel_.onBrowse = [this](int delta) { browser_.step(delta); };
    panel_.onToggleLibrary = [this] { showBrowser(!browser_.isVisible(), true); };
    panel_.onToggleFavourite = [this] { browser_.toggleSelectedFavourite(); };
    addChildComponent(keyboard_);
    keyboard_.setKeyPressBaseOctave(4);
    // The panel keeps its proportions; the status bar and the browser have fixed sizes.
    setConstrainer(&constrainer_);
    setResizable(true, true);
    const bool browser = processor_.browserVisible();
    showBrowser(browser, false);
    const juce::Point<int> size = constrainer_.sizeFor(1372);
    setSize(size.x, size.y);
    timerCallback();
    startTimerHz(4);
}

HydraEditor::~HydraEditor() = default;

void PanelConstrainer::setLayout(int extraWidth, int extraHeight, double aspect, int minPanelWidth, int maxPanelWidth) {
    extraWidth_ = extraWidth;
    extraHeight_ = extraHeight;
    aspect_ = aspect;
    minPanelWidth_ = minPanelWidth;
    maxPanelWidth_ = maxPanelWidth;
    const juce::Point<int> smallest = sizeFor(minPanelWidth), largest = sizeFor(maxPanelWidth);
    setSizeLimits(smallest.x, smallest.y, largest.x, largest.y);
}

juce::Point<int> PanelConstrainer::sizeFor(int panelWidth) const {
    return {panelWidth + extraWidth_, static_cast<int>(std::lround(panelWidth / aspect_)) + extraHeight_};
}

void PanelConstrainer::checkBounds(juce::Rectangle<int>& bounds, const juce::Rectangle<int>&, const juce::Rectangle<int>&,
                                   bool isStretchingTop, bool isStretchingLeft, bool isStretchingBottom, bool isStretchingRight) {
    // The panel width the drag asks for: from the width when a side is dragged, from the height when the top
    // or bottom is; for a corner (or a host's resize request, which names no edge) the size on the aspect
    // ratio's line nearest to the one proposed (stateless, so the steps of a drag do not fight).
    const bool horizontal = isStretchingLeft || isStretchingRight, vertical = isStretchingTop || isStretchingBottom;
    const int fromWidth = bounds.getWidth() - extraWidth_;
    const int fromHeight = static_cast<int>(std::lround((bounds.getHeight() - extraHeight_) * aspect_));
    int panelWidth = fromWidth;
    if (vertical && !horizontal)
        panelWidth = fromHeight;
    else if (vertical == horizontal) {
        const double a2 = aspect_ * aspect_;
        panelWidth = static_cast<int>(std::lround((fromWidth + fromHeight / a2) / (1.0 + 1.0 / a2)));
    }
    panelWidth = std::clamp(panelWidth, minPanelWidth_, maxPanelWidth_);
    const juce::Point<int> size = sizeFor(panelWidth);
    // Keep the edges that are not dragged where they are.
    const int x = isStretchingLeft ? bounds.getRight() - size.x : bounds.getX();
    const int y = isStretchingTop ? bounds.getBottom() - size.y : bounds.getY();
    bounds = {x, y, size.x, size.y};
}

double HydraEditor::blockAspect() const {
    const double panelAspect = PanelView::kCanvasWidth / PanelView::kCanvasHeight;
    return keyboard_.isVisible() ? 1.0 / (1.0 / panelAspect + kPianoShare) : panelAspect;
}

void HydraEditor::updateResizeLimits() {
    constrainer_.setLayout(browser_.isVisible() ? kBrowserWidth : 0, kBarHeight, blockAspect(), 700, 2400);
}

void HydraEditor::showKeyboard(bool visible, bool resizeWindow) {
    toggleKeyboard_.setToggleState(visible, juce::dontSendNotification);
    if (keyboard_.isVisible() == visible && resizeWindow)
        return;
    const int browserWidth = browser_.isVisible() ? kBrowserWidth : 0;
    const double before = blockAspect();
    if (visible)
        keyboardRestorePanelWidth_ = getWidth() - browserWidth;
    keyboard_.setVisible(visible);
    updateResizeLimits();
    if (resizeWindow) {
        // Opening the piano keeps the window's height (the width shrinks to the new proportions); closing restores the width.
        const int panelWidth = visible ? std::max(700, static_cast<int>(std::lround(keyboardRestorePanelWidth_ * blockAspect() / before)))
                                       : (keyboardRestorePanelWidth_ > 0 ? keyboardRestorePanelWidth_ : getWidth() - browserWidth);
        const auto size = constrainer_.sizeFor(panelWidth);
        setSize(size.x, size.y);
        if (visible)
            keyboard_.grabKeyboardFocus();
    } else {
        resized();
    }
}

void HydraEditor::showBrowser(bool visible, bool resizeWindow) {
    togglePatches_.setToggleState(visible, juce::dontSendNotification);
    if (browser_.isVisible() == visible && resizeWindow)
        return;
    browser_.setVisible(visible);
    processor_.setBrowserVisible(visible);
    updateResizeLimits();
    if (resizeWindow) {
        const juce::Point<int> size = constrainer_.sizeFor(getWidth() - (visible ? 0 : kBrowserWidth));
        setSize(size.x, size.y);
    }
    else
        resized();
}

void HydraEditor::paint(juce::Graphics& g) {
    g.setFillType(panelTextureFill(0, 0));
    g.fillAll();
    // The top bar: a faint sheen over near-black, with a shadow line under it.
    g.setGradientFill(juce::ColourGradient(juce::Colour(0xff1d1d1f), 0, 0, juce::Colour(0xff161618), 0, static_cast<float>(kBarHeight), false));
    g.fillRect(0, 0, getWidth(), kBarHeight);
    g.setColour(juce::Colours::black.withAlpha(0.6f));
    g.fillRect(0, kBarHeight, getWidth(), 1);
    g.setColour(art::kInk);
    g.setFont(juce::Font(art::font(15, 2, 0.16f)));
    g.drawText("HYDRASCHMERZ", juce::Rectangle<int>(14, 0, kTitleWidth, kBarHeight), juce::Justification::centredLeft);
}

void HydraEditor::resized() {
    auto area = getLocalBounds();
    auto bar = area.removeFromTop(kBarHeight).reduced(8, 4);
    const auto pillWidth = [](const char* text) { return juce::roundToInt(art::textWidth(art::font(10.5f, 2, 0.14f), text)) + 24; };
    bar.removeFromLeft(kTitleWidth + 14 + 6);
    togglePatches_.setBounds(bar.removeFromLeft(pillWidth("LIBRARY") + 7 + 22 + 7 - 12));
    bar.removeFromLeft(6);
    toggleKeyboard_.setBounds(bar.removeFromLeft(pillWidth("KEYBOARD")));
    bar.removeFromLeft(12);
    chooseFirmware_.setBounds(bar.removeFromRight(pillWidth("FIRMWARE")));
    bar.removeFromRight(6);
    latency_.setBounds(bar.removeFromRight(juce::roundToInt(art::textWidth(art::font(12.5f, 1, 0.02f), "Latency 46 ms")) + 12 + 32));
    bar.removeFromRight(14);
    version_.setBounds(bar.removeFromRight(juce::roundToInt(art::textWidth(art::font(11, 1, 0.04f), "v00.0.00")) + 12));
    bar.removeFromRight(2);
    status_.setBounds(bar.removeFromRight(juce::roundToInt(art::textWidth(art::font(12, 1, 0.02f), "Running     Latency 46.4 ms     Underruns 99999")) + 12));
    firmware_.setBounds(bar);
    if (browser_.isVisible())
        browser_.setBounds(area.removeFromLeft(kBrowserWidth));
    // The synth keeps its proportions, with the piano under it (a fixed share of its width) when that is open, and
    // takes the width it is given. The window is held to those proportions by the constrainer, but a host may
    // give another size, so if the block does not fit the height it is scaled down, and spare room is shared
    // above and below it.
    const double panelAspect = PanelView::kCanvasWidth / PanelView::kCanvasHeight;
    const bool piano = keyboard_.isVisible();
    int panelWidth = area.getWidth(), panelHeight = static_cast<int>(std::lround(panelWidth / panelAspect));
    int pianoHeight = piano ? static_cast<int>(std::lround(panelWidth * kPianoShare)) : 0;
    if (panelHeight + pianoHeight > area.getHeight()) {
        const double scale = static_cast<double>(std::max(1, area.getHeight())) / (panelHeight + pianoHeight);
        panelWidth = static_cast<int>(std::lround(panelWidth * scale));
        panelHeight = static_cast<int>(std::lround(panelHeight * scale));
        pianoHeight = piano ? static_cast<int>(std::lround(panelWidth * kPianoShare)) : 0;
    }
    const int top = area.getY() + std::max(0, area.getHeight() - panelHeight - pianoHeight) / 2;
    const int left = area.getX() + (area.getWidth() - panelWidth) / 2;
    panel_.setBounds(left, top, panelWidth, panelHeight);
    if (piano) {
        keyboard_.setBounds(juce::Rectangle<int>(left, top + panelHeight, panelWidth, pianoHeight).reduced(10, 6));
        // 128 notes are 75 white keys: the keys fill the width.
        keyboard_.setKeyWidth(static_cast<float>(keyboard_.getWidth()) / 75.0f);
    }

    // When the host resized the window, JUCE's wrapper fits the editor to the constrained size and does not tell the
    // host, which keeps the size that was dragged: ask it to follow the editor.
    if (!resyncPending_ && getParentComponent() != nullptr) {
        resyncPending_ = true;
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<HydraEditor>(this)] {
            if (safe == nullptr)
                return;
            safe->resyncPending_ = false;
            if (auto* parent = safe->getParentComponent())
                parent->childBoundsChanged(safe.getComponent());
        });
    }
}

void HydraEditor::showLatencyMenu() {
    juce::PopupMenu menu;
    for (std::size_t i = 0; i < HydraProcessor::kLatencyFrames.size(); ++i)
        menu.addItem(static_cast<int>(i) + 1, "Latency " + juce::String(std::lround(1000.0 * HydraProcessor::kLatencyFrames[i] / 44100.0)) + " ms",
                     true, static_cast<int>(i) == processor_.latencyChoice());
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&latency_), [this](int choice) {
        if (choice > 0) {
            processor_.setLatencyChoice(choice - 1);
            latency_.repaint();
        }
    });
}

void HydraEditor::timerCallback() {
    const juce::File file = processor_.firmwareFile();
    // Only a missing firmware is worth a line; the path is the button's tooltip.
    const bool missing = !file.existsAsFile();
    firmware_.setText(!missing ? juce::String()
                      : file == juce::File() ? juce::String("No firmware chosen: pick the Desktop 2.2.0 firmware (.dat) from the ASM firmware pack")
                                             : "Firmware not found: " + file.getFullPathName(),
                      juce::dontSendNotification);
    chooseFirmware_.setTooltip(missing ? juce::String("Choose the firmware file") : "Firmware: " + file.getFullPathName());
    // "running | latency 13.6 ms | underruns 0" as "Running     Latency 13.6 ms     Underruns 0"
    juce::StringArray parts = juce::StringArray::fromTokens(processor_.statusText(), "|", "");
    for (auto& part : parts)
        part = part.trim().substring(0, 1).toUpperCase() + part.trim().substring(1);
    status_.setText(parts.joinIntoString("     "), juce::dontSendNotification);
}

void HydraEditor::chooseFirmware() {
    chooser_ = std::make_unique<juce::FileChooser>("Desktop 2.2.0 firmware (.dat)", processor_.firmwareFile(), "*.dat");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [this](const juce::FileChooser& chooser) {
                              const juce::File file = chooser.getResult();
                              if (file.existsAsFile())
                                  processor_.setFirmwareFile(file);
                          });
}
