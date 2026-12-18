#include "MainComponent.h"
#include "ChannelMenu.h"
#include "Theme.h"
#include "WindowMemory.h"
#include "engine/HostLimits.h"
#include "engine/WindowCatalog.h"
#include "engine/LatencyCard.h"
#include "engine/LatencyMath.h"
#include "engine/MeterScale.h"
#include "engine/SessionFiles.h"
#include "engine/DeviceWatch.h"
#include "engine/RecordLock.h"
#include "engine/RecordStart.h"
#include "engine/HostLog.h"
#include "engine/ChannelSelect.h"
#include "engine/AudioSetupMenus.h"
#include "engine/SessionChannels.h"
#include "engine/SessionNames.h"
#include "engine/QuitPolicy.h"
#include "engine/Shortcuts.h"
#include "engine/StatusLine.h"
#include "engine/VersionLabel.h"
#include "engine/SyncLost.h"
#include "ui/ToolKeyBind.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <vector>

namespace youhost
{

void showSessionRateNotice(AudioEngine& engine)
{
    const auto notice = engine.takeSessionRateNotice();
    if (notice.isEmpty())
        return;
    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon,
                                           "Sample rate",
                                           notice);
}

// Save = 1, Save As = 2, Don't Save = 3, Cancel = 0.
void showUnsavedChoice(std::function<void(int result)> callback)
{
    auto* window = new juce::AlertWindow("Save changes?",
                                         "This session has unsaved changes.",
                                         juce::MessageBoxIconType::WarningIcon);
    window->addButton("Save", 1);
    window->addButton("Save As", 2);
    window->addButton("Don't Save", 3);
    window->addButton("Cancel", 0);
    window->enterModalState(true, juce::ModalCallbackFunction::create(std::move(callback)), true);
}

namespace
{

int referenceIdFor(int db)
{
    if (db == -14)
        return 1;
    if (db == -18)
        return 2;
    return 3;
}

int referenceDbFor(int id)
{
    if (id == 1)
        return -14;
    if (id == 2)
        return -18;
    return kDefaultRmsReferenceDb;
}

void showTransportResult(const juce::String& problem, std::function<void()> openSetup = {})
{
    if (problem.isEmpty())
        return;
    if (problem == juce::String(kOfflineRecordNotice))
    {
        juce::AlertWindow::showOkCancelBox(
            juce::MessageBoxIconType::WarningIcon,
            "Recording did not start",
            problem,
            "Audio setup",
            "Close",
            nullptr,
            juce::ModalCallbackFunction::create([openSetup](int result)
            {
                if (result == 1 && openSetup != nullptr)
                    openSetup();
            }));
        return;
    }
    const auto title = problem.contains("locked") ? juce::String("Recording is locked")
                       : (problem.contains("Playback") || problem.contains("Nothing recorded")) ? juce::String("Playback")
                                                                                                : juce::String("Recording did not start");
    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, title, problem);
}

void showRadio(juce::TextButton& rms, juce::TextButton& peak, bool showPeak)
{
    rms.setToggleState(! showPeak, juce::dontSendNotification);
    peak.setToggleState(showPeak, juce::dontSendNotification);
}

void quiet(juce::Button& button)
{
    button.setMouseClickGrabsKeyboardFocus(false);
    button.setWantsKeyboardFocus(false);
}

class FloatWindow : public juce::DocumentWindow
{
public:
    FloatWindow(const juce::String& title,
                juce::Component& content,
                AppSettings& settings,
                const juce::String& key,
                int width,
                int height,
                int minWidth,
                int minHeight)
        : juce::DocumentWindow(title, theme::panel, juce::DocumentWindow::closeButton),
          settings_(settings),
          key_(key),
          content_(content)
    {
        setUsingNativeTitleBar(true);
        viewport_.setViewedComponent(&content_, false);
        viewport_.setScrollBarsShown(true, true);
        viewport_.setScrollBarThickness(14);
        setContentNonOwned(&viewport_, false);
        const auto border = getContentComponentBorder();
        int chromeHeight = border.getTopAndBottom();
        if (isUsingNativeTitleBar() && border.getTop() < 22)
            chromeHeight += 28;
        fitWidth_ = width + border.getLeftAndRight();
        fitHeight_ = height + chromeHeight + 8;
        prepareRememberedWindow(*this, settings_, key_, fitWidth_, fitHeight_, minWidth, minHeight);
        setVisible(false);
        layoutContent();
    }

    ~FloatWindow() override
    {
        viewport_.setViewedComponent(nullptr, false);
        setContentNonOwned(nullptr, false);
        saveRememberedWindow(*this, settings_, key_, fitWidth_, fitHeight_);
    }

    void closeButtonPressed() override
    {
        saveRememberedWindow(*this, settings_, key_, fitWidth_, fitHeight_);
        setVisible(false);
    }

    void resized() override
    {
        juce::DocumentWindow::resized();
        layoutContent();
    }

private:
    void layoutContent()
    {
        const int viewWidth = std::max(1, viewport_.getWidth());
        const int viewHeight = std::max(1, viewport_.getHeight());
        const int bar = std::max(8, viewport_.getScrollBarThickness());
        int contentWidth = std::max(kLatencyMinContentWidth, viewWidth);
        if (layoutLatencyCard(contentWidth).contentHeight > viewHeight)
            contentWidth = std::max(kLatencyMinContentWidth, viewWidth - bar);
        const int contentHeight = layoutLatencyCard(contentWidth).contentHeight;
        content_.setSize(contentWidth, contentHeight);
    }

    AppSettings& settings_;
    juce::String key_;
    juce::Component& content_;
    juce::Viewport viewport_;
    int fitWidth_ = 0;
    int fitHeight_ = 0;
};

class AudioSetupForm : public juce::Component,
                       private juce::Timer
{
public:
    explicit AudioSetupForm(AudioEngine& engine)
        : engine_(engine)
    {
        const char* ids[] = { "youhost-audio-card", "youhost-sample-rate", "youhost-bit-depth", "youhost-buffer" };
        const auto initial = audioSetupMenus({}, "", true, 48000.0, 24, kNewSessionBufferSamples);
        for (std::size_t index = 0; index < labels_.size(); ++index)
        {
            labels_[index].setText(initial[index].label, juce::dontSendNotification);
            labels_[index].setJustificationType(juce::Justification::centredRight);
            boxes_[index].setComponentID(ids[index]);
            addAndMakeVisible(labels_[index]);
            addAndMakeVisible(boxes_[index]);
            if (index > 0)
                fillBox(boxes_[index], initial[index]);
        }
        boxes_[0].onChange = [this] { cardChanged(); };
        boxes_[1].onChange = [this] { rateChanged(); };
        boxes_[2].onChange = [this] { bitsChanged(); };
        boxes_[3].onChange = [this] { bufferChanged(); };
        reload();
        startTimerHz(4);
    }

    ~AudioSetupForm() override
    {
        stopTimer();
    }

    void resized() override
    {
        auto area = getLocalBounds();
        const int labelWidth = 130;
        for (std::size_t index = 0; index < labels_.size(); ++index)
        {
            auto row = area.removeFromTop(audioSetupRowHeight());
            labels_[index].setBounds(row.removeFromLeft(labelWidth));
            row.removeFromLeft(8);
            boxes_[index].setBounds(row);
            if (index + 1 < labels_.size())
                area.removeFromTop(audioSetupRowGap());
        }
    }

private:
    void fillBox(juce::ComboBox& box, const AudioSetupMenu& menu)
    {
        box.clear(juce::dontSendNotification);
        for (const auto& choice : menu.choices)
        {
            if (choice.heading)
                box.addSectionHeading(juce::String(choice.text));
            else
                box.addItem(juce::String(choice.text), choice.id);
        }
        if (menu.selectedId > 0)
            box.setSelectedId(menu.selectedId, juce::dontSendNotification);
    }

    void reload()
    {
        const auto devices = engine_.connectedDevices();
        const bool offline = engine_.offlineTemplate();
        const auto menus = audioSetupMenus(devices,
                                            engine_.cardMenuName().toStdString(),
                                            offline,
                                            engine_.preferredSampleRate(),
                                            engine_.wavBitDepth(),
                                            engine_.preferredBuffer());
        std::string signature;
        cardRaws_.clear();
        for (const auto& choice : menus[0].choices)
        {
            signature += choice.text;
            signature += "\n";
            if (! choice.heading)
                cardRaws_[choice.id] = choice.raw;
        }
        applying_ = true;
        if (signature != cardSignature_)
        {
            cardSignature_ = signature;
            fillBox(boxes_[0], menus[0]);
        }
        else if (menus[0].selectedId > 0 && boxes_[0].getSelectedId() != menus[0].selectedId)
            boxes_[0].setSelectedId(menus[0].selectedId, juce::dontSendNotification);
        for (std::size_t index = 1; index < boxes_.size(); ++index)
        {
            const int selected = menus[index].selectedId;
            if (selected > 0 && boxes_[index].getSelectedId() != selected)
                boxes_[index].setSelectedId(selected, juce::dontSendNotification);
        }
        applying_ = false;

        const bool rateOk = recordActionAllowed(RecordDisrupt::changeRate, engine_.isRecording(), engine_.recordLockArmed());
        const bool bufferOk = recordActionAllowed(RecordDisrupt::changeBuffer, engine_.isRecording(), engine_.recordLockArmed());
        boxes_[1].setEnabled(rateOk);
        boxes_[3].setEnabled(bufferOk);
    }

    void timerCallback() override
    {
        reload();
    }

    void cardChanged()
    {
        if (applying_)
            return;
        const int selected = boxes_[0].getSelectedId();
        const auto blocked = deviceSwitchBlockedReason(engine_.isRecording(), engine_.recordLockArmed());
        if (! blocked.empty())
        {
            applying_ = true;
            reload();
            applying_ = false;
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                   "Recording is locked",
                                                   juce::String(blocked));
            return;
        }
        if (selected == kOfflineDeviceItemId)
        {
            engine_.setOfflineTemplate(true);
            return;
        }
        const auto raw = cardRaws_[selected];
        if (raw.empty())
            return;
        engine_.noteUserChoseDevice(juce::String(raw));
        if (engine_.offlineTemplate())
            engine_.setOfflineTemplate(false);
        engine_.openNamedDevice(juce::String(raw));
    }

    void rateChanged()
    {
        if (applying_ || boxes_[1].getSelectedId() <= 0)
            return;
        engine_.setPreferredSampleRate(static_cast<double>(boxes_[1].getSelectedId()));
    }

    void bitsChanged()
    {
        if (applying_ || boxes_[2].getSelectedId() <= 0)
            return;
        engine_.setWavBitDepth(boxes_[2].getSelectedId(), true);
    }

    void bufferChanged()
    {
        if (applying_ || boxes_[3].getSelectedId() <= 0)
            return;
        engine_.setPreferredBuffer(boxes_[3].getSelectedId());
    }

    AudioEngine& engine_;
    std::array<juce::Label, 4> labels_;
    std::array<juce::ComboBox, 4> boxes_;
    std::map<int, std::string> cardRaws_;
    std::string cardSignature_;
    bool applying_ = false;
};

class SetupWindow : public juce::DocumentWindow
{
public:
    SetupWindow(AudioEngine& engine, AppSettings& settings)
        : juce::DocumentWindow("Audio setup", theme::background, juce::DocumentWindow::closeButton),
          settings_(settings),
          content_(engine)
    {
        setUsingNativeTitleBar(true);
        setContentNonOwned(&content_, false);
        prepareRememberedWindow(*this, settings_, "windowSetup", setupWindowWidth(), setupWindowHeight(), 560, setupWindowHeight());
        setVisible(false);
    }

    ~SetupWindow() override
    {
        saveRememberedWindow(*this, settings_, "windowSetup", setupWindowWidth(), setupWindowHeight());
    }

    void closeButtonPressed() override
    {
        saveRememberedWindow(*this, settings_, "windowSetup", setupWindowWidth(), setupWindowHeight());
        setVisible(false);
    }

private:
    class Content : public juce::Component,
                    private juce::Timer
    {
    public:
        explicit Content(AudioEngine& engine)
            : engine_(engine),
              audioSetup_(engine)
        {
            addAndMakeVisible(audioSetup_);
            addAndMakeVisible(showHidden_);
            addAndMakeVisible(note_);
            showHidden_.setComponentID("youhost-show-hidden-channels");
            showHidden_.setClickingTogglesState(true);
            quiet(showHidden_);
            note_.setJustificationType(juce::Justification::centredLeft);
            note_.setColour(juce::Label::textColourId, theme::dim);
            note_.setText(kShowHiddenChannelsNote, juce::dontSendNotification);
            showHidden_.onClick = [this]
            {
                engine_.setRevealUnsupportedChannels(showHidden_.getToggleState());
            };
            syncHiddenSwitch();
            startTimerHz(4);
        }

        ~Content() override
        {
            stopTimer();
        }

        void resized() override
        {
            auto area = getLocalBounds().reduced(16, 12);
            auto extra = area.removeFromBottom(setupChannelToggleHeight());
            audioSetup_.setBounds(area);
            extra.removeFromTop(8);
            showHidden_.setBounds(extra.removeFromTop(28));
            extra.removeFromTop(4);
            note_.setBounds(extra.removeFromTop(22));
        }

    private:
        void timerCallback() override
        {
            syncHiddenSwitch();
        }

        void syncHiddenSwitch()
        {
            const auto view = engine_.channelView();
            const bool offered = cardHidesChannels(view);
            showHidden_.setVisible(offered);
            showHidden_.setEnabled(offered);
            if (! offered)
            {
                showHidden_.setToggleState(false, juce::dontSendNotification);
                note_.setText("Every channel on this card is already shown.", juce::dontSendNotification);
                return;
            }
            showHidden_.setButtonText(juce::String(showHiddenChannelsLabel(view.cardInputs)));
            note_.setText(kShowHiddenChannelsNote, juce::dontSendNotification);
            if (! showHidden_.isMouseButtonDown())
                showHidden_.setToggleState(view.revealed, juce::dontSendNotification);
        }

        AudioEngine& engine_;
        AudioSetupForm audioSetup_;
        juce::ToggleButton showHidden_;
        juce::Label note_;
    };

    AppSettings& settings_;
    Content content_;
};

juce::String sessionNameProblem(const juce::File& parent, const juce::String& rawName, juce::File& folderOut)
{
    if (! parent.isDirectory())
        return "That location is not available. The drive may be missing or unmounted.";
    if (! parent.hasWriteAccess())
        return "That location is not writable.";

    const auto clean = sanitiseSessionName(rawName.toStdString());
    folderOut = parent.getChildFile(juce::String(clean));
    if (folderOut.existsAsFile())
        return folderOut.getFullPathName() + " is a file. Choose another name.";
    if (folderOut.getChildFile(kSessionFileName).existsAsFile())
        return "That folder already has a session. Open it, or choose another name.";
    return {};
}

class SessionPlaceWindow : public juce::DocumentWindow
{
public:
    SessionPlaceWindow(const juce::String& title,
                       juce::File parent,
                       juce::String parentNote,
                       std::function<void(juce::File folder, bool internalDisk)> done)
        : juce::DocumentWindow(title, theme::background, juce::DocumentWindow::closeButton),
          content_(std::move(parent), std::move(parentNote), std::move(done))
    {
        setUsingNativeTitleBar(true);
        setContentNonOwned(&content_, false);
        setResizable(true, false);
        setResizeLimits(480, 260, 900, 520);
        centreWithSize(placeSessionWindowWidth(), placeSessionWindowHeight());
        setVisible(true);
    }

    void closeButtonPressed() override
    {
        content_.cancel();
    }

    ~SessionPlaceWindow() override
    {
        if (isCurrentlyModal())
            exitModalState(0);
    }

private:
    class Content : public juce::Component
    {
    public:
        Content(juce::File parent, juce::String parentNote, std::function<void(juce::File, bool)> done)
            : parent_(std::move(parent)),
              done_(std::move(done))
        {
            addAndMakeVisible(nameLabel_);
            addAndMakeVisible(name_);
            addAndMakeVisible(locationLabel_);
            addAndMakeVisible(location_);
            addAndMakeVisible(note_);
            addAndMakeVisible(browse_);
            addAndMakeVisible(create_);
            addAndMakeVisible(cancel_);
            nameLabel_.setText("Session name", juce::dontSendNotification);
            locationLabel_.setText("Location", juce::dontSendNotification);
            name_.setText(suggestedNewSessionName(parent_), juce::dontSendNotification);
            name_.setSelectAllWhenFocused(true);
            location_.setJustificationType(juce::Justification::centredLeft);
            note_.setJustificationType(juce::Justification::centredLeft);
            note_.setColour(juce::Label::textColourId, theme::amber);
            note_.setText(parentNote, juce::dontSendNotification);
            refreshLocation();
            browse_.onClick = [this] { browse(); };
            create_.onClick = [this] { create(); };
            cancel_.onClick = [this] { cancel(); };
            for (auto* button : { &browse_, &create_, &cancel_ })
            {
                button->setMouseClickGrabsKeyboardFocus(false);
                button->setWantsKeyboardFocus(false);
            }
        }

