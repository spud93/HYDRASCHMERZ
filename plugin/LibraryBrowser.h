#pragma once

#include <filesystem>
#include <memory>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "patch_library.h"

class HydraProcessor;

// The patch library: pick a source (or all), type to search by name, and select a
// patch to load it as the instrument's current sound. "Import..." copies a .hydra
// bank or .patch file into the library's own folder; "More..." adds or removes
// sources and exports what is shown as a .hydra bank.
class LibraryBrowser : public juce::Component, private juce::ListBoxModel {
public:
    explicit LibraryBrowser(HydraProcessor& processor);
    ~LibraryBrowser() override;

    void paint(juce::Graphics& g) override;
    void resized() override;

    // Reads every source again and refreshes the lists.
    void refresh();
    // Moves the selection by `delta` rows (the panel's PATCH knob and PREV / NEXT keys): the row
    // scrolls into view and its patch is loaded, as if it had been clicked. With nothing
    // selected the first row is the first stop.
    void step(int delta);

private:
    int getNumRows() override { return static_cast<int>(shown_.size()); }
    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override;
    void selectedRowsChanged(int lastRowSelected) override;

    void rebuildSources();
    void applyFilter();
    void showMenu();
    void importFiles();
    void addSource(bool folder);
    void exportShown();
    void say(const juce::String& text);

    HydraProcessor& processor_;
    std::vector<std::filesystem::path> sourcePaths_;  // behind the source box: item id 2 + index
    std::vector<std::size_t> shown_;                  // indices into the library's entries
    bool updating_ = false;

    juce::Label title_, status_;
    juce::ComboBox sourceBox_;
    juce::TextEditor search_;
    juce::ListBox list_;
    juce::TextButton import_{"Import..."}, more_{"More..."};
    std::unique_ptr<juce::FileChooser> chooser_;
};
