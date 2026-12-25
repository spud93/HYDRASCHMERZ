#include "PanelView.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <tuple>

#include "HydraProcessor.h"

namespace {
using Input = hydra::Emulator::PanelInput;
constexpr int kShiftButton = 62, kBrowseButton = 45, kPrevButton = 51, kNextButton = 55;
// A button pressed together with SHIFT goes down this much after SHIFT, and
// SHIFT is let go this much after the button: the firmware scans the buttons
// every 5 ms and must see SHIFT held when the other button arrives.
constexpr int kShiftLeadMs = 20, kShiftTrailMs = 80;

// Buttons: label, keyscan id, LED index (-1: none), centre and size on the canvas.
struct Button {
    const char* label;
    int id, led;
    float x, y, w = 64, h = 40;
};
const Button kButtons[] = {
    // Patch browsing: BROWSE is drawn only (the firmware's own bank browser is not used);
    // PREV and NEXT step through the plugin's patch library.
    {"BROWSE", kBrowseButton, -1, 936.6f, 129.3f}, {"PREV", kPrevButton, -1, 1045.1f, 480.0f}, {"NEXT", kNextButton, -1, 1153.6f, 480.0f},
    // Arpeggiator
    {"ON", 26, 30, 420.0f, 406.5f}, {"LATCH", 28, 31, 543.2f, 406.5f}, {"TRIPLET", 46, 32, 665.0f, 406.5f}, {"TAP TEMPO", 48, 29, 788.9f, 406.5f},
    // Knob assignment for cutoff and resonance
    {"FILTER 1", 79, 26, 788.9f, 553.5f}, {"FILTER 2", 80, 27, 788.9f, 618.6f},
    // Patch and system
    {"SAVE", 50, 33, 936.6f, 239.2f}, {"SYSTEM", 27, 38, 936.6f, 313.4f}, {"INIT", 44, 35, 936.6f, 413.5f},
    {"RANDOM", 59, 36, 936.6f, 482.1f}, {"SHIFT", kShiftButton, 39, 936.6f, 589.2f}, {"HOME", 49, -1, 1099.0f, 588.5f, 172, 42},
    // Master control
    {"EXIT", 7, 45, 1835.4f, 129.3f}, {"VOICE", 56, 46, 1835.4f, 236.4f}, {"UP", 60, 47, 1835.4f, 315.5f},
    {"DOWN", 61, 48, 1835.4f, 375.0f}, {"MACRO ASSIGN", 57, 49, 1835.4f, 480.0f}, {"MOD MATRIX", 58, 58, 1835.4f, 588.5f},
    // Macro keys (under and over the encoders)
    {"", 33, 50, 1289.4f, 236.4f, 66, 40}, {"", 34, 51, 1428.0f, 236.4f, 66, 40}, {"", 35, 52, 1565.9f, 236.4f, 66, 40},
    {"", 36, 53, 1703.8f, 236.4f, 66, 40}, {"", 37, 54, 1289.4f, 480.0f, 66, 40}, {"", 38, 55, 1428.0f, 480.0f, 66, 40},
    {"", 39, 56, 1565.9f, 480.0f, 66, 40}, {"", 40, 57, 1703.8f, 480.0f, 66, 40},
    // Module select
    {"OSC 1", 11, 0, 126.0f, 754.4f}, {"MUTANT 1", 14, 3, 226.8f, 754.4f}, {"MUTANT 2", 15, 4, 327.6f, 754.4f},
    {"OSC 2", 12, 1, 126.0f, 818.8f}, {"MUTANT 3", 16, 5, 226.8f, 818.8f}, {"MUTANT 4", 3, 6, 327.6f, 818.8f},
    {"OSC 3", 13, 2, 126.0f, 883.2f}, {"RING-NOISE", 17, 7, 327.6f, 883.2f},
    {"MIXER", 0, 8, 429.1f, 818.8f}, {"FILTER 1", 24, 19, 530.6f, 787.3f}, {"FILTER 2", 25, 20, 530.6f, 851.7f},
    {"AMP", 1, 21, 633.5f, 818.8f}, {"PRE-FX", 2, 22, 735.0f, 818.8f}, {"DELAY", 4, 23, 837.2f, 787.3f},
    {"REVERB", 5, 24, 837.2f, 851.7f}, {"POST-FX", 6, 25, 938.0f, 818.8f},
    {"ENV 1", 70, 9, 530.6f, 712.4f}, {"ENV 2", 71, 10, 633.5f, 712.4f}, {"ENV 3", 72, 11, 735.0f, 712.4f},
    {"ENV 4", 73, 12, 837.2f, 712.4f}, {"ENV 5", 18, 13, 938.0f, 712.4f},
    {"LFO 1", 66, 14, 530.6f, 925.9f}, {"LFO 2", 67, 15, 633.5f, 925.9f}, {"LFO 3", 68, 16, 735.0f, 925.9f},
    {"LFO 4", 69, 17, 837.2f, 925.9f}, {"LFO 5", 47, 18, 938.0f, 925.9f},
};

// Legends printed in white on the panel; the rest are orange.
bool isWhiteLegend(int id) {
    for (const int w : {26, 28, 46, 48, 79, 80, 44, 59, 49, 7, 60, 61, kPrevButton, kNextButton})
        if (w == id)
            return true;
    return false;
}

// Secondary functions printed in orange under some buttons (used with SHIFT).
struct Legend {
    int id;
    const char* text;
};
const Legend kShiftLegends[] = {{26, "EDIT"}, {28, "SUSTAIN"}, {kBrowseButton, "FAVORITE"}, {49, "PANIC"}, {kPrevButton, "-10"}, {kNextButton, "+10"}};

// The pads' SHIFT functions, printed under them: scales on the lower two rows,
// octave, pad mode and key on the top row (pad number = row * 8 + column + 1).
const char* const kPadLegends[3][8] = {
    {"Chromatic", "Major", "Maj Pent", "Min Pent", "Blues", "Bebop", "Whole Tone", "Dim Whole"},
    {"Dorian", "Phrygian", "Lydian", "Mixolydian", "Minor", "Locrian", "Harmonic Min", "Melodic Min"},
    {"OCT -", "OCT +", "PAD MODE -", "PAD MODE +", "KEY", "", "", ""},
};

// Section headings, as on the hardware.
struct Heading {
    const char* text;
    float x, y, w;  // centre x, top, width
};
const Heading kHeadings[] = {
    {"CV / GATE", 607, 32, 514}, {"ARPEGGIATOR", 607, 202, 514}, {"FILTER CONTROLS", 607, 489, 514},
    {"MODULE SELECT", 208, 678, 270}, {"MAIN SYSTEMS", 1048, 32, 300}, {"MASTER CONTROL", 1550, 32, 600},
};

// Knobs: master volume (the plugin's output gain), the arpeggiator switches and
// the analog knobs.
struct Knob {
    enum class Kind { Volume, Arp, Analog } kind;
    const char* label;
    int index;  // switch or knob
    float x, y, radius;
};
const Knob kKnobs[] = {
    {Knob::Kind::Volume, "MASTER VOLUME", 0, 175.0f, 399.5f, 30},
    {Knob::Kind::Arp, "MODE", hydra::FrontPanel::kArpMode, 418.6f, 302.9f, 30},
    {Knob::Kind::Arp, "OCTAVE", hydra::FrontPanel::kArpOctave, 541.1f, 302.9f, 30},
    {Knob::Kind::Arp, "DIVISION", hydra::FrontPanel::kArpDivision, 665.0f, 302.9f, 30},
    {Knob::Kind::Arp, "SWING", hydra::FrontPanel::kArpSwing, 788.9f, 302.9f, 30},
    {Knob::Kind::Analog, "CUTOFF", hydra::FrontPanel::kCutoff, 418.6f, 589.2f, 30},
    {Knob::Kind::Analog, "RESONANCE", hydra::FrontPanel::kResonance, 540.4f, 589.2f, 30},
    {Knob::Kind::Analog, "DRIVE / MORPH", hydra::FrontPanel::kDriveMorph, 665.0f, 589.2f, 30},
};

constexpr float kEncoderX[4] = {1289.4f, 1428.0f, 1565.9f, 1703.8f}, kEncoderY[2] = {130.7f, 588.5f};
constexpr float kEncoderRadius = 32, kRingRadius = 42;
constexpr float kDataX = 1101, kDataY = 158, kDataRadius = 81;  // the big PATCH knob

// Displays: main, then the four above the encoders (top-left corner and size), each 2:1 like the panel.
const juce::Rectangle<float> kDisplays[] = {
    {1019, 318, 162, 81}, {1229.4f, 327, 120, 60}, {1368, 327, 120, 60}, {1505.9f, 327, 120, 60}, {1643.8f, 327, 120, 60}};
const juce::Rectangle<float> kGlass[] = {{1010, 292.5f, 178.5f, 133}, {1218, 292.5f, 558, 133}};

constexpr float kPadW = 80, kPadH = 62, kPadX = 1037.3f, kPadPitch = 106.3f;
constexpr float kPadY[3] = {900.7f - 31, 809.7f - 31, 718.7f - 31};  // top edges, bottom row first
juce::Rectangle<float> padBounds(int row, int column) { return {kPadX + kPadPitch * static_cast<float>(column), kPadY[row], kPadW, kPadH}; }

juce::Rectangle<float> buttonBounds(const Button& b) { return {b.x - b.w / 2, b.y - b.h / 2, b.w, b.h}; }
juce::Point<float> encoderCentre(int e) { return {kEncoderX[e & 3], kEncoderY[e >> 2]}; }

const juce::Colour kBackground(0xff121417), kLabel(0xffece7dc), kLed(0xffffd27a), kOrange(0xffe8782f), kReadout(0xff9fb0c4);

// The WS2812 LEDs run dim: show the hue at full brightness, faded by the level.
juce::Colour ledColour(std::uint32_t rgb, juce::Colour off) {
    const int r8 = static_cast<int>(rgb >> 16 & 0xFF), g8 = static_cast<int>(rgb >> 8 & 0xFF), b8 = static_cast<int>(rgb & 0xFF);
    const int peak = std::max({r8, g8, b8});
    if (peak == 0)
        return off;
    const float scale = 255.0f / static_cast<float>(peak);
    const juce::Colour light(static_cast<std::uint8_t>(static_cast<float>(r8) * scale), static_cast<std::uint8_t>(static_cast<float>(g8) * scale),
                             static_cast<std::uint8_t>(static_cast<float>(b8) * scale));
    return off.interpolatedWith(light, 0.35f + 0.6f * std::sqrt(static_cast<float>(peak) / 255.0f));
}

// A fine grain, tiled, for the panel's matt plastic.
juce::Image makeTexture() {
    juce::Image image(juce::Image::RGB, 256, 256, false);
    juce::Random random(7);
    for (int y = 0; y < 256; ++y)
        for (int x = 0; x < 256; ++x) {
            const auto v = static_cast<std::uint8_t>(27 + random.nextInt(8));
            image.setPixelAt(x, y, juce::Colour(v, v, v));
        }
    return image;
}

juce::Point<float> onCircle(juce::Point<float> c, float radius, float angle) { return c.getPointOnCircumference(radius, angle); }

// A ridged knob: soft shadow, dark fluted skirt, brushed-metal face, and a pointer (angle from 12 o'clock).
void drawKnob(juce::Graphics& g, juce::Point<float> c, float r, float angle, bool pointer) {
    g.setColour(juce::Colours::black.withAlpha(0.45f));
    g.fillEllipse(juce::Rectangle<float>(2 * r + 8, 2 * r + 8).withCentre(c.translated(0, 4)));
    g.setColour(juce::Colour(0xff07090d));
    g.fillEllipse(juce::Rectangle<float>(2 * r + 3, 2 * r + 3).withCentre(c));
    g.setColour(juce::Colour(0xff323842));
    for (int i = 0; i < 36; ++i) {
        const float a = juce::MathConstants<float>::twoPi * static_cast<float>(i) / 36.0f;
        g.drawLine(juce::Line<float>(onCircle(c, r - 2, a), onCircle(c, r + 1.2f, a)), 1.6f);
    }
    const juce::Rectangle<float> face = juce::Rectangle<float>(2 * (r - 3), 2 * (r - 3)).withCentre(c);
    g.setGradientFill(juce::ColourGradient(juce::Colour(0xffe2e5e8), face.getTopLeft(), juce::Colour(0xff6e737a), face.getBottomRight(), false));
    g.fillEllipse(face);
    g.setColour(juce::Colours::black.withAlpha(0.07f));
    for (float rr = 4; rr < r - 3; rr += 2.5f)
        g.drawEllipse(juce::Rectangle<float>(2 * rr, 2 * rr).withCentre(c), 0.6f);
    g.setColour(juce::Colours::white.withAlpha(0.8f));
    g.drawEllipse(face, 1.2f);
    if (pointer) {
        g.setColour(juce::Colour(0xff15171a));
        g.drawLine(juce::Line<float>(onCircle(c, r * 0.3f, angle), onCircle(c, r - 5, angle)), 3.2f);
    }
}

void line(juce::Graphics& g, float x1, float y1, float x2, float y2, float t, juce::Colour colour, bool dashed = false) {
    if (colour == kOrange) {  // the orange runs glow
        g.setColour(colour.withAlpha(0.3f));
        g.drawLine(x1, y1, x2, y2, t + 5);
    }
    g.setColour(colour);
    if (dashed) {
        const float pattern[] = {6.0f, 5.0f};
        g.drawDashedLine(juce::Line<float>(x1, y1, x2, y2), pattern, 2, t);
    } else {
        g.drawLine(x1, y1, x2, y2, t);
    }
}

void glowText(juce::Graphics& g, const juce::String& text, juce::Rectangle<float> r, juce::Colour ink, juce::Colour glow, bool lit, bool fitted) {
    const auto draw = [&](juce::Rectangle<float> at) {
        if (fitted)
            g.drawFittedText(text, at.toNearestInt(), juce::Justification::centred, 2, 1.0f);
        else
            g.drawText(text, at, juce::Justification::centred);
    };
    if (lit) {
        g.setColour(glow.withAlpha(0.28f));
        for (const auto [dx, dy] : {std::pair{-1.5f, 0.0f}, {1.5f, 0.0f}, {0.0f, -1.5f}, {0.0f, 1.5f}})
            draw(r.translated(dx, dy));
    }
    g.setColour(ink);
    draw(r);
}

// The detent of an arp switch position in the shared raster of eight (0 = bottom
// left, clockwise), checked against the firmware's arp edit page.
int arpSlot(int sw, int position) { return sw == hydra::FrontPanel::kArpOctave ? position + 4 : position; }
}  // namespace