        void cancel()
        {
            if (done_ == nullptr)
                return;
            auto done = std::move(done_);
            done(juce::File(), false);
        }

        void resized() override
        {
            auto area = getLocalBounds().reduced(16, 14);
            auto row = area.removeFromTop(28);
            nameLabel_.setBounds(row.removeFromLeft(110));
            name_.setBounds(row);
            area.removeFromTop(8);
            row = area.removeFromTop(28);
            locationLabel_.setBounds(row.removeFromLeft(110));
            browse_.setBounds(row.removeFromRight(96).reduced(4, 0));
            location_.setBounds(row);
            area.removeFromTop(4);
            note_.setBounds(area.removeFromTop(36));
            area.removeFromTop(8);
            row = area.removeFromTop(32);
            create_.setBounds(row.removeFromLeft(150).reduced(0, 2));
            cancel_.setBounds(row.removeFromRight(100).reduced(0, 2));
        }

    private:
        void refreshLocation()
        {
            location_.setText(parent_.getFullPathName(), juce::dontSendNotification);
        }

        void browse()
        {
            if (chooser_ != nullptr)
                return;
            chooser_ = std::make_unique<juce::FileChooser>("Choose a Drive or Folder", parent_, juce::String(), true);
            chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                  [safe = juce::Component::SafePointer<Content>(this)](const juce::FileChooser& chooser)
                                  {
                                      const auto chosen = chooser.getResult();
                                      juce::MessageManager::callAsync([safe, chosen]
                                      {
                                          if (safe == nullptr)
                                              return;
                                          safe->chooser_.reset();
                                          if (chosen.isDirectory())
                                          {
                                              safe->parent_ = chosen;
                                              safe->note_.setText({}, juce::dontSendNotification);
                                              safe->refreshLocation();
                                          }
                                      });
                                  });
        }

        void create()
        {
            juce::File folder;
            const auto problem = sessionNameProblem(parent_, name_.getText(), folder);
            if (problem.isNotEmpty())
            {
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                       "Cannot create the session",
                                                       problem);
                return;
            }
            if (done_ == nullptr)
                return;
            auto done = std::move(done_);
            done(folder, false);
        }

        juce::File parent_;
        std::function<void(juce::File, bool)> done_;
        std::unique_ptr<juce::FileChooser> chooser_;
        juce::Label nameLabel_;
        juce::TextEditor name_;
        juce::Label locationLabel_;
        juce::Label location_;
        juce::Label note_;
        juce::TextButton browse_ { "Browse..." };
        juce::TextButton create_ { "Create session" };
        juce::TextButton cancel_ { "Cancel" };
    };

    Content content_;
};

class StartupWindow : public juce::DocumentWindow
{
public:
    StartupWindow(AudioEngine& engine, std::function<void()> onDone)
        : juce::DocumentWindow("Start session", theme::background, juce::DocumentWindow::closeButton),
          content_(engine, [this] { finish(); })
    {
        onDone_ = std::move(onDone);
        setUsingNativeTitleBar(true);
        setContentNonOwned(&content_, false);
        setResizable(true, false);
        setResizeLimits(640, startupWindowHeight(), 1400, 900);
        centreWithSize(startupWindowWidth(), startupWindowHeight());
        setVisible(true);
    }

    ~StartupWindow() override
    {
        if (isCurrentlyModal())
            exitModalState(0);
    }

    void closeButtonPressed() override
    {
        if (startupLeaveEntersMain(StartupLeave::close))
        {
            finish();
            return;
        }
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon,
                                               "Create or open a session",
                                               "Create a session or open one before continuing. "
                                               "The folder is created when you confirm the name.");
    }

private:
    void finish()
    {
        if (finished_)
            return;
        finished_ = true;
        if (onDone_)
            onDone_();
    }

    class Content : public juce::Component,
                    private juce::Timer
    {
    public:
        Content(AudioEngine& engine, std::function<void()> onDone)
            : engine_(engine),
              onDone_(std::move(onDone)),
              audioSetup_(engine),
              parent_(engine.defaultSessionParent())
        {
            addAndMakeVisible(audioSetup_);
            addAndMakeVisible(nameLabel_);
            addAndMakeVisible(name_);
            addAndMakeVisible(locationLabel_);
            addAndMakeVisible(location_);
            addAndMakeVisible(note_);
            addAndMakeVisible(browse_);
            addAndMakeVisible(create_);
            addAndMakeVisible(open_);
            addAndMakeVisible(recentLabel_);
            addAndMakeVisible(recentViewport_);
            nameLabel_.setText("Session name", juce::dontSendNotification);
            locationLabel_.setText("Location", juce::dontSendNotification);
            recentLabel_.setText("Open recent", juce::dontSendNotification);
            name_.setText(suggestedNewSessionName(parent_), juce::dontSendNotification);
            location_.setJustificationType(juce::Justification::centredLeft);
            note_.setColour(juce::Label::textColourId, theme::amber);
            note_.setText(engine_.missingSessionParentNote(), juce::dontSendNotification);
            refreshLocation();
            recentViewport_.setViewedComponent(&recent_, false);
            recentViewport_.setScrollBarsShown(true, false);
            browse_.onClick = [this] { browse(); };
            create_.onClick = [this] { create(); };
            open_.onClick = [this] { openExisting(); };
            rebuildRecent();
            startTimerHz(4);
        }

        ~Content() override
        {
            engine_.setCopyFinishedHandler(nullptr);
            stopTimer();
            recentViewport_.setViewedComponent(nullptr, false);
        }

        void resized() override
        {
            auto area = getLocalBounds().reduced(16, 12);
            audioSetup_.setBounds(area.removeFromTop(audioSetupFormHeight()));
            area.removeFromTop(10);
            auto row = area.removeFromTop(28);
            nameLabel_.setBounds(row.removeFromLeft(110));
            name_.setBounds(row);
            area.removeFromTop(6);
            row = area.removeFromTop(28);
            locationLabel_.setBounds(row.removeFromLeft(110));
            browse_.setBounds(row.removeFromRight(96).reduced(4, 0));
            location_.setBounds(row);
            note_.setBounds(area.removeFromTop(22));
            area.removeFromTop(6);
            row = area.removeFromTop(32);
            create_.setBounds(row.removeFromLeft(150).reduced(0, 2));
            row.removeFromLeft(8);
            open_.setBounds(row.removeFromLeft(160).reduced(0, 2));
            area.removeFromTop(8);
            recentLabel_.setBounds(area.removeFromTop(20));
            recentViewport_.setBounds(area);
            layoutRecent();
        }

    private:
        void timerCallback() override
        {
            auto note = engine_.missingSessionParentNote();
            const auto deviceNote = engine_.startupDeviceNote();
            if (deviceNote.isNotEmpty())
            {
                if (note.isNotEmpty())
                    note << " " << deviceNote;
                else
                    note = deviceNote;
            }
            note_.setText(note, juce::dontSendNotification);
        }

        void refreshLocation()
        {
            location_.setText(parent_.getFullPathName(), juce::dontSendNotification);
        }

        void layoutRecent()
        {
            const int width = std::max(200, recentViewport_.getMaximumVisibleWidth());
            int y = 0;
            for (auto& button : recentButtons_)
            {
                button->setBounds(0, y, width, 26);
                y += 28;
            }
            if (recentButtons_.empty())
            {
                emptyRecent_.setBounds(0, 0, width, 28);
                y = 28;
            }
            recent_.setSize(width, std::max(y, recentViewport_.getMaximumVisibleHeight()));
        }

        void rebuildRecent()
        {
            recentButtons_.clear();
            emptyRecent_.setText("No recent sessions.", juce::dontSendNotification);
            emptyRecent_.setColour(juce::Label::textColourId, theme::dim);
            const auto sessions = engine_.recentSessions();
            if (sessions.isEmpty())
            {
                recent_.addAndMakeVisible(emptyRecent_);
                return;
            }
            for (int index = 0; index < sessions.size() && index < 10; ++index)
            {
                const auto file = juce::File(sessions[index]);
                auto button = std::make_unique<juce::TextButton>(file.getFileName());
                button->setTooltip(file.getFullPathName());
                button->setMouseClickGrabsKeyboardFocus(false);
                button->onClick = [this, file]
                {
                    const auto open = [safe = juce::Component::SafePointer<Content>(this), file]
                    {
                        if (safe == nullptr)
                            return;
                        if (safe->engine_.loadSessionFrom(file))
                        {
                            showSessionRateNotice(safe->engine_);
                            safe->finish();
                        }
                        else
                            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                                   "Could not open that session",
                                                                   safe->engine_.sessionMessage());
                    };
                    replaceSession(open);
                };
                recent_.addAndMakeVisible(*button);
                recentButtons_.push_back(std::move(button));
            }
        }

        void replaceSession(std::function<void()> proceed)
        {
            if (engine_.recordingLocked())
            {
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                       "Unlock recording first",
                                                       "Click the padlock to unlock. Recording stays locked until you do.");
                return;
            }
            if (engine_.isRecording())
            {
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                       "Stop recording first",
                                                       "Stop the take before closing this session.");
                return;
            }
            if (! engine_.isSessionDirty())
            {
                proceed();
                return;
            }

            showUnsavedChoice([safe = juce::Component::SafePointer<Content>(this), proceed](int result)
            {
                if (safe == nullptr || result == 0)
                    return;
                if (result == 3)
                {
                    proceed();
                    return;
                }
                if (result == 2)
                {
                    safe->saveCopyThen(proceed);
                    return;
                }
                if (! safe->engine_.hasSession() || ! safe->engine_.saveSession())
                {
                    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                           "Could not save",
                                                           safe->engine_.sessionMessage());
                    return;
                }
                proceed();
            });
        }

        void saveCopyThen(std::function<void()> proceed)
        {
            if (chooser_ != nullptr)
                return;
            chooser_ = std::make_unique<juce::FileChooser>("Save a Copy of This Session",
                                                           engine_.suggestedSessionFolder().getParentDirectory(),
                                                           juce::String(),
                                                           true);
            chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectDirectories,
                                  [safe = juce::Component::SafePointer<Content>(this), proceed](const juce::FileChooser& chooser)
                                  {
                                      const auto chosen = chooser.getResult();
                                      juce::MessageManager::callAsync([safe, chosen, proceed]
                                      {
                                          if (safe == nullptr)
                                              return;
                                          safe->chooser_.reset();
                                          if (chosen.getFullPathName().isEmpty())
                                              return;
                                          if (! safe->engine_.beginSessionCopy(chosen))
                                          {
                                              juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                                                     "Could not save the copy",
                                                                                     safe->engine_.sessionMessage());
                                              return;
                                          }
                                          if (safe->engine_.sessionCopyProgress() < 0.0f)
                                          {
                                              proceed();
                                              return;
                                          }
                                          safe->engine_.setCopyFinishedHandler([safe, proceed](bool ok)
                                          {
                                              if (safe != nullptr && ok)
                                                  proceed();
                                          });
                                      });
                                  });
        }

        void browse()
        {
            if (chooser_ != nullptr)
                return;
            chooser_ = std::make_unique<juce::FileChooser>("Choose a Drive or Folder", parent_, juce::String(), true);
            chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                                  [safe = juce::Component::SafePointer<Content>(this)](const juce::FileChooser& chooser)
                                  {
                                      const auto chosen = chooser.getResult();
                                      juce::MessageManager::callAsync([safe, chosen]
                                      {
                                          if (safe == nullptr)
                                              return;
                                          safe->chooser_.reset();
                                          if (chosen.isDirectory())
                                          {
                                              safe->parent_ = chosen;
                                              safe->note_.setText({}, juce::dontSendNotification);
                                              safe->refreshLocation();
                                          }
                                      });
                                  });
        }

        void create()
        {
            juce::File folder;
            const auto problem = sessionNameProblem(parent_, name_.getText(), folder);
            if (problem.isNotEmpty())
            {
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                       "Cannot create the session",
                                                       problem);
                return;
            }
            const auto place = [safe = juce::Component::SafePointer<Content>(this), folder]
            {
                if (safe == nullptr)
                    return;
                if (safe->engine_.placeNewSession(folder, false, true))
                    safe->finish();
                else
                    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                           "Cannot create the session",
                                                           safe->engine_.sessionMessage());
            };
            replaceSession(place);
        }

        void openExisting()
        {
            if (chooser_ != nullptr)
                return;
            chooser_ = std::make_unique<juce::FileChooser>("Open a Session",
                                                           engine_.suggestedSessionFolder(),
                                                           "*.youhost",
                                                           true);
            chooser_->launchAsync(juce::FileBrowserComponent::openMode
                                      | juce::FileBrowserComponent::canSelectFiles
                                      | juce::FileBrowserComponent::canSelectDirectories,
                                  [safe = juce::Component::SafePointer<Content>(this)](const juce::FileChooser& chooser)
                                  {
                                      const auto chosen = chooser.getResult();
                                      juce::MessageManager::callAsync([safe, chosen]
                                      {
                                          if (safe == nullptr)
                                              return;
                                          safe->chooser_.reset();
                                          if (safe == nullptr || chosen.getFullPathName().isEmpty())
                                              return;
                                          const auto open = [safe, chosen]
                                          {
                                              if (safe == nullptr)
                                                  return;
                                              if (safe->engine_.loadSessionFrom(chosen))
                                              {
                                                  showSessionRateNotice(safe->engine_);
                                                  safe->finish();
                                              }
                                              else
                                                  juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                                                         "Could not open that session",
                                                                                         safe->engine_.sessionMessage());
                                          };
                                          safe->replaceSession(open);
                                      });
                                  });
        }

        void finish()
        {
            if (onDone_)
                onDone_();
        }

        AudioEngine& engine_;
        std::function<void()> onDone_;
        AudioSetupForm audioSetup_;
        juce::File parent_;
        std::unique_ptr<juce::FileChooser> chooser_;
        juce::Label nameLabel_;
        juce::TextEditor name_;
        juce::Label locationLabel_;
        juce::Label location_;
        juce::Label note_;
        juce::TextButton browse_ { "Browse..." };
        juce::TextButton create_ { "Create session" };
        juce::TextButton open_ { "Open existing..." };
        juce::Label recentLabel_;
        juce::Viewport recentViewport_;
        juce::Component recent_;
        juce::Label emptyRecent_;
        std::vector<std::unique_ptr<juce::TextButton>> recentButtons_;
    };

    std::function<void()> onDone_;
    bool finished_ = false;
    Content content_;
};

} // namespace

class RecordLockButton : public juce::Button
{
public:
    RecordLockButton()
        : juce::Button("Record lock")
    {
        setMouseClickGrabsKeyboardFocus(false);
        setWantsKeyboardFocus(false);
        setTooltip("Record lock. Click to arm it, and click again to unlock. There is no keyboard shortcut.");
    }

    void setLocked(bool locked)
    {
        if (locked_ == locked && cache_.isValid())
            return;
        locked_ = locked;
        cacheDirty_ = true;
        repaint();
    }

    void resized() override
    {
        cacheDirty_ = true;
    }

