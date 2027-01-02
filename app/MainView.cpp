// SPDX-License-Identifier: GPL-3.0-or-later
#include "MainView.h"
#include <cmath>
namespace aw {
using ui::Action;
using ui::Icon;
using ui::Row;
using ui::Weight;
using Trailing = ui::Row::Trailing;
namespace {
constexpr int headerHeight = 60, sideMargin = 20, maxContentWidth = 480;
const auto centred = juce::Justification::centredTop;
struct QualityChoice {
    Quality value;
    const char *title, *detail;
};
constexpr QualityChoice qualities[] = {
    {Quality::balanced, "Balanced", "Best for everyday calls and listening."},
    {Quality::high, "High", "Clearer sound. Needs strong Wi-Fi."},
    {Quality::maximum, "Maximum", "Uncompressed sound. Needs very strong Wi-Fi."},
    {Quality::voice, "Voice", "Uses the least battery and data."},
};
const char* modeName(Mode m) {
    return m == Mode::speakerphone ? "Speakerphone" : m == Mode::speaker ? "Speaker only" : "Mic only";
}
juce::String spacedCode(const std::string& code) {
    const juce::String c(code);
    return c.length() == 6 ? c.substring(0, 3) + "  " + c.substring(3) : c;
}
double nowMs() {
    return juce::Time::getMillisecondCounterHiRes();
}
} // namespace

void MainView::Body::paint(juce::Graphics& g) {
    g.setColour(ui::theme().card);
    for (const auto& card : cards)
        g.fillRoundedRectangle(card.toFloat(), 18);
}

MainView::MainView(Runtime& runtime, AudioPlatform* audio, bool phone)
    : runtime_(runtime), audio_(audio), phone_(phone),
      mode_({{"Speakerphone", Icon::wave}, {"Speaker only", Icon::speaker}, {"Mic only", Icon::microphone}}),
      allSound_("Use iPhone for all PC sound", "Makes the iPhone the default speaker and microphone in Windows.",
                Trailing::toggle),
      mirror_("Also play on this PC", "Keeps the PC's own speakers on.", Trailing::toggle),
      sound_("Windows sound settings", {}, Trailing::chevron),
      autoConnect_("Reconnect automatically",
                   phone ? "Connects to your PC when it is available." : "Lets a paired iPhone come back by itself.",
                   Trailing::toggle),
      background_("Keep playing in the background", "Sound continues when you switch apps or lock the iPhone.",
                  Trailing::toggle),
      aec_("Echo cancellation", "Stops callers hearing themselves in speakerphone mode.", Trailing::toggle),
      mix_("Mix with other apps", "Plays alongside music and videos on this iPhone.", Trailing::toggle),
      force44100_("Use 44.1 kHz", "Only needed for some external speakers.", Trailing::toggle),
      autostart_("Start with Windows", "AudioWire waits quietly in the notification area.", Trailing::toggle),
      notifications_("Show notifications", "Tells you when your iPhone connects.", Trailing::toggle),
      autoRevert_("Restore PC sound on disconnect", "Switches Windows back to its previous speakers.",
                  Trailing::toggle),
      priority_("Wi-Fi voice priority", "Ask the network to prioritize audio sent by this device.",
                Trailing::toggle),
      permission_("iPhone permissions", "Microphone, camera and local network.", Trailing::chevron),
      source_("Source code and license", "GPLv3 with App Store permission. Based on SonoBus by Jesse Chappell.",
              Trailing::chevron) {
    juce::LookAndFeel::setDefaultLookAndFeel(&look_);
    setLookAndFeel(&look_);
    setOpaque(true);
    dark_ = juce::Desktop::getInstance().isDarkModeActive();
    addAndMakeVisible(viewport_);
    viewport_.setViewedComponent(&body_, false);
    viewport_.setScrollBarsShown(!phone_, false, true, false);
    viewport_.setScrollBarThickness(6);
    addChildComponent(settingsButton_);
    addChildComponent(backButton_);
    for (juce::Component* c : std::initializer_list<juce::Component*>{
             &scan_, &connect_, &searchAgain_, &newCode_, &stop_, &allowNetwork_, &codeEntry_, &address_, &qr_,
             &countdown_, &badge_, &mode_, &volume_, &mute_, &resumeAudio_, &disconnect_, &inputMeter_, &outputMeter_,
             &allSound_, &mirror_, &sound_, &name_, &autoConnect_, &background_, &aec_, &mix_, &force44100_, &autostart_,
             &notifications_, &autoRevert_, &permission_, &source_, &capture_, &reserve_, &copy_, &send_, &copyBoth_, &priority_})
        body_.addChildComponent(c);
    for (const auto& q : qualities) {
        quality_.push_back(std::make_unique<Row>(q.title, q.detail, Trailing::choice));
        auto* choice = quality_.back().get();
        body_.addChildComponent(choice);
        choice->onClick = [this, choice] {
            for (auto& other : quality_)
                other->setToggleState(other.get() == choice, juce::dontSendNotification);
            saveSettings();
        };
    }
    qr_.setTitle("Pairing QR code");
    volume_.setTitle("iPhone volume");
    reserve_.setTitle("Latency versus stability");
    capture_.setTitle("PC sound to send");
    name_.setTitle(phone_ ? "Name shown on your PC" : "Name shown on your iPhone");
    address_.setTitle("PC address");
    inputMeter_.setTitle("Sending level");
    outputMeter_.setTitle("Receiving level");

    for (auto* editor : {&name_, &address_}) {
        editor->setFont(ui::font(17));
        editor->setIndents(14, 0);
        editor->setJustification(juce::Justification::centredLeft);
    }
    address_.setKeyboardType(juce::TextInputTarget::urlKeyboard);
    for (auto* slider : {&volume_, &reserve_}) {
        slider->setSliderStyle(juce::Slider::LinearHorizontal);
        slider->setTextBoxStyle(juce::Slider::NoTextBox, true, 0, 0);
        slider->setViewportIgnoreDragFlag(true);
        slider->setMouseDragSensitivity(200);
    }
    volume_.setRange(0, 1, 0.01);
    reserve_.setNormalisableRange({0, 100, [](double a, double b, double t) { return a + (b - a) * t; },
                                   [](double a, double b, double v) { return (v - a) / (b - a); },
                                   [](double, double, double v) { return reserveStep(v); }});

    settingsButton_.onClick = [this] {
        loadSettings();
        open(Page::settings);
    };
    backButton_.onClick = [this] {
        if (page_ == Page::settings && name_.getText().toStdString() != runtime_.settings().name)
            saveSettings();
        open(Page::home);
    };
    scan_.onClick = [this] { scan(); };
    searchAgain_.onClick = [this] {
        searchStarted_ = nowMs();
        runtime_.searchAgain();
        dirty_ = true;
    };
    allowNetwork_.onClick = [] { openPermissionSettings(); };
    connect_.onClick = [this] { page_ == Page::address ? submitAddress() : submitCode(); };
    codeEntry_.onComplete = [this] { submitCode(); };
    address_.onReturnKey = [this] { submitAddress(); };
    newCode_.onClick = [this] {
        renewals_ = 0;
        runtime_.pairNew();
        dirty_ = true;
    };
    stop_.onClick = [this] { runtime_.disconnect(); };
    disconnect_.onClick = [this] { runtime_.disconnect(); };
    resumeAudio_.onClick = [this] {
        if (audio_)
            audio_->resume();
    };
    mute_.onClick = [this] {
        runtime_.setControl({ControlKind::mute, runtime_.snapshot().muted ? 0.0 : 1.0, {}});
    };
    volume_.onValueChange = [this] { runtime_.setControl({ControlKind::volume, volume_.getValue(), {}}); };
    mode_.onChange = [this](int index) {
        auto s = runtime_.settings();
        s.mode = s.audio.mode = static_cast<Mode>(index);
        runtime_.updateSettings(s);
        dirty_ = true;
    };
    allSound_.onClick = [this] { setAllSound(allSound_.getToggleState()); };
    for (auto* toggle : {&autoConnect_, &background_, &aec_, &mix_, &force44100_, &autostart_, &notifications_,
                         &mirror_, &autoRevert_, &priority_})
        toggle->onClick = [this] { saveSettings(); };
    sound_.onClick = [] { openSoundSettings(); };
    permission_.onClick = [] { openPermissionSettings(); };
    source_.onClick = [] { juce::URL("https://github.com/bryankruman/AudioWire").launchInDefaultBrowser(); };
    send_.onClick = [this] { runtime_.sendDiagnostics(); };
    copyBoth_.onClick = [this] {
        const auto reports = runtime_.receivedDiagnostics();
        if (!reports.empty()) {
            juce::SystemClipboard::copyTextToClipboard(reports);
            copyBoth_.setButtonText("Copied both reports");
        }
    };
    copy_.onClick = [this] {
        juce::SystemClipboard::copyTextToClipboard(runtime_.diagnostics());
        copy_.setButtonText("Copied");
    };
    name_.onReturnKey = [this] {
        saveSettings();
        name_.giveAwayKeyboardFocus();
    };
    name_.onFocusLost = [this] {
        if (name_.getText().toStdString() != runtime_.settings().name)
            saveSettings();
    };
    reserve_.onValueChange = [this] { updateLive(current()); };
    reserve_.onDragEnd = [this] { saveSettings(); };
    capture_.addItem("Automatic", 1);
    if (audio_ && !phone_) {
        int id = 2;
        for (const auto& d : audio_->captureDevices())
            capture_.addItem(d.name, id++);
    }
    capture_.onChange = [this] { saveSettings(); };
    loadSettings();
    searchStarted_ = nowMs();
    applyTheme(dark_);
    setSize(480, 780);
    refresh();
    startTimerHz(20);
}
MainView::~MainView() {
    stopTimer();
    juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
    setLookAndFeel(nullptr);
}

Snapshot MainView::current() const {
    return preview_ ? preview_->snapshot : runtime_.snapshot();
}
std::vector<Device> MainView::paired() const {
    return preview_ ? preview_->paired : runtime_.settings().paired;
}
std::string MainView::code() const {
    return preview_ ? preview_->code : runtime_.pairingCode();
}
void MainView::preview(Preview p, Page page, bool dark) {
    stopTimer();
    preview_ = std::move(p);
    page_ = page;
    chosen_ = preview_->snapshot.devices.empty() ? Device{} : preview_->snapshot.devices.front();
    searchStarted_ = nowMs();
    dark_ = dark;
    applyTheme(dark);
    resetScroll_ = true;
    refresh();
    // Let the smoothed meters settle at the preview level.
    for (int i = 0; i < 30; ++i)
        updateLive(current());
}
void MainView::applyTheme(bool dark) {
    look_.applyTheme(dark);
    for (auto* editor : {&name_, &address_}) {
        editor->applyColourToAllText(ui::theme().text, true);
        editor->setTextToShowWhenEmpty(editor == &name_ ? "Name" : "192.168.1.20", ui::theme().muted);
    }
    codeEntry_.refreshColours();
    sendLookAndFeelChange();
    dirty_ = true;
    repaint();
}
void MainView::paint(juce::Graphics& g) {
    g.fillAll(ui::theme().background);
    auto header = getLocalBounds().withTrimmedTop(insets_.top).withHeight(headerHeight);
    if (page_ == Page::home) {
        const int left = viewport_.getX() + (viewport_.getWidth() - width_) / 2;
        const juce::Rectangle<float> mark(static_cast<float>(left), static_cast<float>(header.getCentreY() - 17), 34,
                                          34);
        g.setColour(ui::theme().accent);
        g.fillRoundedRectangle(mark, 10);
        ui::drawIcon(g, Icon::wave, mark.reduced(6), ui::theme().onAccent, 2.2f);
        g.setColour(ui::theme().text);
        g.setFont(ui::font(20, Weight::bold));
        g.drawText("AudioWire", header.withLeft(left + 46), juce::Justification::centredLeft);
    } else {
        g.setColour(ui::theme().text);
        g.setFont(ui::font(17, Weight::medium));
        g.drawText(page_ == Page::settings  ? "Settings"
                   : page_ == Page::address ? "Connect by address"
                                            : "Pair with your PC",
                   header, juce::Justification::centred);
    }
}
void MainView::resized() {
    viewport_.setBounds(getLocalBounds()
                            .withTrimmedTop(insets_.top + headerHeight)
                            .withTrimmedLeft(insets_.left)
                            .withTrimmedRight(insets_.right));
    layout();
}
void MainView::open(Page page) {
    page_ = page;
    localError_.clear();
    forgetting_.clear();
    copy_.setButtonText("Copy diagnostics");
    copyBoth_.setButtonText("Copy both reports");
    resetScroll_ = dirty_ = true;
}
void MainView::refresh() {
    layout();
    updateLive(current());
    signature_ = signature(current());
    dirty_ = false;
    repaint();
}

// ---- Layout ----------------------------------------------------------------------------------------------
void MainView::show(juce::Component& c) {
    shown_.add(&c);
    c.setVisible(true);
}
void MainView::text(const juce::String& s, float size, Weight weight, Tone tone, juce::Justification j,
                    int gapAfter) {
    if (textsUsed_ == texts_.size()) {
        texts_.add(new ui::Text());
        body_.addAndMakeVisible(texts_.getLast());
    }
    auto* t = texts_[textsUsed_++];
    t->set(s, size, weight, tone, j);
    show(*t);
    const int height = t->heightFor(width_);
    t->setBounds(x_, y_, width_, height);
    y_ += height + gapAfter;
}
void MainView::section(const juce::String& title) {
    y_ += 8;
    text(title, 13, Weight::medium, Tone::muted, juce::Justification::topLeft, 8);
}
void MainView::place(juce::Component& c, int height, int gapAfter) {
    show(c);
    c.setBounds(x_, y_, width_, height);
    y_ += height + gapAfter;
}
void MainView::beginCard() {
    cardTop_ = y_;
}
void MainView::endCard(int gapAfter) {
    if (y_ > cardTop_)
        body_.cards.push_back({x_, cardTop_, width_, y_ - cardTop_});
    y_ += gapAfter;
}
void MainView::inCard(juce::Component& c, int height, int sideInset) {
    show(c);
    c.setBounds(x_ + sideInset, y_, width_ - sideInset * 2, height);
    y_ += height;
}
Row& MainView::row() {
    if (rows_.used == rows_.items.size()) {
        rows_.items.add(new Row());
        body_.addChildComponent(rows_.items.getLast());
    }
    auto& r = *rows_.items[rows_.used++];
    r.onClick = nullptr;
    r.setEnabled(true);
    return r;
}
void MainView::addRow(Row& r) {
    r.setDivider(y_ > cardTop_);
    inCard(r, r.heightFor(width_));
}
void MainView::layout() {
    const int outer = viewport_.getWidth();
    if (outer <= 0)
        return;
    const auto s = current();
    const int previousScroll = viewport_.getViewPositionY();
    shown_.clear();
    body_.cards.clear();
    textsUsed_ = rows_.used = 0;
    countdownText_ = reserveText_ = statsText_ = routeText_ = nullptr;
    width_ = std::min(maxContentWidth, outer - sideMargin * 2);
    x_ = (outer - width_) / 2;
    y_ = 8;
    settingsButton_.setVisible(page_ == Page::home);
    backButton_.setVisible(page_ != Page::home);
    const int headerY = insets_.top + (headerHeight - 48) / 2;
    settingsButton_.setBounds(viewport_.getX() + x_ + width_ - 44, headerY, 48, 48);
    backButton_.setBounds(viewport_.getX() + x_ - 4, headerY, 48, 48);
    switch (page_) {
    case Page::home:
        layoutHome(s);
        break;
    case Page::code:
        layoutCode(s);
        break;
    case Page::address:
        layoutAddress(s);
        break;
    case Page::settings:
        layoutSettings(s);
        break;
    }
    // Hidden only now, so a text box that stays on screen keeps its focus and the keyboard stays open.
    for (auto* child : body_.getChildren())
        if (!shown_.contains(child))
            child->setVisible(false);
    body_.setSize(outer, std::max(viewport_.getHeight(), y_ + insets_.bottom + 12));
    viewport_.setViewPosition(0, resetScroll_ ? 0 : previousScroll);
    resetScroll_ = false;
    body_.repaint();
}
void MainView::layoutNotice(const Snapshot& s) {
    const auto message = localError_.empty() ? s.error : localError_;
    if (message.empty())
        return;
    beginCard();
    auto& r = row();
    r.set(s.state == State::connected ? "Good to know" : "Something needs attention", message, Trailing::text,
          Icon::warning, "Dismiss");
    r.setDanger(true);
    r.onClick = [this] {
        localError_.clear();
        runtime_.reportError("");
        dirty_ = true;
    };
    addRow(r);
    endCard(18);
}
void MainView::layoutHome(const Snapshot& s) {
    if (s.state == State::connected)
        layoutConnected(s);
    else if (phone_)
        layoutPhoneSetup(s);
    else
        layoutPcSetup(s);
}
void MainView::layoutPhoneSetup(const Snapshot& s) {
    const auto saved = paired();
    if (!s.connectingTo.empty() || s.state == State::reconnecting) {
        const bool connecting = !s.connectingTo.empty();
        const auto name = connecting ? s.connectingTo : s.peer.empty() ? std::string("your PC") : s.peer;
        y_ += 4;
        badge_.set(ui::Badge::Look::busy, Icon::monitor);
        place(badge_, 104, 14);
        text((connecting ? "Connecting to " : "Waiting for ") + juce::String(name), 24, Weight::bold, Tone::normal,
             centred, 6);
        text(connecting ? "This only takes a moment."
                        : "AudioWire connects by itself as soon as your PC answers.",
             15, Weight::regular, Tone::muted, centred, 16);
        if (!connecting)
            place(stop_, 48, 20);
        layoutNotice(s);
        if (!connecting)
            place(scan_, 58, 14);
    } else {
        text("Connect to your PC", 30, Weight::bold, Tone::normal, juce::Justification::topLeft, 6);
        text("Open AudioWire on your PC, then scan the code it shows.", 16, Weight::regular, Tone::muted,
             juce::Justification::topLeft, 20);
        layoutNotice(s);
        place(scan_, 60, 14);
    }

    const int headingY = y_ + 8;
    section("PCs on your network");
    const bool lookingLong = !preview_ && nowMs() - searchStarted_ > 12000;
    beginCard();
    int shown = 0;
    auto add = [&](const Device& d, bool known, bool here) {
        auto& r = row();
        r.set(d.name, !known ? "Tap to enter its code" : here ? "Paired. Tap to connect" : "Paired. Not seen right now",
              Trailing::chevron, Icon::monitor);
        r.setEnabled(s.connectingTo.empty());
        r.onClick = [this, d, known] { choose(d, known); };
        addRow(r);
        ++shown;
    };
    auto isSaved = [&](const std::string& id) {
        return std::any_of(saved.begin(), saved.end(), [&](const Device& d) { return d.id == id; });
    };
    for (const auto& d : s.devices)
        add(d, isSaved(d.id), true);
    for (const auto& d : saved)
        if (std::none_of(s.devices.begin(), s.devices.end(), [&](const Device& other) { return other.id == d.id; }))
            add(d, true, false);
    if (s.devices.empty()) {
        auto& r = row();
        if (lookingLong)
            r.set("No PC found yet", "Check that AudioWire is open on your PC, or scan its QR code.",
                  Trailing::none, Icon::monitor);
        else {
            r.set("Looking for your PC", "This can take a few seconds.", Trailing::none, Icon::monitor);
            r.setBusy(true);
        }
        addRow(r);
    }
    auto& manual = row();
    manual.set("Enter the PC's address", {}, Trailing::chevron, Icon::keyboard);
    manual.onClick = [this] { open(Page::address); };
    addRow(manual);
    endCard();
    if ((shown || lookingLong) && s.connectingTo.empty()) {
        show(searchAgain_);
        searchAgain_.setBounds(x_ + width_ - 144, headingY - 10, 144, 36);
    }
    if (s.bonjourBlocked) {
        text("AudioWire isn't allowed to look for devices on your network. Turn on Local Network in iPhone Settings, "
             "or scan the QR code.",
             14, Weight::regular, Tone::warning, juce::Justification::topLeft, 10);
        place(allowNetwork_, 48);
    }
}
void MainView::layoutPcSetup(const Snapshot& s) {
    const auto active = code();
    const auto saved = paired();
    if (s.state == State::reconnecting) {
        beginCard();
        auto& r = row();
        const bool holdingSound = revertGrace_.pending() && runtime_.settings().allSound;
        r.set("Waiting for " + juce::String(s.peer.empty() ? "your iPhone" : s.peer),
              holdingSound ? "Keeping PC sound ready for a few seconds while it reconnects."
                           : "It reconnects when AudioWire is open on the iPhone.",
              Trailing::none, Icon::phone);
        r.setBusy(true);
        addRow(r);
        endCard(18);
    }
    text("Connect your iPhone", 28, Weight::bold, Tone::normal, centred, 6);
    text("Open AudioWire on your iPhone and tap Scan QR code.", 15, Weight::regular, Tone::muted, centred, 18);
    layoutNotice(s);
    beginCard();
    y_ += 22;
    const int inset = 24;
    if (active.empty()) {
        badge_.set(ui::Badge::Look::quiet, Icon::phone);
        inCard(badge_, 120);
        y_ += 12;
        text("The code has expired", 18, Weight::medium, Tone::normal, centred, 4);
        text("Each code works for two minutes, which keeps strangers out.", 14, Weight::regular, Tone::muted,
             centred, 18);
        inCard(newCode_, 54, inset);
        y_ += 22;
    } else {
        const int side = std::min(248, width_ - inset * 2);
        show(qr_);
        qr_.setBounds(x_ + (width_ - side) / 2, y_, side, side);
        y_ += side + 18;
        text("Or enter this code", 14, Weight::regular, Tone::muted, centred, 2);
        text(spacedCode(active), 40, Weight::bold, Tone::accent, centred, 10);
        show(countdown_);
        countdown_.setBounds(x_ + width_ / 2 - 90, y_, 180, 5);
        y_ += 12;
        text("New code in 0:00", 13, Weight::regular, Tone::muted, centred, 18);
        countdownText_ = texts_[textsUsed_ - 1];
    }
    endCard();
    beginCard();
    if (!saved.empty()) {
        auto& r = row();
        r.set(juce::String(saved.back().name) + " is paired", "It connects by itself. No code is needed.",
              Trailing::none, Icon::check);
        addRow(r);
    }
    const auto ip = preview_ ? preview_->address : lanAddress();
    if (!ip.empty()) {
        auto& r = row();
        const int port = preview_ ? fixedPort : runtime_.tcpPort();
        r.set("PC address: " + juce::String(ip) + (port == fixedPort ? "" : ":" + juce::String(port)),
              "Only needed if the iPhone can't scan the code or find this PC.", Trailing::none, Icon::monitor);
        addRow(r);
    }
    endCard();
}
void MainView::layoutConnected(const Snapshot& s) {
    const auto mode = preview_ ? preview_->mode : runtime_.settings().mode;
    const bool paused = phoneAudioPaused();
    badge_.set(paused ? ui::Badge::Look::quiet : ui::Badge::Look::live, phone_ ? Icon::wave : Icon::phone);
    place(badge_, 120, 8);
    text("Connected", 14, Weight::medium, Tone::accent, centred, 2);
    text(s.peer, 26, Weight::bold, Tone::normal, centred, 4);
    // A blank placeholder can measure zero lines and clip the live status.
    text("Audio", 14, Weight::regular, Tone::muted, centred, 18);
    routeText_ = texts_[textsUsed_ - 1];
    layoutNotice(s);
    if (paused)
        place(resumeAudio_, 52);
    place(mode_, 76, 10);
    text(paused ? "Finish using audio in the other app, then tap Resume audio."
         : mode == Mode::speakerphone ? "PC sound plays on the iPhone, and its microphone works on the PC."
         : mode == Mode::speaker    ? "PC sound plays on the iPhone. The iPhone microphone is off."
                                    : "The iPhone is the PC's microphone. PC sound stays on the PC.",
         13, Weight::regular, Tone::muted, centred, 18);

    auto level = [&](const juce::String& title, ui::Meter& meter) {
        x_ += 18;
        width_ -= 36;
        text(title, 13, Weight::regular, Tone::muted, juce::Justification::topLeft, 6);
        place(meter, 12, 14);
        x_ -= 18;
        width_ += 36;
    };
    beginCard();
    y_ += 16;
    if (plays(mode)) {
        x_ += 18;
        width_ -= 36;
        text("iPhone volume", 13, Weight::regular, Tone::muted, juce::Justification::topLeft, 2);
        place(volume_, 40, 12);
        x_ -= 18;
        width_ += 36;
        level("PC sound", phone_ ? outputMeter_ : inputMeter_);
    }
    if (records(mode))
        level("iPhone microphone", phone_ ? inputMeter_ : outputMeter_);
    y_ += 4;
    endCard();
    if (records(mode))
        place(mute_, 56);
    if (!phone_) {
        beginCard();
        addRow(allSound_);
        addRow(mirror_);
        addRow(sound_);
        endCard();
    }
    layoutDiagnostics(s);
    place(disconnect_, 52);
}
void MainView::layoutCode(const Snapshot& s) {
    const bool busy = !s.connectingTo.empty();
    text("Enter the code", 28, Weight::bold, Tone::normal, juce::Justification::topLeft, 6);
    text("Type the six digits shown in AudioWire on " + juce::String(chosen_.name.empty() ? "your PC" : chosen_.name) +
             ".",
         16, Weight::regular, Tone::muted, juce::Justification::topLeft, 20);
    layoutNotice(s);
    place(codeEntry_, 64, 16);
    codeEntry_.setEnabled(!busy);
    connect_.setButtonText(busy ? "Connecting" : "Connect");
    connect_.setEnabled(!busy);
    place(connect_, 56, 12);
    scan_.setEnabled(!busy);
    scan_.setStyle(Action::Style::secondary);
    place(scan_, 52, 16);
    text("No code on the PC? Click the AudioWire icon next to the Windows clock.", 14, Weight::regular, Tone::muted,
         centred, 8);
}
void MainView::layoutAddress(const Snapshot& s) {
    text("Enter the PC's address", 28, Weight::bold, Tone::normal, juce::Justification::topLeft, 6);
    text("It's at the bottom of the AudioWire window on your PC.", 16, Weight::regular, Tone::muted,
         juce::Justification::topLeft, 20);
    layoutNotice(s);
    place(address_, 54, 14);
    connect_.setButtonText("Continue");
    connect_.setEnabled(true);
    place(connect_, 56, 12);
}
void MainView::layoutDiagnostics(const Snapshot& s) {
    if (phone_) {
        const bool connected = s.state == State::connected;
        send_.setEnabled(connected && s.canSendDiagnostics && !s.sendingDiagnostics);
        send_.setButtonText(s.sendingDiagnostics ? "Sending…" : "Send diagnostics");
        place(send_, 50, 6);
        const auto note = !s.reportStatus.empty() ? juce::String(s.reportStatus)
            : !connected ? juce::String("Connect to a PC to send a report.")
            : !s.canSendDiagnostics ? juce::String("Update AudioWire on the PC to receive reports.")
            : "Send audio and network stats to " + juce::String(s.peer) + ". No recordings or pairing codes.";
        text(note, 13, Weight::regular, Tone::muted, centred, 14);
    } else if (!s.receivedAt.empty()) {
        text("iPhone diagnostics received " + juce::Time::fromISO8601(juce::String(s.receivedAt))
                 .toString(true, true, true, false),
             13, Weight::regular, Tone::muted, centred, 6);
        copyBoth_.setButtonText("Copy both reports");
        place(copyBoth_, 50);
    }
}
void MainView::layoutSettings(const Snapshot& s) {
    layoutNotice(s);
    section(phone_ ? "Name shown on your PC" : "Name shown on your iPhone");
    place(name_, 50);

    section("Sound quality");
    beginCard();
    for (auto& choice : quality_)
        addRow(*choice);
    endCard();

    section(phone_ ? "Connection and sound" : "Behavior");
    beginCard();
    if (phone_)
        for (auto* r : {&autoConnect_, &background_, &aec_, &mix_, &force44100_})
            addRow(*r);
    else
        for (auto* r : {&autoConnect_, &autostart_, &notifications_, &mirror_, &autoRevert_})
            addRow(*r);
    endCard();

    if (!phone_) {
        section("PC sound to send");
        place(capture_, 50);
    }

    section("Latency and stability");
    beginCard();
    addRow(priority_);
    endCard(8);
    beginCard();
    y_ += 14;
    x_ += 18;
    width_ -= 36;
    text("Automatic", 16, Weight::medium, Tone::normal, juce::Justification::topLeft, 2);
    reserveText_ = texts_[textsUsed_ - 1];
    text("Move right if the sound breaks up. Further left means less delay.", 13, Weight::regular, Tone::muted,
         juce::Justification::topLeft, 4);
    place(reserve_, 40, 8);
    x_ -= 18;
    width_ += 36;
    endCard();

    const auto saved = paired();
    section(phone_ ? "Paired PCs" : "Paired iPhones");
    beginCard();
    for (const auto& d : saved) {
        const bool confirm = forgetting_ == d.id;
        auto& r = row();
        r.set(d.name, confirm ? juce::String("You will need a new code to connect again.") : juce::String(d.host),
              Trailing::text, phone_ ? Icon::monitor : Icon::phone, confirm ? "Tap to confirm" : "Forget");
        r.setDanger(confirm);
        r.onClick = [this, id = d.id] {
            if (forgetting_ == id) {
                forgetting_.clear();
                runtime_.forget(id);
            } else
                forgetting_ = id;
            dirty_ = true;
        };
        addRow(r);
    }
    if (saved.empty()) {
        auto& r = row();
        r.set("None yet", {}, Trailing::none);
        addRow(r);
    }
    endCard();

    section("Details");
    beginCard();
    y_ += 14;
    x_ += 18;
    width_ -= 36;
    // Placeholder with the right number of lines; updateLive() fills it in.
    text("-\n-\n-\n-", 14, Weight::regular, Tone::muted, juce::Justification::topLeft, 12);
    statsText_ = texts_[textsUsed_ - 1];
    x_ -= 18;
    width_ += 36;
    endCard();
    layoutDiagnostics(s);
    place(copy_, 50, 16);
    beginCard();
    if (phone_)
        addRow(permission_);
    addRow(source_);
    endCard(10);
    text("AudioWire " AUDIOWIRE_VERSION, 13, Weight::regular, Tone::muted, centred, 4);
}

// ---- State -----------------------------------------------------------------------------------------------
bool MainView::phoneAudioPaused() const {
    return phone_ && (preview_ ? preview_->paused : audio_ && audio_->interrupted());
}
std::string MainView::signature(const Snapshot& s) const {
    // Everything that changes which controls are shown. Levels and counters are updated in place instead.
    std::string r = std::to_string(static_cast<int>(page_)) + '|' + std::to_string(static_cast<int>(s.state)) + '|' +
                    s.connectingTo + '|' + s.peer + '|' + s.error + '|' + localError_ + '|' + code() + '|' +
                    (s.bonjourBlocked ? '1' : '0') + (nowMs() - searchStarted_ > 12000 ? '1' : '0') +
                    std::to_string(static_cast<int>(runtime_.settings().mode));
    r += '|' + s.reportStatus + '|' + s.receivedAt + (s.canSendDiagnostics ? "Y" : "N") +
         (revertGrace_.pending() ? "G" : "");
    if (phoneAudioPaused())
        r += "|paused";
    for (const auto& d : s.devices)
        r += '|' + d.id + d.name + d.host;
    r += '#';
    for (const auto& d : paired())
        r += '|' + d.id + d.name + d.host;
    return r;
}
void MainView::updateLive(const Snapshot& s) {
    const auto own = runtime_.settings();
    const auto mode = preview_ ? preview_->mode : own.mode;
    mode_.setSelected(static_cast<int>(mode));
    if (!volume_.isMouseButtonDown())
        volume_.setValue(s.volume, juce::dontSendNotification);
    mute_.setButtonText(s.muted ? "Microphone is muted. Tap to unmute" : "Mute microphone");
    mute_.setTitle(mute_.getButtonText());
    mute_.setIcon(s.muted ? Icon::microphoneOff : Icon::microphone);
    mute_.setStyle(s.muted ? Action::Style::danger : Action::Style::secondary);
    const bool paused = phoneAudioPaused();
    inputMeter_.setLevel(paused ? 0 : s.input);
    outputMeter_.setLevel(paused ? 0 : s.output);
    badge_.advance(paused ? 0 : std::max(s.input, s.output));
    for (int i = 0; i < rows_.used; ++i)
        rows_.items[i]->advance();
    if (routeText_) {
        juce::String line;
        if (paused)
            line = "iPhone audio paused";
        else if (phone_)
            line = "Playing on " + juce::String(s.route.empty() ? "iPhone Speaker" : s.route);
        else {
            line = modeName(mode);
            if (s.battery >= 0)
                line += ", " + juce::String(static_cast<int>(s.battery)) + "% battery";
        }
        routeText_->set(line, 14, Weight::regular, paused ? Tone::warning : Tone::muted, centred);
    }
    if (!phone_) {
        const auto active = code();
        qr_.setText(active.empty() ? std::string()
                    : preview_     ? "audiowire://pair?ip=" + preview_->address + "&port=47821&code=" + active
                                   : runtime_.pairingUrl());
        countdown_.setValue(static_cast<float>(s.pairSeconds) / 120.0f);
        if (countdownText_)
            countdownText_->set("Changes in " + juce::String(s.pairSeconds / 60) + ":" +
                                    juce::String(s.pairSeconds % 60).paddedLeft('0', 2),
                                13, Weight::regular, Tone::muted, centred);
    }
    if (reserveText_) {
        const int ms = static_cast<int>(reserve_.getValue());
        reserveText_->set(ms == 0 ? juce::String("Automatic") : juce::String(ms) + " ms reserve", 16,
                          Weight::medium, Tone::normal, juce::Justification::topLeft);
    }
    if (statsText_) {
        const bool live = s.state == State::connected;
        statsText_->set("Connection round trip: " +
                            (live && s.latencyMs > 0 ? juce::String(static_cast<int>(s.latencyMs)) + " ms"
                                                     : juce::String("not connected")) +
                            "\nAudio reserve: " + juce::String(s.bufferMs) + " ms\nAudio received: " +
                            juce::String(static_cast<juce::int64>(s.packets)) + " packets, " +
                            juce::String(static_cast<juce::int64>(s.lost)) + " lost\n" +
                            (phone_ ? "PCs found: " + juce::String(static_cast<int>(s.devices.size()))
                                    : juce::String(s.micAvailable ? "PC microphone: ready"
                                                                  : "PC microphone: driver needed, speaker mode works")),
                        14, Weight::regular, Tone::muted, juce::Justification::topLeft);
    }
}
void MainView::updateInsets() {
    auto* peer = phone_ ? getPeer() : nullptr;
    if (!peer)
        return;
    const auto i = screenInsets(peer->getNativeHandle());
    if (i.top == insets_.top && i.bottom == insets_.bottom && i.left == insets_.left && i.right == insets_.right)
        return;
    insets_ = i;
    resized();
    repaint();
}
void MainView::parentHierarchyChanged() {
    updateInsets();
}
void MainView::timerCallback() {
    updateInsets();
    const bool dark = juce::Desktop::getInstance().isDarkModeActive();
    if (dark != dark_) {
        dark_ = dark;
        applyTheme(dark);
    }
    auto s = runtime_.snapshot();
    if (attempting_ && s.connectingTo.empty()) {
        attempting_ = false;
        if (s.state == State::connected) {
            codeEntry_.clear();
            address_.clear();
            open(Page::home);
        } else if (!s.error.empty()) {
            codeEntry_.clear();
            // A paired PC that no longer knows this phone needs a code, so go straight to it.
            const bool needsCode =
                !attemptHadCode_ && juce::String(s.error).containsIgnoreCase("code") && page_ != Page::code;
            if (needsCode)
                open(Page::code);
            if (page_ == Page::code)
                codeEntry_.focus();
        }
    }
    if (s.state == State::connected && !connectedBefore_ && (page_ == Page::code || page_ == Page::address))
        open(Page::home);
    if (!phone_) {
        const bool connected = s.state == State::connected;
        // While someone is looking at the window, replace an expired code a few times so the QR code stays
        // usable. Wrong guesses stop this: a new code then needs a click.
        if (!connected && isShowing() && page_ == Page::home && s.triesLeft == 5 && renewals_ < 4 &&
            runtime_.pairingCode().empty()) {
            ++renewals_;
            runtime_.pairNew();
        }
        if (revertGrace_.update(s.state, runtime_.settings().autoRevert, RevertGrace::Clock::now()) && audio_) {
            audio_->useAsDefault(false);
            allSound_.setToggleState(false, juce::dontSendNotification);
            auto settings = runtime_.settings();
            if (settings.allSound) {
                settings.allSound = false;
                runtime_.updateSettings(settings);
            }
        }
        if (connectedBefore_ && !connected)
            renewals_ = 0;
        s = runtime_.snapshot();
    }
    connectedBefore_ = s.state == State::connected;
    if (dirty_ || signature(s) != signature_)
        refresh();
    else
        updateLive(s);
}
bool MainView::setAllSound(bool enabled) {
    if (!audio_)
        return false;
    const bool applied = audio_->useAsDefault(enabled) && enabled;
    if (!applied)
        revertGrace_.cancel();
    allSound_.setToggleState(applied, juce::dontSendNotification);
    if (enabled && !applied) {
        localError_ = audio_->status();
        dirty_ = true;
    } else if (applied) {
        localError_.clear();
        dirty_ = true;
    }
    auto s = runtime_.settings();
    s.allSound = applied;
    runtime_.updateSettings(s);
    return applied;
}
void MainView::showPairing() {
    renewals_ = 0;
    if (page_ != Page::settings)
        open(Page::home);
}

// ---- Actions ---------------------------------------------------------------------------------------------
void MainView::scan() {
    auto* peer = getPeer();
    if (!peer)
        return;
    const auto safe = juce::Component::SafePointer<MainView>(this);
    scanPairingCode(peer->getNativeHandle(), [safe](std::string link) {
        if (safe)
            safe->handlePairLink(link);
    });
}
void MainView::choose(const Device& d, bool known) {
    chosen_ = d;
    runtime_.reportError("");
    if (!known) {
        codeEntry_.clear();
        open(Page::code);
        refresh();
        codeEntry_.focus();
        return;
    }
    attempting_ = true;
    attemptHadCode_ = false;
    runtime_.connect(d, "");
}
void MainView::submitCode() {
    if (attempting_)
        return;
    const auto code = codeEntry_.code();
    if (code.length() != 6) {
        localError_ = "Enter all six digits of the code.";
        dirty_ = true;
        return;
    }
    localError_.clear();
    attempting_ = attemptHadCode_ = true;
    runtime_.connect(chosen_, code.toStdString());
}
void MainView::submitAddress() {
    const auto entered = address_.getText().trim();
    if (entered.startsWithIgnoreCase("audiowire://")) {
        handlePairLink(entered);
        return;
    }
    // The port is optional because AudioWire normally uses the same one.
    const int colon = entered.lastIndexOfChar(':');
    const auto host = colon < 0 ? entered : entered.substring(0, colon);
    const auto portText = colon < 0 ? juce::String(fixedPort) : entered.substring(colon + 1);
    const int port = portText.getIntValue();
    if (host.isEmpty() || host.containsAnyOf(" /") || !portText.containsOnly("0123456789") || port < 1 ||
        port > 65535) {
        localError_ = "Enter the address exactly as your PC shows it, for example 192.168.1.20.";
        dirty_ = true;
        return;
    }
    chosen_ = {"", "", host.toStdString(), static_cast<uint16_t>(port)};
    runtime_.reportError("");
    codeEntry_.clear();
    open(Page::code);
    refresh();
    codeEntry_.focus();
}
void MainView::handlePairLink(const juce::String& link) {
    if (!phone_) {
        runtime_.pairNew();
        showPairing();
        return;
    }
    const juce::URL u(link);
    if (!u.getScheme().equalsIgnoreCase("audiowire"))
        return;
    const auto names = u.getParameterNames(), values = u.getParameterValues();
    auto value = [&](const char* key) {
        const int i = names.indexOf(key);
        return i >= 0 ? values[i] : juce::String();
    };
    const auto ip = value("ip"), code = value("code");
    const int port = value("port").getIntValue();
    open(Page::home);
    if (ip.isEmpty() || port < 1 || port > 65535 || code.length() != 6 || !code.containsOnly("0123456789")) {
        localError_ = "That code is incomplete. Show a new one on your PC and scan it again.";
        return;
    }
    chosen_ = {"", "", ip.toStdString(), static_cast<uint16_t>(port)};
    for (const auto& d : runtime_.snapshot().devices)
        if (d.host == chosen_.host && d.port == chosen_.port)
            chosen_.name = d.name;
    attempting_ = attemptHadCode_ = true;
    runtime_.connect(chosen_, code.toStdString());
}
void MainView::loadSettings() {
    const auto s = runtime_.settings();
    loading_ = true;
    name_.setText(s.name, false);
    for (size_t i = 0; i < quality_.size(); ++i)
        quality_[i]->setToggleState(qualities[i].value == s.quality, juce::dontSendNotification);
    auto set = [](Row& r, bool on) { r.setToggleState(on, juce::dontSendNotification); };
    set(autoConnect_, s.autoConnect);
    set(priority_, s.voicePriority);
    set(background_, s.audio.background);
    set(aec_, s.audio.aec);
    set(mix_, s.audio.mix);
    set(force44100_, s.audio.force44100);
    set(autostart_, s.autostart);
    set(notifications_, s.notifications);
    set(mirror_, s.audio.mirror);
    set(autoRevert_, s.autoRevert);
    set(allSound_, s.allSound);
    reserve_.setValue(s.bufferMs, juce::dontSendNotification);
    int selected = 1;
    for (int i = 0; i < capture_.getNumItems(); ++i)
        if (!s.audio.captureDevice.empty() && capture_.getItemText(i).toStdString() == s.audio.captureDevice)
            selected = capture_.getItemId(i);
    capture_.setSelectedId(selected, juce::dontSendNotification);
    loading_ = false;
}
void MainView::saveSettings() {
    if (loading_)
        return;
    auto s = runtime_.settings();
    const auto oldName = s.name;
    const auto name = displayName(name_.getText().trim().toStdString());
    if (!name.empty())
        s.name = name;
    for (size_t i = 0; i < quality_.size(); ++i)
        if (quality_[i]->getToggleState())
            s.quality = qualities[i].value;
    s.bufferMs = static_cast<int>(reserve_.getValue());
    s.audio.mix = mix_.getToggleState();
    s.audio.aec = aec_.getToggleState();
    s.audio.background = background_.getToggleState();
    s.audio.force44100 = force44100_.getToggleState();
    s.audio.mirror = mirror_.getToggleState();
    s.autostart = autostart_.getToggleState();
    s.notifications = notifications_.getToggleState();
    s.autoRevert = autoRevert_.getToggleState();
    s.autoConnect = autoConnect_.getToggleState();
    s.voicePriority = priority_.getToggleState();
    s.audio.captureDevice = capture_.getSelectedId() > 1 ? capture_.getText().toStdString() : "";
    try {
        runtime_.updateSettings(s);
        if (s.name != oldName)
            runtime_.setControl({ControlKind::rename, 0, s.name});
        if (!phone_)
            setAutostart(s.autostart);
    } catch (const std::exception& e) {
        localError_ = e.what();
        dirty_ = true;
    }
}

// ---- Screenshots -----------------------------------------------------------------------------------------
int renderUi(const juce::File& directory) {
    if (directory.createDirectory().failed())
        return 1;
    Settings settings;
    settings.id = randomId();
    settings.name = "AudioWire preview";
    settings.autoConnect = false;
    using Page = MainView::Page;
    struct Shot {
        const char* name;
        Page page;
        MainView::Preview state;
    };
    const Device pc{"00112233445566aa", "Living room PC", "192.168.1.20", fixedPort},
        phone{"00112233445566bb", "My iPhone", "192.168.1.31", 0};
    auto state = [](auto change) {
        MainView::Preview p;
        change(p);
        return p;
    };
    auto connected = [&](const Device& peer) {
        return state([&](auto& p) {
            p.snapshot.state = State::connected;
            p.snapshot.peer = peer.name;
            p.snapshot.battery = 82;
            p.snapshot.input = 0.12f;
            p.snapshot.output = 0.35f;
            p.snapshot.latencyMs = 6;
            p.snapshot.packets = 48210;
            p.snapshot.micAvailable = true;
            p.snapshot.canSendDiagnostics = peer.id == pc.id;
            if (peer.id == phone.id)
                p.snapshot.receivedAt = "2026-12-30T14:30:00.000Z";
            p.paired = {peer};
        });
    };
    auto muted = connected(pc);
    auto paused = connected(pc);
    paused.paused = true;
    muted.snapshot.muted = true;
    muted.snapshot.input = 0;
    auto speakerOnly = connected(pc);
    speakerOnly.mode = Mode::speaker;
    speakerOnly.snapshot.error =
        "Your PC needs the AudioWire audio driver for microphone mode. Speaker mode still works.";
    const std::vector<Shot> phoneShots{
        {"searching", Page::home, state([](auto& p) { p.snapshot.state = State::discovering; })},
        {"found", Page::home, state([&](auto& p) { p.snapshot.devices = {pc}; })},
        {"blocked", Page::home, state([&](auto& p) {
             p.snapshot.bonjourBlocked = true;
             p.snapshot.error = "Couldn't reach your PC. Check that AudioWire is open on it and that your iPhone "
                                "is on your home Wi-Fi.";
             p.paired = {pc};
         })},
        {"connecting", Page::home, state([&](auto& p) {
             p.snapshot.connectingTo = pc.name;
             p.snapshot.devices = {pc};
         })},
        {"reconnecting", Page::home, state([&](auto& p) {
             p.snapshot.state = State::reconnecting;
             p.snapshot.peer = pc.name;
             p.paired = {pc};
         })},
        {"code", Page::code, state([&](auto& p) { p.snapshot.devices = {pc}; })},
        {"address", Page::address, state([](auto&) {})},
        {"connected", Page::home, connected(pc)},
        {"paused", Page::home, paused},
        {"muted", Page::home, muted},
        {"speaker-only", Page::home, speakerOnly},
        {"settings", Page::settings, connected(pc)},
    };
    const std::vector<Shot> pcShots{
        {"pair", Page::home, state([](auto& p) {
             p.code = "482917";
             p.address = "192.168.1.20";
             p.snapshot.pairSeconds = 84;
         })},
        {"expired", Page::home, state([&](auto& p) {
             p.address = "192.168.1.20";
             p.paired = {phone};
         })},
        {"connected", Page::home, connected(phone)},
        {"settings", Page::settings, connected(phone)},
    };
    auto save = [&](MainView& view, const juce::String& name) {
        const auto image = view.createComponentSnapshot(view.getLocalBounds(), true, 2.0f);
        juce::FileOutputStream out(directory.getChildFile(name + ".png"));
        if (!out.openedOk())
            return false;
        out.setPosition(0);
        out.truncate();
        return juce::PNGImageFormat().writeImageToStream(image, out);
    };
    for (const bool isPhone : {true, false}) {
        Runtime runtime(isPhone ? Role::phone : Role::pc, settings, false);
        MainView view(runtime, nullptr, isPhone);
        for (const auto& shot : isPhone ? phoneShots : pcShots)
            for (const bool dark : {false, true}) {
                const bool tall = shot.page == Page::settings;
                view.setSize(isPhone ? 390 : 480, tall ? 1900 : isPhone ? 797 : 780);
                view.preview(shot.state, shot.page, dark);
                if (!save(view, juce::String(isPhone ? "phone-" : "windows-") + shot.name + (dark ? "-dark" : "")))
                    return 1;
            }
    }
    return 0;
}
} // namespace aw
