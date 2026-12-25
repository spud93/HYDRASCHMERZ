#pragma once

#include <memory>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>

#include "ArtWidgets.h"
#include "PanelView.h"
#include "LibraryBrowser.h"

class HydraProcessor;

// Keeps the window's proportions when it is resized: the synth (or the synth and the piano under it,
// when that is open) keeps a fixed aspect ratio, whichever edge or corner is dragged; the top bar and
// the library are fixed extras.
class PanelConstrainer : public juce::ComponentBoundsConstrainer {
public:
    void setLayout(int extraWidth, int extraHeight, double aspect, int minPanelWidth, int maxPanelWidth);
    // The window size for a panel width.
    juce::Point<int> sizeFor(int panelWidth) const;
    void checkBounds(juce::Rectangle<int>& bounds, const juce::Rectangle<int>& previous, const juce::Rectangle<int>& limits,
                     bool isStretchingTop, bool isStretchingLeft, bool isStretchingBottom, bool isStretchingRight) override;

private:
    int extraWidth_ = 0, extraHeight_ = 0, minPanelWidth_ = 700, maxPanelWidth_ = 2400;
    double aspect_ = 1.96;
};

// The editor: a status bar (emulator status, firmware file) above the patch
// library and the emulated front panel.
class HydraEditor : public juce::AudioProcessorEditor, private juce::Timer {
public:
    explicit HydraEditor(HydraProcessor& owner);
    ~HydraEditor() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

private:
    static constexpr int kBarHeight = 36, kBrowserWidth = 270, kTitleWidth = 150;
    // The piano under the synth is this share of the synth's width tall (a fixed proportion, so that the two scale together).
    static constexpr double kPianoShare = 112.0 / 1740.0;
    double blockAspect() const;  // width over height of the synth, with the piano if it is open

    void timerCallback() override;
    void chooseFirmware();
    // Shows or hides the patch browser; the window grows or shrinks by its width.
    void showBrowser(bool visible, bool resizeWindow);
    void showKeyboard(bool visible, bool resizeWindow);
    void updateResizeLimits();

    HydraProcessor& processor_;
    void showLatencyMenu();
    juce::Label firmware_, status_, version_;
    art::Button chooseFirmware_{"firmware"}, togglePatches_{"library"}, toggleKeyboard_{"keyboard"}, latency_{"latency"};
    std::unique_ptr<juce::FileChooser> chooser_;
    LibraryBrowser browser_;
    PanelView panel_;
    juce::MidiKeyboardComponent keyboard_;
    PanelConstrainer constrainer_;
    int keyboardRestorePanelWidth_ = -1;
    bool resyncPending_ = false;
};