    void paintButton(juce::Graphics& graphics, bool, bool) override
    {
        ensureCache();
        if (cache_.isValid())
            graphics.drawImageAt(cache_, 0, 0);
    }

private:
    void ensureCache()
    {
        const int width = std::max(1, getWidth());
        const int height = std::max(1, getHeight());
        if (! cacheDirty_ && cache_.isValid() && cache_.getWidth() == width && cache_.getHeight() == height && cacheLocked_ == locked_)
            return;

        cache_ = juce::Image(juce::Image::ARGB, width, height, true);
        juce::Graphics image(cache_);
        const auto fill = juce::Colour(locked_ ? kRecordLockLocked : kRecordLockUnlocked);
        image.setColour(fill);
        image.fillRoundedRectangle(1.0f, 1.0f, static_cast<float>(width - 2), static_cast<float>(height - 2), 8.0f);
        image.setColour(juce::Colours::white);

        const float bodyW = static_cast<float>(width) * 0.42f;
        const float bodyH = static_cast<float>(height) * 0.34f;
        const float bodyX = (static_cast<float>(width) - bodyW) * 0.5f;
        const float bodyY = static_cast<float>(height) * 0.46f;
        image.fillRoundedRectangle(bodyX, bodyY, bodyW, bodyH, 3.0f);

        const float shackleW = bodyW * 0.72f;
        const float shackleX = bodyX + (bodyW - shackleW) * 0.5f;
        const float shackleTop = static_cast<float>(height) * 0.18f;
        const float shackleBottom = bodyY + 4.0f;
        juce::Path shackle;
        if (locked_)
        {
            shackle.addRoundedRectangle(shackleX, shackleTop, shackleW, shackleBottom - shackleTop, shackleW * 0.5f, shackleW * 0.5f, true, true, false, false);
        }
        else
        {
            const float openShift = shackleW * 0.28f;
            shackle.addRoundedRectangle(shackleX + openShift, shackleTop, shackleW, (shackleBottom - shackleTop) * 0.72f, shackleW * 0.5f, shackleW * 0.5f, true, true, false, false);
        }
        image.setColour(fill);
        image.fillRect(shackleX + 3.0f, shackleTop + shackleW * 0.35f, shackleW - 6.0f, shackleBottom - shackleTop);
        image.setColour(juce::Colours::white);
        image.strokePath(shackle, juce::PathStrokeType(std::max(2.0f, static_cast<float>(height) * 0.07f)));

        cacheDirty_ = false;
        cacheLocked_ = locked_;
    }

    bool locked_ = false;
    bool cacheLocked_ = false;
    bool cacheDirty_ = true;
    juce::Image cache_;
};

struct MainComponent::KeyProxy : juce::KeyListener
{
    explicit KeyProxy(MainComponent& ownerIn)
        : owner(ownerIn)
    {
    }

    bool keyPressed(const juce::KeyPress& key, juce::Component* originating) override
    {
        return owner.handleKey(key, originating);
    }

    MainComponent& owner;
};

class MainComponent::FileMenu : public juce::MenuBarModel
{
public:
    explicit FileMenu(MainComponent& ownerIn)
        : owner(ownerIn)
    {
    }

    juce::StringArray getMenuBarNames() override
    {
        return { "File", "Edit", "Windows" };
    }

    juce::PopupMenu getMenuForIndex(int menuIndex, const juce::String&) override
    {
        if (menuIndex == 2)
        {
            juce::PopupMenu windows;
            windows.addItem(210, "Markers");
            windows.addItem(211, "Take over");
            return windows;
        }
        if (menuIndex == 1)
        {
            juce::PopupMenu edit;
            edit.addCommandItem(&owner.commandManager_, MainComponent::selectAllCommand);
            edit.addCommandItem(&owner.commandManager_, MainComponent::makeGroupCommand);
            return edit;
        }

        const bool recording = owner.engine_.isRecording();
        const bool armed = owner.engine_.recordLockArmed();
        const bool fileOk = recordActionAllowed(RecordDisrupt::newSession, recording, armed);
        juce::PopupMenu menu;
        menu.addItem(1, "New", fileOk);
        menu.addItem(2, "Open...", fileOk);

        juce::PopupMenu recent;
        const auto sessions = owner.engine_.recentSessions();
        for (int index = 0; index < sessions.size() && index < 10; ++index)
        {
            recent.addItem(100 + index, juce::File(sessions[index]).getFileName(), fileOk);
        }
        menu.addSubMenu("Open Recent", recent, fileOk && ! sessions.isEmpty());
        menu.addItem(5, "Import Recording Folder...", recordActionAllowed(RecordDisrupt::importRecordings, recording, armed));
        menu.addSeparator();
        menu.addCommandItem(&owner.commandManager_, MainComponent::saveCommand);
        menu.addCommandItem(&owner.commandManager_, MainComponent::saveAsCommand);
        return menu;
    }

    void menuItemSelected(int id, int) override
    {
        if (id == MainComponent::saveCommand || id == MainComponent::saveAsCommand
            || id == MainComponent::selectAllCommand || id == MainComponent::makeGroupCommand)
            return;
        if (id == 1)
            owner.newSession();
        else if (id == 2)
            owner.openSession();
        else if (id == 5)
            owner.importRecordings();
        else if (id == 210)
            owner.toggleMarkers();
        else if (id == 211)
            owner.toggleTakeover();
        else if (id >= 100 && id < 110)
            owner.openRecent(id - 100);
        owner.refresh();
    }

private:
    MainComponent& owner;
};

class MainComponent::BrandMark : public juce::Component,
                                 public juce::SettableTooltipClient
{
public:
    BrandMark()
    {
        setTooltip("Email Ambient Audio");
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
    }

    void setLogo(const juce::Image& image)
    {
        logo_ = image;
        repaint();
    }

    void paint(juce::Graphics& graphics) override
    {
        if (logo_.isValid())
        {
            graphics.setOpacity(0.45f);
            graphics.drawImageWithin(logo_, 0, 0, 120, getHeight(),
                                     juce::RectanglePlacement::xLeft | juce::RectanglePlacement::centred | juce::RectanglePlacement::onlyReduceInSize);
            return;
        }
        graphics.setColour(theme::text.withAlpha(0.38f));
        graphics.setFont(juce::Font(juce::FontOptions(11.0f)));
        graphics.drawText("Ambient Audio Oy", getLocalBounds(), juce::Justification::centredLeft, true);
    }

    void mouseUp(const juce::MouseEvent& event) override
    {
        if (! event.mouseWasClicked())
            return;
        juce::URL("mailto:mika.paananen@ambientaudio.fi?subject=YouHost").launchInDefaultBrowser();
    }

private:
    juce::Image logo_;
};

MainComponent::MainComponent(AudioEngine& engine, AppSettings& settings)
    : engine_(engine),
      settings_(settings),
      pluginPage_(engine, settings),
      scanner_(engine, settings),
      dropouts_(engine, settings),
      cpu_(engine, settings),
      gig_(engine, settings)
{
    setOpaque(true);
    setWantsKeyboardFocus(true);
    keys_ = std::make_unique<KeyProxy>(*this);
    showPeak_ = false;
    rmsReferenceDb_ = settings_.loadRmsReferenceDb();
    engine_.setSessionMeters(false, rmsReferenceDb_);
    engine_.setMeterRestoreHandler([this](bool peak, int reference)
    {
        rmsReferenceDb_ = normaliseRmsReferenceDb(reference);
        referenceBox_.setSelectedId(referenceIdFor(rmsReferenceDb_), juce::dontSendNotification);
        setPeakMode(peak, false);
    });
    engine_.setPageRestoreHandler([this](int page) { showPage(page); });
    engine_.setTimelineStateProvider([this]
    {
        auto state = timeline_.viewState();
        state.height = timelineHeight_;
        return state;
    });
    engine_.setTimelineStateHandler([this](const SessionTimelineState& state)
    {
        timeline_.setViewState(state);
        if (state.height <= 0)
            return;
        timelineHeight_ = state.height;
        settings_.saveTimelineHeight(state.height);
        resized();
    });
    engine_.setPluginSlotHandler([this](int channel) { onPluginSlot(channel); });

    addAndMakeVisible(meterViewport_);
    addAndMakeVisible(leftScale_);
    addAndMakeVisible(rightScale_);
    addAndMakeVisible(timeline_);
    addAndMakeVisible(pluginPage_);
    addAndMakeVisible(recorderButton_);
    addAndMakeVisible(pluginsButton_);
    addAndMakeVisible(scannerButton_);
    addAndMakeVisible(cpuButton_);
    addAndMakeVisible(prevButton_);
    addAndMakeVisible(nextButton_);
    addAndMakeVisible(stopButton_);
    addAndMakeVisible(playButton_);
    addAndMakeVisible(recButton_);
    addAndMakeVisible(timeLabel_);
    addAndMakeVisible(modeLabel_);
    addAndMakeVisible(helpButton_);
    brand_ = std::make_unique<BrandMark>();
    addAndMakeVisible(*brand_);
    addAndMakeVisible(rmsButton_);
    addAndMakeVisible(peakButton_);
    addAndMakeVisible(referenceLabel_);
    addAndMakeVisible(referenceBox_);
    addAndMakeVisible(clearClipsButton_);
    addAndMakeVisible(newButton_);
    addAndMakeVisible(openButton_);
    addAndMakeVisible(saveButton_);
    addAndMakeVisible(saveAsButton_);
    addAndMakeVisible(dropoutsButton_);
    addAndMakeVisible(markersButton_);
    addAndMakeVisible(takeoverButton_);
    addAndMakeVisible(markerButton_);
    addAndMakeVisible(setupButton_);
    addAndMakeVisible(latencyButton_);
    addAndMakeVisible(retryButton_);
    addAndMakeVisible(groupButton_);
    addAndMakeVisible(allButton_);
    addAndMakeVisible(hideButton_);
    addAndMakeVisible(globalRecButton_);
    addAndMakeVisible(globalInputButton_);
    addAndMakeVisible(globalOffButton_);
    recordLock_ = std::make_unique<RecordLockButton>();
    addAndMakeVisible(*recordLock_);
    addAndMakeVisible(latencyLabel_);
    meterViewport_.setViewedComponent(&meterGrid_, false);
    meterViewport_.setScrollBarsShown(false, true);

    const auto latencyCard = layoutLatencyCard(kLatencyPreferredWidth);
    latencyWindow_ = std::make_unique<FloatWindow>("LATENCY",
                                                   latencyReadout_,
                                                   settings_,
                                                   "windowLatency",
                                                   latencyCard.contentWidth,
                                                   latencyCard.contentHeight,
                                                   420,
                                                   220);
    if (keys_ != nullptr)
    {
        scanner_.addKeyListener(keys_.get());
        bindToolKeys(dropouts_, *keys_);
        bindToolKeys(cpu_, *keys_);
        bindToolKeys(*latencyWindow_, *keys_);
    }
    setupWindow_ = std::make_unique<SetupWindow>(engine_, settings_);
    commandManager_.registerAllCommandsForTarget(this);
    commandManager_.setFirstCommandTarget(this);
    engine_.setGlobalKeyListener(commandManager_.getKeyMappings());
    latencyReadout_.setResetHandler([this] { engine_.resetDropouts(); });
    latencyReadout_.setAlignHandler([this](int mode) { engine_.setAlignGroup(mode); });
    timeline_.setWaveformGainHandler([this](float gain) { engine_.setWaveformGain(gain); });
    fileMenu_ = std::make_unique<FileMenu>(*this);
#if JUCE_MAC
    juce::MenuBarModel::setMacMainMenu(fileMenu_.get());
#endif

    for (auto* button : { &recorderButton_, &pluginsButton_, &scannerButton_, &prevButton_, &nextButton_,
                          &stopButton_, &playButton_, &recButton_, &helpButton_, &rmsButton_, &peakButton_,
                          &clearClipsButton_, &newButton_, &openButton_, &saveButton_, &saveAsButton_,
                          &dropoutsButton_, &cpuButton_, &gigButton_, &setupButton_, &latencyButton_, &markersButton_, &takeoverButton_, &markerButton_,
                          &retryButton_, &groupButton_,
                          &allButton_, &hideButton_, &globalRecButton_, &globalInputButton_, &globalOffButton_ })
        quiet(*button);

    for (auto* button : { &recorderButton_, &pluginsButton_, &scannerButton_, &dropoutsButton_, &cpuButton_, &gigButton_, &latencyButton_,
                          &markersButton_, &takeoverButton_, &setupButton_, &groupButton_, &allButton_, &hideButton_ })
        button->setColour(juce::TextButton::buttonOnColourId, theme::buttonOn);

    recorderButton_.onClick = [this] { showPage(1); };
    pluginsButton_.onClick = [this] { showPage(2); };
    scannerButton_.onClick = [this] { toggleScanner(); };
    scannerButton_.setTooltip("SCAN (" + juce::String(shortcutChord(ShortcutId::scanner))
                              + "). Used when new plugins are installed.");
    cpuButton_.onClick = [this] { toggleCpu(); };
    gigButton_.onClick = [this] { toggleGig(); };
    gigButton_.setTooltip("Gig mode. While a card is open, YouHost joins its audio workgroup, turns App Nap and idle sleep off, and lists heavy background tasks.");
    cpuButton_.setTooltip("CPU (" + juce::String(shortcutChord(ShortcutId::cpu))
                          + "). DSP is the buffer. 100% fills it.");
    prevButton_.onClick = [this] { engine_.transportJump(-1); };
    nextButton_.onClick = [this] { engine_.transportJump(1); };
    stopButton_.onClick = [this]
    {
        showTransportResult(engine_.transportStop(), [this] { toggleSetup(); });
        refresh();
    };
    playButton_.onClick = [this]
    {
        if (engine_.isRecordReady() && engine_.transportView().mode == TransportMode::stopped)
            requestRecord();
        else
            showTransportResult(engine_.transportPlay(), [this] { toggleSetup(); });
        refresh();
    };
    recButton_.onClick = [this] { engine_.toggleRecordReady(); refresh(); };
    helpButton_.onClick = [this] { showHelp(); };
    newButton_.onClick = [this] { newSession(); };
    openButton_.onClick = [this] { showOpenMenu(); };
    openButton_.setTooltip("Open a recent session, or browse for one.");
    saveButton_.onClick = [this] { saveSession(); };
    saveAsButton_.onClick = [this] { saveSessionAs(); };
    dropoutsButton_.onClick = [this] { toggleDropouts(); };
    recorderButton_.setTooltip("Recorder page (" + juce::String(shortcutChord(ShortcutId::recPage)) + ").");
    pluginsButton_.setTooltip("Plugins page (" + juce::String(shortcutChord(ShortcutId::hostPage)) + ").");
    dropoutsButton_.setTooltip("Open or close the dropout timeline (" + juce::String(shortcutChord(ShortcutId::dropouts)) + ").");
    latencyButton_.setTooltip("Open or close the latency card (" + juce::String(shortcutChord(ShortcutId::latency)) + ").");
    groupButton_.setTooltip("New group from the selected channels ("
                             + juce::String(shortcutChord(ShortcutId::makeGroup))
                             + "). The name is selected. Colour swatches sit under it. Enter folds the group.");
    groupButton_.onClick = [this]
    {
        showMakeGroupDialog(engine_);
        refresh();
    };
    allButton_.setTooltip("Show every channel. Opens every group.");
    hideButton_.setTooltip("Fold every channel that belongs to a group. Channels with no group stay visible.");
    saveButton_.setTooltip("Save session.youhost (" + juce::String(shortcutChord(ShortcutId::save)) + ").");
    saveAsButton_.setTooltip("Copy the WAV files on a background thread, write session.youhost once, skip Backups, then continue in the new folder ("
                             + juce::String(shortcutChord(ShortcutId::saveAs)) + "). Not while recording.");
    latencyButton_.onClick = [this] { toggleLatency(); };
    markersButton_.onClick = [this] { toggleMarkers(); };
    markersButton_.setTooltip("Open or close MARKERS (" + juce::String(shortcutChord(ShortcutId::markers)) + ").");
    takeoverButton_.onClick = [this] { toggleTakeover(); };
    takeoverButton_.setTooltip("Take over this Mac for the show (" + juce::String(shortcutChord(ShortcutId::takeOver))
                               + "). Nothing changes until you press Take over. Bluetooth stays on.");
    diskTimeLabel_.setJustificationType(juce::Justification::centredLeft);
    diskTimeLabel_.setFont(juce::Font(juce::FontOptions(13.0f)));
    diskTimeLabel_.setColour(juce::Label::textColourId, theme::text);
    diskTimeLabel_.setInterceptsMouseClicks(false, false);
    diskTimeLabel_.setMinimumHorizontalScale(0.7f);
    diskTimeLabel_.setText(juce::String(formatDiskRecordingTime(0, 0)), juce::dontSendNotification);
    addAndMakeVisible(diskTimeLabel_);
    markerButton_.onClick = [this] { engine_.dropMarker(); refresh(); };
    markerButton_.setTooltip("Drop a marker at the playhead (M). Recording keeps going.");
    syncOverlay_.onOpenDetails = [this] { showSyncRestoredDialog(); };
    syncDialog_.onOk = [this]
    {
        engine_.acknowledgeSyncLost();
        syncDialog_.setVisible(false);
        refresh();
    };
    addChildComponent(syncOverlay_);
    pluginNotice_.onAction = [this](int action) { engine_.respondPluginNotice(action); };
    addChildComponent(pluginNotice_);
    addChildComponent(syncDialog_);

    prevButton_.setTooltip("Previous take (Left).");
    nextButton_.setTooltip("Next take (Right).");
    stopButton_.setTooltip("Stop (Space).");
    playButton_.setTooltip("Play the recorded takes (Space). If Record is armed, Play starts the take.");
    recButton_.setTooltip("Arm recording. The button blinks red. Press Play to start, or Cmd+Space to record immediately.");
    helpButton_.setTooltip(juce::String::fromUTF8(helpButtonTip()));
    allButton_.onClick = [this] { engine_.expandAllGroups(); refresh(); };
    hideButton_.onClick = [this] { engine_.hideGroupedChannels(); refresh(); };
    globalRecButton_.onClick = [this] { applyGlobalListen(ChannelListen::record); };
    globalInputButton_.onClick = [this] { applyGlobalListen(ChannelListen::input); };
    globalOffButton_.onClick = [this] { applyGlobalListen(ChannelListen::off); };
    globalRecButton_.setTooltip("Set every visible channel to REC. A selection does not limit this. While recording, a change asks twice.");
    globalInputButton_.setTooltip("Set every visible channel to HOST. A selection does not limit this. While recording, a change asks twice.");
    globalOffButton_.setTooltip("Set every visible channel to OFF. A selection does not limit this. While recording, a change asks twice.");
    recordLock_->onClick = [this]
    {
        engine_.setRecordLockArmed(! engine_.recordLockArmed());
        refresh();
    };
    recButton_.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff8d2430));
    recButton_.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xffff3344));
    recButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    recButton_.setColour(juce::TextButton::textColourOnId, juce::Colours::white);
    playButton_.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff1f7a4a));
    playButton_.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff2fbf6e));
    playButton_.setColour(juce::TextButton::textColourOffId, juce::Colours::white);
    playButton_.setColour(juce::TextButton::textColourOnId, juce::Colours::white);

    timeLabel_.setFont(juce::Font(juce::FontOptions(28.0f).withStyle("Bold")));
    timeLabel_.setJustificationType(juce::Justification::centred);
    timeLabel_.setText("00:00:00", juce::dontSendNotification);
    modeLabel_.setFont(juce::Font(juce::FontOptions(13.0f).withStyle("Bold")));
    modeLabel_.setJustificationType(juce::Justification::centredLeft);
    latencyLabel_.setFont(juce::Font(juce::FontOptions(12.0f)));
    latencyLabel_.setJustificationType(juce::Justification::centredRight);
    latencyLabel_.setColour(juce::Label::textColourId, theme::dim);

    rmsButton_.setRadioGroupId(1);
    peakButton_.setRadioGroupId(1);
    rmsButton_.setClickingTogglesState(true);
    peakButton_.setClickingTogglesState(true);
    showRadio(rmsButton_, peakButton_, false);
    referenceLabel_.setJustificationType(juce::Justification::centredRight);
    referenceLabel_.setFont(juce::Font(juce::FontOptions(13.0f)));
    referenceBox_.addItem("-14 dBFS", 1);
    referenceBox_.addItem("-18 dBFS", 2);
    referenceBox_.addItem("-20 dBFS", 3);
    referenceBox_.setSelectedId(referenceIdFor(rmsReferenceDb_), juce::dontSendNotification);
    referenceBox_.setTooltip("Line level for the RMS scale. 0 VU sits at this many dBFS. Meters are green below this point and yellow above it.");
    timelineHeight_ = settings_.loadTimelineHeight();

    rmsButton_.onClick = [this] { setPeakMode(false, true); };
    peakButton_.onClick = [this] { setPeakMode(true, true); };
    referenceBox_.onChange = [this] { setRmsReference(referenceDbFor(referenceBox_.getSelectedId()), true); };
    clearClipsButton_.onClick = [this] { engine_.requestClipClearAll(); };
    clearClipsButton_.setTooltip("Clear every latched clip mark");
    setupButton_.onClick = [this] { toggleSetup(); };
    setupButton_.setTooltip("Device, sample rate, and buffer size. The interface opens with all channels. REC, HOST, and OFF choose what each channel does.");

    meterGrid_.setClearHandler([this](int channel)
    {
        if (optionClickAppliesToAllChannels(juce::ModifierKeys::getCurrentModifiers().isAltDown()))
        {
            engine_.requestClipClearAll();
            return;
        }
        if (engine_.clipFor(channel))
            engine_.requestClipClear(channel);
    });
    meterGrid_.setRecordHandler([this](int channel)
    {
        if (optionClickAppliesToAllChannels(juce::ModifierKeys::getCurrentModifiers().isAltDown()))
            applyGlobalListen(cycleChannelListen(engine_.channelListen(channel)));
        else
            requestChannelListenCycle(channel);
    });
    meterGrid_.setChannelMenuHandler([this](int channel)
    {
        showChannelMenu(engine_, meterGrid_, channel, [this](int chosen)
        {
            meterGrid_.beginNameEdit(chosen);
        });
        refresh();
    });
    pluginPage_.setListenHandler([this](int channel)
    {
        if (optionClickAppliesToAllChannels(juce::ModifierKeys::getCurrentModifiers().isAltDown()))
            applyGlobalListen(cycleChannelListen(engine_.channelListen(channel)));
        else
            requestChannelListenCycle(channel);
    });
    meterGrid_.setNameCommitHandler([this](int channel, juce::String name) { engine_.setChannelName(channel, name); });
    meterGrid_.setNameStepHandler([this](int channel, int direction)
    {
        const auto strips = engine_.displayStrips(engine_.visibleChannels());
        return adjacentVisibleChannel(strips.data(), static_cast<int>(strips.size()), channel, direction);
    });
    meterGrid_.setGroupMenuHandler([this](int group) { showGroupMenu(engine_, meterGrid_, group); });
    meterGrid_.setGroupRenameHandler([this](int group) { renameGroup(engine_, group); });
    meterGrid_.setGroupToggleHandler([this](int group) { engine_.toggleGroupCollapsed(group); });
    meterGrid_.setGroupNudgeHandler([this](int group, int direction) { engine_.nudgeCollapsedGroup(group, direction); });
    meterGrid_.setSelectHandler([this](int channel, bool extend, bool toggle)
    {
        if (channel < 0)
            engine_.clearChannelSelection();
        else
            engine_.selectChannel(channel, extend, toggle);
    });
    engine_.setSelectionHandler([this](int channel)
    {
        timeline_.focusChannelLane(channel, page_ == 1);
    });
    timeline_.setSelectedChannel([this] { return engine_.selectedChannel(); });
    timeline_.setLocateHandler([this](std::int64_t sample) { engine_.transportLocate(sample); });
    timeline_.setMarkerHandlers([this](int index) { selectMarker(index); },
                                [this](int index) { deleteMarkerIndex(index); });
    timeline_.setLaneProvider([this](const TimelineView::LanePaint& paint)
    {
        engine_.visitTimelineLanes(paint);
    });
    timeline_.setHeightHandler([this](int height)
    {
        const int clamped = juce::jlimit(72, std::max(160, getHeight() / 2), height);
        if (clamped == timelineHeight_)
            return;
        timelineHeight_ = clamped;
        settings_.saveTimelineHeight(clamped);
        resized();
    });

    retryButton_.onClick = [this]
    {
        juce::RuntimePermissions::request(juce::RuntimePermissions::recordAudio,
                                          [this](bool granted)
                                          {
                                              juce::MessageManager::callAsync([this, granted]
                                              {
                                                  engine_.start(granted);
                                                  resized();
                                                  refresh();
                                              });
                                          });
    };

    addMouseListener(this, true);
    startTimerHz(30);
    engine_.pluginCatalogue().startIfEmpty();
    showPage(1);
    refresh();
    juce::Component::SafePointer<MainComponent> safe(this);
    juce::MessageManager::callAsync([safe]
    {
        if (safe != nullptr)
            safe->openStartup();
    });
}