PanelView::PanelView(HydraProcessor& processor)
    : processor_(processor), lights_(std::make_unique<hydra::FrontPanel::Lights>()), texture_(makeTexture()) {
    for (auto& image : displays_)
        image = juce::Image(juce::Image::RGB, hydra::Oled::kWidth, hydra::Oled::kHeight, true);
    setOpaque(true);
    startTimerHz(60);
}

PanelView::~PanelView() = default;

void PanelView::followShiftKey() {
    const bool down = isMouseOver(true) && juce::ModifierKeys::getCurrentModifiersRealtime().isShiftDown();
    if (down == shiftKeyHeld_)
        return;
    shiftKeyHeld_ = down;
    if (!shiftLatched_ && !shiftForGesture_) {
        if (down)
            pressShift();
        else
            releaseShift(kShiftTrailMs);
    }
    repaint();
}

void PanelView::timerCallback() {
    followShiftKey();
    if (!processor_.readPanel(*lights_, generation_))
        return;
    const bool first = !live_;
    live_ = true;
    if (!shown_)
        shown_ = std::make_unique<hydra::FrontPanel::Lights>();
    // Only what changed is repainted: the displays that differ, the buttons
    // whose LED level moved by more than a 32nd (the levels are PWM samples and
    // jitter), the encoder rings and pads that differ. Glows reach past the parts.
    juce::Rectangle<int> dirty;
    const auto mark = [&](juce::Rectangle<float> canvas) {
        const float sx = static_cast<float>(getWidth()) / kCanvasWidth, sy = static_cast<float>(getHeight()) / kCanvasHeight;
        const juce::Rectangle<int> r(static_cast<int>(std::floor(canvas.getX() * sx)) - 1, static_cast<int>(std::floor(canvas.getY() * sy)) - 1,
                                     static_cast<int>(std::ceil(canvas.getWidth() * sx)) + 3, static_cast<int>(std::ceil(canvas.getHeight() * sy)) + 3);
        dirty = dirty.isEmpty() ? r : dirty.getUnion(r);
    };
    for (int d = 0; d < hydra::PanelDisplays::kCount; ++d) {
        const auto i = static_cast<std::size_t>(d);
        const auto& pixels = lights_->displays[i];
        if (!first && pixels == shown_->displays[i])
            continue;
        shown_->displays[i] = pixels;
        juce::Image::BitmapData bitmap(displays_[i], juce::Image::BitmapData::writeOnly);
        for (int y = 0; y < hydra::Oled::kHeight; ++y)
            for (int x = 0; x < hydra::Oled::kWidth; ++x) {
                const std::uint8_t v = pixels[static_cast<std::size_t>(y * hydra::Oled::kWidth + x)];
                bitmap.setPixelColour(x, y, juce::Colour(v, v, v));
            }
        mark(kDisplays[d].expanded(4));
    }
    for (const Button& b : kButtons) {
        if (b.led < 0)
            continue;
        const auto i = static_cast<std::size_t>(b.led);
        if (!first && std::lround(lights_->buttons[i] * 32) == std::lround(shown_->buttons[i] * 32))
            continue;
        shown_->buttons[i] = lights_->buttons[i];
        mark(buttonBounds(b).expanded(10));
    }
    for (int e = 0; e < hydra::FrontPanel::kEncoders; ++e) {
        const auto i = static_cast<std::size_t>(e);
        if (!first && lights_->rings[i] == shown_->rings[i])
            continue;
        shown_->rings[i] = lights_->rings[i];
        const float reach = kRingRadius + 10;
        mark(juce::Rectangle<float>(2 * reach, 2 * reach).withCentre(encoderCentre(e)));
    }
    for (int row = 0; row < hydra::FrontPanel::kPadRows; ++row)
        for (int column = 0; column < hydra::FrontPanel::kPadColumns; ++column) {
            const auto i = static_cast<std::size_t>(row * hydra::FrontPanel::kPadColumns + column);
            if (!first && lights_->pads[i] == shown_->pads[i])
                continue;
            shown_->pads[i] = lights_->pads[i];
            mark(padBounds(row, column).expanded(14));
        }
    if (first)
        repaint();
    else if (!dirty.isEmpty())
        repaint(dirty);
}

