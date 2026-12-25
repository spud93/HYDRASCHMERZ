// Headless look at the plugin's editor: runs the plugin, feeds it audio in real time so the
// emulator boots, opens the editor at a given size, optionally turns the big PATCH knob with
// mouse-wheel events, and writes PNG snapshots of the window.
//
//   uisnapshot <out-prefix> [knob-notches...]
//
// Builds the plugin's own processor and editor in this process (the VST3 host wrapper would hide the
// editor in a native view). The firmware comes from HYDRA_FIRMWARE or the plugin's usual places.

#include <atomic>
#include <cstdio>
#include <thread>

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "HydraProcessor.h"

namespace {
constexpr double kRate = 48000.0;
constexpr int kBlock = 512, kWidth = 2230, kHeight = 1036;

void pump(int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }

void save(juce::Component& c, const juce::String& path) {
    juce::Image image(juce::Image::RGB, c.getWidth(), c.getHeight(), true);
    juce::Graphics g(image);
    c.paintEntireComponent(g, true);
    juce::File file(path);
    file.deleteFile();
    juce::FileOutputStream stream(file);
    juce::PNGImageFormat().writeImageToStream(image, stream);
    std::printf("wrote %s (%dx%d)\n", path.toRawUTF8(), image.getWidth(), image.getHeight());
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: %s <out-prefix> [knob-notches...]\n", argv[0]);
        return 2;
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    juce::ScopedJuceInitialiser_GUI juce;
    HydraProcessor plugin;
    const bool libraryWasShown = plugin.browserVisible();
    plugin.setBrowserVisible(true);
    plugin.setPlayConfigDetails(0, 2, kRate, kBlock);
    plugin.prepareToPlay(kRate, kBlock);
    std::atomic<bool> stop{false};
    std::thread audio([&] {
        juce::AudioBuffer<float> buffer(2, kBlock);
        juce::MidiBuffer midi;
        auto next = std::chrono::steady_clock::now();
        while (!stop) {
            next += std::chrono::microseconds(static_cast<long>(1e6 * kBlock / kRate));
            std::this_thread::sleep_until(next);
            buffer.clear();
            plugin.processBlock(buffer, midi);
        }
    });

    std::unique_ptr<juce::AudioProcessorEditor> editor(plugin.createEditorIfNeeded());
    editor->setBounds(0, 0, kWidth, kHeight);
    pump(20000);  // the emulator boots
    if (std::getenv("KEYBOARD"))  // open the piano, as the KEYBOARD pill does
        for (auto* child : editor->getChildren())
            if (auto* button = dynamic_cast<juce::Button*>(child); button && button->getName() == "keyboard")
                button->triggerClick();
    pump(1000);
    if (const char* size = std::getenv("SIZE")) {  // a window size the host picked, whatever the editor would like: WIDTHxHEIGHT
        const auto parts = juce::StringArray::fromTokens(size, "x", "");
        std::printf("before SIZE: editor %dx%d\n", editor->getWidth(), editor->getHeight());
        editor->setBoundsConstrained({0, 0, parts[0].getIntValue(), parts[1].getIntValue()});  // as a host's resize does
        std::printf("after SIZE: editor %dx%d\n", editor->getWidth(), editor->getHeight());
        for (const auto& proposal : {juce::Rectangle<int>(0, 0, 2360, 1430), juce::Rectangle<int>(0, 0, 1500, 900), juce::Rectangle<int>(0, 0, 2000, 700)}) {
            auto b = proposal;  // a corner drag proposing this size: what the constrainer makes of it
            editor->getConstrainer()->checkBounds(b, editor->getBounds(), juce::Rectangle<int>(0, 0, 4000, 3000), false, false, true, true);
            const double aspect = static_cast<double>(b.getWidth() - (plugin.browserVisible() ? 270 : 0)) / (b.getHeight() - 36);
            std::printf("  proposal %dx%d -> %dx%d (synth+piano proportions %.3f)\n", proposal.getWidth(), proposal.getHeight(), b.getWidth(), b.getHeight(), aspect);
        }
    }
    pump(500);
    const juce::String prefix(argv[1]);
    save(*editor, prefix + "-boot.png");
    std::printf("status: %s\n", plugin.statusText().toRawUTF8());
    std::printf("pacing: %s\n", plugin.pacingText().toRawUTF8());

    if (std::getenv("SHIFT_BROWSE")) {  // select a patch with the knob, then SHIFT + click BROWSE: the patch is starred, again: unstarred
        juce::Component* panel = nullptr;
        for (auto* child : editor->getChildren())
            if (!panel || child->getWidth() * child->getHeight() > panel->getWidth() * panel->getHeight())
                panel = child;
        const auto scaleX = static_cast<float>(panel->getWidth()) / 1960.0f, scaleY = static_cast<float>(panel->getHeight()) / 1000.0f;
        const auto click = [&](juce::Point<float> at, bool shift) {
            const auto event = [&](bool down) {
                const int mods = (down ? juce::ModifierKeys::leftButtonModifier : 0) | (shift ? juce::ModifierKeys::shiftModifier : 0);
                return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys(mods), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, panel,
                                        panel, juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 1, false);
            };
            panel->mouseDown(event(true));
            panel->mouseUp(event(false));
            pump(500);
        };
        const juce::Point<float> browse(936.6f * scaleX, 129.3f * scaleY), next(1153.6f * scaleX, 480.0f * scaleY);
        click(next, false);  // select a patch
        pump(3000);
        click(browse, true);
        save(*editor, prefix + "-starred.png");
        click(browse, true);
        save(*editor, prefix + "-unstarred.png");
        std::printf("library still shown: %s\n", plugin.browserVisible() ? "yes" : "no");
        return 0;
    }
    if (const char* clicks = std::getenv("BROWSE_CLICKS")) {  // click the panel's BROWSE key n times: the library should open and close
        juce::Component* panel = nullptr;
        for (auto* child : editor->getChildren())
            if (!panel || child->getWidth() * child->getHeight() > panel->getWidth() * panel->getHeight())
                panel = child;
        const auto scaleX = static_cast<float>(panel->getWidth()) / 1960.0f, scaleY = static_cast<float>(panel->getHeight()) / 1000.0f;
        const juce::Point<float> at(936.6f * scaleX, 129.3f * scaleY);
        std::printf("start: library %s, editor width %d\n", plugin.browserVisible() ? "shown" : "hidden", editor->getWidth());
        for (int n = 1; n <= std::atoi(clicks); ++n) {
            const auto event = [&](bool down) {
                return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys(down ? juce::ModifierKeys::leftButtonModifier : 0), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                        panel, panel, juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 1, false);
            };
            panel->mouseDown(event(true));
            panel->mouseUp(event(false));
            pump(500);
            std::printf("click %d: library %s, editor width %d\n", n, plugin.browserVisible() ? "shown" : "hidden", editor->getWidth());
            save(*editor, prefix + "-browse" + juce::String(n) + ".png");
        }
        return 0;
    }
    if (const char* press = std::getenv("PRESS")) {  // e.g. PRESS=26,28: press those buttons, then list the lit button LEDs
        const auto lit = [&](const char* when) {
            hydra::FrontPanel::Lights lights;
            std::uint64_t generation = 0;
            plugin.readPanel(lights, generation);
            std::printf("%s lit LEDs:", when);
            for (std::size_t i = 0; i < lights.buttons.size(); ++i)
                if (lights.buttons[i] > 0.01f)
                    std::printf(" %zu=%.2f", i, static_cast<double>(lights.buttons[i]));
            std::printf("\n");
        };
        lit("before");
        for (const juce::String& id : juce::StringArray::fromTokens(press, ",", "")) {
            plugin.panelInput({hydra::Emulator::PanelInput::Kind::Button, id.getIntValue(), 1, 0, 0});
            plugin.panelInput({hydra::Emulator::PanelInput::Kind::Button, id.getIntValue(), 0, 0, 150});
            pump(1500);
            lit(("after " + id).toRawUTF8());
        }
        save(*editor, prefix + "-pressed.png");
        return 0;
    }
    if (std::getenv("NO_UI")) {  // is the editor's painting what disturbs the emulator?
        editor.reset();
        plugin.editorBeingDeleted(nullptr);
        pump(std::atoi(std::getenv("IDLE_SECONDS")) * 1000);
        std::printf("no editor: %s | %s\n", plugin.statusText().toRawUTF8(), plugin.pacingText().toRawUTF8());
        return 0;
    }
    if (std::getenv("IDLE_SECONDS")) {  // steady state: do the stalls go on with nothing happening?
        pump(std::atoi(std::getenv("IDLE_SECONDS")) * 1000);
        std::printf("after idle: %s | %s\n", plugin.statusText().toRawUTF8(), plugin.pacingText().toRawUTF8());
    }
    // The panel is the largest child. A wheel notch down on the big knob (canvas 1101,158) is one patch on.
    juce::Component* panel = nullptr;
    for (auto* child : editor->getChildren())
        if (!panel || child->getWidth() * child->getHeight() > panel->getWidth() * panel->getHeight())
            panel = child;
    for (int a = 2; a < argc; ++a) {
        const int notches = std::atoi(argv[a]);
        const juce::Point<float> at(1101.0f * static_cast<float>(panel->getWidth()) / 1960.0f, 158.0f * static_cast<float>(panel->getHeight()) / 1000.0f);
        for (int n = 0; n < std::abs(notches); ++n) {
            const juce::MouseEvent event(juce::Desktop::getInstance().getMainMouseSource(), at, juce::ModifierKeys(), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                         panel, panel, juce::Time::getCurrentTime(), at, juce::Time::getCurrentTime(), 1, false);
            juce::MouseWheelDetails wheel{};
            wheel.deltaY = notches > 0 ? -0.125f : 0.125f;
            panel->mouseWheelMove(event, wheel);
        }
        pump(6000);  // the patch loads
        save(*editor, prefix + "-knob" + juce::String(a - 1) + ".png");
    }
    stop = true;
    audio.join();
    editor.reset();
    plugin.setBrowserVisible(libraryWasShown);
    plugin.releaseResources();
    return 0;
}
