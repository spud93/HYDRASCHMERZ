#include "LibraryBrowser.h"

#include "HydraProcessor.h"

namespace {
juce::String toJuce(const std::string& s) { return juce::String::fromUTF8(s.c_str()); }
juce::File toFile(const std::filesystem::path& p) { return juce::File(toJuce(p.string())); }
constexpr int kPad = 8, kGap = 8;
}  // namespace

LibraryBrowser::LibraryBrowser(HydraProcessor& processor) : processor_(processor) {
    // The patch pill: reset, save, favourite and the arrows.
    reset_.draw = [](juce::Graphics& g, juce::Rectangle<float> r, bool over, bool, bool) {
        if (over)
            g.setColour(juce::Colours::white.withAlpha(0.05f)), g.fillRoundedRectangle(r, 5);
        art::resetArrow(g, r.getCentre().translated(-13, -11), art::kSoft);
    };
    reset_.setTooltip("Load the selected patch again");
    reset_.onClick = [this] { reloadSelected(); };
    save_.draw = [](juce::Graphics& g, juce::Rectangle<float> r, bool over, bool, bool) { art::drawKey(g, r, "SAVE", over, true); };
    save_.setTooltip("Saving edits back to a library patch is not available yet");
    favourite_.draw = [this](juce::Graphics& g, juce::Rectangle<float> r, bool over, bool, bool) {
        if (over)
            g.setColour(juce::Colours::white.withAlpha(0.05f)), g.fillRoundedRectangle(r, 5);
        const auto* entry = selectedEntry();
        const bool fav = entry && isFavourite(*entry);
        art::heart(g, r.getCentre().translated(-13, -11), fav, fav ? art::kOrange : entry ? art::kFaint : juce::Colour(0xff4a4c52));
    };
    favourite_.setTooltip("Favourite this patch");
    favourite_.onClick = [this] { toggleSelectedFavourite(); };
    previous_.draw = [](juce::Graphics& g, juce::Rectangle<float> r, bool over, bool, bool) {
        if (over)
            g.setColour(juce::Colours::white.withAlpha(0.05f)), g.fillRoundedRectangle(r, 5);
        juce::Path p;
        p.addTriangle(4, 17, 14, 17, 9, 9.5f);
        g.setColour(art::kSoft);
        g.fillPath(p, juce::AffineTransform::translation(r.getX() + (r.getWidth() - 18) / 2, r.getY()));
    };
    previous_.setTooltip("Previous patch");
    previous_.onClick = [this] { walk(-1); };
    next_.draw = [](juce::Graphics& g, juce::Rectangle<float> r, bool over, bool, bool) {
        if (over)
            g.setColour(juce::Colours::white.withAlpha(0.05f)), g.fillRoundedRectangle(r, 5);
        juce::Path p;
        p.addTriangle(4, 11, 14, 11, 9, 18.5f);
        g.setColour(art::kSoft);
        g.fillPath(p, juce::AffineTransform::translation(r.getX() + (r.getWidth() - 18) / 2, r.getY()));
    };
    next_.setTooltip("Next patch");
    next_.onClick = [this] { walk(1); };

    source_.draw = [this](juce::Graphics& g, juce::Rectangle<float> r, bool over, bool, bool) {
        art::pill(g, r, 9, over ? juce::Colour(0xff151517) : art::kPillFill);
        g.setColour(juce::Colour(0xffe3e4e6));
        g.setFont(juce::Font(art::font(13)));
        g.drawText(sourceName(sourceId_), r.withTrimmedLeft(13).withTrimmedRight(30), juce::Justification::centredLeft, true);
        art::chevron(g, {r.getRight() - 16, r.getCentreY()}, art::kSoft);
    };
    source_.onClick = [this] { showSourceMenu(); };
    favouritesOnly_.draw = [this](juce::Graphics& g, juce::Rectangle<float> r, bool over, bool, bool) {
        art::pill(g, r, 9, onlyFavourites_ ? art::kKeyFill : over ? juce::Colour(0xff151517) : art::kPillFill);
        art::heart(g, r.getCentre().translated(-13, -11), onlyFavourites_, onlyFavourites_ ? art::kOrange : art::kFaint);
    };
    favouritesOnly_.setTooltip("Show favourites only");
    favouritesOnly_.onClick = [this] {
        onlyFavourites_ = !onlyFavourites_;
        applyFilter();
    };

    search_.setTextToShowWhenEmpty("Search names", art::kFaint);
    search_.setFont(juce::Font(art::font(13)));
    search_.setColour(juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
    search_.setColour(juce::TextEditor::textColourId, art::kInk);
    search_.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
    search_.setColour(juce::TextEditor::focusedOutlineColourId, art::kOrange.withAlpha(0.7f));
    search_.setIndents(13, 8);
    search_.setBorder({0, 0, 0, 0});
    search_.onTextChange = [this] { applyFilter(); };
    addAndMakeVisible(search_);

    list_.setModel(this);
    list_.setRowHeight(26);
    list_.setColour(juce::ListBox::backgroundColourId, juce::Colours::transparentBlack);
    list_.setColour(juce::ListBox::outlineColourId, juce::Colours::transparentBlack);
    list_.getVerticalScrollBar().setColour(juce::ScrollBar::thumbColourId, juce::Colour(0xff3a3b40));
    list_.getVerticalScrollBar().setAutoHide(true);
    addAndMakeVisible(list_);

    import_.draw = [](juce::Graphics& g, juce::Rectangle<float> r, bool over, bool, bool) { art::drawKey(g, r, "IMPORT", over); };
    import_.setTooltip("Copy a .hydra bank or .patch file into the library");
    import_.onClick = [this] { importFiles(); };
    more_.draw = [](juce::Graphics& g, juce::Rectangle<float> r, bool over, bool, bool) { art::drawKey(g, r, "MORE", over); };
    more_.setTooltip("Add or remove sources, export, open the library folder");
    more_.onClick = [this] { showMenu(); };
    for (art::Button* b : {&reset_, &save_, &favourite_, &previous_, &next_, &source_, &favouritesOnly_, &import_, &more_}) {
        b->setMouseCursor(juce::MouseCursor::PointingHandCursor);
        addAndMakeVisible(*b);
    }
    save_.setEnabled(false);

    loadFavourites();
    refresh();
}

LibraryBrowser::~LibraryBrowser() = default;

void LibraryBrowser::paint(juce::Graphics& g) {
    g.setFillType(panelTextureFill(0, 0));
    g.fillAll();
    g.setColour(juce::Colour(0xff050506));
    g.fillRect(getWidth() - 1, 0, 1, getHeight());

    // The patch pill.
    const juce::Rectangle<float> p = pill_.toFloat();
    art::pill(g, p, 9);
    g.setColour(art::kDim);
    g.setFont(juce::Font(art::font(10, 2, 0.2f)));
    g.drawText("PATCH", juce::Rectangle<float>(p.getX() + 13, p.getY() + 6, 44, 28), juce::Justification::centredLeft);
    art::patchMark(g, {p.getX() + 13 + 44 + 2, p.getY() + 9}, art::kSoft);
    const auto* entry = selectedEntry();
    g.setColour(art::kInk);
    g.setFont(juce::Font(art::font(17, 0, 0.02f)));
    g.drawText(entry ? toJuce(entry->name) : juce::String("No patch"), juce::Rectangle<float>(p.getX() + 13, p.getY() + 40, p.getWidth() - 13 - 7 - 28 - 24 - 24, 32),
               juce::Justification::centredLeft, true);

    art::pill(g, searchBox_.toFloat(), 9);
    art::pill(g, listBox_.toFloat(), 9);

    g.setColour(art::kDim);
    g.setFont(juce::Font(art::font(11.5f)));
    g.drawText(status_, footer_.withTrimmedRight(68 + 58 + 12).withTrimmedLeft(5), juce::Justification::centredLeft, true);
}

void LibraryBrowser::resized() {
    auto area = getLocalBounds().reduced(kPad);
    pill_ = area.removeFromTop(78);
    {
        auto top = pill_.reduced(7, 6);
        auto row1 = top.removeFromTop(28);
        save_.setBounds(row1.removeFromRight(58).withSizeKeepingCentre(58, 26));
        reset_.setBounds(row1.removeFromRight(28).withSizeKeepingCentre(28, 26));
        top.removeFromTop(6);
        auto row2 = top.removeFromTop(32);
        next_.setBounds(row2.removeFromRight(24).withSizeKeepingCentre(24, 28));
        previous_.setBounds(row2.removeFromRight(24).withSizeKeepingCentre(24, 28));
        favourite_.setBounds(row2.removeFromRight(28).withSizeKeepingCentre(28, 28));
    }
    area.removeFromTop(kGap);
    auto sourceRow = area.removeFromTop(32);
    favouritesOnly_.setBounds(sourceRow.removeFromRight(38));
    sourceRow.removeFromRight(6);
    source_.setBounds(sourceRow);
    area.removeFromTop(kGap);
    searchBox_ = area.removeFromTop(32);
    search_.setBounds(searchBox_);
    area.removeFromTop(kGap);
    footer_ = area.removeFromBottom(28);
    area.removeFromBottom(kGap);
    listBox_ = area;
    list_.setBounds(listBox_.reduced(5));
    auto keys = footer_;
    more_.setBounds(keys.removeFromRight(58));
    keys.removeFromRight(6);
    import_.setBounds(keys.removeFromRight(68));
}

const hydra::PatchLibrary::Entry* LibraryBrowser::selectedEntry() const {
    const auto& entries = processor_.library().entries();
    return selectedIndex_ >= 0 && static_cast<std::size_t>(selectedIndex_) < entries.size() ? &entries[static_cast<std::size_t>(selectedIndex_)] : nullptr;
}

void LibraryBrowser::reloadSelected() {
    if (const auto* entry = selectedEntry()) {
        const juce::String error = processor_.loadLibraryPatch(*entry);
        say(error.isEmpty() ? "Loading " + toJuce(entry->name) + "..." : error);
    }
}

juce::String LibraryBrowser::sourceName(int id) const {
    if (id < 2 || static_cast<std::size_t>(id - 2) >= sourcePaths_.size())
        return "All sources";
    return id == 2 ? juce::String("Library folder") : toJuce(sourcePaths_[static_cast<std::size_t>(id - 2)].filename().string());
}

juce::String LibraryBrowser::favouriteKey(const hydra::PatchLibrary::Entry& entry) const { return toJuce(entry.source) + "\t" + toJuce(entry.name); }

void LibraryBrowser::loadFavourites() {
    const juce::File file = toFile(processor_.library().root()).getChildFile("favourites.txt");
    if (file.existsAsFile())
        favourites_.addLines(file.loadFileAsString());
    favourites_.removeEmptyStrings();
}

void LibraryBrowser::saveFavourites() const {
    const juce::File file = toFile(processor_.library().root()).getChildFile("favourites.txt");
    file.getParentDirectory().createDirectory();
    file.replaceWithText(favourites_.joinIntoString("\n") + "\n");
}

void LibraryBrowser::toggleSelectedFavourite() {
    const auto* entry = selectedEntry();
    if (!entry)
        return;
    const juce::String key = favouriteKey(*entry);
    if (favourites_.contains(key))
        favourites_.removeString(key);
    else
        favourites_.add(key);
    saveFavourites();
    if (onlyFavourites_)
        applyFilter();
    else
        list_.repaint();
    repaint();
}

void LibraryBrowser::walk(int delta) {
    if (shown_.empty() || delta == 0)
        return;
    const int n = static_cast<int>(shown_.size()), current = list_.getSelectedRow();
    list_.selectRow(current < 0 ? (delta > 0 ? 0 : n - 1) : ((current + delta) % n + n) % n);
}

void LibraryBrowser::step(int delta) {
    if (shown_.empty() || delta == 0)
        return;
    const int current = list_.getSelectedRow();
    const int row = juce::jlimit(0, static_cast<int>(shown_.size()) - 1, (current < 0 ? -1 : current) + delta);
    list_.selectRow(row);  // scrolls it into view and loads the patch (selectedRowsChanged)
}

void LibraryBrowser::say(const juce::String& text) {
    status_ = text;
    repaint(footer_);
}

void LibraryBrowser::refresh() {
    processor_.library().rescan();
    rebuildSources();
    applyFilter();
}

void LibraryBrowser::rebuildSources() {
    const std::filesystem::path previousPath = sourceId_ >= 2 && static_cast<std::size_t>(sourceId_ - 2) < sourcePaths_.size()
                                                   ? sourcePaths_[static_cast<std::size_t>(sourceId_ - 2)]
                                                   : std::filesystem::path();
    sourcePaths_ = processor_.library().sources();
    sourceId_ = 1;
    for (std::size_t i = 0; i < sourcePaths_.size(); ++i)
        if (!previousPath.empty() && sourcePaths_[i] == previousPath)
            sourceId_ = static_cast<int>(i) + 2;
    source_.repaint();
}

void LibraryBrowser::showSourceMenu() {
    juce::PopupMenu menu;
    menu.addItem(1, "All sources", true, sourceId_ == 1);
    for (std::size_t i = 0; i < sourcePaths_.size(); ++i)
        menu.addItem(static_cast<int>(i) + 2, sourceName(static_cast<int>(i) + 2), true, sourceId_ == static_cast<int>(i) + 2);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&source_).withMinimumWidth(210), [this](int choice) {
        if (choice > 0) {
            sourceId_ = choice;
            source_.repaint();
            applyFilter();
        }
    });
}