MainComponent::~MainComponent()
{
    engine_.setPluginSlotHandler(nullptr);
    stopTimer();
    copyWindow_.reset();
#if JUCE_MAC
    juce::MenuBarModel::setMacMainMenu(nullptr);
#endif
    commandManager_.setFirstCommandTarget(nullptr);
    engine_.setGlobalKeyListener(nullptr);
    if (startupWindow_ != nullptr && startupWindow_->isCurrentlyModal())
        startupWindow_->exitModalState(0);
    startupWindow_.reset();
    if (placeWindow_ != nullptr && placeWindow_->isCurrentlyModal())
        placeWindow_->exitModalState(0);
    placeWindow_.reset();
    setupWindow_.reset();
    fileMenu_.reset();
    if (keyTarget_ != nullptr)
    {
        if (keys_ != nullptr)
            keyTarget_->removeKeyListener(keys_.get());
        keyTarget_->removeKeyListener(commandManager_.getKeyMappings());
    }
    if (keys_ != nullptr)
    {
        scanner_.removeKeyListener(keys_.get());
        unbindToolKeys(dropouts_, *keys_);
        unbindToolKeys(cpu_, *keys_);
        if (latencyWindow_ != nullptr)
            unbindToolKeys(*latencyWindow_, *keys_);
        if (markersWindow_ != nullptr)
            unbindToolKeys(*markersWindow_, *keys_);
    }
    engine_.setMeterRestoreHandler(nullptr);
    engine_.setPageRestoreHandler(nullptr);
    engine_.setTimelineStateProvider(nullptr);
    engine_.setTimelineStateHandler(nullptr);
    latencyWindow_.reset();
}

void MainComponent::parentHierarchyChanged()
{
    auto* top = getTopLevelComponent();
    if (top == keyTarget_)
        return;
    if (keyTarget_ != nullptr)
    {
        if (keys_ != nullptr)
            keyTarget_->removeKeyListener(keys_.get());
        keyTarget_->removeKeyListener(commandManager_.getKeyMappings());
    }
    keyTarget_ = top;
    if (keyTarget_ != nullptr)
    {
        if (keys_ != nullptr)
            keyTarget_->addKeyListener(keys_.get());
        keyTarget_->addKeyListener(commandManager_.getKeyMappings());
    }
    grabKeyboardFocus();
}

bool textEditing(juce::Component* component)
{
    if (componentIsTextInput(component))
        return true;
    if (component == nullptr)
        return false;
    if (dynamic_cast<juce::AudioProcessorEditor*>(component) != nullptr)
        return true;
    if (component->findParentComponentOfClass<juce::AudioProcessorEditor>() != nullptr)
        return true;
    return false;
}

bool MainComponent::shortcutBlocked(juce::Component* originating) const
{
    return textEditing(originating) || textEditing(juce::Component::getCurrentlyFocusedComponent());
}

bool MainComponent::handleKey(const juce::KeyPress& key, juce::Component* originating)
{
    if (shortcutBlocked(originating))
        return false;

    if (key == juce::KeyPress::escapeKey)
    {
        engine_.clearChannelSelection();
        return true;
    }

    const auto matched = dispatchRawKey(rawKeyFromPress(key), page_, false);
    if (! matched.has_value())
        return false;
    return runShortcut(*matched);
}

bool MainComponent::runShortcut(ShortcutId id)
{
    switch (id)
    {
        case ShortcutId::recPage:
            showPage(1);
            return true;
        case ShortcutId::hostPage:
            showPage(2);
            return true;
        case ShortcutId::dropouts:
            toggleDropouts();
            return true;
        case ShortcutId::cpu:
            toggleCpu();
            return true;
        case ShortcutId::latency:
            toggleLatency();
            return true;
        case ShortcutId::markers:
            toggleMarkers();
            return true;
        case ShortcutId::takeOver:
            toggleTakeover();
            return true;
        case ShortcutId::marker:
            engine_.dropMarker();
            refresh();
            return true;
        case ShortcutId::deleteMarker:
            deleteMarkerIndex(selectedMarkerIndex_);
            return true;
        case ShortcutId::undo:
            engine_.undoEdit();
            refresh();
            return true;
        case ShortcutId::redo:
            engine_.redoEdit();
            refresh();
            return true;
        case ShortcutId::scanner:
            toggleScanner();
            return true;
        case ShortcutId::zoomIn:
            timeline_.zoomIn();
            return true;
        case ShortcutId::zoomOut:
            timeline_.zoomOut();
            return true;
        case ShortcutId::fit:
            timeline_.fitAll();
            return true;
        case ShortcutId::goToChannel:
            timeline_.focusChannelJump();
            return true;
        case ShortcutId::selectAll:
            engine_.selectAllVisibleChannels();
            refresh();
            return true;
        case ShortcutId::makeGroup:
            showMakeGroupDialog(engine_);
            refresh();
            return true;
        case ShortcutId::lanesTaller:
            timeline_.verticalZoomIn();
            return true;
        case ShortcutId::lanesShorter:
            timeline_.verticalZoomOut();
            return true;
        case ShortcutId::recordNow:
            requestRecord();
            return true;
        case ShortcutId::playOrStop:
        {
            const auto mode = engine_.transportView().mode;
            if (mode == TransportMode::stopped && engine_.isRecordReady())
                requestRecord();
            else if (mode == TransportMode::stopped)
            {
                if (const auto sample = markerPlaySample())
                    engine_.transportLocate(*sample);
                showTransportResult(engine_.transportPlay(), [this] { toggleSetup(); });
            }
            else
                showTransportResult(engine_.transportStop(), [this] { toggleSetup(); });
            refresh();
            return true;
        }
        case ShortcutId::previousTake:
            engine_.transportJump(-1);
            return true;
        case ShortcutId::nextTake:
            engine_.transportJump(1);
            return true;
        case ShortcutId::nudgeBack:
            engine_.transportNudge(-5.0);
            return true;
        case ShortcutId::nudgeForward:
            engine_.transportNudge(5.0);
            return true;
        case ShortcutId::save:
            saveSession();
            return true;
        case ShortcutId::saveAs:
            saveSessionAs();
            return true;
        case ShortcutId::count:
            break;
    }
    return false;
}

juce::ApplicationCommandTarget* MainComponent::getNextCommandTarget()
{
    return nullptr;
}

void MainComponent::getAllCommands(juce::Array<juce::CommandID>& commands)
{
    commands.add(saveCommand);
    commands.add(saveAsCommand);
    commands.add(selectAllCommand);
    commands.add(makeGroupCommand);
    commands.add(undoCommand);
    commands.add(redoCommand);
}

void MainComponent::getCommandInfo(juce::CommandID commandID, juce::ApplicationCommandInfo& result)
{
    const auto shortcut = shortcutIdForCommand(static_cast<int>(commandID));
    if (! shortcut.has_value())
        return;

    const auto addKeys = [&result](ShortcutId id)
    {
        for (const auto& binding : kBindings)
        {
            if (binding.id != id || ! binding.commandBinding)
                continue;
            int mods = 0;
            if (binding.command == 1)
                mods |= juce::ModifierKeys::commandModifier;
            if (binding.shift == 1)
                mods |= juce::ModifierKeys::shiftModifier;
            if (binding.alt == 1)
                mods |= juce::ModifierKeys::altModifier;
            result.addDefaultKeypress(binding.commandCharacter, mods);
        }
    };

    const char* name = "Command";
    const char* category = "File";
    if (*shortcut == ShortcutId::save)
        name = "Save";
    else if (*shortcut == ShortcutId::saveAs)
        name = "Save As...";
    else if (*shortcut == ShortcutId::selectAll)
    {
        name = "Select All";
        category = "Edit";
    }
    else if (*shortcut == ShortcutId::makeGroup)
    {
        name = "Make Group";
        category = "Edit";
    }
    else if (*shortcut == ShortcutId::undo)
    {
        name = "Undo";
        category = "Edit";
    }
    else if (*shortcut == ShortcutId::redo)
    {
        name = "Redo";
        category = "Edit";
    }
    result.setInfo(name, shortcutMeaning(*shortcut), category, 0);
    addKeys(*shortcut);
}

