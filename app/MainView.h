// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "Runtime.h"
#include "Ui.h"
#include "core/RevertGrace.h"
namespace aw {
class MainView : public juce::Component, private juce::Timer {
  public:
    enum class Page { home, code, address, settings };
    // Fixed state for screenshots, so every screen can be reviewed without a second device.
    struct Preview {
        Snapshot snapshot;
        std::string code, address;
        std::vector<Device> paired;
        Mode mode = Mode::speakerphone;
        bool paused = false;
    };
    MainView(Runtime&, AudioPlatform*, bool phone);
    ~MainView() override;
    void paint(juce::Graphics&) override;
    void resized() override;
    void parentHierarchyChanged() override;
    void handlePairLink(const juce::String&);
    // Brings the PC's pairing code back on screen, renewing it when it has expired.
    void showPairing();
    void preview(Preview, Page, bool dark);
    bool setAllSound(bool enabled);
    bool revertGracePending() const {
        return revertGrace_.pending();
    }

  private:
    using Tone = ui::Text::Tone;
    struct Rows {
        juce::OwnedArray<ui::Row> items;
        int used = 0;
    };
    void timerCallback() override;
    void open(Page);
    void refresh();
    void applyTheme(bool dark);
    void updateInsets();
    Snapshot current() const;
    std::vector<Device> paired() const;
    std::string code() const;
    std::string signature(const Snapshot&) const;
    void updateLive(const Snapshot&);
    bool phoneAudioPaused() const;

    void layout();
    void show(juce::Component&);
    void layoutHome(const Snapshot&);
    void layoutPhoneSetup(const Snapshot&);
    void layoutPcSetup(const Snapshot&);
    void layoutConnected(const Snapshot&);
    void layoutCode(const Snapshot&);
    void layoutAddress(const Snapshot&);
    void layoutSettings(const Snapshot&);
    void layoutDiagnostics(const Snapshot&);
    void layoutNotice(const Snapshot&);
    void text(const juce::String&, float size, ui::Weight, Tone, juce::Justification = juce::Justification::topLeft,
              int gapAfter = 8);
    void section(const juce::String& title);
    void place(juce::Component&, int height, int gapAfter = 12);
    void beginCard();
    void endCard(int gapAfter = 16);
    void inCard(juce::Component&, int height, int sideInset = 0);
    ui::Row& row();
    void addRow(ui::Row&);

    void choose(const Device&, bool known);
    void submitCode();
    void submitAddress();
    void scan();
    void saveSettings();
    void loadSettings();

    Runtime& runtime_;
    AudioPlatform* audio_;
    const bool phone_;
    Page page_ = Page::home;
    ui::LookAndFeel look_;
    bool dark_ = true;
    std::optional<Preview> preview_;

    class Body final : public juce::Component {
      public:
        std::vector<juce::Rectangle<int>> cards;
        void paint(juce::Graphics&) override;
    };
    juce::Viewport viewport_;
    Body body_;
    juce::Array<juce::Component*> shown_;
    // Layout cursor.
    int x_ = 0, y_ = 0, width_ = 0, cardTop_ = 0;
    juce::OwnedArray<ui::Text> texts_;
    int textsUsed_ = 0;
    Rows rows_;

    ui::Action settingsButton_{"Settings", ui::Action::Style::round, ui::Icon::sliders},
        backButton_{"Back", ui::Action::Style::round, ui::Icon::back};
    // Finding and pairing.
    ui::Action scan_{"Scan QR code", ui::Action::Style::primary, ui::Icon::camera},
        connect_{"Connect", ui::Action::Style::primary},
        searchAgain_{"Search again", ui::Action::Style::quiet, ui::Icon::refresh},
        newCode_{"Show a new code", ui::Action::Style::primary, ui::Icon::refresh},
        stop_{"Stop trying", ui::Action::Style::secondary},
        allowNetwork_{"Open iPhone Settings", ui::Action::Style::secondary};
    ui::CodeEntry codeEntry_;
    juce::TextEditor address_;
    ui::QrView qr_;
    ui::Progress countdown_;
    ui::Badge badge_;
    // Connected.
    ui::Segments mode_;
    juce::Slider volume_;
    ui::Action mute_{"Mute microphone", ui::Action::Style::secondary, ui::Icon::microphone},
        resumeAudio_{"Resume audio", ui::Action::Style::primary, ui::Icon::refresh},
        disconnect_{"Disconnect", ui::Action::Style::danger, ui::Icon::power};
    ui::Meter inputMeter_, outputMeter_;
    ui::Row allSound_, mirror_, sound_;
    // Settings.
    juce::TextEditor name_;
    std::vector<std::unique_ptr<ui::Row>> quality_;
    ui::Row autoConnect_, background_, aec_, mix_, force44100_, autostart_, notifications_, autoRevert_, priority_, permission_,
        source_;
    juce::ComboBox capture_;
    juce::Slider reserve_;
    ui::Action copy_{"Copy diagnostics", ui::Action::Style::secondary},
        send_{"Send diagnostics", ui::Action::Style::secondary},
        copyBoth_{"Copy both reports", ui::Action::Style::secondary};
    ui::Text *countdownText_ = nullptr, *reserveText_ = nullptr, *statsText_ = nullptr, *routeText_ = nullptr;

    Device chosen_;
    bool attempting_ = false, attemptHadCode_ = false;
    std::string forgetting_, signature_, localError_;
    int renewals_ = 0;
    double searchStarted_ = 0;
    ScreenInsets insets_;
    RevertGrace revertGrace_;
    bool dirty_ = true, resetScroll_ = false, loading_ = false, connectedBefore_ = false;
};
int renderUi(const juce::File&);
} // namespace aw