void LibraryBrowser::applyFilter() {
    if (updating_)
        return;
    const std::filesystem::path source =
        sourceId_ >= 2 && static_cast<std::size_t>(sourceId_ - 2) < sourcePaths_.size() ? sourcePaths_[static_cast<std::size_t>(sourceId_ - 2)] : std::filesystem::path();
    shown_ = processor_.library().search(search_.getText().toStdString(), source);
    const auto& entries = processor_.library().entries();
    if (onlyFavourites_)
        std::erase_if(shown_, [&](std::size_t i) { return !isFavourite(entries[i]); });
    updating_ = true;
    list_.deselectAllRows();
    list_.updateContent();
    // The patch in the pill stays selected if it is still listed.
    for (std::size_t row = 0; row < shown_.size(); ++row)
        if (static_cast<int>(shown_[row]) == selectedIndex_)
            list_.selectRow(static_cast<int>(row), true, true);
    updating_ = false;
    list_.repaint();
    const int shown = static_cast<int>(shown_.size()), total = static_cast<int>(entries.size());
    say(shown == total ? juce::String(total) + " patches" : juce::String(shown) + " of " + juce::String(total) + " patches");
    repaint();
}

void LibraryBrowser::paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) {
    if (row < 0 || static_cast<std::size_t>(row) >= shown_.size())
        return;
    const auto& entry = processor_.library().entries()[shown_[static_cast<std::size_t>(row)]];
    if (selected) {
        g.setColour(juce::Colours::white.withAlpha(0.08f));
        g.fillRoundedRectangle(0.0f, 0.0f, static_cast<float>(width), static_cast<float>(height), 5);
    }
    const juce::String name = toJuce(entry.name), source = toJuce(entry.source);
    const juce::FontOptions nameFont = art::font(13), sourceFont = art::font(11);
    const float heartWidth = 28, sourceWidth = std::min(art::textWidth(sourceFont, source), static_cast<float>(width) * 0.28f);
    const float tickWidth = selected ? 18.0f : 0.0f;
    const float nameWidth = static_cast<float>(width) - 9 - heartWidth - sourceWidth - 7 - tickWidth - 7;
    g.setColour(selected ? art::kInk : juce::Colour(0xffd5d6da));
    g.setFont(juce::Font(nameFont));
    g.drawText(name, juce::Rectangle<float>(9, 0, nameWidth, static_cast<float>(height)), juce::Justification::centredLeft, true);
    if (selected) {
        g.setColour(art::kOrange);
        g.setFont(juce::Font(art::font(11)));
        const float nameDrawn = std::min(art::textWidth(nameFont, name), nameWidth);
        g.drawText(juce::String::fromUTF8("\xe2\x9c\x93"), juce::Rectangle<float>(9 + nameDrawn + 7, 0, 14, static_cast<float>(height)), juce::Justification::centredLeft);
    }
    g.setColour(art::kFaint);
    g.setFont(juce::Font(sourceFont));
    g.drawText(source, juce::Rectangle<float>(static_cast<float>(width) - heartWidth - sourceWidth, 0, sourceWidth, static_cast<float>(height)), juce::Justification::centredRight, true);
    if (isFavourite(entry))
        art::heart(g, {static_cast<float>(width) - heartWidth, (static_cast<float>(height) - 22) / 2}, true, art::kOrange);
}

