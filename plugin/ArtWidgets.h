#pragma once

#include <functional>

#include <juce_gui_basics/juce_gui_basics.h>

// The panel's plastic texture, tiled from (x, y) (defined in PanelView.cpp).
juce::FillType panelTextureFill(float x, float y);

// The pieces the design's top bar and library panel are made of.
namespace art {

inline const juce::Colour kPillFill(0xff0c0c0e), kKeyFill(0xff26272b), kKeyHover(0xff303136), kInk(0xfff1f2f4), kSoft(0xffc9cbd0), kDim(0xff9a9ca3),
    kFaint(0xff8d8f96), kOrange(0xfff08a24);

// weight: 0 regular, 1 medium, 2 bold (the system font has no medium; regular stands in). spacing: letter spacing in em.
inline juce::FontOptions font(float size, int weight = 0, float spacing = 0.0f) {
    juce::FontOptions f("Helvetica Neue", size, weight >= 2 ? juce::Font::bold : juce::Font::plain);
    return spacing != 0.0f ? f.withKerningFactor(spacing) : f;
}

inline float textWidth(const juce::FontOptions& options, const juce::String& text) {
    juce::GlyphArrangement glyphs;
    glyphs.addLineOfText(juce::Font(options), text, 0, 0);
    return glyphs.getBoundingBox(0, -1, true).getWidth();
}

// A black rounded box with a faint edge.
inline void pill(juce::Graphics& g, juce::Rectangle<float> r, float radius, juce::Colour fill = kPillFill, float edge = 0.09f) {
    g.setColour(fill);
    g.fillRoundedRectangle(r, radius);
    g.setColour(juce::Colours::white.withAlpha(edge));
    g.drawRoundedRectangle(r.reduced(0.5f), radius, 1.0f);
}

// The icons are drawn in the design's 26 x 22 box; `at` is that box's top left.
inline void heart(juce::Graphics& g, juce::Point<float> at, bool filled, juce::Colour colour) {
    juce::Path p;
    p.startNewSubPath(13, 17.4f);
    p.cubicTo(8.2f, 13.8f, 6.8f, 11.6f, 6.8f, 9.3f);
    p.cubicTo(6.8f, 7.2f, 8.3f, 5.8f, 10, 5.8f);
    p.cubicTo(11.4f, 5.8f, 12.4f, 6.6f, 13, 7.8f);
    p.cubicTo(13.6f, 6.6f, 14.6f, 5.8f, 16, 5.8f);
    p.cubicTo(17.7f, 5.8f, 19.2f, 7.2f, 19.2f, 9.3f);
    p.cubicTo(19.2f, 11.6f, 17.8f, 13.8f, 13, 17.4f);
    p.closeSubPath();
    p.applyTransform(juce::AffineTransform::translation(at.x, at.y));
    g.setColour(colour);
    if (filled)
        g.fillPath(p);
    g.strokePath(p, juce::PathStrokeType(1.3f, juce::PathStrokeType::curved));
}

// Three bars and a slanted stroke: the patch mark.
inline void patchMark(juce::Graphics& g, juce::Point<float> at, juce::Colour colour) {
    g.setColour(colour);
    for (float x : {4.0f, 8.0f, 12.0f})
        g.fillRect(at.x + x, at.y + 3, 1.8f, 16.0f);
    g.drawLine(at.x + 14.5f, at.y + 19, at.x + 19.5f, at.y + 3, 1.8f);
}

inline void resetArrow(juce::Graphics& g, juce::Point<float> at, juce::Colour colour) {
    juce::Path arc, head;
    arc.addCentredArc(13, 11, 6.05f, 6.05f, 0, 2.16f, 1.30f + juce::MathConstants<float>::twoPi, true);
    head.addTriangle(15.4f, 8.9f, 22.2f, 8.9f, 18.8f, 13.4f);
    const auto move = juce::AffineTransform::translation(at.x, at.y);
    arc.applyTransform(move);
    head.applyTransform(move);
    g.setColour(colour);
    g.strokePath(arc, juce::PathStrokeType(1.6f));
    g.fillPath(head);
}

inline void chevron(juce::Graphics& g, juce::Point<float> centre, juce::Colour colour, bool up = false) {
    juce::Path p;
    const float s = up ? -1.0f : 1.0f;
    p.startNewSubPath(centre.x - 3.5f, centre.y - 1.5f * s);
    p.lineTo(centre.x, centre.y + 2.0f * s);
    p.lineTo(centre.x + 3.5f, centre.y - 1.5f * s);
    g.setColour(colour);
    g.strokePath(p, juce::PathStrokeType(1.5f));
}

// A button that draws itself with a callback: (graphics, bounds, mouse over, mouse down, toggled on).
class Button : public juce::Button {
public:
    explicit Button(const juce::String& name) : juce::Button(name) {}
    std::function<void(juce::Graphics&, juce::Rectangle<float>, bool, bool, bool)> draw;
    void paintButton(juce::Graphics& g, bool over, bool down) override {
        if (draw)
            draw(g, getLocalBounds().toFloat(), over, down, getToggleState());
    }
};

// The small black pills with spaced capitals (top bar), and the grey keys (library).
inline void drawPillButton(juce::Graphics& g, juce::Rectangle<float> r, const juce::String& text, const juce::FontOptions& options, bool over, bool on,
                           juce::Justification justification = juce::Justification::centred, float textInset = 0) {
    pill(g, r, 7, on ? juce::Colour(0xff2c2d32) : over ? juce::Colour(0xff1c1d20) : kPillFill, on ? 0.16f : 0.09f);
    g.setColour(on ? kInk : juce::Colour(0xffc9cbd0));
    g.setFont(juce::Font(options));
    g.drawText(text, r.withTrimmedLeft(textInset), justification);
}

inline void drawKey(juce::Graphics& g, juce::Rectangle<float> r, const juce::String& text, bool over, bool dimmed = false) {
    pill(g, r, 6, over && !dimmed ? kKeyHover : kKeyFill, 0.1f);
    g.setColour(dimmed ? juce::Colour(0xff6a6c72) : juce::Colour(0xffe3e4e6));
    g.setFont(juce::Font(font(10.5f, 2, 0.12f)));
    g.drawText(text, r, juce::Justification::centred);
}

}  // namespace art