juce::Point<float> PanelView::toCanvas(juce::Point<float> p) const {
    return {p.x * kCanvasWidth / static_cast<float>(getWidth()), p.y * kCanvasHeight / static_cast<float>(getHeight())};
}

void PanelView::paint(juce::Graphics& g) {
    // The parts that never change are drawn once per size into an image.
    const float scale = juce::Component::getApproximateScaleFactorForComponent(this);
    const int iw = std::max(1, juce::roundToInt(static_cast<float>(getWidth()) * scale)), ih = std::max(1, juce::roundToInt(static_cast<float>(getHeight()) * scale));
    if (!staticLayer_.isValid() || staticLayer_.getWidth() != iw || staticLayer_.getHeight() != ih) {
        staticLayer_ = juce::Image(juce::Image::RGB, iw, ih, false);
        juce::Graphics layer(staticLayer_);
        layer.addTransform(juce::AffineTransform::scale(static_cast<float>(iw) / kCanvasWidth, static_cast<float>(ih) / kCanvasHeight));
        paintStatic(layer);
    }
    g.drawImage(staticLayer_, 0, 0, getWidth(), getHeight(), 0, 0, iw, ih);
    g.addTransform(juce::AffineTransform::scale(static_cast<float>(getWidth()) / kCanvasWidth,
                                                static_cast<float>(getHeight()) / kCanvasHeight));
    paintDisplays(g);
    paintButtons(g);
    paintKnobs(g);
    paintEncoders(g);
    paintBigKnob(g);
    paintPads(g);
    if (!live_) {
        g.setColour(kLabel);
        g.setFont(juce::FontOptions(28.0f));
        g.drawText("waiting for the emulator...", kDisplays[0].expanded(200, 0).translated(0, 100),
                   juce::Justification::centred);
    }
}

// ---- The fixed layer -------------------------------------------------------------------------