bool MainComponent::perform(const juce::ApplicationCommandTarget::InvocationInfo& info)
{
    if (startupWindow_ != nullptr || placeWindow_ != nullptr)
        return true;

    const auto shortcut = shortcutIdForCommand(static_cast<int>(info.commandID));
    if (! shortcut.has_value())
        return false;
    if ((*shortcut == ShortcutId::undo || *shortcut == ShortcutId::redo)
        && shortcutBlocked(info.originatingComponent))
        return false;
    if (! commandApplies(*shortcut, page_, shortcutBlocked(info.originatingComponent)))
        return true;
    return runShortcut(*shortcut);
}

void MainComponent::openStartup()
{
    if (startupWindow_ != nullptr)
        return;
    juce::Component::SafePointer<MainComponent> safe(this);
    startupWindow_ = std::make_unique<StartupWindow>(engine_, [safe]
    {
        juce::MessageManager::callAsync([safe]
        {
            if (safe != nullptr)
                safe->dismissStartup();
        });
    });
    startupWindow_->enterModalState(true, nullptr, false);
}

void MainComponent::dismissStartup()
{
    if (! mainWindowAllowed(engine_.hasSession(), engine_.offlineTemplate()))
    {
        if (startupWindow_ == nullptr)
            openStartup();
        return;
    }
    if (startupWindow_ == nullptr)
        return;
    if (startupWindow_->isCurrentlyModal())
        startupWindow_->exitModalState(0);
    startupWindow_.reset();
    refresh();
    grabKeyboardFocus();
    offerTakeover();
}

void MainComponent::runAfterUnsavedCheck(std::function<void()> action)
{
    if (engine_.recordingLocked())
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                               "Unlock recording first",
                                               "Click the padlock to unlock. Recording stays locked until you do.");
        return;
    }
    if (engine_.isRecording())
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                               "Stop recording first",
                                               "Stop the take before closing this session.");
        return;
    }
    if (! engine_.isSessionDirty())
    {
        action();
        return;
    }

    showUnsavedChoice([safe = juce::Component::SafePointer<MainComponent>(this), action](int result)
                            {
                                if (safe == nullptr || result == 0)
                                    return;
                                if (result == 3)
                                {
                                    action();
                                    return;
                                }
                                if (result == 2)
                                {
                                    safe->chooseSaveAsDestination([safe, action](bool saved)
                                    {
                                        if (saved && safe != nullptr)
                                            action();
                                    });
                                    return;
                                }
                                if (! safe->engine_.saveSession())
                                    return;
                                action();
                            });
}

void MainComponent::requestApplicationQuit(std::function<void()> quit)
{
    // The start screen has no session. Command-Q leaves immediately.
    // A session with unsaved changes still asks. Recording still blocks.
    if (! commandQuitPromptsForUnsaved(engine_.hasSession(), engine_.isSessionDirty()))
    {
        if (! engine_.hasSession())
        {
            if (quit)
                quit();
            return;
        }
    }
    runAfterUnsavedCheck(std::move(quit));
}

namespace
{

// The alert chrome is dark, so this body paints its own light panel.
// "Switch" is red. The rest of the line is black.
class ListenWarningBody : public juce::Component
{
public:
    ListenWarningBody(juce::String headline, juce::String detail)
        : headline_(std::move(headline)),
          detail_(std::move(detail))
    {
        setSize(460, 78);
    }

    void paint(juce::Graphics& graphics) override
    {
        graphics.fillAll(juce::Colour(0xfff7f4ee));
        auto area = getLocalBounds().toFloat().reduced(8.0f, 6.0f);
        graphics.setFont(juce::Font(juce::FontOptions(16.0f).withStyle("Bold")));
        const juce::String verb(kListenChangeVerb);
        auto line = area.removeFromTop(22.0f);
        if (headline_.startsWith(verb))
        {
            const float verbWidth = juce::GlyphArrangement::getStringWidth(graphics.getCurrentFont(), verb);
            graphics.setColour(juce::Colours::red);
            graphics.drawText(verb, line.removeFromLeft(verbWidth), juce::Justification::centredLeft, false);
            graphics.setColour(juce::Colours::black);
            graphics.drawText(headline_.substring(verb.length()), line, juce::Justification::centredLeft, false);
        }
        else
        {
            graphics.setColour(juce::Colours::black);
            graphics.drawText(headline_, line, juce::Justification::centredLeft, false);
        }
        graphics.setFont(juce::Font(juce::FontOptions(14.0f)));
        graphics.setColour(juce::Colours::black);
        graphics.drawFittedText(detail_, area.toNearestInt(), juce::Justification::topLeft, 3);
    }

private:
    juce::String headline_;
    juce::String detail_;
};

} // namespace

void MainComponent::confirmListenChange(const juce::String& headline, std::function<void()> apply)
{
    auto* window = new juce::AlertWindow("Recording", {}, juce::MessageBoxIconType::WarningIcon);
    window->addButton("OK", 1, juce::KeyPress(juce::KeyPress::returnKey));
    window->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    auto* body = new ListenWarningBody(headline, kListenChangeDetail);
    window->addCustomComponent(body);
    window->enterModalState(true,
                            juce::ModalCallbackFunction::create(
                                [safe = juce::Component::SafePointer<MainComponent>(this), apply, body](int result)
                                {
                                    delete body;
                                    if (result != 1 || safe == nullptr)
                                        return;
                                    juce::AlertWindow::showOkCancelBox(
                                        juce::MessageBoxIconType::WarningIcon,
                                        kListenChangeSureTitle,
                                        "Apply this change to the running recording?",
                                        "OK",
                                        "Cancel",
                                        nullptr,
                                        juce::ModalCallbackFunction::create([safe, apply](int second)
                                        {
                                            if (safe == nullptr
                                                || ! listenChangeApplies(ListenChangeKind::confirm, 1, second))
                                                return;
                                            apply();
                                            safe->refresh();
                                        }));
                                }),
                            true);
}

void MainComponent::requestChannelListenCycle(int channel)
{
    if (channel < 0 || channel >= kMaxChannels)
        return;
    const bool recording = engine_.isRecording();
    if (! recordActionAllowed(RecordDisrupt::channelListen, recording, engine_.recordLockArmed()))
        return;
    const auto current = engine_.channelListen(channel);
    const auto next = cycleChannelListen(current);
    const auto kind = classifyListenChange(recording, false, current != next);
    if (kind == ListenChangeKind::now)
    {
        engine_.cycleChannelListen(channel);
        refresh();
        return;
    }
    if (kind != ListenChangeKind::confirm)
        return;
    confirmListenChange(channelListenChangeLine(channel, current, next),
                        [safe = juce::Component::SafePointer<MainComponent>(this), channel]()
                        {
                            if (safe != nullptr)
                                safe->engine_.cycleChannelListen(channel);
                        });
}

void MainComponent::applyGlobalListen(ChannelListen mode)
{
    const bool recording = engine_.isRecording();
    if (! recordActionAllowed(RecordDisrupt::globalListen, recording, engine_.recordLockArmed()))
        return;
    const auto selected = engine_.selectedChannels();
    const auto targets = channelsForGlobalListen(selected.data(), static_cast<int>(selected.size()), engine_.visibleChannels());
    bool differ = false;
    for (const int channel : targets)
        if (engine_.channelListen(channel) != mode)
            differ = true;
    const auto kind = classifyListenChange(recording, false, differ);
    if (kind != ListenChangeKind::confirm)
    {
        if (kind == ListenChangeKind::now)
        {
            engine_.setSelectionListen(mode, true);
            refresh();
        }
        return;
    }

    confirmListenChange(globalListenChangeLine(mode),
                        [safe = juce::Component::SafePointer<MainComponent>(this), mode]()
                        {
                            if (safe != nullptr)
                                safe->engine_.setSelectionListen(mode, true);
                        });
}

void MainComponent::promptForSession(const juce::String& title, std::function<void(bool placed)> then, bool clean)
{
    if (placeWindow_ != nullptr || startupWindow_ != nullptr)
        return;

    juce::Component::SafePointer<MainComponent> safe(this);
    placeWindow_ = std::make_unique<SessionPlaceWindow>(
        title,
        engine_.defaultSessionParent(),
        engine_.missingSessionParentNote(),
        [safe, then, clean](juce::File chosen, bool internalDisk)
        {
            juce::MessageManager::callAsync([safe, then, chosen, internalDisk, clean]
            {
                if (safe == nullptr)
                    return;
                if (safe->placeWindow_ != nullptr && safe->placeWindow_->isCurrentlyModal())
                    safe->placeWindow_->exitModalState(0);
                safe->placeWindow_.reset();

                bool placed = false;
                if (internalDisk)
                {
                    if (clean)
                        safe->engine_.resetToCleanSession();
                    placed = safe->engine_.createInternalSession();
                }
                else if (chosen.getFullPathName().isNotEmpty())
                    placed = safe->engine_.placeNewSession(chosen, false, clean);

                safe->refresh();
                if (placed)
                    safe->offerTakeover();
                if (then != nullptr)
                    then(placed);
            });
        });
    placeWindow_->enterModalState(true, nullptr, false);
}

void MainComponent::newSession()
{
    runAfterUnsavedCheck([this] { promptForSession("New Session", nullptr, true); });
}

void MainComponent::requestRecord()
{
    if (startupWindow_ != nullptr || placeWindow_ != nullptr)
    {
        appendHostLog(settings_, "record start failed: the session window is still open");
        showTransportResult("Close the session window before recording.", [this] { toggleSetup(); });
        return;
    }
    startRecordingIfReady();
}

void MainComponent::startRecordingIfReady()
{
    showTransportResult(engine_.transportRecord(), [this] { toggleSetup(); });
    refresh();
}

void MainComponent::layoutMeters()
{
    if (page_ != 1 || bridgeArea_.isEmpty())
        return;

    constexpr int scaleW = 36;
    const int guess = std::max(1, bridgeArea_.getWidth() - scaleW * 2);
    const int natural = meterGrid_.naturalContentWidth(guess);
    if (natural == laidOutNatural_ && bridgeArea_ == laidOutBridge_ && meterViewport_.getWidth() > 0)
        return;

    laidOutNatural_ = natural;
    laidOutBridge_ = bridgeArea_;

    juce::Rectangle<int> view;
    if (natural + scaleW * 2 <= bridgeArea_.getWidth())
    {
        const int block = natural + scaleW * 2;
        const int x = bridgeArea_.getX() + (bridgeArea_.getWidth() - block) / 2;
        leftScale_.setBounds(x, bridgeArea_.getY(), scaleW, bridgeArea_.getHeight());
        view = { x + scaleW, bridgeArea_.getY(), natural, bridgeArea_.getHeight() };
        rightScale_.setBounds(x + scaleW + natural, bridgeArea_.getY(), scaleW, bridgeArea_.getHeight());
    }
    else
    {
        leftScale_.setBounds(bridgeArea_.getX(), bridgeArea_.getY(), scaleW, bridgeArea_.getHeight());
        rightScale_.setBounds(bridgeArea_.getRight() - scaleW, bridgeArea_.getY(), scaleW, bridgeArea_.getHeight());
        view = bridgeArea_.withTrimmedLeft(scaleW).withTrimmedRight(scaleW);
    }

    meterViewport_.setBounds(view);
    meterGrid_.setFitWidth(view.getWidth());
    const int width = std::max(view.getWidth(), meterGrid_.preferredWidth(view.getWidth()));
    const int height = std::max(1, meterViewport_.getMaximumVisibleHeight());
    meterGrid_.setSize(width, height);
}

void MainComponent::showPage(int page)
{
    page_ = page == 2 ? 2 : 1;
    engine_.setSessionPage(page_);
    recorderButton_.setToggleState(page_ == 1, juce::dontSendNotification);
    pluginsButton_.setToggleState(page_ == 2, juce::dontSendNotification);
    resized();
}

void MainComponent::toggleScanner()
{
    scanner_.toggle();
    scannerButton_.setToggleState(scanner_.isVisible(), juce::dontSendNotification);
}

void MainComponent::raiseMonitorWindows(MonitorWindow front)
{
    struct Item
    {
        MonitorWindow id;
        juce::Component* window;
    };
    const Item items[] = {
        { MonitorWindow::dropouts, &dropouts_ },
        { MonitorWindow::cpu, &cpu_ },
        { MonitorWindow::latency, latencyWindow_.get() },
    };
    for (const auto& item : items)
        if (item.window != nullptr && item.id != front && item.window->isVisible())
            item.window->toFront(false);
    for (const auto& item : items)
        if (item.window != nullptr && item.id == front && item.window->isVisible())
            item.window->toFront(true);
}

void MainComponent::keepMonitorWindowsOpen(MonitorWindow front)
{
    // A click activates the main window and buries the other monitor windows.
    // Raise them again after that activation, on this click and on the next turn.
    raiseMonitorWindows(front);
    juce::Component::SafePointer<MainComponent> safe(this);
    juce::MessageManager::callAsync([safe, front]
    {
        if (safe != nullptr)
            safe->raiseMonitorWindows(front);
    });
}

void MainComponent::toggleDropouts()
{
    dropouts_.toggle();
    dropoutsButton_.setToggleState(dropouts_.isVisible(), juce::dontSendNotification);
    if (dropouts_.isVisible())
        keepMonitorWindowsOpen(MonitorWindow::dropouts);
}

void MainComponent::toggleCpu()
{
    cpu_.toggle();
    cpuButton_.setToggleState(cpu_.isVisible(), juce::dontSendNotification);
    if (cpu_.isVisible())
        keepMonitorWindowsOpen(MonitorWindow::cpu);
}

void MainComponent::toggleGig()
{
    gig_.toggle();
    gigButton_.setToggleState(gig_.isVisible(), juce::dontSendNotification);
}

void MainComponent::toggleLatency()
{
    if (latencyWindow_ == nullptr)
        return;
    const bool show = ! latencyWindow_->isVisible();
    latencyWindow_->setVisible(show);
    latencyButton_.setToggleState(show, juce::dontSendNotification);
    if (show)
        keepMonitorWindowsOpen(MonitorWindow::latency);
}

class MarkersWindow : public juce::DocumentWindow, private juce::Timer
{
public:
    MarkersWindow(AudioEngine& engine, AppSettings& settings, juce::KeyListener* keys,
                  std::function<void(int)> onSelect, std::function<void(int)> onDelete)
        : juce::DocumentWindow("MARKERS", theme::panel, juce::DocumentWindow::closeButton),
          engine_(engine),
          settings_(settings),
          keys_(keys),
          onSelect_(std::move(onSelect)),
          onDelete_(std::move(onDelete))
    {
        setUsingNativeTitleBar(true);
        setContentOwned(new Body(*this), true);
        prepareRememberedWindow(*this, settings_, "windowMarkers", 420, 360, 280, 220);
        setVisible(false);
        if (keys_ != nullptr)
            bindToolKeys(*this, *keys_);
        startTimerHz(4);
    }

    ~MarkersWindow() override
    {
        stopTimer();
        saveRememberedWindow(*this, settings_, "windowMarkers", 420, 360);
    }

    void closeButtonPressed() override
    {
        saveRememberedWindow(*this, settings_, "windowMarkers", 420, 360);
        setVisible(false);
    }

    std::optional<std::int64_t> selectedSample() const
    {
        if (selectedIndex_ < 0 || selectedIndex_ >= engine_.markerCount())
            return std::nullopt;
        return engine_.markerSample(selectedIndex_);
    }

    bool nameEditActive() const
    {
        if (auto* body = dynamic_cast<Body*>(getContentComponent()))
            return body->nameEditActive();
        return false;
    }

    void showSelected(int index)
    {
        selectedIndex_ = index;
        if (auto* body = dynamic_cast<Body*>(getContentComponent()))
            body->showSelection(index);
    }

    void refreshNow()
    {
        if (auto* body = dynamic_cast<Body*>(getContentComponent()))
            body->refresh();
    }

private:
    class Body : public juce::Component
    {
    public:
        explicit Body(MarkersWindow& owner)
            : owner_(owner)
        {
            addAndMakeVisible(viewport_);
            viewport_.setViewedComponent(&column_, false);
            viewport_.setScrollBarsShown(true, false);
        }

        ~Body() override
        {
            viewport_.setViewedComponent(nullptr, false);
        }

        void refresh()
        {
            const int count = owner_.engine_.markerCount();
            if (count == built_ && owner_.engine_.markerRevision() == revision_)
                return;
            built_ = count;
            revision_ = owner_.engine_.markerRevision();
            rows_.clear();
            if (owner_.selectedIndex_ >= count)
                owner_.selectedIndex_ = count - 1;
            for (int index = 0; index < count; ++index)
            {
                auto row = std::make_unique<Row>(owner_, index);
                column_.addAndMakeVisible(*row);
                row->setChosen(index == owner_.selectedIndex_);
                rows_.push_back(std::move(row));
            }
            if (owner_.keys_ != nullptr)
                for (auto& row : rows_)
                    bindToolKeys(*row, *owner_.keys_);
            resized();
        }

