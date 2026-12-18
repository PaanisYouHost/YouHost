#include "youtakeover/YouTakeoverApplication.h"

#include "engine/Takeover.h"
#include "ui/Theme.h"
#include "ui/YouHostLookAndFeel.h"
#include "youtakeover/LicenceHook.h"
#include "youtakeover/YouTakeoverHelp.h"

namespace youtakeover
{
namespace
{

class HelpWindow : public juce::DocumentWindow
{
public:
    HelpWindow()
        : juce::DocumentWindow("YouTakeover help", youhost::theme::panel, juce::DocumentWindow::closeButton)
    {
        auto text = std::make_unique<juce::TextEditor>();
        text->setMultiLine(true);
        text->setReadOnly(true);
        text->setScrollbarsShown(true);
        text->setCaretVisible(false);
        text->setColour(juce::TextEditor::backgroundColourId, youhost::theme::background);
        text->setColour(juce::TextEditor::textColourId, youhost::theme::text);
        text->setFont(juce::Font(juce::FontOptions(15.0f)));
        text->setText(juce::String::fromUTF8(kYouTakeoverHelp));
        setUsingNativeTitleBar(true);
        setContentOwned(text.release(), true);
        centreWithSize(640, 720);
        setResizable(true, false);
        setVisible(true);
    }

    void closeButtonPressed() override
    {
        setVisible(false);
    }
};

class MainContent : public juce::Component
{
public:
    MainContent()
    {
        power_.setColour(juce::TextButton::buttonColourId, youhost::theme::buttonOn);
        power_.setColour(juce::TextButton::textColourOffId, youhost::theme::text);
        power_.onClick = [this] { toggle(); };
        help_.onClick = [this]
        {
            if (helpWindow_ == nullptr)
                helpWindow_ = std::make_unique<HelpWindow>();
            helpWindow_->setVisible(true);
            helpWindow_->toFront(true);
        };
        allow_.onClick = [] { youhost::takeoverMenuActivated("pick-app"); };
        addAndMakeVisible(power_);
        addAndMakeVisible(help_);
        addAndMakeVisible(allow_);
        setSize(720, 640);
        refresh();
    }

    void refresh()
    {
        const bool on = youhost::takeoverIsActive();
        power_.setButtonText(on ? "OFF" : "ON");
        allow_.setEnabled(on);
        repaint();
    }

    void paint(juce::Graphics& graphics) override
    {
        graphics.fillAll(youhost::theme::background);
        auto area = getLocalBounds().reduced(28, 24);
        graphics.setColour(youhost::theme::text);
        graphics.setFont(juce::Font(juce::FontOptions(28.0f).withStyle("Bold")));
        const auto version = juce::JUCEApplication::getInstance() != nullptr
                                 ? juce::JUCEApplication::getInstance()->getApplicationVersion()
                                 : juce::String("1.0.2");
        graphics.drawText("YouTakeover " + version, area.removeFromTop(36), juce::Justification::centredLeft, false);
        area.removeFromTop(8);
        graphics.setColour(youhost::theme::dim);
        graphics.setFont(juce::Font(juce::FontOptions(15.0f)));
        graphics.drawFittedText(juce::String(youhost::takeoverExplain("YouTakeover")),
                                area.removeFromTop(340),
                                juce::Justification::topLeft,
                                16);
        area.removeFromTop(8);
        graphics.setColour(note_.isEmpty() ? youhost::theme::fainter : youhost::theme::text);
        graphics.drawFittedText(note_.isEmpty() ? juce::String("Nothing changes until ON and the administrator password.")
                                                : note_,
                                area.removeFromTop(72),
                                juce::Justification::topLeft,
                                4);
    }

    void resized() override
    {
        auto row = getLocalBounds().reduced(28).removeFromBottom(64);
        help_.setBounds(row.removeFromRight(120).reduced(0, 8));
        row.removeFromRight(12);
        allow_.setBounds(row.removeFromRight(220).reduced(0, 8));
        row.removeFromRight(12);
        power_.setBounds(row.reduced(0, 4));
    }

private:
    void toggle()
    {
        if (youhost::takeoverIsActive())
        {
            youhost::releaseTakeover();
            note_ = "The Mac is back to how it was. Bluetooth was left on.";
            refresh();
            return;
        }
        power_.setEnabled(false);
        note_ = juce::String(juce::CharPointer_UTF8("Waiting for the administrator password…"));
        repaint();
        youhost::TakeoverOptions options;
        options.keepApp = "YouTakeover";
        options.statusTitle = "YouTakeover";
        const auto result = youhost::engageTakeover(options);
        note_ = juce::String(result.note);
        power_.setEnabled(true);
        refresh();
    }

    juce::TextButton power_ { "ON" };
    juce::TextButton help_ { "Help" };
    juce::TextButton allow_ { juce::String(juce::CharPointer_UTF8("Allow an app…")) };
    juce::String note_;
    std::unique_ptr<HelpWindow> helpWindow_;
};

} // namespace

class YouTakeoverApplication::Window : public juce::DocumentWindow
{
public:
    Window()
        : juce::DocumentWindow("YouTakeover "
                                  + (juce::JUCEApplication::getInstance() != nullptr
                                         ? juce::JUCEApplication::getInstance()->getApplicationVersion()
                                         : juce::String("1.0.2")),
                              youhost::theme::background,
                              juce::DocumentWindow::allButtons)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(new MainContent(), true);
        centreWithSize(720, 680);
        setResizable(true, false);
        setResizeLimits(640, 560, 1200, 1000);
        setVisible(true);
    }

    void closeButtonPressed() override
    {
        juce::JUCEApplication::getInstance()->systemRequestedQuit();
    }
};

YouTakeoverApplication::YouTakeoverApplication() = default;

YouTakeoverApplication::~YouTakeoverApplication() = default;

const juce::String YouTakeoverApplication::getApplicationName()
{
    return "YouTakeover";
}

const juce::String YouTakeoverApplication::getApplicationVersion()
{
#ifdef YOUTAKEOVER_VERSION
    return YOUTAKEOVER_VERSION;
#else
    return "1.0.2";
#endif
}

bool YouTakeoverApplication::moreThanOneInstanceAllowed()
{
    return false;
}

void YouTakeoverApplication::initialise(const juce::String&)
{
    if (! licenceAllowsUse())
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                               "YouTakeover",
                                               "This copy is not licensed.");
        quit();
        return;
    }
    lookAndFeel_ = std::make_unique<youhost::YouHostLookAndFeel>();
    juce::LookAndFeel::setDefaultLookAndFeel(lookAndFeel_.get());
    youhost::restoreTakeoverIfAbandoned();
    window_ = std::make_unique<Window>();
}

void YouTakeoverApplication::shutdown()
{
    youhost::releaseTakeover();
    window_.reset();
    juce::LookAndFeel::setDefaultLookAndFeel(nullptr);
    lookAndFeel_.reset();
}

void YouTakeoverApplication::systemRequestedQuit()
{
    quit();
}

} // namespace youtakeover