void PanelView::paintStatic(juce::Graphics& g) {
    g.fillAll(kBackground);
    paintBackground(g);
    paintHeadings(g);
    paintModuleLines(g);
    paintJacks(g);
    // The screens' dark glass.
    for (const auto& glass : kGlass) {
        g.setColour(juce::Colours::black);
        g.fillRoundedRectangle(glass.expanded(1), 3);
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff0c0d0f), glass.getX(), glass.getY(), juce::Colour(0xff050607), glass.getX(), glass.getY() + 40, false));
        g.fillRoundedRectangle(glass, 2);
        g.setColour(juce::Colour(0xff969fa0).withAlpha(0.3f));
        g.drawRoundedRectangle(glass.reduced(0.5f), 2, 1);
    }
    // The buttons' wells, legends and numbers.
    for (const Button& b : kButtons) {
        const juce::Rectangle<float> r = buttonBounds(b);
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xbf000000), r.getX(), r.getY(), juce::Colour(0x47464c52), r.getX(), r.getBottom(), false));
        g.fillRoundedRectangle(r, 4);
        g.setColour(juce::Colours::black.withAlpha(0.85f));
        g.drawRoundedRectangle(r.expanded(0.5f), 4, 1);
        if (b.id == kShiftButton) {  // ringed in orange
            g.setColour(juce::Colour(0xff141414));
            g.drawRoundedRectangle(r.expanded(2), 5, 2);
            g.setColour(juce::Colour(0xffe8622a));
            g.drawRoundedRectangle(r.expanded(4.5f), 7, 5);
        }
        for (const Legend& legend : kShiftLegends)
            if (legend.id == b.id) {
                g.setColour(kOrange);
                g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
                g.drawText(legend.text, juce::Rectangle<float>(r.getX() - 20, r.getBottom() + (b.id == 49 ? 11.0f : 14.0f), r.getWidth() + 40, 14),
                           juce::Justification::centred);
            }
        // The macro keys' numbers: under the upper row, above the lower one.
        if (b.id >= 33 && b.id <= 40) {
            const int number = b.id - 32;
            g.setColour(kLabel);
            g.setFont(juce::FontOptions(12.0f));
            g.drawText(juce::String(number), juce::Rectangle<float>(r.getX(), number <= 4 ? r.getBottom() + 12 : r.getY() - 24, r.getWidth(), 14),
                       juce::Justification::centred);
        }
        if (b.id == 61) {  // DOWN: the pair is labelled PAGE
            g.setColour(kLabel);
            g.setFont(juce::FontOptions(12.0f, juce::Font::bold));
            g.drawText("PAGE", juce::Rectangle<float>(r.getX() - 10, r.getBottom() + 14, r.getWidth() + 20, 14), juce::Justification::centred);
        }
    }
    // Knob names and the arpeggiator switches' position legends.
    for (const Knob& k : kKnobs) {
        g.setColour(kLabel);
        g.setFont(juce::FontOptions(13.0f, juce::Font::bold));
        g.drawText(k.label, juce::Rectangle<float>(k.x - 70, k.y + k.radius + 11, 140, 16), juce::Justification::centred);
        if (k.kind != Knob::Kind::Arp)
            continue;
        static const char* const kArpLegends[hydra::FrontPanel::kArpSwitches][8] = {
            {"UP", "DOWN", "UP / DN", "UP & DN", "ORDER", "RANDOM", "CHORD", "PHRASE"},
            {"", "", "", "", "1", "2", "3", "4"},
            {"1/4", "1/8", "1/16", "1/32", "", "", "", ""},
            {"OFF", "52%", "54%", "58%", "62%", "66%", "70%", "75%"},
        };
        static const float kReachLeft[4] = {70, 0, 60, 60}, kReachRight[4] = {80, 47, 0, 58};
        for (int slot = 0; slot < 8; ++slot) {
            const char* text = kArpLegends[k.index][slot];
            if (!*text)
                continue;
            // Each legend sits on a rule that ends at its switch position; the top pair bends down to the knob.
            const bool left = slot < 4, top = slot == 3 || slot == 4;
            const float side = left ? -1.0f : 1.0f;
            const float sa = juce::degreesToRadians(-105.0f + 30.0f * static_cast<float>(slot)), reach = k.radius + 6;
            const juce::Point<float> from(k.x + reach * std::sin(sa), k.y - reach * std::cos(sa));
            const float y = top ? from.y - 7 : from.y;
            const juce::Point<float> elbow(top ? from.x + side * 7 : from.x, y);
            const float outer = k.x + side * (left ? kReachLeft[k.index] : kReachRight[k.index]);
            if (top)
                line(g, from.x, from.y, elbow.x, elbow.y, 1.5f, juce::Colour(0xffcfccc4));
            line(g, std::min(elbow.x, outer), y, std::max(elbow.x, outer), y, 1.5f, juce::Colour(0xffcfccc4));
            g.setColour(kLabel);
            g.setFont(juce::FontOptions(10.0f, juce::Font::bold));
            g.drawText(text, juce::Rectangle<float>(left ? outer : outer - 60, y - 13, 60, 12), left ? juce::Justification::centredLeft : juce::Justification::centredRight);
        }
    }
    // The pads' legends.
    for (int row = 0; row < hydra::FrontPanel::kPadRows; ++row)
        for (int column = 0; column < hydra::FrontPanel::kPadColumns; ++column) {
            const char* legend = kPadLegends[row][column];
            if (!*legend)
                continue;
            const juce::Rectangle<float> r = padBounds(row, column), label(r.getX() - 12, r.getBottom() + 7, r.getWidth() + 24, 14);
            g.setFont(juce::FontOptions(11.0f, juce::Font::bold));
            if (std::strcmp(legend, "KEY") == 0) {  // printed on an orange field
                const juce::Rectangle<float> box = label.withSizeKeepingCentre(36, 14);
                g.setGradientFill(juce::ColourGradient(juce::Colour(0xfff29a4e), box.getX(), box.getY(), juce::Colour(0xffc75d1c), box.getX(), box.getBottom(), false));
                g.fillRoundedRectangle(box, 2);
                g.setColour(juce::Colour(0xff1b1d21));
                g.drawText(legend, box, juce::Justification::centred);
            } else {
                g.setColour(kOrange);
                g.drawText(legend, label, juce::Justification::centred);
            }
        }
}

void PanelView::paintBackground(juce::Graphics& g) {
    const juce::Rectangle<float> panel(20, 20, kCanvasWidth - 40, kCanvasHeight - 40);
    g.setTiledImageFill(texture_, 20, 20, 1.0f);
    g.fillRoundedRectangle(panel, 16);
    g.setGradientFill(juce::ColourGradient(juce::Colours::transparentBlack, 0, 820, juce::Colours::black.withAlpha(0.35f), 0, 980, false));
    g.fillRoundedRectangle(panel, 16);
    g.setColour(juce::Colour(0xff050506));
    g.drawRoundedRectangle(panel.expanded(0.5f), 16, 1);
    g.setColour(juce::Colours::white.withAlpha(0.08f));
    g.drawLine(40, 21.5f, kCanvasWidth - 40, 21.5f, 1);
    g.setColour(kLabel);
    g.setFont(juce::FontOptions(32.0f, juce::Font::bold));
    g.drawText("HYDRASCHMERZ", juce::Rectangle<float>(50, 58, 310, 50), juce::Justification::centredLeft);
}