        bool nameEditActive() const
        {
            for (const auto& row : rows_)
                if (row->nameBeingEdited())
                    return true;
            return false;
        }

        void showSelection(int index)
        {
            for (int row = 0; row < static_cast<int>(rows_.size()); ++row)
                rows_[static_cast<std::size_t>(row)]->setChosen(row == index);
        }

        void resized() override
        {
            viewport_.setBounds(getLocalBounds());
            const int width = std::max(1, viewport_.getMaximumVisibleWidth());
            const int height = std::max(getHeight(), 8 + static_cast<int>(rows_.size()) * 36);
            column_.setSize(width, height);
            auto area = column_.getLocalBounds().reduced(8, 8);
            for (auto& row : rows_)
            {
                row->setBounds(area.removeFromTop(32));
                area.removeFromTop(4);
            }
        }

        void paint(juce::Graphics& graphics) override
        {
            graphics.fillAll(theme::background);
        }

    private:
        class Row : public juce::Component
        {
        public:
            Row(MarkersWindow& owner, int index)
                : owner_(owner),
                  index_(index)
            {
                addAndMakeVisible(jump_);
                addAndMakeVisible(name_);
                addAndMakeVisible(remove_);
                addMouseListener(this, true);
                const double rate = owner_.engine_.preferredSampleRate() > 0.0 ? owner_.engine_.preferredSampleRate() : 48000.0;
                jump_.setButtonText(timecodeText(owner_.engine_.markerSample(index_), rate));
                jump_.setMouseClickGrabsKeyboardFocus(false);
                jump_.setWantsKeyboardFocus(false);
                name_.setText(owner_.engine_.markerName(index_), juce::dontSendNotification);
                name_.setEditable(false, true, false);
                name_.setWantsKeyboardFocus(false);
                name_.onTextChange = [this]
                {
                    owner_.engine_.setMarkerName(index_, name_.getText());
                };
                jump_.onClick = [this] { choose(); };
                remove_.setButtonText(kMarkerDeleteItem);
                remove_.setMouseClickGrabsKeyboardFocus(false);
                remove_.setWantsKeyboardFocus(false);
                remove_.onClick = [this] { owner_.askDelete(index_); };
            }

            void setChosen(bool chosen)
            {
                if (chosen_ == chosen)
                    return;
                chosen_ = chosen;
                repaint();
            }

            bool nameBeingEdited() const
            {
                return name_.isBeingEdited();
            }

            void resized() override
            {
                auto area = getLocalBounds();
                jump_.setBounds(area.removeFromLeft(96).reduced(0, 2));
                area.removeFromLeft(6);
                remove_.setBounds(area.removeFromRight(72).reduced(0, 2));
                area.removeFromRight(6);
                name_.setBounds(area);
            }

            void paint(juce::Graphics& graphics) override
            {
                if (! chosen_)
                    return;
                graphics.setColour(theme::buttonOn);
                graphics.fillRect(getLocalBounds());
            }

            void mouseDown(const juce::MouseEvent& event) override
            {
                if (event.mods.isPopupMenu())
                {
                    owner_.selectFromRow(index_);
                    owner_.showDeleteMenu(index_);
                    return;
                }
                if (event.eventComponent == &remove_)
                    return;
                choose();
            }

        private:
            void choose()
            {
                owner_.selectFromRow(index_);
                owner_.engine_.transportLocate(owner_.engine_.markerSample(index_));
            }

            MarkersWindow& owner_;
            int index_ = 0;
            bool chosen_ = false;
            juce::TextButton jump_;
            juce::Label name_;
            juce::TextButton remove_;
        };

        MarkersWindow& owner_;
        juce::Viewport viewport_;
        juce::Component column_;
        std::vector<std::unique_ptr<Row>> rows_;
        int built_ = -1;
        int revision_ = -1;
    };

    void timerCallback() override
    {
        if (! isVisible())
            return;
        if (auto* body = dynamic_cast<Body*>(getContentComponent()))
            body->refresh();
    }

    void selectFromRow(int index)
    {
        showSelected(index);
        if (onSelect_ != nullptr)
            onSelect_(index);
    }

    void askDelete(int index)
    {
        if (onDelete_ == nullptr)
            return;
        juce::Component::SafePointer<MarkersWindow> safe(this);
        juce::MessageManager::callAsync([safe, index]
        {
            if (safe != nullptr && safe->onDelete_ != nullptr)
                safe->onDelete_(index);
        });
    }

    void showDeleteMenu(int index)
    {
        juce::PopupMenu menu;
        menu.addItem(1, kMarkerDeleteItem);
        juce::Component::SafePointer<MarkersWindow> safe(this);
        menu.showMenuAsync(juce::PopupMenu::Options().withMousePosition(),
                           [safe, index](int result)
                           {
                               if (safe == nullptr || result != 1)
                                   return;
                               safe->askDelete(index);
                           });
    }

    AudioEngine& engine_;
    AppSettings& settings_;
    juce::KeyListener* keys_ = nullptr;
    std::function<void(int)> onSelect_;
    std::function<void(int)> onDelete_;
    int selectedIndex_ = -1;
};

void MainComponent::selectMarker(int index)
{
    selectedMarkerIndex_ = index;
    timeline_.setSelectedMarker(index);
    if (auto* window = dynamic_cast<MarkersWindow*>(markersWindow_.get()))
        window->showSelected(index);
}

void MainComponent::deleteMarkerIndex(int index)
{
    if (! engine_.deleteMarker(index))
        return;
    selectedMarkerIndex_ = markerIndexAfterDelete(selectedMarkerIndex_, index, engine_.markerCount());
    timeline_.setSelectedMarker(selectedMarkerIndex_);
    if (auto* window = dynamic_cast<MarkersWindow*>(markersWindow_.get()))
    {
        window->showSelected(selectedMarkerIndex_);
        window->refreshNow();
    }
    refresh();
}

std::optional<std::int64_t> MainComponent::markerPlaySample() const
{
    auto* window = dynamic_cast<MarkersWindow*>(markersWindow_.get());
    if (window == nullptr)
        return std::nullopt;
    const auto sample = window->selectedSample();
    if (! sample.has_value())
        return std::nullopt;
    const bool stopped = engine_.transportView().mode == TransportMode::stopped;
    const bool startingPlayback = stopped && ! engine_.isRecordReady();
    return playSampleFromSelectedMarker(window->isVisible(),
                                        window->nameEditActive(),
                                        true,
                                        *sample,
                                        startingPlayback);
}

void MainComponent::toggleMarkers()
{
    if (markersWindow_ == nullptr)
    {
        markersWindow_ = std::make_unique<MarkersWindow>(engine_, settings_, keys_.get(),
                                                         [this](int index) { selectMarker(index); },
                                                         [this](int index) { deleteMarkerIndex(index); });
        if (auto* window = dynamic_cast<MarkersWindow*>(markersWindow_.get()))
            window->showSelected(selectedMarkerIndex_);
    }
    const bool show = ! markersWindow_->isVisible();
    markersWindow_->setVisible(show);
    markersButton_.setToggleState(show, juce::dontSendNotification);
    if (show)
        markersWindow_->toFront(true);
}

void MainComponent::toggleTakeover()
{
    if (takeover_ == nullptr)
        takeover_ = std::make_unique<TakeoverWindow>(engine_, settings_);
    takeover_->toggle();
    takeoverButton_.setToggleState(takeover_->isVisible(), juce::dontSendNotification);
}

void MainComponent::offerTakeover()
{
    if (! engine_.hasSession())
        return;
    const auto path = engine_.sessionFolder().getFullPathName();
    if (path.isEmpty() || path == takeoverOfferedFor_)
        return;
    takeoverOfferedFor_ = path;
    if (takeover_ == nullptr)
        takeover_ = std::make_unique<TakeoverWindow>(engine_, settings_);
    takeover_->showOffer();
    takeoverButton_.setToggleState(true, juce::dontSendNotification);
}

void MainComponent::saveSession()
{
    engine_.saveSession();
    refresh();
}

void MainComponent::saveSessionAs()
{
    if (engine_.recordingLocked())
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                               "Unlock recording first",
                                               "Click the padlock to unlock before saving a copy.");
        return;
    }
    if (engine_.transportView().mode == TransportMode::recording)
    {
        juce::AlertWindow::showOkCancelBox(
            juce::MessageBoxIconType::WarningIcon,
            "Stop recording first",
            "Save As copies the whole session, including the audio files. Recording has to stop before the copy starts.",
            "Stop recording",
            "Cancel",
            nullptr,
            juce::ModalCallbackFunction::create([this](int result)
            {
                if (result == 0)
                    return;
                engine_.transportStop();
                chooseSaveAsDestination();
            }));
        return;
    }
    chooseSaveAsDestination();
}

void MainComponent::chooseSaveAsDestination(std::function<void(bool saved)> then)
{
    if (fileChooser_ != nullptr)
    {
        if (then != nullptr)
            then(false);
        return;
    }

    fileChooser_ = std::make_unique<juce::FileChooser>("Save a Copy of This Session",
                                                       engine_.suggestedSessionFolder().getParentDirectory(),
                                                       juce::String(),
                                                       true);
    fileChooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectDirectories
                                  | juce::FileBrowserComponent::warnAboutOverwriting,
                              [this, then](const juce::FileChooser& chooser)
                              {
                                  const auto chosen = chooser.getResult();
                                  juce::MessageManager::callAsync([this, chosen, then]
                                  {
                                      fileChooser_.reset();
                                      if (chosen.getFullPathName().isEmpty() || ! engine_.beginSessionCopy(chosen))
                                      {
                                          if (then != nullptr)
                                              then(false);
                                          refresh();
                                          return;
                                      }
                                      if (then != nullptr)
                                          afterCopy_ = then;
                                      refresh();
                                  });
                              });
}

void MainComponent::importRecordings()
{
    if (engine_.recordingLocked())
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                               "Unlock recording first",
                                               "Click the padlock to unlock. Recording stays locked until you do.");
        return;
    }
    if (engine_.isRecording())
    {
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                               "Stop recording first",
                                               "Stop the take before importing.");
        return;
    }
    if (fileChooser_ != nullptr)
        return;

    fileChooser_ = std::make_unique<juce::FileChooser>("Import a Recording Folder",
                                                       engine_.suggestedSessionFolder(),
                                                       juce::String(),
                                                       true);
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                              [this](const juce::FileChooser& chooser)
                              {
                                  const auto chosen = chooser.getResult();
                                  juce::MessageManager::callAsync([this, chosen]
                                  {
                                      fileChooser_.reset();
                                      if (chosen.getFullPathName().isNotEmpty())
                                          engine_.importRecordingFolder(chosen);
                                      refresh();
                                  });
                              });
}

void MainComponent::openRecent(int index)
{
    const auto sessions = engine_.recentSessions();
    if (index < 0 || index >= sessions.size())
        return;
    const auto folder = juce::File(sessions[index]);
    runAfterUnsavedCheck([this, folder]
    {
        if (engine_.loadSessionFrom(folder))
            offerTakeover();
        showSessionRateNotice(engine_);
        refresh();
    });
}

void MainComponent::showOpenMenu()
{
    juce::PopupMenu menu;
    const auto sessions = engine_.recentSessions();
    if (sessions.isEmpty())
        menu.addItem(-1, "No recent sessions", false);
    for (int index = 0; index < sessions.size() && index < 10; ++index)
        menu.addItem(100 + index, juce::File(sessions[index]).getFileName());
    menu.addSeparator();
    menu.addItem(2, "Browse...");
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&openButton_),
                       [this](int result)
                       {
                           if (result == 2)
                               openSession();
                           else if (result >= 100 && result < 110)
                               openRecent(result - 100);
                       });
}

void MainComponent::mouseDown(const juce::MouseEvent& event)
{
    if (! timeline_.goFieldIs(event.eventComponent))
        timeline_.releaseGoFocus();
}

class CopyProgressWindow : public juce::DocumentWindow,
                           private juce::Timer
{
public:
    explicit CopyProgressWindow(double& value)
        : juce::DocumentWindow("Saving a copy", theme::background, 0),
          value_(value),
          bar_(value_)
    {
        setUsingNativeTitleBar(true);
        auto* content = new juce::Component();
        content->addAndMakeVisible(label_);
        content->addAndMakeVisible(bar_);
        label_.setJustificationType(juce::Justification::centredLeft);
        label_.setText("Saving a copy", juce::dontSendNotification);
        setContentOwned(content, false);
        centreWithSize(380, 110);
        startTimerHz(8);
        setVisible(true);
        setAlwaysOnTop(true);
        resized();
    }

    void closeButtonPressed() override
    {
    }

    void resized() override
    {
        juce::DocumentWindow::resized();
        if (auto* content = getContentComponent())
        {
            auto area = content->getLocalBounds().reduced(16, 14);
            label_.setBounds(area.removeFromTop(22));
            area.removeFromTop(8);
            bar_.setBounds(area.removeFromTop(18));
        }
    }

private:
    void timerCallback() override
    {
        label_.setText("Saving a copy   " + juce::String(juce::roundToInt(value_ * 100.0)) + "%",
                       juce::dontSendNotification);
    }

    double& value_;
    juce::Label label_;
    juce::ProgressBar bar_;
};

void MainComponent::syncCopyProgress()
{
    const auto failure = engine_.takeCopyFailure();
    if (failure.isNotEmpty())
    {
        copyFailedSeen_ = true;
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                               "Could not save the copy",
                                               failure);
    }

    const float progress = engine_.sessionCopyProgress();
    if (progress < 0.0f)
    {
        copyWindow_.reset();
        if (copyWasRunning_ || engine_.hasCopyFinishedHandler())
        {
            const bool wasRunning = copyWasRunning_;
            copyWasRunning_ = false;
            const bool ok = ! copyFailedSeen_;
            copyFailedSeen_ = false;
            if (wasRunning && afterCopy_ != nullptr)
            {
                auto next = std::move(afterCopy_);
                next(ok);
            }
            if (engine_.hasCopyFinishedHandler())
                engine_.notifyCopyFinished(ok);
        }
        else
        {
            copyFailedSeen_ = false;
        }
        return;
    }
    copyWasRunning_ = true;

    copyProgressValue_ = static_cast<double>(progress);
    if (copyWindow_ == nullptr)
        copyWindow_ = std::make_unique<CopyProgressWindow>(copyProgressValue_);
}

class HelpWindow : public juce::DocumentWindow
{
public:
    explicit HelpWindow(AppSettings& settings)
        : juce::DocumentWindow(versionLabel(), theme::panel, juce::DocumentWindow::closeButton),
          settings_(settings)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(new Body(), true);
        const int characters = static_cast<int>(shortcutHelpText().size());
        prepareRememberedWindow(*this, settings_, "windowHelp", helpWindowWidth(), helpWindowHeightFor(characters), 480, 280);
        setVisible(false);
    }

    ~HelpWindow() override
    {
        const int characters = static_cast<int>(shortcutHelpText().size());
        saveRememberedWindow(*this, settings_, "windowHelp", helpWindowWidth(), helpWindowHeightFor(characters));
    }

    void closeButtonPressed() override
    {
        const int characters = static_cast<int>(shortcutHelpText().size());
        saveRememberedWindow(*this, settings_, "windowHelp", helpWindowWidth(), helpWindowHeightFor(characters));
        setVisible(false);
    }

private:
    class Body : public juce::Component
    {
    public:
        Body()
        {
            text_.setMultiLine(true, true);
            text_.setReadOnly(true);
            text_.setScrollbarsShown(true);
            text_.setCaretVisible(false);
            text_.setText(juce::String::fromUTF8(shortcutHelpText().c_str()), juce::dontSendNotification);
            text_.setColour(juce::TextEditor::backgroundColourId, theme::background);
            text_.setColour(juce::TextEditor::textColourId, theme::text);
            text_.setColour(juce::TextEditor::outlineColourId, theme::panelEdge);
            text_.setFont(juce::Font(juce::FontOptions(14.0f).withName(juce::Font::getDefaultMonospacedFontName())));
            addAndMakeVisible(text_);
        }

        void resized() override
        {
            text_.setBounds(getLocalBounds().reduced(8));
        }

    private:
        juce::TextEditor text_;
    };

    AppSettings& settings_;
};

