// SPDX-License-Identifier: GPL-3.0-or-later
#include "Ui.h"
#include <cmath>
namespace aw::ui {
namespace {
Theme current;
constexpr float pi = juce::MathConstants<float>::pi;
void spinner(juce::Graphics& g, juce::Rectangle<float> r, float turn, juce::Colour colour, float stroke) {
    juce::Path ring;
    ring.addCentredArc(r.getCentreX(), r.getCentreY(), r.getWidth() / 2, r.getHeight() / 2, turn, 0, pi * 1.5f,
                       true);
    g.setColour(colour);
    g.strokePath(ring, juce::PathStrokeType(stroke, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}
void focusRing(juce::Graphics& g, const juce::Component& c, juce::Rectangle<float> r, float radius) {
    if (c.hasKeyboardFocus(true) && !juce::Desktop::getInstance().getMainMouseSource().isTouch()) {
        g.setColour(current.accent);
        g.drawRoundedRectangle(r.reduced(1), radius, 2);
    }
}
float busyTurn() {
    return static_cast<float>(std::fmod(juce::Time::getMillisecondCounterHiRes() / 900.0, 1.0)) * pi * 2;
}
} // namespace
const Theme& theme() {
    return current;
}
void setTheme(bool dark) {
    using C = juce::Colour;
    current = dark ? Theme{C(0xff0c1118), C(0xff161e29), C(0xff232e3d), C(0xff283446), C(0xff5fe0b7),
                           C(0xff04231a), C(0xfff1f5f9), C(0xff97a6b8), C(0xffff8078), C(0xffffbd5c)}
                   : Theme{C(0xfff2f5f9), C(0xffffffff), C(0xffe6ecf3), C(0xffdfe6ee), C(0xff0b7a5d),
                           C(0xffffffff), C(0xff121c29), C(0xff566779), C(0xffc22f2f), C(0xff9a5b00)};
}
juce::Font font(float size, Weight weight) {
#if JUCE_IOS
    const juce::String family = "Helvetica Neue", medium = "Medium";
#elif JUCE_WINDOWS
    const juce::String family = "Segoe UI", medium = "Semibold";
#else
    const juce::String family = juce::Font::getDefaultSansSerifFontName(), medium = "Bold";
#endif
    juce::Font f(family, weight == Weight::medium ? medium : weight == Weight::bold ? "Bold" : "Regular", size);
    // JUCE sizes fonts by line height; this makes "size" the usual point size.
    return f.withPointHeight(size);
}
void drawIcon(juce::Graphics& g, Icon icon, juce::Rectangle<float> r, juce::Colour colour, float stroke) {
    const char* outline = "";
    juce::Path p;
    switch (icon) {
    case Icon::none:
        return;
    case Icon::camera:
        outline = "M4 8 L7 8 L8.6 5.4 L15.4 5.4 L17 8 L20 8 A1.5 1.5 0 0 1 21.5 9.5 L21.5 17.5 A1.5 1.5 0 0 1 "
                  "20 19 L4 19 A1.5 1.5 0 0 1 2.5 17.5 L2.5 9.5 A1.5 1.5 0 0 1 4 8 Z";
        p.addEllipse(8.4f, 9.6f, 7.2f, 7.2f);
        break;
    case Icon::sliders:
        outline = "M3.5 7.5 L12.5 7.5 M18 7.5 L20.5 7.5 M3.5 16.5 L6 16.5 M11.5 16.5 L20.5 16.5";
        p.addEllipse(12.6f, 4.8f, 5.4f, 5.4f);
        p.addEllipse(6.1f, 13.8f, 5.4f, 5.4f);
        break;
    case Icon::back:
        outline = "M15 5 L8 12 L15 19";
        break;
    case Icon::chevron:
        outline = "M9.5 6 L15.5 12 L9.5 18";
        break;
    case Icon::monitor:
        p.addRoundedRectangle(2.5f, 4.0f, 19.0f, 12.5f, 2.0f);
        outline = "M12 16.5 L12 20 M8 20 L16 20";
        break;
    case Icon::phone:
        p.addRoundedRectangle(7.0f, 2.5f, 10.0f, 19.0f, 2.5f);
        outline = "M11 18.3 L13 18.3";
        break;
    case Icon::microphone:
    case Icon::microphoneOff:
        p.addRoundedRectangle(9.0f, 2.8f, 6.0f, 11.4f, 3.0f);
        outline = icon == Icon::microphone
                      ? "M5.5 11.5 A6.5 6.5 0 0 0 18.5 11.5 M12 18 L12 21.2"
                      : "M5.5 11.5 A6.5 6.5 0 0 0 18.5 11.5 M12 18 L12 21.2 M4 3.5 L20 20.5";
        break;
    case Icon::speaker:
        outline = "M3.5 9.5 L3.5 14.5 L7 14.5 L11.5 18.5 L11.5 5.5 L7 9.5 Z M15 9 A4.3 4.3 0 0 1 15 15 M17.6 "
                  "6.3 A8 8 0 0 1 17.6 17.7";
        break;
    case Icon::wave:
        outline = "M4 10 L4 14 M8 7 L8 17 M12 4 L12 20 M16 7 L16 17 M20 10 L20 14";
        break;
    case Icon::keyboard:
        p.addRoundedRectangle(2.5f, 6.0f, 19.0f, 12.5f, 2.0f);
        outline = "M6.5 10 L6.6 10 M10.2 10 L10.3 10 M13.9 10 L14 10 M17.5 10 L17.6 10 M8 14.5 L16 14.5";
        break;
    case Icon::refresh:
        outline = "M19.5 12 A7.5 7.5 0 1 1 16.8 6.2 M17.2 2.8 L17.2 6.6 L13.4 6.6";
        break;
    case Icon::warning:
        outline = "M12 3.8 L21.5 20 L2.5 20 Z M12 10 L12 14.2 M12 17 L12 17.1";
        break;
    case Icon::check:
        outline = "M5 12.5 L9.8 17.3 L19 7.3";
        break;
    case Icon::close:
        outline = "M6 6 L18 18 M18 6 L6 18";
        break;
    case Icon::power:
        outline = "M12 3 L12 11.5 M7 6 A8 8 0 1 0 17 6";
        break;
    }
    p.addPath(juce::Drawable::parseSVGPath(outline));
    const float scale = std::min(r.getWidth(), r.getHeight()) / 24.0f;
    p.applyTransform(juce::AffineTransform::scale(scale).translated(r.getCentreX() - 12 * scale,
                                                                   r.getCentreY() - 12 * scale));
    g.setColour(colour);
    g.strokePath(p, juce::PathStrokeType(stroke, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
}

LookAndFeel::LookAndFeel() {
    applyTheme(juce::Desktop::getInstance().isDarkModeActive());
}
void LookAndFeel::applyTheme(bool dark) {
    setTheme(dark);
    const auto& t = current;
    setColour(juce::ResizableWindow::backgroundColourId, t.background);
    setColour(juce::TextButton::buttonColourId, t.raised);
    setColour(juce::TextButton::textColourOffId, t.text);
    setColour(juce::ComboBox::textColourId, t.text);
    setColour(juce::ComboBox::arrowColourId, t.muted);
    setColour(juce::PopupMenu::backgroundColourId, t.card);
    setColour(juce::PopupMenu::textColourId, t.text);
    setColour(juce::PopupMenu::highlightedBackgroundColourId, t.raised);
    setColour(juce::PopupMenu::highlightedTextColourId, t.text);
    setColour(juce::TextEditor::textColourId, t.text);
    setColour(juce::TextEditor::highlightColourId, t.accent.withAlpha(0.3f));
    setColour(juce::TextEditor::highlightedTextColourId, t.text);
    setColour(juce::CaretComponent::caretColourId, t.accent);
    setColour(juce::Label::textColourId, t.text);
    setColour(juce::ScrollBar::thumbColourId, t.muted.withAlpha(0.5f));
    setColour(juce::AlertWindow::backgroundColourId, t.card);
    setColour(juce::AlertWindow::textColourId, t.text);
    setColour(juce::AlertWindow::outlineColourId, t.line);
}
juce::Font LookAndFeel::getTextButtonFont(juce::TextButton&, int) {
    return font(15, Weight::medium);
}
void LookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& b, const juce::Colour& colour,
                                       bool over, bool down) {
    g.setColour(colour.interpolatedWith(current.text, down ? 0.12f : over ? 0.06f : 0.0f));
    g.fillRoundedRectangle(b.getLocalBounds().toFloat().reduced(1), 12);
}
int LookAndFeel::getSliderThumbRadius(juce::Slider&) {
    return 13;
}
void LookAndFeel::drawLinearSlider(juce::Graphics& g, int x, int y, int width, int height, float position,
                                   float, float, juce::Slider::SliderStyle, juce::Slider& s) {
    const float middle = static_cast<float>(y) + static_cast<float>(height) / 2, left = static_cast<float>(x),
                right = static_cast<float>(x + width);
    g.setColour(current.raised);
    g.fillRoundedRectangle(left - 6, middle - 3, right - left + 12, 6, 3);
    g.setColour(current.accent);
    g.fillRoundedRectangle(left - 6, middle - 3, position - left + 6, 6, 3);
    const auto thumb = juce::Rectangle<float>(24, 24).withCentre({position, middle});
    g.setColour(juce::Colours::black.withAlpha(0.18f));
    g.fillEllipse(thumb.translated(0, 1.5f).expanded(0.5f));
    g.setColour(juce::Colours::white);
    g.fillEllipse(thumb);
    g.setColour(juce::Colours::black.withAlpha(0.16f));
    g.drawEllipse(thumb.reduced(0.5f), 1);
    if (s.hasKeyboardFocus(true) || s.isMouseButtonDown()) {
        g.setColour(current.accent);
        g.drawEllipse(thumb.reduced(1), 2);
    }
}
void LookAndFeel::fillTextEditorBackground(juce::Graphics& g, int w, int h, juce::TextEditor&) {
    g.setColour(current.raised);
    g.fillRoundedRectangle(0, 0, static_cast<float>(w), static_cast<float>(h), 12);
}
void LookAndFeel::drawTextEditorOutline(juce::Graphics& g, int w, int h, juce::TextEditor& e) {
    if (e.hasKeyboardFocus(true)) {
        g.setColour(current.accent);
        g.drawRoundedRectangle(1, 1, static_cast<float>(w - 2), static_cast<float>(h - 2), 11, 2);
    }
}
void LookAndFeel::drawComboBox(juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& box) {
    const auto r = juce::Rectangle<int>(w, h).toFloat();
    g.setColour(current.raised);
    g.fillRoundedRectangle(r, 12);
    juce::Path arrow;
    const float x = r.getRight() - 24, y = r.getCentreY();
    arrow.startNewSubPath(x - 5, y - 2.5f);
    arrow.lineTo(x, y + 2.5f);
    arrow.lineTo(x + 5, y - 2.5f);
    g.setColour(current.muted);
    g.strokePath(arrow, juce::PathStrokeType(2, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    focusRing(g, box, r, 12);
}
juce::Font LookAndFeel::getComboBoxFont(juce::ComboBox&) {
    return font(15);
}
void LookAndFeel::positionComboBoxText(juce::ComboBox& box, juce::Label& l, juce::Drawable*) {
    l.setBounds(8, 1, box.getWidth() - 48, box.getHeight() - 2);
    l.setFont(getComboBoxFont(box));
}
juce::Font LookAndFeel::getPopupMenuFont() {
    return font(15);
}

void Text::set(const juce::String& text, float size, Weight weight, Tone tone, juce::Justification j) {
    if (text != text_)
        setTitle(text);
    text_ = text;
    size_ = size;
    weight_ = weight;
    tone_ = tone;
    justification_ = j;
    setInterceptsMouseClicks(false, false);
    repaint();
}
juce::AttributedString Text::attributed() const {
    const auto& t = current;
    juce::AttributedString s;
    s.setJustification(justification_);
    s.setWordWrap(juce::AttributedString::byWord);
    s.setLineSpacing(size_ < 20 ? 2.0f : 0.0f);
    s.append(text_, font(size_, weight_),
             tone_ == Tone::muted     ? t.muted
             : tone_ == Tone::accent  ? t.accent
             : tone_ == Tone::warning ? t.warning
             : tone_ == Tone::danger  ? t.danger
                                      : t.text);
    return s;
}
int Text::heightFor(int width) const {
    juce::TextLayout layout;
    layout.createLayout(attributed(), static_cast<float>(width));
    return static_cast<int>(std::ceil(layout.getHeight())) + 2;
}
void Text::paint(juce::Graphics& g) {
    juce::TextLayout layout;
    layout.createLayout(attributed(), static_cast<float>(getWidth()));
    layout.draw(g, getLocalBounds().toFloat());
}
std::unique_ptr<juce::AccessibilityHandler> Text::createAccessibilityHandler() {
    return std::make_unique<juce::AccessibilityHandler>(*this, juce::AccessibilityRole::staticText);
}

Action::Action(const juce::String& text, Style style, Icon icon) : Button(text), style_(style), icon_(icon) {
    setButtonText(text);
    setTitle(text);
}
void Action::setIcon(Icon icon) {
    if (icon != icon_) {
        icon_ = icon;
        repaint();
    }
}
void Action::setStyle(Style style) {
    if (style != style_) {
        style_ = style;
        repaint();
    }
}
void Action::paintButton(juce::Graphics& g, bool over, bool down) {
    const auto& t = current;
    auto r = getLocalBounds().toFloat();
    const float alpha = isEnabled() ? 1.0f : 0.45f, shade = down ? 0.16f : over ? 0.07f : 0.0f;
    if (style_ == Style::round) {
        const auto circle = r.withSizeKeepingCentre(40, 40);
        g.setColour(t.raised.interpolatedWith(t.text, shade).withMultipliedAlpha(alpha));
        g.fillEllipse(circle);
        focusRing(g, *this, circle, 20);
        drawIcon(g, icon_, circle.reduced(10), t.text.withMultipliedAlpha(alpha), 1.9f);
        return;
    }
    const float radius = std::min(16.0f, r.getHeight() / 2);
    juce::Colour fill, ink;
    switch (style_) {
    case Style::primary:
        fill = t.accent;
        ink = t.onAccent;
        break;
    case Style::danger:
        fill = t.danger.withAlpha(0.13f);
        ink = t.danger;
        break;
    case Style::quiet:
        fill = juce::Colours::transparentBlack;
        ink = t.accent;
        break;
    default:
        fill = t.raised;
        ink = t.text;
    }
    g.setColour(style_ == Style::quiet ? t.accent.withAlpha(shade)
                : style_ == Style::danger
                    ? t.danger.withAlpha(0.13f + shade)
                    : fill.interpolatedWith(style_ == Style::primary ? t.onAccent : t.text, shade)
                          .withMultipliedAlpha(alpha));
    g.fillRoundedRectangle(r, radius);
    focusRing(g, *this, r, radius);
    const auto f = font(style_ == Style::primary ? 17.0f : 15.0f, Weight::medium);
    const float textWidth = f.getStringWidthFloat(getButtonText());
    const float iconSize = icon_ == Icon::none ? 0.0f : style_ == Style::primary ? 24.0f : 20.0f,
                gap = iconSize > 0 ? 10.0f : 0.0f;
    const float total = std::min(textWidth + iconSize + gap, r.getWidth() - 20);
    auto content = r.withSizeKeepingCentre(total, r.getHeight());
    if (iconSize > 0)
        drawIcon(g, icon_, content.removeFromLeft(iconSize).withSizeKeepingCentre(iconSize, iconSize),
                 ink.withMultipliedAlpha(alpha), style_ == Style::primary ? 2.2f : 1.9f);
    content.removeFromLeft(gap);
    g.setColour(ink.withMultipliedAlpha(alpha));
    g.setFont(f);
    g.drawFittedText(getButtonText(), content.expanded(2, 0).toNearestInt(), juce::Justification::centred, 1);
}

Row::Row(const juce::String& title, const juce::String& detail, Trailing trailing, Icon icon)
    : Button(title), trailing_(trailing), icon_(icon) {
    set(title, detail, trailing, icon);
}
void Row::set(const juce::String& title, const juce::String& detail, Trailing trailing, Icon icon,
              const juce::String& trailingText) {
    title_ = title;
    detail_ = detail;
    trailing_ = trailing;
    icon_ = icon;
    trailingText_ = trailingText;
    busy_ = danger_ = false;
    setTitle(trailingText.isEmpty() ? title : trailingText + " " + title);
    setDescription(detail);
    setClickingTogglesState(trailing == Trailing::toggle);
    repaint();
}
void Row::setDetail(const juce::String& detail) {
    if (detail != detail_) {
        detail_ = detail;
        setDescription(detail);
        repaint();
    }
}
void Row::setBusy(bool busy) {
    busy_ = busy;
    repaint();
}
void Row::setDanger(bool danger) {
    danger_ = danger;
    repaint();
}
void Row::setDivider(bool divider) {
    divider_ = divider;
}
void Row::advance() {
    if (busy_)
        repaint(0, 0, 60, getHeight());
}
juce::Rectangle<int> Row::textArea(int width) const {
    juce::Rectangle<int> r(width, 10000);
    r.removeFromLeft(icon_ == Icon::none && !busy_ ? 16 : 58);
    r.removeFromRight(trailing_ == Trailing::toggle  ? 80
                      : trailing_ == Trailing::text  ? 34 + juce::roundToInt(font(15, Weight::medium)
                                                                                .getStringWidthFloat(trailingText_))
                      : trailing_ == Trailing::none  ? 16
                                                     : 48);
    return r;
}
int Row::heightFor(int width) const {
    if (detail_.isEmpty())
        return 54;
    Text detail;
    detail.set(detail_, 13, Weight::regular, Text::Tone::muted, juce::Justification::topLeft);
    return std::max(64, 12 + 21 + 2 + detail.heightFor(textArea(width).getWidth()) + 12);
}
void Row::paintButton(juce::Graphics& g, bool over, bool down) {
    const auto& t = current;
    const auto r = getLocalBounds().toFloat();
    if (trailing_ != Trailing::none && isEnabled() && (over || down)) {
        g.setColour(t.text.withAlpha(down ? 0.08f : 0.035f));
        g.fillRoundedRectangle(r.reduced(4), 12);
    }
    focusRing(g, *this, r.reduced(3), 12);
    const float alpha = isEnabled() || trailing_ == Trailing::none ? 1.0f : 0.45f;
    const auto lead = juce::Rectangle<float>(16, r.getCentreY() - 14, 28, 28);
    if (busy_)
        spinner(g, lead.reduced(4), busyTurn(), t.accent, 2.4f);
    else
        drawIcon(g, icon_, lead.reduced(1), (danger_ ? t.warning : t.accent).withMultipliedAlpha(alpha), 1.9f);
    auto area = textArea(getWidth()).withHeight(getHeight());
    const int textHeight = heightFor(getWidth());
    area = area.withSizeKeepingCentre(area.getWidth(), std::min(getHeight(), textHeight));
    g.setColour(t.text.withMultipliedAlpha(alpha));
    g.setFont(font(16, detail_.isEmpty() ? Weight::regular : Weight::medium));
    if (detail_.isEmpty())
        g.drawFittedText(title_, area, juce::Justification::centredLeft, 1, 0.8f);
    else {
        area.removeFromTop(12);
        g.drawFittedText(title_, area.removeFromTop(21), juce::Justification::centredLeft, 1, 0.8f);
        area.removeFromTop(2);
        juce::AttributedString s;
        s.setWordWrap(juce::AttributedString::byWord);
        s.setLineSpacing(2);
        s.append(detail_, font(13), t.muted.withMultipliedAlpha(alpha));
        juce::TextLayout layout;
        layout.createLayout(s, static_cast<float>(area.getWidth()));
        layout.draw(g, area.toFloat());
    }
    const float middle = r.getCentreY(), right = r.getRight();
    if (trailing_ == Trailing::chevron)
        drawIcon(g, Icon::chevron, {right - 38, middle - 11, 22, 22}, t.muted, 2.0f);
    else if (trailing_ == Trailing::choice) {
        if (getToggleState())
            drawIcon(g, Icon::check, {right - 40, middle - 12, 24, 24}, t.accent, 2.6f);
    } else if (trailing_ == Trailing::text) {
        g.setColour(danger_ ? t.danger : t.accent);
        g.setFont(font(15, Weight::medium));
        g.drawText(trailingText_, getLocalBounds().withTrimmedRight(18), juce::Justification::centredRight);
    } else if (trailing_ == Trailing::toggle) {
        const bool on = getToggleState();
        const juce::Rectangle<float> track(right - 66, middle - 15, 50, 30);
        g.setColour((on ? t.accent : t.muted.withAlpha(0.45f)).withMultipliedAlpha(alpha));
        g.fillRoundedRectangle(track, 15);
        g.setColour(on ? (t.accent.getBrightness() > 0.7f ? t.onAccent : juce::Colours::white)
                       : juce::Colours::white.withMultipliedAlpha(alpha));
        g.fillEllipse(on ? track.getRight() - 27 : track.getX() + 3, track.getY() + 3, 24, 24);
    }
    if (divider_) {
        g.setColour(t.line);
        g.fillRect(static_cast<float>(textArea(getWidth()).getX()), 0.0f,
                   r.getWidth() - static_cast<float>(textArea(getWidth()).getX()), 1.0f);
    }
}

class Segments::Segment final : public juce::Button {
  public:
    explicit Segment(Item item) : Button(item.title), item_(std::move(item)) {
        setTitle(item_.title);
        setButtonText(item_.title);
    }
    void paintButton(juce::Graphics& g, bool over, bool down) override {
        const auto& t = current;
        const auto r = getLocalBounds().toFloat().reduced(4);
        const bool on = getToggleState();
        if (on || over || down) {
            g.setColour(on ? t.accent : t.text.withAlpha(down ? 0.1f : 0.05f));
            g.fillRoundedRectangle(r, 13);
        }
        focusRing(g, *this, r, 13);
        const auto ink = on ? t.onAccent : t.text;
        auto area = r.withSizeKeepingCentre(r.getWidth(), 48);
        drawIcon(g, item_.icon, area.removeFromTop(26).withSizeKeepingCentre(24, 24), ink, 2.0f);
        g.setColour(ink);
        g.setFont(font(13, Weight::medium));
        g.drawFittedText(item_.title, area.toNearestInt(), juce::Justification::centredBottom, 1, 0.75f);
    }

  private:
    Item item_;
};
Segments::Segments(std::vector<Item> items) {
    int index = 0;
    for (auto& item : items) {
        auto* b = buttons_.add(new Segment(std::move(item)));
        addAndMakeVisible(b);
        b->onClick = [this, index] {
            if (index == selected_)
                return;
            setSelected(index);
            if (onChange)
                onChange(index);
        };
        ++index;
    }
    setSelected(0);
}
void Segments::setSelected(int index) {
    selected_ = index;
    for (int i = 0; i < buttons_.size(); ++i)
        buttons_[i]->setToggleState(i == index, juce::dontSendNotification);
}
void Segments::resized() {
    auto r = getLocalBounds();
    const int width = r.getWidth() / std::max(1, buttons_.size());
    for (auto* b : buttons_)
        b->setBounds(b == buttons_.getLast() ? r : r.removeFromLeft(width));
}
void Segments::paint(juce::Graphics& g) {
    g.setColour(current.card);
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 17);
}

CodeEntry::CodeEntry() {
    addAndMakeVisible(editor_);
    editor_.setInputRestrictions(6, "0123456789");
    editor_.setKeyboardType(juce::TextInputTarget::phoneNumberKeyboard);
    editor_.setTitle("Six digit pairing code");
    editor_.setCaretVisible(false);
    editor_.setOpaque(false);
    editor_.setAlpha(0.02f); // Kept in the tree for typing and accessibility; the boxes show the digits.
    editor_.onTextChange = [this] {
        repaint();
        if (editor_.getText().length() == 6 && onComplete)
            onComplete();
    };
    editor_.onFocusLost = [this] { repaint(); };
}
void CodeEntry::setCode(const juce::String& code) {
    editor_.setText(code, false);
    repaint();
}
void CodeEntry::clear() {
    setCode({});
}
void CodeEntry::focus() {
    editor_.grabKeyboardFocus();
    repaint();
}
void CodeEntry::refreshColours() {
    repaint();
}
void CodeEntry::resized() {
    editor_.setBounds(getLocalBounds());
}
void CodeEntry::paint(juce::Graphics& g) {
    const auto& t = current;
    const auto text = editor_.getText();
    const float gap = 8, middle = 8, width = (static_cast<float>(getWidth()) - gap * 5 - middle) / 6;
    float x = 0;
    for (int i = 0; i < 6; ++i) {
        const juce::Rectangle<float> box(x, 0, width, static_cast<float>(getHeight()));
        g.setColour(t.raised);
        g.fillRoundedRectangle(box, 13);
        if (i == std::min(5, text.length()) && editor_.hasKeyboardFocus(true)) {
            g.setColour(t.accent);
            g.drawRoundedRectangle(box.reduced(1), 12, 2);
        }
        if (i < text.length()) {
            g.setColour(t.text);
            g.setFont(font(28, Weight::medium));
            g.drawText(text.substring(i, i + 1), box, juce::Justification::centred);
        }
        x += width + gap + (i == 2 ? middle : 0);
    }
}

void Meter::setLevel(float level) {
    const float target = juce::jlimit(0.0f, 1.0f, std::sqrt(std::max(0.0f, level)));
    const float next = target > level_ ? target : level_ + (target - level_) * 0.25f;
    if (std::abs(next - level_) > 0.002f) {
        level_ = next;
        repaint();
    }
}
void Meter::paint(juce::Graphics& g) {
    const int bars = std::max(8, getWidth() / 9);
    const float step = static_cast<float>(getWidth()) / static_cast<float>(bars);
    for (int i = 0; i < bars; ++i) {
        g.setColour(static_cast<float>(i) < level_ * static_cast<float>(bars) ? current.accent : current.raised);
        g.fillRoundedRectangle(static_cast<float>(i) * step, 0, step - 3, static_cast<float>(getHeight()), 2);
    }
}

void Badge::set(Look look, Icon icon) {
    if (look != look_ || icon != icon_) {
        look_ = look;
        icon_ = icon;
        level_ = 0;
        repaint();
    }
}
void Badge::advance(float level) {
    if (look_ == Look::busy) {
        turn_ = busyTurn();
        repaint();
    } else if (look_ == Look::live) {
        const float target = juce::jlimit(0.0f, 1.0f, std::sqrt(std::max(0.0f, level)));
        const float next = level_ + (target - level_) * (target > level_ ? 0.6f : 0.15f);
        if (std::abs(next - level_) > 0.002f) {
            level_ = next;
            repaint();
        }
    }
}
void Badge::paint(juce::Graphics& g) {
    const auto& t = current;
    const auto r = getLocalBounds().toFloat();
    const float size = std::min(r.getWidth(), r.getHeight());
    auto circle = [&](float diameter) { return juce::Rectangle<float>(diameter, diameter).withCentre(r.getCentre()); };
    if (look_ == Look::live) {
        g.setColour(t.accent.withAlpha(0.10f));
        g.fillEllipse(circle(size * (0.76f + 0.24f * level_)));
        g.setColour(t.accent.withAlpha(0.20f));
        g.fillEllipse(circle(size * (0.70f + 0.12f * level_)));
        g.setColour(t.accent);
        g.fillEllipse(circle(size * 0.62f));
        drawIcon(g, icon_, circle(size * 0.32f), t.onAccent, size * 0.022f);
        return;
    }
    g.setColour(t.raised);
    g.fillEllipse(circle(size * 0.80f));
    drawIcon(g, icon_, circle(size * 0.38f), look_ == Look::busy ? t.accent : t.muted, size * 0.024f);
    if (look_ == Look::busy)
        spinner(g, circle(size * 0.92f), turn_, t.accent, 3);
}

void QrView::setText(const std::string& text) {
    if (text == text_)
        return;
    text_ = text;
    code_.reset();
    if (!text.empty())
        try {
            code_ = std::make_unique<qrcodegen::QrCode>(
                qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM));
        } catch (const std::exception&) {
        }
    repaint();
}
void QrView::paint(juce::Graphics& g) {
    g.setColour(juce::Colours::white);
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 18);
    if (!code_)
        return;
    // Whole pixels keep the modules sharp for the camera.
    const int modules = code_->getSize(), scale = std::max(1, std::min(getWidth(), getHeight()) / (modules + 6));
    const int left = (getWidth() - modules * scale) / 2, top = (getHeight() - modules * scale) / 2;
    g.setColour(juce::Colour(0xff0c1118));
    for (int row = 0; row < modules; ++row)
        for (int column = 0; column < modules; ++column)
            if (code_->getModule(column, row))
                g.fillRect(left + column * scale, top + row * scale, scale, scale);
}

void Progress::setValue(float value) {
    if (std::abs(value - value_) > 0.001f) {
        value_ = value;
        repaint();
    }
}
void Progress::paint(juce::Graphics& g) {
    const auto r = getLocalBounds().toFloat();
    g.setColour(current.raised);
    g.fillRoundedRectangle(r, r.getHeight() / 2);
    g.setColour(value_ < 0.17f ? current.warning : current.accent);
    g.fillRoundedRectangle(r.withWidth(std::max(r.getHeight(), r.getWidth() * value_)), r.getHeight() / 2);
}
} // namespace aw::ui