void PanelView::paintHeadings(juce::Graphics& g) {
    g.setFont(juce::FontOptions(20.0f, juce::Font::bold));
    for (const Heading& h : kHeadings) {
        const juce::Rectangle<float> r(h.x - h.w / 2, h.y, h.w, 26);
        g.setColour(juce::Colour(0xff101010));
        g.fillRoundedRectangle(r, 4);
        g.setColour(juce::Colours::black);
        g.drawRoundedRectangle(r.reduced(0.5f), 4, 1.5f);
        g.setColour(kOrange.withAlpha(0.3f));
        g.drawText(h.text, r.translated(0, 0.5f).expanded(1, 0), juce::Justification::centred);
        g.setColour(kOrange);
        g.drawText(h.text, r, juce::Justification::centred);
    }
}

void PanelView::paintJacks(juce::Graphics& g) {
    // The patch bay is for show: nothing plugs in.
    static constexpr float kJackX[] = {382.9f, 454.3f, 529.2f, 601.3f, 674.1f, 747.6f, 820.4f};
    static const char* const kJackNames[] = {"MOD 1", "MOD 2", "PITCH", "GATE", "MOD 1", "MOD 2", "CLOCK"};
    g.setFont(juce::FontOptions(12.0f, juce::Font::bold));
    for (int i = 0; i < 7; ++i) {
        const juce::Point<float> c(kJackX[i], 115.3f);
        g.setColour(juce::Colours::black.withAlpha(0.5f));
        g.fillEllipse(juce::Rectangle<float>(46, 46).withCentre(c.translated(0, 2)));
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xffeceef0), c.x - 20, c.y - 20, juce::Colour(0xff7d8289), c.x + 20, c.y + 20, false));
        g.fillEllipse(juce::Rectangle<float>(45.6f, 45.6f).withCentre(c));
        juce::Path hex;
        hex.addPolygon(c, 6, 19.5f, juce::MathConstants<float>::pi / 6);
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xffd9dcdf), c.x - 15, c.y - 15, juce::Colour(0xff9a9fa6), c.x + 15, c.y + 15, false));
        g.fillPath(hex);
        g.setColour(juce::Colour(0xff5d6269));
        g.strokePath(hex, juce::PathStrokeType(1.2f));
        g.setColour(juce::Colour(0xffa88a3c));
        g.fillEllipse(juce::Rectangle<float>(25, 25).withCentre(c));
        g.setColour(juce::Colours::black);
        g.fillEllipse(juce::Rectangle<float>(19, 19).withCentre(c));
        g.setColour(kLabel);
        g.drawText(kJackNames[i], juce::Rectangle<float>(kJackX[i] - 45, 146.5f, 90, 16), juce::Justification::centred);
    }
    g.drawText("INPUTS", juce::Rectangle<float>(419.3f - 45, 71.6f, 90, 16), juce::Justification::centred);
    g.drawText("OUTPUTS", juce::Rectangle<float>(674.1f - 45, 71.6f, 90, 16), juce::Justification::centred);
}

// The signal-flow lines of the Module Select section, drawn behind its buttons, and the printed dividers.
void PanelView::paintModuleLines(juce::Graphics& g) {
    const auto box = [](int id) {
        for (const Button& b : kButtons)
            if (b.id == id && b.y > 700)  // the module buttons (FILTER 1/2 also exist in the filter section)
                return buttonBounds(b);
        return juce::Rectangle<float>();
    };
    const juce::Colour grey(0xff8e939b);
    const auto L = [&](float x1, float y1, float x2, float y2, float t = 2, juce::Colour c = juce::Colour(0xff8e939b), bool dashed = false) {
        line(g, x1, y1, x2, y2, t, c, dashed);
    };
    for (const auto& [id, last] : {std::pair{70, 18}, {66, 47}})
        L(box(id).getX() - 18, box(id).getCentreY(), box(last).getRight() + 18, box(id).getCentreY(), 7, kOrange);
    for (const auto& [a, c] : {std::pair{11, 14}, {14, 15}, {12, 16}, {16, 3}})
        L(box(a).getRight(), box(a).getCentreY(), box(c).getX(), box(a).getCentreY());
    const float mixBus = (box(15).getRight() + box(0).getX()) / 2;
    for (const int id : {15, 3, 17})
        L(box(id).getRight(), box(id).getCentreY(), mixBus, box(id).getCentreY());
    // OSC 3 drops below RING-NOISE and joins the mixer bus.
    const float oscDrop = box(14).getCentreX(), oscLow = box(66).getCentreY();
    L(box(13).getRight(), box(13).getCentreY(), oscDrop, box(13).getCentreY());
    L(oscDrop, box(13).getCentreY(), oscDrop, oscLow);
    L(oscDrop, oscLow, mixBus, oscLow);
    L(mixBus, box(15).getCentreY(), mixBus, oscLow);
    L(mixBus, box(0).getCentreY(), box(0).getX(), box(0).getCentreY());
    // Mixer to the filters (series or parallel) and on to the amp.
    const float inBus = (box(0).getRight() + box(24).getX()) / 2, outBus = (box(24).getRight() + box(1).getX()) / 2;
    L(box(0).getRight(), box(0).getCentreY(), inBus, box(0).getCentreY());
    L(outBus, box(1).getCentreY(), box(1).getX(), box(1).getCentreY());
    for (const float bus : {inBus, outBus}) {
        L(bus, box(24).getCentreY(), bus, box(25).getCentreY());
        for (const int id : {24, 25})
            L(bus, box(id).getCentreY(), bus == inBus ? box(id).getX() : box(id).getRight(), box(id).getCentreY());
    }
    L(box(24).getCentreX(), box(24).getBottom(), box(24).getCentreX(), box(25).getY());
    // The pre-wired modulators: ENV 1 / LFO 1 to the filters, ENV 2 / LFO 2 to the amp.
    for (const auto& [top, mt, mb, bottom] : {std::tuple{70, 24, 25, 66}, std::tuple{71, 1, 1, 67}}) {
        const float x = box(mt).getCentreX();
        L(x, box(top).getBottom(), x, box(mt).getY(), 2, grey, true);
        L(x, box(mb).getBottom(), x, box(bottom).getY(), 2, grey, true);
    }
    // Amp, pre-FX, delay and reverb (in series or parallel), post-FX.
    L(box(1).getRight(), box(1).getCentreY(), box(2).getX(), box(2).getCentreY());
    const float fxIn = (box(2).getRight() + box(4).getX()) / 2, fxOut = (box(4).getRight() + box(6).getX()) / 2;
    L(box(2).getRight(), box(2).getCentreY(), fxIn, box(2).getCentreY());
    L(fxOut, box(6).getCentreY(), box(6).getX(), box(6).getCentreY());
    L(fxIn, box(2).getCentreY(), fxIn, box(4).getCentreY());
    L(fxIn, box(4).getCentreY(), box(4).getX(), box(4).getCentreY());
    L(box(5).getRight(), box(5).getCentreY(), fxOut, box(5).getCentreY());
    L(fxOut, box(5).getCentreY(), fxOut, box(6).getCentreY());
    L(box(4).getCentreX(), box(4).getBottom(), box(4).getCentreX(), box(5).getY());
    // Printed dividers either side of the main screen, and by the patch bay.
    const juce::Colour print(0xffcfccc4);
    for (const float x : {993.3f, 1202.6f})
        L(x, 77.5f, x, 635.4f, 1.5f, print, true);
    L(492.1f, 77.5f, 492.1f, 159.4f, 1.5f, print, true);
}

