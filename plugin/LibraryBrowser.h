#pragma once

#include <filesystem>
#include <memory>
#include <vector>

#include <juce_gui_basics/juce_gui_basics.h>

#include "ArtWidgets.h"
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
    // Moves the selection by `delta` rows (the panel's PATCH knob): the row scrolls into view
    // and its patch is loaded, as if it had been clicked. With nothing selected the first row
    // is the first stop. Stops at the ends.
    void step(int delta);
    // The same, wrapping round the ends (the pill's arrows and the panel's PREV / NEXT keys).
    void walk(int delta);
    // Stars or unstars the selected patch (the heart; SHIFT + BROWSE on the panel).
    void toggleSelectedFavourite();

private:
    int getNumRows() override { return static_cast<int>(shown_.size()); }
    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override;
    void selectedRowsChanged(int lastRowSelected) override;

    void rebuildSources();
    void applyFilter();
    void showSourceMenu();
    void showMenu();
    void importFiles();
    void addSource(bool folder);
    void exportShown();
    void say(const juce::String& text);
    juce::String sourceName(int id) const;
    juce::String favouriteKey(const hydra::PatchLibrary::Entry& entry) const;
    bool isFavourite(const hydra::PatchLibrary::Entry& entry) const { return favourites_.contains(favouriteKey(entry)); }
    void loadFavourites();
    void saveFavourites() const;
    const hydra::PatchLibrary::Entry* selectedEntry() const;
    void reloadSelected();

    HydraProcessor& processor_;
    std::vector<std::filesystem::path> sourcePaths_;  // behind the source menu: id 2 + index
    int sourceId_ = 1;                                // 1 = all sources
    std::vector<std::size_t> shown_;                  // indices into the library's entries
    int selectedIndex_ = -1;                          // the library entry in the pill
    bool updating_ = false, onlyFavourites_ = false;
    juce::StringArray favourites_;
    juce::String status_;

    juce::Rectangle<int> pill_, listBox_, searchBox_, footer_;
    art::Button reset_{"reset"}, save_{"save"}, favourite_{"favourite"}, previous_{"previous"}, next_{"next"}, source_{"source"}, favouritesOnly_{"favourites"},
        import_{"import"}, more_{"more"};
    juce::TextEditor search_;
    juce::ListBox list_;
    std::unique_ptr<juce::FileChooser> chooser_;
};
