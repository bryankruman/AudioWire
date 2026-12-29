// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <juce_gui_extra/juce_gui_extra.h>
#include <qrcodegen.hpp>
namespace aw::ui {
struct Theme {
    juce::Colour background, card, raised, line, accent, onAccent, text, muted, danger, warning;
};
const Theme& theme();
void setTheme(bool dark);

enum class Weight { regular, medium, bold };
juce::Font font(float size, Weight = Weight::regular);

enum class Icon {
    none,
    camera,
    sliders,
    back,
    chevron,
    monitor,
    phone,
    microphone,
    microphoneOff,
    speaker,
    wave,
    keyboard,
    refresh,
    warning,
    check,
    close,
    power
};
void drawIcon(juce::Graphics&, Icon, juce::Rectangle<float>, juce::Colour, float stroke = 2.0f);

class LookAndFeel : public juce::LookAndFeel_V4 {
  public:
    LookAndFeel();
    void applyTheme(bool dark);
    juce::Font getTextButtonFont(juce::TextButton&, int) override;
    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour&, bool, bool) override;
    void drawLinearSlider(juce::Graphics&, int, int, int, int, float, float, float, juce::Slider::SliderStyle,
                          juce::Slider&) override;
    int getSliderThumbRadius(juce::Slider&) override;
    void fillTextEditorBackground(juce::Graphics&, int, int, juce::TextEditor&) override;
    void drawTextEditorOutline(juce::Graphics&, int, int, juce::TextEditor&) override;
    void drawComboBox(juce::Graphics&, int, int, bool, int, int, int, int, juce::ComboBox&) override;
    juce::Font getComboBoxFont(juce::ComboBox&) override;
    void positionComboBoxText(juce::ComboBox&, juce::Label&, juce::Drawable*) override;
    juce::Font getPopupMenuFont() override;
};

// Wrapped text that screen readers can read.
class Text final : public juce::Component {
  public:
    enum class Tone { normal, muted, accent, warning, danger };
    void set(const juce::String&, float size, Weight, Tone, juce::Justification);
    int heightFor(int width) const;
    void paint(juce::Graphics&) override;
    std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override;

  private:
    juce::AttributedString attributed() const;
    juce::String text_;
    float size_ = 15;
    Weight weight_ = Weight::regular;
    Tone tone_ = Tone::normal;
    juce::Justification justification_ = juce::Justification::topLeft;
};

class Action final : public juce::Button {
  public:
    enum class Style { primary, secondary, danger, quiet, round };
    Action(const juce::String& text, Style, Icon = Icon::none);
    void setIcon(Icon);
    void setStyle(Style);
    void paintButton(juce::Graphics&, bool over, bool down) override;

  private:
    Style style_;
    Icon icon_;
};

// One line of a grouped card: a destination, a switch, a choice or an item with its own small action.
class Row final : public juce::Button {
  public:
    enum class Trailing { none, chevron, toggle, choice, text };
    explicit Row(const juce::String& title = {}, const juce::String& detail = {},
                 Trailing = Trailing::chevron, Icon = Icon::none);
    void set(const juce::String& title, const juce::String& detail, Trailing, Icon = Icon::none,
             const juce::String& trailingText = {});
    void setDetail(const juce::String&);
    void setBusy(bool);
    void setDanger(bool);
    void setDivider(bool);
    int heightFor(int width) const;
    void paintButton(juce::Graphics&, bool over, bool down) override;
    void advance();

  private:
    juce::Rectangle<int> textArea(int width) const;
    juce::String title_, detail_, trailingText_;
    Trailing trailing_;
    Icon icon_;
    bool busy_ = false, danger_ = false, divider_ = false;
};

class Segments final : public juce::Component {
  public:
    struct Item {
        juce::String title;
        Icon icon;
    };
    explicit Segments(std::vector<Item>);
    std::function<void(int)> onChange;
    void setSelected(int);
    int selected() const {
        return selected_;
    }
    void resized() override;
    void paint(juce::Graphics&) override;

  private:
    class Segment;
    juce::OwnedArray<juce::Button> buttons_;
    int selected_ = 0;
};

// Six large boxes over a normal text field, so the keypad, paste and autofill still work.
class CodeEntry final : public juce::Component {
  public:
    CodeEntry();
    std::function<void()> onComplete;
    juce::String code() const {
        return editor_.getText();
    }
    void setCode(const juce::String&);
    void clear();
    void focus();
    void resized() override;
    void paint(juce::Graphics&) override;
    void refreshColours();

  private:
    juce::TextEditor editor_;
};

class Meter final : public juce::Component {
  public:
    void setLevel(float);
    void paint(juce::Graphics&) override;

  private:
    float level_ = 0;
};

// The large status badge. It breathes with the sound while connected and turns while busy.
class Badge final : public juce::Component {
  public:
    enum class Look { quiet, busy, live };
    Badge() {
        setInterceptsMouseClicks(false, false);
    }
    void set(Look, Icon);
    void advance(float level);
    void paint(juce::Graphics&) override;

  private:
    Look look_ = Look::quiet;
    Icon icon_ = Icon::wave;
    float level_ = 0, turn_ = 0;
};

class QrView final : public juce::Component {
  public:
    void setText(const std::string&);
    void paint(juce::Graphics&) override;

  private:
    std::string text_;
    std::unique_ptr<qrcodegen::QrCode> code_;
};

class Progress final : public juce::Component {
  public:
    void setValue(float);
    void paint(juce::Graphics&) override;

  private:
    float value_ = 0;
};
} // namespace aw::ui