// ---- The moving layer --------------------------------------------------------------------------

void PanelView::paintDisplays(juce::Graphics& g) {
    const juce::Graphics::ScopedSaveState state(g);
    g.setImageResamplingQuality(juce::Graphics::lowResamplingQuality);
    for (int d = 0; d < hydra::PanelDisplays::kCount; ++d) {
        const juce::Rectangle<float> r = kDisplays[d];
        g.setColour(juce::Colours::black);
        g.fillRect(r.expanded(2));
        g.setOpacity(1.0f);
        g.drawImage(displays_[static_cast<std::size_t>(d)], r, juce::RectanglePlacement::stretchToFit);
    }
}

void PanelView::paintButtons(juce::Graphics& g) {
    for (const Button& b : kButtons) {
        const juce::Rectangle<float> r = buttonBounds(b);
        const bool held = (active_.kind == Target::Kind::Button && &kButtons[active_.index] == &b) ||
                          (b.id == kShiftButton && (shiftLatched_ || shiftForGesture_ || shiftKeyHeld_));
        const float level = b.led >= 0 ? lights_->buttons[static_cast<std::size_t>(b.led)] : 0.0f;
        const bool lit = level > 0.01f || (b.id == kShiftButton && held);
        const bool macro = b.id >= 33 && b.id <= 40, white = isWhiteLegend(b.id);
        const juce::Colour ink = white ? (lit ? juce::Colours::white : juce::Colour(0xffd9dadb)) : (lit ? juce::Colour(0xffffd796) : kOrange);
        const juce::Colour glow = white ? juce::Colour(0xffe1eeff) : juce::Colour(0xffff6b1e);
        const juce::Graphics::ScopedSaveState state(g);
        if (held)
            g.addTransform(juce::AffineTransform::translation(0, 1));
        // The label plate under the clear cap: macro keys are lit white all over, label keys glow behind their lettering.
        const juce::Rectangle<float> plate = macro ? r.reduced(6) : r.reduced(5, 6);
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff191c1f), plate.getX(), plate.getY(), juce::Colour(0xff101214), plate.getX(), plate.getBottom(), false));
        g.fillRoundedRectangle(plate, 1.5f);
        if (lit) {
            const juce::Colour tint = macro ? juce::Colour(0xffffffff) : (white ? juce::Colour(0x57bed0e1) : juce::Colour(0x5cff6014));
            g.setGradientFill(juce::ColourGradient(tint, plate.getCentreX(), plate.getCentreY(), macro ? juce::Colour(0xffc3dde9) : tint.withAlpha(0.0f),
                                                   plate.getRight(), plate.getCentreY(), true));
            g.fillRoundedRectangle(plate, 1.5f);
        }
        const juce::Point<float> c = r.getCentre();
        if (b.id == 60 || b.id == 61 || b.id == kPrevButton || b.id == kNextButton) {
            juce::Path arrow;
            if (b.id == kPrevButton)
                arrow.addTriangle(c.x - 8, c.y, c.x + 8, c.y - 7, c.x + 8, c.y + 7);
            else if (b.id == kNextButton)
                arrow.addTriangle(c.x - 8, c.y - 7, c.x + 8, c.y, c.x - 8, c.y + 7);
            else if (b.id == 60)
                arrow.addTriangle(c.x, c.y - 7, c.x + 8, c.y + 7, c.x - 8, c.y + 7);
            else
                arrow.addTriangle(c.x - 8, c.y - 7, c.x + 8, c.y - 7, c.x, c.y + 7);
            g.setColour(ink);
            g.fillPath(arrow);
        } else if (*b.label) {
            juce::String text = b.label;
            const int space = text.indexOfChar(' ');
            if (space >= 0)
                text = text.replaceSection(space, 1, "\n");
            text = text.replace("-N", "-\nN");
            g.setFont(juce::FontOptions(11.5f, juce::Font::bold));
            glowText(g, text, r.reduced(2, 4), ink, glow, lit, true);
        }
        // The cap: clear plastic that catches the light on its edges.
        g.setColour(juce::Colour(0xffd7e4ee).withAlpha(0.17f));
        g.drawRoundedRectangle(r.reduced(0.5f), 4, 1);
        g.setColour(juce::Colour(0xffe1ecf4).withAlpha(0.34f));
        g.drawLine(r.getX() + 5, r.getY() + 3, r.getRight() - 5, r.getY() + 3, 1.2f);
        g.setColour(juce::Colours::white.withAlpha(0.12f));
        g.drawLine(r.getX() + 5, r.getBottom() - 3, r.getRight() - 5, r.getBottom() - 3, 1.0f);
    }
}

void PanelView::paintKnobs(juce::Graphics& g) {
    for (const Knob& k : kKnobs) {
        float angle = 0;
        switch (k.kind) {
        case Knob::Kind::Volume:
            angle = juce::MathConstants<float>::pi * (-0.75f + 1.5f * processor_.outputGain().convertTo0to1(processor_.outputGain().get()));
            break;
        case Knob::Kind::Arp:
            // The arp switches are 8-way: 30 degree steps from -105 to +105. OCTAVE uses the right four detents, DIVISION the left four.
            angle = juce::degreesToRadians(-105.0f + 30.0f * static_cast<float>(arpSlot(k.index, arpPositions_[static_cast<std::size_t>(k.index)])));
            break;
        case Knob::Kind::Analog: angle = juce::MathConstants<float>::pi * (-0.75f + 1.5f * knobValues_[static_cast<std::size_t>(k.index)]); break;
        }
        drawKnob(g, {k.x, k.y}, k.radius, angle, true);
        if (k.kind == Knob::Kind::Volume) {
            g.setColour(kReadout);
            g.setFont(juce::FontOptions(12.0f));
            g.drawText(juce::String(processor_.outputGain().get(), 1) + " dB", juce::Rectangle<float>(k.x - 70, k.y + k.radius + 28, 140, 16),
                       juce::Justification::centred);
        }
    }
}

void PanelView::paintEncoders(juce::Graphics& g) {
    for (int e = 0; e < hydra::FrontPanel::kEncoders; ++e) {
        const juce::Point<float> c = encoderCentre(e);
        g.setColour(juce::Colours::black.withAlpha(0.45f));
        g.fillEllipse(juce::Rectangle<float>(2 * kEncoderRadius + 8, 2 * kEncoderRadius + 8).withCentre(c.translated(0, 4)));
        g.setColour(juce::Colour(0xff0a0b0d));
        g.fillEllipse(juce::Rectangle<float>(2 * kEncoderRadius, 2 * kEncoderRadius).withCentre(c));
        g.setGradientFill(juce::ColourGradient(juce::Colour(0xff454a52), c.x - 20, c.y - 20, juce::Colour(0xff15171a), c.x + 20, c.y + 20, false));
        g.fillEllipse(juce::Rectangle<float>(2 * kEncoderRadius - 6, 2 * kEncoderRadius - 6).withCentre(c));
        g.setColour(juce::Colour(0xff6a7079));
        g.drawEllipse(juce::Rectangle<float>(2 * kEncoderRadius - 6, 2 * kEncoderRadius - 6).withCentre(c), 1.2f);
        // The ring: 15 LEDs over 270 degrees, from bottom left to bottom right.
        for (int l = 0; l < hydra::FrontPanel::kRingLeds; ++l) {
            const float angle = juce::MathConstants<float>::pi * (-0.75f + 1.5f * static_cast<float>(l) / 14.0f);
            const bool lit = lights_->rings[static_cast<std::size_t>(e)][static_cast<std::size_t>(l)];
            const juce::Point<float> p = onCircle(c, kRingRadius, angle);
            if (lit) {
                g.setColour(juce::Colour(0xff6fd3ff).withAlpha(0.3f));
                g.fillEllipse(juce::Rectangle<float>(13, 13).withCentre(p));
            }
            g.setColour(lit ? juce::Colour(0xffa9e6ff) : juce::Colour(0xff262a30));
            g.fillEllipse(juce::Rectangle<float>(6.5f, 6.5f).withCentre(p));
        }
    }
}

