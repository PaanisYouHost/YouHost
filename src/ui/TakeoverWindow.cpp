#include "TakeoverWindow.h"

#include "Theme.h"
#include "WindowMemory.h"
#include "engine/Takeover.h"

namespace youhost
{
namespace
{

constexpr int kWidth = 560;
constexpr int kHeight = 460;

} // namespace

class TakeoverWindow::Content : public juce::Component
{
public:
    Content(AudioEngine& engine, std::function<void()> onClose)
        : engine_(engine),
          onClose_(std::move(onClose))
    {
        takeButton_.onClick = [this] { engage(); };
        restoreButton_.onClick = [this] { restore(); };
        closeButton_.onClick = [this]
        {
            if (onClose_ != nullptr)
                onClose_();
        };
        addAndMakeVisible(takeButton_);
        addAndMakeVisible(restoreButton_);
        addAndMakeVisible(closeButton_);
        setSize(kWidth, kHeight - 28);
        refresh();
    }

    void refresh()
    {
        const bool on = takeoverIsActive();
        takeButton_.setEnabled(! on);
        takeButton_.setButtonText(on ? "Take over is on" : "Take over");
        restoreButton_.setEnabled(on);
        repaint();
    }

    void paint(juce::Graphics& graphics) override
    {
        graphics.fillAll(theme::background);
        auto area = getLocalBounds().reduced(18, 16);
        graphics.setColour(theme::text);
        graphics.setFont(juce::Font(juce::FontOptions(20.0f).withStyle("Bold")));
        graphics.drawText(kTakeoverTitle, area.removeFromTop(28), juce::Justification::centredLeft, false);
        area.removeFromTop(6);
        graphics.setColour(theme::dim);
        graphics.setFont(juce::Font(juce::FontOptions(14.0f)));
        graphics.drawFittedText(kTakeoverBody, area.removeFromTop(220), juce::Justification::topLeft, 12);
        area.removeFromTop(8);
        graphics.setColour(note_.isEmpty() ? theme::fainter : theme::text);
        graphics.drawFittedText(note_.isEmpty() ? juce::String("Shortcut: ") + kTakeoverShortcut : note_,
                                area.removeFromTop(64),
                                juce::Justification::topLeft,
                                4);
    }

    void resized() override
    {
        auto row = getLocalBounds().reduced(18).removeFromBottom(36);
        closeButton_.setBounds(row.removeFromRight(96));
        row.removeFromRight(8);
        restoreButton_.setBounds(row.removeFromRight(110));
        row.removeFromRight(8);
        takeButton_.setBounds(row.removeFromLeft(160));
    }

private:
    void engage()
    {
        takeButton_.setEnabled(false);
        note_ = "Waiting for permission…";
        repaint();
        const auto selected = engine_.cardMenuName().toStdString();
        const auto result = engageTakeover(selected);
        note_ = juce::String(result.note);
        refresh();
    }

    void restore()
    {
        releaseTakeover();
        note_ = "The Mac is back to how it was. Bluetooth was left on.";
        refresh();
    }

    AudioEngine& engine_;
    std::function<void()> onClose_;
    juce::TextButton takeButton_ { "Take over" };
    juce::TextButton restoreButton_ { "Restore" };
    juce::TextButton closeButton_ { "Close" };
    juce::String note_;
};

TakeoverWindow::TakeoverWindow(AudioEngine& engine, AppSettings& settings)
    : juce::DocumentWindow(kTakeoverTitle, theme::panel, juce::DocumentWindow::closeButton),
      settings_(settings)
{
    auto content = std::make_unique<Content>(engine, [this] { closeButtonPressed(); });
    content_ = content.get();
    setUsingNativeTitleBar(true);
    setContentOwned(content.release(), true);
    prepareRememberedWindow(*this, settings_, "windowTakeover", kWidth, kHeight, 480, 420);
    setVisible(false);
}

TakeoverWindow::~TakeoverWindow()
{
    saveRememberedWindow(*this, settings_, "windowTakeover", kWidth, kHeight);
}

void TakeoverWindow::showOffer()
{
    setVisible(true);
    if (content_ != nullptr)
        content_->refresh();
    toFront(true);
}

void TakeoverWindow::toggle()
{
    setVisible(! isVisible());
    if (isVisible())
    {
        if (content_ != nullptr)
            content_->refresh();
        toFront(true);
    }
}

void TakeoverWindow::closeButtonPressed()
{
    saveRememberedWindow(*this, settings_, "windowTakeover", kWidth, kHeight);
    setVisible(false);
}

} // namespace youhost