void LibraryBrowser::selectedRowsChanged(int lastRowSelected) {
    if (updating_ || lastRowSelected < 0 || static_cast<std::size_t>(lastRowSelected) >= shown_.size())
        return;
    selectedIndex_ = static_cast<int>(shown_[static_cast<std::size_t>(lastRowSelected)]);
    const auto& entry = processor_.library().entries()[static_cast<std::size_t>(selectedIndex_)];
    const juce::String error = processor_.loadLibraryPatch(entry);
    say(error.isEmpty() ? "Loading " + toJuce(entry.name) + "..." : error);
    repaint(pill_);
    favourite_.repaint();
}

void LibraryBrowser::showMenu() {
    const int id = sourceId_;
    const bool specific = id >= 3;  // a source other than "All" and the library folder
    juce::PopupMenu menu;
    menu.addItem(1, "Add folder as a source...");
    menu.addItem(2, "Add .hydra or .patch file as a source...");
    menu.addItem(3, "Remove this source from the library", specific);
    menu.addSeparator();
    menu.addItem(4, "Export the shown patches as .hydra...", !shown_.empty());
    menu.addSeparator();
    menu.addItem(5, "Open the library folder");
    menu.addItem(6, "Rescan sources");
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&more_), [this, id, specific](int choice) {
        if (choice == 1)
            addSource(true);
        else if (choice == 2)
            addSource(false);
        else if (choice == 3 && specific && static_cast<std::size_t>(id - 2) < sourcePaths_.size()) {
            processor_.library().removeSource(sourcePaths_[static_cast<std::size_t>(id - 2)]);
            refresh();
        } else if (choice == 4)
            exportShown();
        else if (choice == 5) {
            const juce::File folder = toFile(processor_.library().ownFolder());
            folder.createDirectory();
            folder.revealToUser();
        } else if (choice == 6)
            refresh();
    });
}