void PanelView::paintBigKnob(juce::Graphics& g) {
    // The PATCH knob: glowing blue collar, a fluted skirt that turns with the knob, a bright rim and a brushed face.
    const juce::Point<float> c(kDataX, kDataY);
    const float R = kDataRadius;
    for (int i = 5; i > 0; --i) {
        g.setColour(juce::Colour(0xff2450ff).withAlpha(0.06f));
        g.fillEllipse(juce::Rectangle<float>(2 * (R + 4.0f * static_cast<float>(i)), 2 * (R + 4.0f * static_cast<float>(i))).withCentre(c));
    }
    juce::ColourGradient collar(juce::Colour(0xff04070d), c, juce::Colour(0xff1737c8), c.translated(R, 0), true);
    collar.addColour(0.77, juce::Colour(0xff04070d));
    collar.addColour(0.81, juce::Colour(0xff2e9dff));
    collar.addColour(0.88, juce::Colour(0xff5cc0ff));
    collar.addColour(0.94, juce::Colour(0xff48b0ff));
    collar.addColour(0.975, juce::Colour(0xff1f6cf0));
    g.setGradientFill(collar);
    g.fillEllipse(juce::Rectangle<float>(2 * R, 2 * R).withCentre(c));
    g.setColour(juce::Colour(0xff07090d));
    g.fillEllipse(juce::Rectangle<float>(2 * 67, 2 * 67).withCentre(c));
    g.setColour(juce::Colour(0xff3a404b));
    for (int i = 0; i < 36; ++i) {
        const float a = juce::degreesToRadians(bigKnobTurn_ + 10.0f * static_cast<float>(i));
        g.drawLine(juce::Line<float>(onCircle(c, 56, a), onCircle(c, 66, a)), 2.2f);
    }
    const juce::Rectangle<float> rim = juce::Rectangle<float>(124, 124).withCentre(c), face = juce::Rectangle<float>(119, 119).withCentre(c);
    g.setGradientFill(juce::ColourGradient(juce::Colours::white, rim.getX(), rim.getY(), juce::Colour(0xffd6d9dd), rim.getRight(), rim.getBottom(), false));
    g.fillEllipse(rim);
    g.setGradientFill(juce::ColourGradient(juce::Colour(0xffc9ccd0), face.getX(), face.getY(), juce::Colour(0xff7f8389), face.getRight(), face.getBottom(), false));
    g.fillEllipse(face);
    g.setColour(juce::Colours::black.withAlpha(0.05f));
    for (float rr = 3; rr < 59; rr += 2.0f)
        g.drawEllipse(juce::Rectangle<float>(2 * rr, 2 * rr).withCentre(c), 0.6f);
    g.setColour(juce::Colour(0xff282a2e).withAlpha(0.35f));
    g.fillEllipse(juce::Rectangle<float>(7, 7).withCentre(c));
}

void PanelView::paintPads(juce::Graphics& g) {
    for (int row = 0; row < hydra::FrontPanel::kPadRows; ++row)
        for (int column = 0; column < hydra::FrontPanel::kPadColumns; ++column) {
            const juce::Rectangle<float> r = padBounds(row, column);
            const std::uint32_t rgb = lights_->pads[static_cast<std::size_t>(row * hydra::FrontPanel::kPadColumns + column)];
            const juce::Colour colour = ledColour(rgb, juce::Colour(0xff2a2f38));
            if (rgb != 0)
                for (int i = 3; i > 0; --i) {
                    g.setColour(colour.withAlpha(0.07f));
                    g.fillRoundedRectangle(r.expanded(4.0f * static_cast<float>(i)), 9 + 3.0f * static_cast<float>(i));
                }
            g.setColour(juce::Colour(0xff0b1018));
            g.fillRoundedRectangle(r.expanded(2), 8);
            g.setGradientFill(juce::ColourGradient(colour.brighter(rgb != 0 ? 0.45f : 0.1f), r.getCentreX(), r.getCentreY(), colour.darker(0.45f), r.getX(), r.getY(), true));
            g.fillRoundedRectangle(r.reduced(2), 6);
            g.setColour(juce::Colours::white.withAlpha(0.18f));
            g.drawLine(r.getX() + 6, r.getY() + 4, r.getRight() - 6, r.getY() + 4, 1.2f);
            const bool held = active_.kind == Target::Kind::Pad && active_.index == row * hydra::FrontPanel::kPadColumns + column;
            if (held) {
                g.setColour(juce::Colours::white);
                g.drawRoundedRectangle(r, 8, 3.0f);
            }
        }
}

// ---- Input -------------------------------------------------------------------------------------

PanelView::Target PanelView::targetAt(juce::Point<float> p) const {
    if (p.getDistanceFrom({kDataX, kDataY}) <= kDataRadius)
        return {Target::Kind::DataEncoder, 0};
    for (std::size_t i = 0; i < std::size(kButtons); ++i)
        if (kButtons[i].id != kBrowseButton && buttonBounds(kButtons[i]).contains(p))
            return {Target::Kind::Button, static_cast<int>(i)};
    for (std::size_t i = 0; i < std::size(kKnobs); ++i)
        if (p.getDistanceFrom({kKnobs[i].x, kKnobs[i].y}) <= kKnobs[i].radius + 4)
            return {Target::Kind::Knob, static_cast<int>(i)};
    for (int e = 0; e < hydra::FrontPanel::kEncoders; ++e)
        if (p.getDistanceFrom(encoderCentre(e)) <= kEncoderRadius + 4)
            return {Target::Kind::Encoder, e};
    for (int row = 0; row < hydra::FrontPanel::kPadRows; ++row)
        for (int column = 0; column < hydra::FrontPanel::kPadColumns; ++column)
            if (padBounds(row, column).contains(p))
                return {Target::Kind::Pad, row * hydra::FrontPanel::kPadColumns + column};
    return {};
}