void MainComponent::showHelp()
{
    if (helpWindow_ == nullptr)
        helpWindow_ = std::make_unique<HelpWindow>(settings_);
    const bool show = ! helpWindow_->isVisible();
    helpWindow_->setVisible(show);
    if (show)
        helpWindow_->toFront(true);
}

void MainComponent::setPeakMode(bool peak, bool fromUser)
{
    showPeak_ = peak;
    showRadio(rmsButton_, peakButton_, showPeak_);
    referenceBox_.setEnabled(! showPeak_);
    referenceLabel_.setEnabled(! showPeak_);
    if (fromUser)
    {
        engine_.setSessionMeters(showPeak_, rmsReferenceDb_);
        engine_.noteSessionEdit();
    }
    pluginPage_.setMeterMode(showPeak_, rmsReferenceDb_);
    refresh();
}

void MainComponent::setRmsReference(int db, bool fromUser)
{
    rmsReferenceDb_ = normaliseRmsReferenceDb(db);
    settings_.saveRmsReferenceDb(rmsReferenceDb_);
    referenceBox_.setSelectedId(referenceIdFor(rmsReferenceDb_), juce::dontSendNotification);
    if (fromUser)
    {
        engine_.setSessionMeters(showPeak_, rmsReferenceDb_);
        engine_.noteSessionEdit();
    }
    pluginPage_.setMeterMode(showPeak_, rmsReferenceDb_);
    refresh();
}

void MainComponent::openSession()
{
    if (fileChooser_ != nullptr)
        return;

    runAfterUnsavedCheck([this]
    {
    if (fileChooser_ != nullptr)
        return;
    fileChooser_ = std::make_unique<juce::FileChooser>("Open a Session",
                                                       engine_.suggestedSessionFolder(),
                                                       "*.youhost",
                                                       true);
    fileChooser_->launchAsync(juce::FileBrowserComponent::openMode
                                  | juce::FileBrowserComponent::canSelectFiles
                                  | juce::FileBrowserComponent::canSelectDirectories,
                              [this](const juce::FileChooser& chooser)
                              {
                                  const auto chosen = chooser.getResult();
                                  juce::MessageManager::callAsync([this, chosen]
                                  {
                                      fileChooser_.reset();
                                      if (chosen.getFullPathName().isNotEmpty())
                                      {
                                          if (engine_.loadSessionFrom(chosen))
                                              offerTakeover();
                                          showSessionRateNotice(engine_);
                                      }
                                      refresh();
                                  });
                              });
    });
}

void MainComponent::timerCallback()
{
    // The card-open branch below skips pollDeviceStats, which used to be the
    // only heartbeat. An idle message thread was then logged as a stall that
    // grew for as long as the card stayed up.
    engine_.beatMessageThread();
    engine_.watchClockSync();
    if (++pollDivider_ >= 6)
    {
        pollDivider_ = 0;
        engine_.sampleLiveCpu();
        if (! (engine_.deviceSetupLocked() && engine_.deviceIsOpen() && ! engine_.deviceLost()))
            engine_.pollDeviceStats();
        // A locked card still has to notice when SoundGrid's channel list grows.
        engine_.recheckOpenChannels();
        engine_.maintainSession();
        if (++diskPoll_ >= 10)
        {
            diskPoll_ = 0;
            recordingMinutes_ = 0;
            recordedMinutes_ = 0;
            if (engine_.hasSession() && engine_.sessionFolder().isDirectory())
            {
                int channels = 0;
                const int visible = engine_.visibleChannels();
                for (int channel = 0; channel < visible; ++channel)
                    if (engine_.channelListen(channel) == ChannelListen::record)
                        ++channels;
                const double rate = engine_.preferredSampleRate();
                recordingMinutes_ = recordingMinutesRemaining(engine_.sessionFolder().getBytesFreeOnVolume(),
                                                              rate,
                                                              channels,
                                                              engine_.wavBitDepth());
                recordedMinutes_ = recordingMinutesFromSamples(engine_.recordedSampleCount(), rate);
            }
            diskTimeLabel_.setText(juce::String(formatDiskRecordingTime(recordedMinutes_, recordingMinutes_)),
                                   juce::dontSendNotification);
        }
    }
    syncCopyProgress();
    refresh();
}

void MainComponent::onPluginSlot(int channel)
{
    if (channel < 0)
    {
        refresh();
    }
    else
    {
        pluginPage_.refreshChannel(channel);
        publishMeters(false);
        repaint(statusArea_);
        repaint(hintArea_);
    }
}

void MainComponent::publishMeters(bool repaintLevels)
{
    auto transport = engine_.transportView();
    const bool recording = transport.mode == TransportMode::recording;
    const int channels = engine_.visibleChannels();
    const auto strips = engine_.displayStrips(channels);
    std::vector<BridgeCell> cells;
    cells.reserve(strips.size());
    for (const auto& item : strips)
    {
        BridgeCell cell;
        if (item.kind == StripKind::groupHeader)
        {
            cell.header = true;
            cell.group = item.group;
            cell.color = engine_.groupColor(item.group);
            cell.collapsed = engine_.groupCollapsed(item.group);
            cell.title = engine_.groupName(item.group);
            for (int channel = 0; channel < channels; ++channel)
            {
                if (engine_.channelGroup(channel) != item.group)
                    continue;
                ++cell.memberCount;
                const auto listen = engine_.channelListen(channel);
                if (listen == ChannelListen::record)
                    ++cell.membersRecord;
                else if (listen == ChannelListen::input)
                    ++cell.membersInput;
                if (channelListenAudible(listen))
                    ++cell.membersOn;
                const float level = showPeak_ ? engine_.peakFor(channel) : engine_.rmsFor(channel);
                if (showPeak_)
                    cell.reading.peak = std::max(cell.reading.peak, level);
                else
                    cell.reading.rms = std::max(cell.reading.rms, level);
                cell.reading.clipped = cell.reading.clipped || engine_.clipFor(channel);
            }
        }
        else
        {
            cell.channel = item.channel;
            cell.color = engine_.channelColor(item.channel);
            cell.selected = engine_.isChannelSelected(item.channel);
            cell.title = engine_.channelName(item.channel);
            cell.shield = engine_.channelProtected(item.channel);
            cell.reading.rms = engine_.rmsFor(item.channel);
            cell.reading.peak = engine_.peakFor(item.channel);
            cell.reading.clipped = engine_.clipFor(item.channel);
            cell.reading.hasInput = engine_.inputActive(item.channel);
            const auto listen = engine_.channelListen(item.channel);
            cell.reading.listen = static_cast<int>(listen);
            cell.reading.recordArmed = channelListenRecords(listen);
            cell.reading.recordLive = recording && cell.reading.recordArmed && cell.reading.hasInput;
            cell.pdc = engine_.channelPdcText(item.channel);
        }
        cells.push_back(std::move(cell));
    }
    meterGrid_.setCells(std::move(cells), showPeak_, rmsReferenceDb_, repaintLevels);
}

void MainComponent::refresh()
{
    showSessionRateNotice(engine_);
    if (recordLock_ != nullptr)
        recordLock_->setLocked(engine_.recordLockArmed());
    const bool recording = engine_.isRecording();
    const bool showArmHint = engine_.isRecordReady() && ! recording;
    if (showArmHint != armHintVisible_)
    {
        armHintVisible_ = showArmHint;
        resized();
    }
    const bool armedLock = engine_.recordLockArmed();
    const bool lockedNow = engine_.recordingLocked();
    if (lockedNow != lockLayout_)
        repaint(transportRowArea_);
    lockLayout_ = lockedNow;
    diskTimeLabel_.setColour(juce::Label::textColourId,
                             lockedNow ? juce::Colour(kRecordLockLocked) : theme::text);
    const bool fileOk = recordActionAllowed(RecordDisrupt::newSession, recording, armedLock);
    newButton_.setEnabled(fileOk);
    openButton_.setEnabled(fileOk);
    stopButton_.setEnabled(recordActionAllowed(RecordDisrupt::stop, recording, armedLock));
    recButton_.setEnabled(recordActionAllowed(RecordDisrupt::recToggle, recording, armedLock));
    const bool listenOk = recordActionAllowed(RecordDisrupt::globalListen, recording, armedLock);
    globalRecButton_.setEnabled(listenOk);
    globalInputButton_.setEnabled(listenOk);
    globalOffButton_.setEnabled(listenOk);
    meterGrid_.setListenChangesEnabled(listenOk);
    const bool loading = engine_.isLoadingPlugins();
    if (loading != heavyPaintSuspended_)
    {
        heavyPaintSuspended_ = loading;
        meterGrid_.setBufferedToImage(loading);
        pluginPage_.setBufferedToImage(loading);
        timeline_.setBufferedToImage(loading);
        heavyPaintHeld_ = false;
    }
    if (loading && heavyPaintHeld_)
    {
        repaint(statusArea_);
        repaint(hintArea_);
        return;
    }

    latencyReadout_.setNumbers(engine_.latencyNumbers());
    GroupLatencyLine groupLines[kMaxDisplayGroups];
    const int groupLinesCount = engine_.copyGroupLatency(groupLines, kMaxDisplayGroups);
    latencyReadout_.setGroupLines(groupLines, groupLinesCount);
    const auto numbers = engine_.latencyNumbers();
    if (numbers.deviceOpen)
    {
        latencyLabel_.setText("Delay " + juce::String(samplesToMilliseconds(numbers.compensationSamples, numbers.sampleRate), 1)
                                  + " ms   USB " + juce::String(samplesToMilliseconds(numbers.roundTripSamples, numbers.sampleRate), 1)
                                  + " ms",
                              juce::dontSendNotification);
    }
    else
    {
        latencyLabel_.setText("No device", juce::dontSendNotification);
    }

    auto transport = engine_.transportView();
    if (transport.naturalEnd || transport.failed)
    {
        engine_.finishTransport();
        transport = engine_.transportView();
    }
    if (transport.mode == TransportMode::recording)
        engine_.touchSession();
    timeline_.setWaveformGain(engine_.waveformGain());
    const bool editorsOpen = engine_.hasOpenPluginEditor();
    const bool transportMoving = transport.mode == TransportMode::playing || transport.mode == TransportMode::recording;
    if (! editorsOpen || transportMoving || transport.position != lastTimelinePosition_
        || static_cast<int>(transport.mode) != lastTimelineMode_)
    {
        timeline_.setTransport(transport);
        lastTimelinePosition_ = transport.position;
        lastTimelineMode_ = static_cast<int>(transport.mode);
    }
    timeLabel_.setText(timecodeText(transport.position, transport.sampleRate), juce::dontSendNotification);
    const bool showingRecord = transport.mode == TransportMode::recording;
    const bool playing = transport.mode == TransportMode::playing;
    timeLabel_.setColour(juce::Label::textColourId, showingRecord ? juce::Colours::white : theme::text);
    timeLabel_.setColour(juce::Label::backgroundColourId, showingRecord ? juce::Colour(0xff8d2430) : theme::panel);
    modeLabel_.setText(playing ? "PLAYBACK" : showingRecord ? "RECORD" : juce::String(), juce::dontSendNotification);
    modeLabel_.setColour(juce::Label::textColourId, playing ? theme::amber : theme::red);
    const bool blink = engine_.isRecordReady() && ! showingRecord && ((juce::Time::getMillisecondCounter() / 450u) % 2u) == 0u;
    recButton_.setToggleState(showingRecord || blink, juce::dontSendNotification);
    playButton_.setToggleState(playing, juce::dontSendNotification);
    scannerButton_.setToggleState(scanner_.isVisible(), juce::dontSendNotification);
    dropoutsButton_.setToggleState(dropouts_.isVisible(), juce::dontSendNotification);
    cpuButton_.setToggleState(cpu_.isVisible(), juce::dontSendNotification);
    gigButton_.setToggleState(gig_.isVisible(), juce::dontSendNotification);
    latencyButton_.setToggleState(latencyWindow_ != nullptr && latencyWindow_->isVisible(), juce::dontSendNotification);
    markersButton_.setToggleState(markersWindow_ != nullptr && markersWindow_->isVisible(), juce::dontSendNotification);
    if (engine_.markerRevision() != markerRevisionSeen_)
    {
        markerRevisionSeen_ = engine_.markerRevision();
        std::vector<std::pair<std::int64_t, juce::String>> marks;
        marks.reserve(static_cast<std::size_t>(engine_.markerCount()));
        for (int index = 0; index < engine_.markerCount(); ++index)
            marks.emplace_back(engine_.markerSample(index), engine_.markerName(index));
        timeline_.setMarkers(marks);
        timeline_.setSelectedMarker(selectedMarkerIndex_);
    }
    latencyReadout_.setAlignGroup(engine_.alignGroup());
    setupButton_.setToggleState(setupWindow_ != nullptr && setupWindow_->isVisible(), juce::dontSendNotification);
    allButton_.setToggleState(engine_.groupsAreExpanded(), juce::dontSendNotification);
    hideButton_.setToggleState(engine_.groupsAreHidden(), juce::dontSendNotification);
    leftScale_.setScale(showPeak_, rmsReferenceDb_, false);
    rightScale_.setScale(showPeak_, rmsReferenceDb_, true);

    // Plugin editors, especially Waves, draw on this same thread. Meters and
    // the rack stay live, but they do not repaint on every 30 Hz tick while a
    // plugin window is open.
    ++editorPaintTick_;
    const bool lightEditors = editorsOpen && (editorPaintTick_ % 3) != 0;
    if (! lightEditors)
        publishMeters(false);
    layoutMeters();
    pluginPage_.setMeterMode(showPeak_, rmsReferenceDb_);
    if (! lightEditors)
        pluginPage_.refresh();
    const int cpuNow = engine_.callbackCpuPercent();
    std::string statusKey = engine_.missingCardStatus().isNotEmpty() ? engine_.missingCardStatus().toStdString()
                                                                     : engine_.cardMenuName().toStdString();
    statusKey += "|";
    statusKey += std::to_string(engine_.inputCount());
    statusKey += "|";
    statusKey += std::to_string(engine_.outputCount());
    statusKey += "|";
    statusKey += engine_.wavBitDepthLabel().toStdString();
    if (engine_.hasSession())
        statusKey += engine_.sessionName().toStdString();
    if (statusKey != lastStatusWithoutCpu_)
    {
        lastStatusWithoutCpu_ = std::move(statusKey);
        repaint(statusArea_);
    }
    else if (cpuNow != lastCpuPercent_)
    {
        lastCpuPercent_ = cpuNow;
        repaint(cpuStatusArea_);
    }
    else
        lastCpuPercent_ = cpuNow;
    if (pollDivider_ == 0 || page_ != hintPage_)
    {
        hintPage_ = page_;
        repaint(hintArea_);
        if (! bannerArea_.isEmpty())
            repaint(bannerArea_);
    }
    const auto& syncState = engine_.syncLostState();
    if (syncOverlay_.sync(syncState))
    {
        const bool show = syncOverlay_.place() != SyncLostChrome::hidden;
        if (show)
            placeSyncOverlay();
        syncOverlay_.setVisible(show);
        if (! show)
            syncDialog_.setVisible(false);
    }
    if (syncOverlay_.place() == SyncLostChrome::corner && ! syncDialog_.isVisible())
        syncOverlay_.setBlinkPhase(syncLostBlink(juce::Time::getMillisecondCounter()));
    engine_.pluginCatalogue().startIfEmpty();
    const auto& pluginState = engine_.pluginNotice();
    if (pluginNotice_.sync(pluginState))
    {
        const bool show = pluginState.kind != PluginNoticeKind::none;
        pluginNotice_.setVisible(show);
        if (show)
            placePluginNotice();
    }
    if (pluginNoticeBlinks(pluginState.kind))
        pluginNotice_.setBlinkPhase(syncLostBlink(juce::Time::getMillisecondCounter()));
    if (syncDialog_.isVisible())
    {
        if (syncOverlay_.place() == SyncLostChrome::hidden)
            syncDialog_.setVisible(false);
        else
            syncDialog_.setMessage(syncLostExplanation(engine_.syncLostState()));
    }
    if (loading)
        heavyPaintHeld_ = true;
}

void MainComponent::toggleSetup()
{
    if (setupWindow_ == nullptr)
        return;
    const bool show = ! setupWindow_->isVisible();
    setupWindow_->setVisible(show);
    if (show)
        setupWindow_->toFront(true);
}