void LibraryBrowser::importFiles() {
    chooser_ = std::make_unique<juce::FileChooser>("Import a bank (.hydra) or patch (.patch)", juce::File(), "*.hydra;*.patch");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles |
                              juce::FileBrowserComponent::canSelectMultipleItems,
                          [this](const juce::FileChooser& chooser) {
                              int imported = 0;
                              juce::String errors;
                              for (const juce::File& file : chooser.getResults()) {
                                  try {
                                      processor_.library().importFile(file.getFullPathName().toStdString());
                                      ++imported;
                                  } catch (const std::exception& e) {
                                      errors += juce::String(e.what()) + "\n";
                                  }
                              }
                              if (imported > 0)
                                  refresh();
                              say(imported > 0 ? "Imported " + juce::String(imported) + " file(s) into the library folder" : juce::String());
                              if (errors.isNotEmpty())
                                  juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Import", errors);
                          });
}

void LibraryBrowser::addSource(bool folder) {
    chooser_ = std::make_unique<juce::FileChooser>(folder ? "Choose a folder of patches" : "Choose a .hydra or .patch file", juce::File(),
                                                   folder ? "*" : "*.hydra;*.patch");
    const int flags = juce::FileBrowserComponent::openMode | (folder ? juce::FileBrowserComponent::canSelectDirectories
                                                                     : juce::FileBrowserComponent::canSelectFiles);
    chooser_->launchAsync(flags, [this](const juce::FileChooser& chooser) {
        const juce::File file = chooser.getResult();
        if (file == juce::File())
            return;
        try {
            processor_.library().addSource(file.getFullPathName().toStdString());
        } catch (const std::exception& e) {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Add source", e.what());
            return;
        }
        refresh();
    });
}

void LibraryBrowser::exportShown() {
    chooser_ = std::make_unique<juce::FileChooser>(
        "Export as a .hydra bank", juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("Exported bank.hydra"), "*.hydra");
    chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles |
                              juce::FileBrowserComponent::warnAboutOverwriting,
                          [this](const juce::FileChooser& chooser) {
                              const juce::File file = chooser.getResult();
                              if (file == juce::File())
                                  return;
                              std::vector<hydra::PatchLibrary::Entry> entries;
                              for (std::size_t i : shown_)
                                  entries.push_back(processor_.library().entries()[i]);
                              try {
                                  processor_.library().exportEntries(entries, file.withFileExtension("hydra").getFullPathName().toStdString());
                              } catch (const std::exception& e) {
                                  juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Export", e.what());
                                  return;
                              }
                              say("Exported " + juce::String(static_cast<int>(entries.size())) + " patches");
                          });
}
