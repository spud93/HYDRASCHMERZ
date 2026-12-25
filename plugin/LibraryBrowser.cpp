#include "LibraryBrowser.h"

#include "HydraProcessor.h"

namespace {
const juce::Colour kBackground(0xff0b0c0e), kRow(0xff1f1f1f), kRowEven(0xff1a1c20), kRowOdd(0xff121417), kText(0xffece7dc), kDim(0xff8b909a),
    kCount(0xff9fb0c4), kEdge(0xff050607);

juce::String toJuce(const std::string& s) { return juce::String::fromUTF8(s.c_str()); }
juce::File toFile(const std::filesystem::path& p) { return juce::File(toJuce(p.string())); }
}  // namespace

LibraryBrowser::LibraryBrowser(HydraProcessor& processor) : processor_(processor) {
    title_.setText("Library", juce::dontSendNotification);
    title_.setFont(juce::FontOptions(15.0f, juce::Font::bold));
    title_.setColour(juce::Label::textColourId, kText);
    addAndMakeVisible(title_);

    sourceBox_.onChange = [this] { applyFilter(); };
    addAndMakeVisible(sourceBox_);

    search_.setTextToShowWhenEmpty("Search names", kDim);
    search_.setColour(juce::TextEditor::backgroundColourId, kBackground);
    search_.setColour(juce::TextEditor::textColourId, kText);
    search_.setColour(juce::TextEditor::outlineColourId, kEdge);
    search_.onTextChange = [this] { applyFilter(); };
    addAndMakeVisible(search_);

    list_.setModel(this);
    list_.setRowHeight(22);
    list_.setColour(juce::ListBox::backgroundColourId, kBackground);
    list_.setColour(juce::ListBox::outlineColourId, kEdge);
    list_.setOutlineThickness(1);
    addAndMakeVisible(list_);

    import_.setTooltip("Copy a .hydra bank or .patch file into the library");
    import_.onClick = [this] { importFiles(); };
    addAndMakeVisible(import_);
    more_.setTooltip("Add or remove sources, export, open the library folder");
    more_.onClick = [this] { showMenu(); };
    addAndMakeVisible(more_);

    status_.setFont(juce::FontOptions(12.0f));
    status_.setColour(juce::Label::textColourId, kCount);
    addAndMakeVisible(status_);
    sourceBox_.setColour(juce::ComboBox::backgroundColourId, kBackground);
    sourceBox_.setColour(juce::ComboBox::textColourId, kText);
    sourceBox_.setColour(juce::ComboBox::outlineColourId, kEdge);
    for (juce::TextButton* button : {&import_, &more_}) {
        button->setColour(juce::TextButton::buttonColourId, juce::Colour(0xff3a3e45));
        button->setColour(juce::TextButton::textColourOffId, kText);
    }

    refresh();
}

LibraryBrowser::~LibraryBrowser() = default;

void LibraryBrowser::paint(juce::Graphics& g) { g.fillAll(kRow); }

void LibraryBrowser::resized() {
    auto area = getLocalBounds().reduced(8, 6);
    title_.setBounds(area.removeFromTop(24));
    area.removeFromTop(4);
    sourceBox_.setBounds(area.removeFromTop(26));
    area.removeFromTop(4);
    search_.setBounds(area.removeFromTop(26));
    area.removeFromTop(6);
    auto buttons = area.removeFromBottom(26);
    import_.setBounds(buttons.removeFromLeft(buttons.getWidth() / 2).withTrimmedRight(3));
    more_.setBounds(buttons.withTrimmedLeft(3));
    area.removeFromBottom(4);
    status_.setBounds(area.removeFromBottom(18));
    area.removeFromBottom(4);
    list_.setBounds(area);
}

void LibraryBrowser::step(int delta) {
    if (shown_.empty() || delta == 0)
        return;
    const int current = list_.getSelectedRow();
    const int row = juce::jlimit(0, static_cast<int>(shown_.size()) - 1, (current < 0 ? -1 : current) + delta);
    list_.selectRow(row);  // scrolls it into view and loads the patch (selectedRowsChanged)
}

