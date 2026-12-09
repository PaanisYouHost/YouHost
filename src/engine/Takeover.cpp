#include "Takeover.h"

#include <juce_core/juce_core.h>

#include <atomic>
#include <vector>

#if defined(__APPLE__)
#include <unistd.h>
#else
#include <unistd.h>
#endif

namespace youhost
{

#if defined(__APPLE__)
void takeoverHideAndCloseOtherApps();
void takeoverBlockOtherDevices(const std::string&, std::vector<std::string>&);
void takeoverUnblockDevices();
bool takeoverRunAdminScript(const std::string&, std::string&);
#endif

namespace
{

std::atomic<bool> active_ { false };
std::vector<std::string> blockedDevices_;
bool appNapChanged_ = false;
bool appNapPrevious_ = false;
bool wifiChanged_ = false;
std::string wifiPortSaved_;

juce::File takeoverDir()
{
    auto dir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                   .getChildFile("Ambient Audio")
                   .getChildFile("YouHost")
                   .getChildFile("takeover");
    dir.createDirectory();
    return dir;
}

std::string runCommand(const juce::String& command)
{
    juce::ChildProcess process;
    if (! process.start(command))
        return {};
    if (! process.waitForProcessToFinish(2500))
    {
        process.kill();
        return {};
    }
    return process.readAllProcessOutput().toStdString();
}

void startUserWatcher(int pid, const juce::File& restoreScript)
{
    const auto watcher = takeoverDir().getChildFile("user-watch.sh");
    juce::String body;
    body << "#!/bin/sh\n";
    body << "PID=" << pid << "\n";
    body << "RESTORE=\"" << restoreScript.getFullPathName() << "\"\n";
    body << "FLAG=\"" << takeoverDir().getChildFile("release").getFullPathName() << "\"\n";
    body << "while kill -0 \"$PID\" 2>/dev/null; do\n";
    body << "  if [ -f \"$FLAG\" ]; then break; fi\n";
    body << "  sleep 1\ndone\n";
    body << "if [ -f \"$RESTORE\" ]; then sh \"$RESTORE\"; rm -f \"$RESTORE\"; fi\n";
    watcher.replaceWithText(body);
    watcher.setExecutePermission(true);
    // sh exits after nohup, so this process is not the watcher's parent.
    juce::ChildProcess process;
    juce::StringArray args;
    args.add("/bin/sh");
    args.add("-c");
    args.add(juce::String("nohup \"") + watcher.getFullPathName() + "\" >/dev/null 2>&1 &");
    process.start(args);
    process.waitForProcessToFinish(1500);
}

void writeUserRestore(const juce::File& file)
{
    juce::String body = "#!/bin/sh\n";
    if (appNapChanged_)
    {
        if (appNapPrevious_)
            body += "defaults write NSGlobalDomain NSAppSleepDisabled -bool YES >/dev/null 2>&1 || true\n";
        else
            body += "defaults delete NSGlobalDomain NSAppSleepDisabled >/dev/null 2>&1 || true\n";
    }
    if (wifiChanged_ && ! wifiPortSaved_.empty())
        body += juce::String("networksetup -setairportpower ") + juce::String(wifiPortSaved_)
              + " on >/dev/null 2>&1 || true\n";
    body += "osascript -e 'tell application \"System Events\" to set visible of every process whose background only is false to true' >/dev/null 2>&1 || true\n";
    file.replaceWithText(body);
    file.setExecutePermission(true);
}

void applyAppNapOff()
{
    const auto current = runCommand("defaults read NSGlobalDomain NSAppSleepDisabled");
    appNapPrevious_ = current.find("1") != std::string::npos;
    appNapChanged_ = true;
    runCommand("defaults write NSGlobalDomain NSAppSleepDisabled -bool YES");
}

TakeoverSaved readSavedSettings()
{
    TakeoverSaved saved;
    const auto ports = runCommand("networksetup -listallhardwareports");
    std::string port = "en0";
    const auto wifi = ports.find("Wi-Fi");
    const auto airport = ports.find("AirPort");
    const auto at = wifi != std::string::npos ? wifi : airport;
    if (at != std::string::npos)
    {
        const auto device = ports.find("Device:", at);
        if (device != std::string::npos)
        {
            auto end = ports.find('\n', device);
            auto token = ports.substr(device + 7, end == std::string::npos ? std::string::npos : end - (device + 7));
            while (! token.empty() && token.front() == ' ')
                token.erase(token.begin());
            while (! token.empty() && (token.back() == ' ' || token.back() == '\r'))
                token.pop_back();
            if (! token.empty())
                port = token;
        }
    }
    saved.wifiPort = port;
    const auto power = runCommand(juce::String("networksetup -getairportpower ") + juce::String(port));
    if (power.find("On") != std::string::npos || power.find("on") != std::string::npos)
    {
        saved.wifiKnown = true;
        saved.wifiWasOn = true;
    }
    else if (power.find("Off") != std::string::npos || power.find("off") != std::string::npos)
    {
        saved.wifiKnown = true;
        saved.wifiWasOn = false;
    }
    const auto spotlight = runCommand("mdutil -s /");
    saved.spotlightWasOn = spotlight.find("disabled") == std::string::npos;
    const auto tm = runCommand("defaults read /Library/Preferences/com.apple.TimeMachine AutoBackup");
    saved.timeMachineWasOn = tm.find('1') != std::string::npos;
    const auto updates = runCommand("defaults read /Library/Preferences/com.apple.SoftwareUpdate AutomaticDownload");
    saved.updatesWereOn = updates.find('1') != std::string::npos;
    return saved;
}

#if ! defined(__APPLE__)
void takeoverHideAndCloseOtherApps() {}
void takeoverBlockOtherDevices(const std::string&, std::vector<std::string>&) {}
void takeoverUnblockDevices() {}
bool takeoverRunAdminScript(const std::string&, std::string& error)
{
    error = "Administrator changes are only applied on macOS.";
    return false;
}
#endif

} // namespace

void restoreTakeoverIfAbandoned() noexcept
{
    const auto dir = takeoverDir();
    const auto active = dir.getChildFile("active");
    if (! active.existsAsFile())
        return;
    const auto userRestore = dir.getChildFile("user-restore.sh");
    if (userRestore.existsAsFile())
        runCommand(juce::String("sh \"") + userRestore.getFullPathName() + "\"");
    takeoverUnblockDevices();
    const auto rootRestore = dir.getChildFile("root-restore.sh");
    if (rootRestore.existsAsFile())
    {
        std::string ignored;
        takeoverRunAdminScript((juce::String("sh \"") + rootRestore.getFullPathName() + "\"").toStdString(), ignored);
    }
    dir.getChildFile("release").replaceWithText("1");
    active.deleteFile();
    userRestore.deleteFile();
    active_.store(false);
}

void releaseTakeover() noexcept
{
    if (! active_.load() && ! takeoverDir().getChildFile("active").existsAsFile())
        return;
    const auto dir = takeoverDir();
    const auto userRestore = dir.getChildFile("user-restore.sh");
    if (userRestore.existsAsFile())
    {
        runCommand(juce::String("sh \"") + userRestore.getFullPathName() + "\"");
        userRestore.deleteFile();
    }
    takeoverUnblockDevices();
    blockedDevices_.clear();
    dir.getChildFile("release").replaceWithText("1");
    dir.getChildFile("active").deleteFile();
    appNapChanged_ = false;
    wifiChanged_ = false;
    wifiPortSaved_.clear();
    active_.store(false);
}

bool takeoverIsActive() noexcept
{
    return active_.load();
}

TakeoverResult engageTakeover(const std::string& selectedDevice)
{
    TakeoverResult result;
    if (active_.load())
    {
        result.engaged = true;
        result.note = "Take over is already on.";
        return result;
    }
    const auto dir = takeoverDir();
    dir.getChildFile("release").deleteFile();
    dir.getChildFile("active").replaceWithText("1");

    const auto saved = readSavedSettings();
    takeoverHideAndCloseOtherApps();
    blockedDevices_.clear();
    takeoverBlockOtherDevices(selectedDevice, blockedDevices_);
    applyAppNapOff();

    wifiChanged_ = false;
    wifiPortSaved_.clear();
    if (saved.wifiKnown && saved.wifiWasOn && ! saved.wifiPort.empty())
    {
        runCommand(juce::String("networksetup -setairportpower ") + juce::String(saved.wifiPort) + " off");
        wifiChanged_ = true;
        wifiPortSaved_ = saved.wifiPort;
    }

    const auto userRestore = dir.getChildFile("user-restore.sh");
    writeUserRestore(userRestore);
    startUserWatcher(static_cast<int>(::getpid()), userRestore);

    const auto rootRestore = dir.getChildFile("root-restore.sh");
    const auto script = takeoverAdminScript(saved, static_cast<int>(::getpid()), rootRestore.getFullPathName().toStdString());
    const auto scriptFile = dir.getChildFile("admin-apply.sh");
    scriptFile.replaceWithText(juce::String(script));
    scriptFile.setExecutePermission(true);
    std::string adminError;
    result.adminGranted = takeoverRunAdminScript(scriptFile.getFullPathName().toStdString(), adminError);
    active_.store(true);
    result.engaged = true;
    if (result.adminGranted)
        result.note = "Take over is on. Bluetooth stays on. Restore puts the Mac back.";
    else if (! adminError.empty())
        result.note = "Take over is on for the steps that do not need an administrator. " + adminError
                    + " Bluetooth stays on.";
    else
        result.note = "Take over is on for the steps that do not need an administrator. Bluetooth stays on.";
    return result;
}

} // namespace youhost