void PanelView::setKnob(int index, float value) {
    const Knob& k = kKnobs[index];
    value = juce::jlimit(0.0f, 1.0f, value);
    switch (k.kind) {
    case Knob::Kind::Volume: processor_.outputGain().setValueNotifyingHost(value); break;
    case Knob::Kind::Arp: {
        const int positions = hydra::FrontPanel::kArpPositions[static_cast<std::size_t>(k.index)];
        const int position = juce::roundToInt(value * static_cast<float>(positions - 1));
        if (position != arpPositions_[static_cast<std::size_t>(k.index)]) {
            arpPositions_[static_cast<std::size_t>(k.index)] = position;
            processor_.panelInput({Input::Kind::ArpSwitch, k.index, position, 0});
        }
        break;
    }
    case Knob::Kind::Analog:
        knobValues_[static_cast<std::size_t>(k.index)] = value;
        processor_.panelInput({Input::Kind::Knob, k.index, 0, value});
        break;
    }
    repaint();
}

void PanelView::turn(const Target& target, int detents) {
    if (detents == 0)
        return;
    switch (target.kind) {
    case Target::Kind::Encoder: processor_.panelInput({Input::Kind::Encoder, target.index, detents, 0}); break;
    case Target::Kind::DataEncoder:
        bigKnobTurn_ = std::fmod(bigKnobTurn_ + 15.0f * static_cast<float>(detents), 360.0f);
        if (onBrowse)
            onBrowse(detents);
        repaint();
        break;
    case Target::Kind::Knob: {
        const Knob& k = kKnobs[target.index];
        if (k.kind == Knob::Kind::Arp) {
            const int positions = hydra::FrontPanel::kArpPositions[static_cast<std::size_t>(k.index)];
            const int position = arpPositions_[static_cast<std::size_t>(k.index)] + detents;
            setKnob(target.index, static_cast<float>(position) / static_cast<float>(positions - 1));
        } else {
            const float value = k.kind == Knob::Kind::Volume ? processor_.outputGain().convertTo0to1(processor_.outputGain().get())
                                                             : knobValues_[static_cast<std::size_t>(k.index)];
            setKnob(target.index, value + 0.02f * static_cast<float>(detents));
        }
        break;
    }
    default: break;
    }
}

void PanelView::mouseDown(const juce::MouseEvent& e) {
    active_ = targetAt(toCanvas(e.position));
    dragStartY_ = e.position.y;
    dragAccumulator_ = 0;
    switch (active_.kind) {
    case Target::Kind::Button: {
        const int id = kButtons[active_.index].id;
        if (id == kPrevButton || id == kNextButton) {
            // These step the patch library (10 at a time with SHIFT), not the firmware: a SHIFT the
            // panel latched is let go again so the firmware does not stay in it.
            const bool tenAtATime = shiftLatched_ || shiftKeyHeld_ || e.mods.isShiftDown();
            if (onBrowse)
                onBrowse((id == kNextButton ? 1 : -1) * (tenAtATime ? 10 : 1));
            if (shiftLatched_) {
                releaseShift(0);
                shiftLatched_ = false;
            }
            active_ = {};
            repaint();
            return;
        }
        if (id == kShiftButton) {
            if (shiftLatched_)
                releaseShift(0);
            else
                pressShift();
            shiftLatched_ = !shiftLatched_;
            break;
        }
        int delay = 0;
        if (shiftKeyHeld_) {
            delay = kShiftLeadMs;  // SHIFT is down already; keep the order safe
        } else if (!shiftLatched_ && e.mods.isShiftDown()) {
            pressShift();
            shiftForGesture_ = true;
            delay = kShiftLeadMs;
        }
        processor_.panelInput({Input::Kind::Button, id, 1, 0, delay});
        break;
    }
    case Target::Kind::DataEncoder: break;
    case Target::Kind::Encoder:
        if (!shiftLatched_ && !shiftKeyHeld_ && e.mods.isShiftDown()) {
            pressShift();
            shiftForGesture_ = true;
        }
        break;
    case Target::Kind::Pad: {
        // Pressure from where the pad is hit: harder towards its top.
        const int row = active_.index / hydra::FrontPanel::kPadColumns, column = active_.index % hydra::FrontPanel::kPadColumns;
        const juce::Rectangle<float> r = padBounds(row, column);
        const float pressure = juce::jlimit(0.2f, 1.0f, 1.0f - (toCanvas(e.position).y - r.getY()) / r.getHeight() * 0.8f);
        processor_.panelInput({Input::Kind::Pad, active_.index, 0, pressure});
        break;
    }
    case Target::Kind::Knob: {
        const Knob& k = kKnobs[active_.index];
        dragValue_ = k.kind == Knob::Kind::Volume ? processor_.outputGain().convertTo0to1(processor_.outputGain().get())
                     : k.kind == Knob::Kind::Arp
                         ? static_cast<float>(arpPositions_[static_cast<std::size_t>(k.index)]) /
                               static_cast<float>(hydra::FrontPanel::kArpPositions[static_cast<std::size_t>(k.index)] - 1)
                         : knobValues_[static_cast<std::size_t>(k.index)];
        break;
    }
    default: break;
    }
    repaint();
}

void PanelView::mouseDrag(const juce::MouseEvent& e) {
    const float dy = dragStartY_ - e.position.y;  // up is positive
    switch (active_.kind) {
    case Target::Kind::Knob: setKnob(active_.index, dragValue_ + dy / 200.0f); break;
    case Target::Kind::Encoder:
    case Target::Kind::DataEncoder: {
        // One detent per 8 pixels of vertical movement.
        const float total = dy / 8.0f;
        const int detents = static_cast<int>(total - dragAccumulator_);
        dragAccumulator_ += static_cast<float>(detents);
        turn(active_, detents);
        break;
    }
    default: break;
    }
}

void PanelView::mouseUp(const juce::MouseEvent&) {
    switch (active_.kind) {
    case Target::Kind::Button: {
        const int id = kButtons[active_.index].id;
        if (id == kShiftButton)
            break;  // latched or released by the click itself
        const int delay = shiftForGesture_ || shiftKeyHeld_ ? kShiftLeadMs : 0;
        processor_.panelInput({Input::Kind::Button, id, 0, 0, delay});
        if (shiftLatched_ || shiftForGesture_) {
            releaseShift(delay + kShiftTrailMs);
            shiftLatched_ = shiftForGesture_ = false;
        }
        break;
    }
    case Target::Kind::Encoder:
    case Target::Kind::DataEncoder:
        if (shiftForGesture_) {
            releaseShift(kShiftTrailMs + 100);  // after the last detents
            shiftForGesture_ = false;
        }
        break;
    case Target::Kind::Pad: processor_.panelInput({Input::Kind::Pad, active_.index, 0, 0.0f}); break;
    default: break;
    }
    active_ = {};
    repaint();
}

void PanelView::pressShift() { processor_.panelInput({Input::Kind::Button, kShiftButton, 1, 0, 0}); }

void PanelView::releaseShift(int delayMs) { processor_.panelInput({Input::Kind::Button, kShiftButton, 0, 0, delayMs}); }

void PanelView::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) {
    // A wheel notch (0.1-0.25 per notch, depending on the platform) is one detent.
    wheelAccumulator_ += wheel.deltaY * 8.0f;
    const int detents = static_cast<int>(wheelAccumulator_);
    wheelAccumulator_ -= static_cast<float>(detents);
    const Target target = targetAt(toCanvas(e.position));
    turn(target, target.kind == Target::Kind::DataEncoder ? -detents : detents);  // scrolling down: later patches
}