void LibraryBrowser::say(const juce::String& text) { status_.setText(text, juce::dontSendNotification); }

void LibraryBrowser::refresh() {
    processor_.library().rescan();
    rebuildSources();
    applyFilter();
}

void LibraryBrowser::rebuildSources() {
    const int previous = sourceBox_.getSelectedId();
    const std::filesystem::path previousPath = previous >= 2 && static_cast<std::size_t>(previous - 2) < sourcePaths_.size()
                                                   ? sourcePaths_[static_cast<std::size_t>(previous - 2)]
                                                   : std::filesystem::path();
    sourcePaths_ = processor_.library().sources();
    updating_ = true;
    sourceBox_.clear(juce::dontSendNotification);
    sourceBox_.addItem("All sources", 1);
    int select = 1;
    for (std::size_t i = 0; i < sourcePaths_.size(); ++i) {
        const juce::String label = i == 0 ? juce::String("Library folder") : toJuce(sourcePaths_[i].filename().string());
        sourceBox_.addItem(label, static_cast<int>(i) + 2);
        if (!previousPath.empty() && sourcePaths_[i] == previousPath)
            select = static_cast<int>(i) + 2;
    }
    sourceBox_.setSelectedId(select, juce::dontSendNotification);
    updating_ = false;
}

void LibraryBrowser::applyFilter() {
    if (updating_)
        return;
    const int id = sourceBox_.getSelectedId();
    const std::filesystem::path source =
        id >= 2 && static_cast<std::size_t>(id - 2) < sourcePaths_.size() ? sourcePaths_[static_cast<std::size_t>(id - 2)] : std::filesystem::path();
    shown_ = processor_.library().search(search_.getText().toStdString(), source);
    updating_ = true;
    list_.deselectAllRows();
    list_.updateContent();
    updating_ = false;
    list_.repaint();
    say(juce::String(static_cast<int>(shown_.size())) + " of " + juce::String(static_cast<int>(processor_.library().entries().size())) + " patches");
}

void LibraryBrowser::paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) {
    if (row < 0 || static_cast<std::size_t>(row) >= shown_.size())
        return;
    const auto& entry = processor_.library().entries()[shown_[static_cast<std::size_t>(row)]];
    if (selected)
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff5a6d94), 0, 0, juce::Colour(0xff34446a), 0, static_cast<float>(height), false));
    else
        g.setColour(row % 2 ? kRowOdd : kRowEven);
    g.fillRect(0, 0, width, height);
    if (selected) {
        g.setColour(juce::Colours::white.withAlpha(0.2f));
        g.fillRect(0, 0, width, 1);
    }
    g.setColour(kText);
    g.setFont(juce::FontOptions(14.0f));
    g.drawText(toJuce(entry.name), 8, 0, width * 6 / 10 - 8, height, juce::Justification::centredLeft, true);
    g.setColour(selected ? juce::Colour(0xffe4e9f2) : kDim);
    g.setFont(juce::FontOptions(11.0f));
    g.drawText(toJuce(entry.source), width * 6 / 10, 0, width * 4 / 10 - 6, height, juce::Justification::centredRight, true);
}

void LibraryBrowser::selectedRowsChanged(int lastRowSelected) {
    if (updating_ || lastRowSelected < 0 || static_cast<std::size_t>(lastRowSelected) >= shown_.size())
        return;
    const auto& entry = processor_.library().entries()[shown_[static_cast<std::size_t>(lastRowSelected)]];
    const juce::String error = processor_.loadLibraryPatch(entry);
    say(error.isEmpty() ? "Loading " + toJuce(entry.name) + "..." : error);
}

void LibraryBrowser::showMenu() {
    const int id = sourceBox_.getSelectedId();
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