void MainComponent::paint(juce::Graphics& graphics)
{
    graphics.fillAll(theme::background);
    graphics.setColour(juce::Colour(0xff5c677c));
    graphics.fillRect(fileRule_);
    graphics.fillRect(transportRule_);
    graphics.fillRect(scanTick_);
    graphics.setColour(theme::text);
    graphics.setFont(juce::Font(juce::FontOptions(18.0f)));
    graphics.drawText(versionLabel(), titleArea_, juce::Justification::centredLeft, false);

    const auto numbers = engine_.latencyNumbers();
    const auto cardStatus = engine_.missingCardStatus();
    std::string device = cardStatus.isNotEmpty() ? cardStatus.toStdString() : engine_.cardMenuName().toStdString();
    std::string io;
    std::string rate;
    if (numbers.deviceOpen && numbers.sampleRate > 0.0)
    {
        io = std::to_string(engine_.inputCount()) + " in / " + std::to_string(engine_.outputCount()) + " out";
        rate = juce::String(numbers.sampleRate / 1000.0, 1).toStdString() + " kHz";
    }
    else if (engine_.missingCardStatus().isNotEmpty())
    {
        const auto view = engine_.channelView();
        io = std::to_string(view.visible) + " ch";
    }
    std::string session;
    if (engine_.hasSession())
        session = engine_.sessionName().toStdString();
    if (engine_.sessionIsOnInternalDisk())
        session += " disk";
    if (engine_.recordingVolumeWarning().isNotEmpty())
        session += " exFAT";
    const auto line = formatStatusLine(device, io, rate, engine_.wavBitDepthLabel().toStdString(),
                                       engine_.callbackCpuPercent(),
                                       session);

    graphics.setColour(theme::dim);
    graphics.setFont(statusFont_);
    graphics.drawText(juce::String(line), statusArea_, juce::Justification::centredLeft, false);

    if (engine_.recordingLocked() && lockTextArea_.getWidth() > 8)
    {
        graphics.setColour(juce::Colour(kRecordLockLocked));
        graphics.fillRoundedRectangle(lockTextArea_.toFloat(), 8.0f);
        graphics.setColour(juce::Colours::white);
        graphics.setFont(juce::Font(juce::FontOptions(16.0f).withStyle("Bold")));
        graphics.drawText("RECORDING LOCKED", lockTextArea_, juce::Justification::centred, true);
    }

    if (! engine_.microphoneGranted())
    {
        graphics.setColour(juce::Colour(0xff3a2a22));
        graphics.fillRoundedRectangle(bannerArea_.toFloat(), 8.0f);
        graphics.setColour(theme::amber);
        graphics.setFont(juce::Font(juce::FontOptions(13.0f)));
        graphics.drawFittedText("Microphone access is off, so inputs stay silent. Allow YouHost under "
                                "System Settings, Privacy & Security, Microphone, then press Retry.",
                                bannerArea_.reduced(12, 4).withTrimmedRight(96),
                                juce::Justification::centredLeft,
                                2);
    }

    if (! recordArmArea_.isEmpty())
    {
        graphics.setColour(juce::Colour(0xff5a1e28));
        graphics.fillRoundedRectangle(recordArmArea_.toFloat(), 6.0f);
        graphics.setColour(juce::Colour(0xffff3344));
        graphics.setFont(juce::Font(juce::FontOptions(15.0f).withStyle("Bold")));
        graphics.drawText(kRecordArmedHint, recordArmArea_.reduced(12, 0), juce::Justification::centredLeft, true);
    }

    juce::String hint = engine_.pluginLoadProgress();
    if (hint.isEmpty())
        hint = engine_.openError().isNotEmpty() ? engine_.openError() : juce::String();
    if (hint.isEmpty())
        hint = engine_.recordingVolumeWarning();
    if (hint.isEmpty())
        hint = engine_.rateWarning();
    if (hint.isEmpty() && page_ == 1)
        hint = "The channel number stays visible. Record blinks when armed. Play starts the take. Cmd+Space records immediately. T and R zoom the timeline. Live sound still passes through.";
    if (hint.isEmpty())
        hint = "The channel number stays visible. Drag a slot to move that plugin. Option-drag copies it. A drag is ignored while a plugin on that channel is still loading.";

    graphics.setColour(engine_.openError().isNotEmpty() || engine_.rateWarning().isNotEmpty()
                               || engine_.recordingVolumeWarning().isNotEmpty()
                           ? theme::red
                           : theme::fainter);
    graphics.setFont(juce::Font(juce::FontOptions(12.0f)));
    auto hintBounds = hintArea_;
    hintBounds.removeFromLeft(148);
    graphics.drawFittedText(hint, hintBounds, juce::Justification::centredLeft, 2);

    ensureLogo();
}

void MainComponent::ensureLogo()
{
    if (logoTried_)
        return;
    logoTried_ = true;

    juce::Array<juce::File> candidates;
#ifdef YOUHOST_RESOURCE_DIR
    candidates.add(juce::File(YOUHOST_RESOURCE_DIR).getChildFile("logo.png"));
#endif
    candidates.add(juce::File::getSpecialLocation(juce::File::currentExecutableFile).getSiblingFile("logo.png"));
    candidates.add(juce::File::getSpecialLocation(juce::File::currentApplicationFile).getChildFile("Contents/Resources/logo.png"));
    for (const auto& file : candidates)
    {
        if (! file.existsAsFile())
            continue;
        logo_ = juce::ImageFileFormat::loadFrom(file);
        if (logo_.isValid())
        {
            if (brand_ != nullptr)
                brand_->setLogo(logo_);
            return;
        }
    }
}

void MainComponent::layoutStatusLine()
{
    auto font = juce::Font(juce::FontOptions(13.0f).withName(juce::Font::getDefaultMonospacedFontName()));
    const int chars = statusLineChars();
    const int available = std::max(0, statusArea_.getWidth());
    if (chars > 0 && available > 0)
    {
        const float natural = juce::GlyphArrangement::getStringWidth(font, juce::String::repeatedString("0", chars));
        if (natural > static_cast<float>(available))
            font = font.withHeight(std::max(8.0f, font.getHeight() * static_cast<float>(available) / natural));
    }
    statusFont_ = font;

    float advance = 8.0f;
    if (chars > 0)
    {
        const float measured = juce::GlyphArrangement::getStringWidth(statusFont_, juce::String::repeatedString("0", chars));
        if (measured > 0.0f)
            advance = measured / static_cast<float>(chars);
    }
    const int cpuIndex = statusCpuColumnIndex();
    const int cpuX = static_cast<int>(std::floor(advance * static_cast<float>(cpuIndex)));
    const int cpuRight = static_cast<int>(std::ceil(advance * static_cast<float>(cpuIndex + kStatusCpuChars)));
    const int cpuWidth = std::max(1, cpuRight - cpuX);
    const int room = std::max(0, statusArea_.getWidth() - cpuX);
    cpuStatusArea_ = statusArea_.withTrimmedLeft(cpuX).withWidth(std::min(cpuWidth, room));
}

void MainComponent::resized()
{
    auto area = getLocalBounds().reduced(12);
    auto title = area.removeFromTop(22);
    const auto titleFont = juce::Font(juce::FontOptions(18.0f));
    const int titleWidth = std::max(90, static_cast<int>(std::ceil(juce::GlyphArrangement::getStringWidth(titleFont, versionLabel()))) + 12);
    titleArea_ = title.removeFromLeft(std::min(titleWidth, title.getWidth() / 2));
    statusArea_ = title;
    layoutStatusLine();
    area.removeFromTop(6);

    auto views = area.removeFromTop(34);
    newButton_.setBounds(views.removeFromLeft(46).reduced(0, 2));
    views.removeFromLeft(4);
    openButton_.setBounds(views.removeFromLeft(50).reduced(0, 2));
    views.removeFromLeft(4);
    saveButton_.setBounds(views.removeFromLeft(46).reduced(0, 2));
    views.removeFromLeft(4);
    saveAsButton_.setBounds(views.removeFromLeft(72).reduced(0, 2));
    views.removeFromLeft(8);
    setupButton_.setBounds(views.removeFromLeft(96).reduced(0, 2));
    views.removeFromLeft(4);
    gigButton_.setBounds(views.removeFromLeft(52).reduced(0, 2));
    views.removeFromLeft(8);
    groupButton_.setBounds(views.removeFromLeft(56).reduced(0, 2));
    views.removeFromLeft(4);
    allButton_.setBounds(views.removeFromLeft(40).reduced(0, 2));
    views.removeFromLeft(4);
    hideButton_.setBounds(views.removeFromLeft(48).reduced(0, 2));
    takeoverButton_.setBounds(views.removeFromRight(148).reduced(0, 2));
    views.removeFromRight(4);
    markersButton_.setBounds(views.removeFromRight(118).reduced(0, 2));
    views.removeFromRight(4);
    latencyButton_.setBounds(views.removeFromRight(108).reduced(0, 2));
    views.removeFromRight(4);
    cpuButton_.setBounds(views.removeFromRight(76).reduced(0, 2));
    views.removeFromRight(4);
    dropoutsButton_.setBounds(views.removeFromRight(124).reduced(0, 2));
    views.removeFromRight(4);
    pluginsButton_.setBounds(views.removeFromRight(88).reduced(0, 2));
    views.removeFromRight(4);
    recorderButton_.setBounds(views.removeFromRight(76).reduced(0, 2));
    auto scanGap = views.removeFromRight(28);
    scanTick_ = juce::Rectangle<int>(scanGap.getCentreX(), scanGap.getY() + 6, 1, std::max(8, scanGap.getHeight() - 12));
    scannerButton_.setBounds(views.removeFromRight(68).reduced(0, 2));

    auto fileGap = area.removeFromTop(4);
    fileRule_ = fileGap.withSizeKeepingCentre(fileGap.getWidth(), 1);
    auto transport = area.removeFromTop(kRecordLockRowHeight);
    transportRowArea_ = transport;
    markerButton_.setBounds(transport.removeFromRight(96).reduced(2, kTransportControlInsetY));
    constexpr int transportWidth = 72 + 64 + 64 + 72 + 84 + kRecordLockButtonWidth + 8 + 148;
    auto cluster = transport.withSizeKeepingCentre(transportWidth, transport.getHeight());
    const auto clusterBox = cluster;
    prevButton_.setBounds(cluster.removeFromLeft(72).reduced(2, kTransportControlInsetY));
    nextButton_.setBounds(cluster.removeFromLeft(64).reduced(2, kTransportControlInsetY));
    stopButton_.setBounds(cluster.removeFromLeft(64).reduced(2, kTransportControlInsetY));
    playButton_.setBounds(cluster.removeFromLeft(72).reduced(2, kTransportControlInsetY));
    recButton_.setBounds(cluster.removeFromLeft(84).reduced(2, kTransportControlInsetY));
    if (recordLock_ != nullptr)
        recordLock_->setBounds(cluster.removeFromLeft(kRecordLockButtonWidth).reduced(2, 0));
    cluster.removeFromLeft(8);
    timeLabel_.setBounds(cluster.removeFromLeft(148).reduced(0, 2));
    modeLabel_.setBounds(cluster.reduced(4, 8));
    {
        const int clusterLeft = transportRowArea_.getCentreX() - transportWidth / 2;
        auto disk = transportRowArea_.withWidth(juce::jmax(0, clusterLeft - transportRowArea_.getX() - 8));
        diskTimeLabel_.setBounds(disk.reduced(0, 6));
        const int gapLeft = clusterBox.getRight() + 8;
        const int gapRight = markerButton_.getX() - 4;
        lockTextArea_ = juce::Rectangle<int>(gapLeft,
                                             transportRowArea_.getY() + 4,
                                             std::max(0, gapRight - gapLeft),
                                             std::max(0, transportRowArea_.getHeight() - 8));
    }

    if (armHintVisible_)
    {
        area.removeFromTop(4);
        recordArmArea_ = area.removeFromTop(28);
    }
    else
    {
        recordArmArea_ = {};
    }

    auto transportGap = area.removeFromTop(4);
    transportRule_ = transportGap.withSizeKeepingCentre(transportGap.getWidth(), 1);
    auto tools = area.removeFromTop(32);
    rmsButton_.setBounds(tools.removeFromLeft(52).reduced(0, 2));
    peakButton_.setBounds(tools.removeFromLeft(58).reduced(0, 2));
    tools.removeFromLeft(8);
    referenceLabel_.setBounds(tools.removeFromLeft(52));
    referenceBox_.setBounds(tools.removeFromLeft(110).reduced(0, 2));
    tools.removeFromLeft(8);
    clearClipsButton_.setBounds(tools.removeFromLeft(96).reduced(0, 2));
    latencyLabel_.setBounds(tools.reduced(8, 0));

    const bool showBanner = ! engine_.microphoneGranted();
    retryButton_.setVisible(showBanner);
    if (showBanner)
    {
        area.removeFromTop(8);
        bannerArea_ = area.removeFromTop(48);
        retryButton_.setBounds(bannerArea_.removeFromRight(88).reduced(8, 10));
    }
    else
    {
        bannerArea_ = {};
    }

    area.removeFromTop(8);
    hintArea_ = area.removeFromBottom(32);
    if (brand_ != nullptr)
        brand_->setBounds(hintArea_.getX(), hintArea_.getY(), 148, hintArea_.getHeight());
    helpButton_.setBounds(getWidth() - 40, getHeight() - 36, 28, 28);
    hintArea_.removeFromRight(36);
    area.removeFromBottom(6);

    const bool recorder = page_ == 1;
    timeline_.setVisible(true);
    meterViewport_.setVisible(recorder);
    leftScale_.setVisible(recorder);
    rightScale_.setVisible(recorder);
    pluginPage_.setVisible(! recorder);

    const int automatic = recorder ? juce::jlimit(96, 180, getHeight() / 7)
                                   : juce::jlimit(88, 120, getHeight() / 10);
    const int timelineHeight = timelineHeight_ > 0 ? juce::jlimit(72, std::max(160, getHeight() / 2), timelineHeight_)
                                                   : automatic;
    timeline_.setBounds(area.removeFromTop(timelineHeight));
    area.removeFromTop(6);
    auto listenRow = area.removeFromTop(32);
    globalRecButton_.setBounds(listenRow.removeFromLeft(88).reduced(0, 2));
    listenRow.removeFromLeft(4);
    globalInputButton_.setBounds(listenRow.removeFromLeft(100).reduced(0, 2));
    listenRow.removeFromLeft(4);
    globalOffButton_.setBounds(listenRow.removeFromLeft(84).reduced(0, 2));
    area.removeFromTop(6);
    if (recorder)
    {
        bridgeArea_ = area;
        laidOutNatural_ = -1;
        layoutMeters();
    }
    else
    {
        bridgeArea_ = {};
        pluginPage_.setBounds(area);
    }
    if (syncOverlay_.isVisible())
        placeSyncOverlay();
    if (pluginNotice_.isVisible())
        placePluginNotice();
    if (syncDialog_.isVisible())
        placeSyncDialog();
    repaint();
}

void MainComponent::placePluginNotice()
{
    const auto kind = pluginNotice_.kind();
    const bool details = pluginNotice_.detailsOpen() || pluginNotice_.model().detailsOpen;
    const auto box = pluginNoticeBox(getWidth(), getHeight(), kind, details);
    pluginNotice_.setBounds(box.x, box.y, box.w, box.h);
    pluginNotice_.toFront(false);
}

void MainComponent::placeSyncOverlay()
{
    const auto box = syncOverlay_.place() == SyncLostChrome::corner
                         ? syncLostCornerBox(getWidth(), getHeight())
                         : syncLostCenterBox(getWidth(), getHeight());
    syncOverlay_.setBounds(box.x, box.y, box.w, box.h);
    syncOverlay_.toFront(false);
}

void MainComponent::placeSyncDialog()
{
    const auto box = syncLostDialogBox(getWidth(), getHeight());
    syncDialog_.setBounds(box.x, box.y, box.w, box.h);
    syncDialog_.toFront(false);
}

void MainComponent::showSyncRestoredDialog()
{
    if (syncOverlay_.place() == SyncLostChrome::hidden)
        return;
    syncDialog_.setMessage(syncLostExplanation(engine_.syncLostState()));
    placeSyncDialog();
    syncDialog_.setVisible(true);
    syncDialog_.toFront(false);
}

} // namespace youhost
