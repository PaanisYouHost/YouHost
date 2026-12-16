#pragma once

#include <algorithm>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace youhost
{

// Take over runs only after the button and the administrator prompt.
// Bluetooth stays on. Nothing here runs on the audio thread, and the audio
// thread never waits on it.

inline bool takeoverDisablesBluetooth() noexcept
{
    return false;
}

inline constexpr const char* kTakeoverShortcut = "7";

inline constexpr const char* kTakeoverTitle = "Take over";

inline constexpr const char* kTakeoverDaemonLabel = "fi.ambientaudio.takeover.restore";

inline constexpr const char* kTakeoverBody =
    "Take over this Mac for the work.\n\n"
    "Press Take over. macOS asks for the administrator password before anything changes. "
    "Cancel, or a denied password, changes nothing and Take over stays off.\n\n"
    "When it is on, YouHost stays. Everything else that can disturb the work is turned off: "
    "other apps, menu-bar helpers, cloud sync, updaters, background services, Wi-Fi, and other internet. "
    "Other audio devices are blocked. The menu bar and Dock hide, and the desktop goes black. "
    "Bluetooth stays on, so a keyboard and mouse keep working.\n\n"
    "After that, open any normal app yourself from the Applications folder. It is allowed and is not closed again. "
    "The Take over menu at the top of the screen lists the hidden things you cannot reach that way: "
    "background services, menu-bar helpers, cloud sync, updaters, Wi-Fi, internet, audio devices, "
    "Spotlight, and Time Machine. Click one to turn it back on. It stays on. Everything else stays off "
    "and is stopped again if it relaunches. Closed apps are listed too, as a convenience.\n\n"
    "Move the pointer to the top of the screen if the menu bar is hidden. "
    "Restore all, Turn off, quit, a crash, or a restart puts the Mac back. A restart does not ask for the password again. "
    "Recording is not stopped and no latency is added.";

inline std::string takeoverExplain(std::string_view appName)
{
    std::string text;
    text += "Press ON. macOS asks for the administrator password before anything changes. ";
    text += "Cancel, or a denied password, changes nothing and Take over stays off.\n\n";
    text += "When it is on, ";
    text += appName;
    text += " stays. Everything else that can disturb the work is turned off: other apps, menu-bar helpers, ";
    text += "cloud sync, updaters, background services, Wi-Fi, and other internet. Other audio devices are blocked. ";
    text += "The menu bar and Dock hide, and the desktop goes black. Bluetooth stays on.\n\n";
    text += "Open any normal app yourself from the Applications folder. It is allowed and is not closed again. ";
    text += "The menu at the top of the screen lists the hidden things you cannot reach that way: background services, ";
    text += "menu-bar helpers, cloud sync, updaters, Wi-Fi, internet, audio devices, Spotlight, and Time Machine. ";
    text += "Click one to turn it back on. Closed apps are listed too, as a convenience.\n\n";
    text += "Move the pointer to the top of the screen if the menu bar is hidden. ";
    text += "Restore all, OFF, quit, a crash, or a restart puts the Mac back. A restart does not ask for the password again.";
    return text;
}

// Finder, Dock, and anything the live card or Bluetooth needs is left running.
inline bool processMayBeSuspended(std::string_view name) noexcept
{
    if (name.empty())
        return false;
    auto same = [&](const char* keep)
    {
        return name == keep;
    };
    if (same("YouHost") || same("Finder") || same("Dock")
        || same("Control Center") || same("ControlCenter")
        || same("SystemUIServer") || same("coreaudiod") || same("bluetoothd") || same("Bluetooth")
        || same("WindowServer") || same("loginwindow") || same("youhost-takeover-restore"))
        return false;
    if (name.find("Bluetooth") != std::string_view::npos || name.find("bluetooth") != std::string_view::npos)
        return false;
    if (name.find("Core Audio") != std::string_view::npos || name.find("coreaudio") != std::string_view::npos)
        return false;
    return true;
}

// Other cards are blocked. The open card is not touched.
inline bool deviceShouldBeBlocked(std::string_view device, std::string_view selected) noexcept
{
    if (device.empty() || selected.empty())
        return false;
    if (device == selected)
        return false;
    if (device == "Offline" || device == "Offline (no audio)")
        return false;
    return true;
}

inline bool takeoverNameContains(std::string_view text, std::string_view needle) noexcept
{
    if (needle.empty() || text.size() < needle.size())
        return false;
    for (std::size_t index = 0; index + needle.size() <= text.size(); ++index)
    {
        bool match = true;
        for (std::size_t step = 0; step < needle.size(); ++step)
        {
            char left = text[index + step];
            char right = needle[step];
            if (left >= 'A' && left <= 'Z')
                left = static_cast<char>(left - 'A' + 'a');
            if (right >= 'A' && right <= 'Z')
                right = static_cast<char>(right - 'A' + 'a');
            if (left != right)
            {
                match = false;
                break;
            }
        }
        if (match)
            return true;
    }
    return false;
}

// Cloud sync, updaters, and link helpers relaunch themselves. A normal app does not.
inline bool takeoverHelperRelaunches(std::string_view name) noexcept
{
    static constexpr const char* kHelpers[] = {
        "dropbox", "onedrive", "one drive", "google drive", "backup and sync",
        "icloud", "creative cloud", "adobe", "coresync", "ccxprocess",
        "avid", "waveslocal", "waves plugin", "wavesshell", "google software update",
        "microsoft update", "microsoft autoupdate", "box sync", "pcloud", "backblaze",
        "carbonite", "crashplan", "synology", "maestral"
    };
    for (const char* helper : kHelpers)
        if (takeoverNameContains(name, helper))
            return true;
    return false;
}

enum class TakeoverAppClass
{
    essential,
    host,
    menuBar,
    backgroundHelper,
    normal
};

inline TakeoverAppClass classifyTakeoverApp(std::string_view name, bool menuBar, std::string_view keepApp) noexcept
{
    if (! name.empty() && name == keepApp)
        return TakeoverAppClass::host;
    if (! processMayBeSuspended(name) && name != "YouHost" && name != "YouTakeover")
        return TakeoverAppClass::essential;
    if (menuBar)
        return TakeoverAppClass::menuBar;
    if (takeoverHelperRelaunches(name))
        return TakeoverAppClass::backgroundHelper;
    return TakeoverAppClass::normal;
}

// First pass turns normal apps off too. Later, an app the user opens stays.
// Menu-bar helpers and background services are stopped again unless allowed.
inline bool takeoverShouldStopApp(TakeoverAppClass kind, bool initialSweep, bool allowed) noexcept
{
    if (allowed || kind == TakeoverAppClass::essential || kind == TakeoverAppClass::host)
        return false;
    if (kind == TakeoverAppClass::normal)
        return initialSweep;
    return kind == TakeoverAppClass::menuBar || kind == TakeoverAppClass::backgroundHelper;
}

inline bool takeoverLabelHas(std::string_view label, const char* needle) noexcept
{
    return takeoverNameContains(label, needle);
}

// SIP-protected Apple jobs and the audio path stay. Third-party agents do not.
inline bool launchdLabelMayStop(std::string_view label, std::string_view plistPath) noexcept
{
    if (label.empty())
        return false;
    if (label.size() >= 10 && label.substr(0, 10) == "com.apple.")
        return false;
    if (plistPath.find("/System/Library/") != std::string_view::npos)
        return false;
    if (takeoverLabelHas(label, "bluetooth") || takeoverLabelHas(label, "coreaudio")
        || takeoverLabelHas(label, "coreaudiod") || takeoverLabelHas(label, "soundgrid")
        || takeoverLabelHas(label, "dante") || takeoverLabelHas(label, "audinate")
        || takeoverLabelHas(label, "waves") || takeoverLabelHas(label, "windowserver")
        || takeoverLabelHas(label, "loginwindow") || takeoverLabelHas(plistPath, "bluetooth")
        || takeoverLabelHas(plistPath, "coreaudio") || takeoverLabelHas(plistPath, "soundgrid")
        || takeoverLabelHas(plistPath, "dante") || takeoverLabelHas(plistPath, "waves"))
        return false;
    if (plistPath.find("/Library/LaunchAgents/") == std::string_view::npos
        && plistPath.find("/Library/LaunchDaemons/") == std::string_view::npos)
        return false;
    return true;
}

inline bool deviceNeedsNetworkAudio(std::string_view name) noexcept
{
    return takeoverNameContains(name, "soundgrid") || takeoverNameContains(name, "dante")
           || takeoverNameContains(name, "audinate") || takeoverNameContains(name, "avb")
           || takeoverNameContains(name, "ravenna") || takeoverNameContains(name, "aes67")
           || takeoverNameContains(name, "waves");
}

inline bool takeoverAdminErrorIsDenial(int errorNumber) noexcept
{
    // -128 user canceled. -60005 denied. -60006 authorization canceled.
    // Any other AppleScript error is a failed command, not a denied password.
    return errorNumber == -128 || errorNumber == -60005 || errorNumber == -60006;
}

inline std::string takeoverReadableServiceName(std::string_view label)
{
    if (label.empty())
        return "Background service";
    std::string_view leaf = label;
    const auto dot = label.rfind('.');
    if (dot != std::string_view::npos && dot + 1 < label.size())
        leaf = label.substr(dot + 1);
    std::string words;
    char previous = ' ';
    for (char character : leaf)
    {
        if (character == '_' || character == '-' || character == '.')
        {
            if (! words.empty() && words.back() != ' ')
                words.push_back(' ');
            previous = ' ';
            continue;
        }
        const bool upper = character >= 'A' && character <= 'Z';
        const bool prevLower = previous >= 'a' && previous <= 'z';
        const bool prevDigit = previous >= '0' && previous <= '9';
        if (upper && (prevLower || prevDigit) && ! words.empty() && words.back() != ' ')
            words.push_back(' ');
        words.push_back(character);
        previous = character;
    }
    while (! words.empty() && words.back() == ' ')
        words.pop_back();
    if (words.empty())
        return "Background service";
    if (takeoverNameContains(label, "dropbox") && ! takeoverNameContains(words, "dropbox"))
        words = "Dropbox " + words;
    else if (takeoverNameContains(label, "avid") && ! takeoverNameContains(words, "avid"))
        words = "Avid " + words;
    else if (takeoverNameContains(label, "adobe") && ! takeoverNameContains(words, "adobe"))
        words = "Adobe " + words;
    else if (takeoverNameContains(label, "google") && ! takeoverNameContains(words, "google"))
        words = "Google " + words;
    else if (takeoverNameContains(label, "microsoft") && ! takeoverNameContains(words, "microsoft")
             && ! takeoverNameContains(words, "onedrive"))
        words = "Microsoft " + words;
    return words;
}

inline std::string takeoverShellQuote(std::string_view text)
{
    std::string out = "\"";
    for (char character : text)
    {
        if (character == '\n' || character == '\r')
            continue;
        if (character == '"' || character == '\\' || character == '$' || character == '`')
            out.push_back('\\');
        out.push_back(character);
    }
    out.push_back('"');
    return out;
}

inline bool takeoverInterfaceToken(std::string_view name) noexcept
{
    if (name.empty() || name.size() > 16)
        return false;
    for (char character : name)
    {
        const bool ok = (character >= 'a' && character <= 'z')
                        || (character >= 'A' && character <= 'Z')
                        || (character >= '0' && character <= '9');
        if (! ok)
            return false;
    }
    return true;
}

inline std::string takeoverPfRules(bool allowInternet, const std::vector<std::string>& passInterfaces)
{
    if (allowInternet)
        return "pass quick all\n";
    std::string rules = "pass quick on lo0 all\n";
    for (const auto& iface : passInterfaces)
    {
        if (! takeoverInterfaceToken(iface) || iface == "lo0")
            continue;
        rules += "pass quick on ";
        rules += iface;
        rules += " all\n";
    }
    rules += "block drop quick inet all\n";
    rules += "block drop quick inet6 all\n";
    return rules;
}

struct TakeoverSaved
{
    bool wifiWasOn = false;
    bool wifiKnown = false;
    std::string wifiPort;
    bool spotlightWasOn = true;
    bool timeMachineWasOn = false;
    bool updatesWereOn = false;
    bool appNapWasDisabled = false;
    bool appNapKnown = false;
    int sleepMinutes = -1;
    int diskSleepMinutes = -1;
    int displaySleepMinutes = -1;
    int powerNap = -1;
};

struct TakeoverAdminInput
{
    TakeoverSaved saved;
    int pid = 0;
    int userId = 0;
    std::string restorePath;
    std::string logPath;
    std::string requestDir;
    std::string bootScriptPath;
    std::string plistPath;
    std::string pfRulesPath;
    std::string pidPath;
    std::string releaseFlagPath;
    std::string journalPath;
    std::vector<std::string> daemonLabels;
    std::vector<std::string> daemonPlists;
    std::vector<std::string> passInterfaces;
    bool blockNetwork = false;
};

inline void takeoverAppendRun(std::string& script, const std::string& name, const std::string& command)
{
    // yh_run, not run: macOS /bin/sh rejected `run() {` (AppleScript error 2,
    // unexpected '(') after the password. The path also contains a space.
    script += "yh_run ";
    script += name;
    script += " ";
    script += command;
    script += "\n";
}

// Each command is logged and cannot fail the script. The script always exits 0.
// A background watcher is not left attached to this shell: launchd owns it.
inline std::string takeoverAdminScript(const TakeoverAdminInput& input)
{
    std::string script;
    script += "#!/bin/bash\n";
    script += "LOG=";
    script += takeoverShellQuote(input.logPath.empty() ? std::string("/tmp/youhost-takeover-admin.log") : input.logPath);
    script += "\n";
    script += "yh_run() {\n";
    script += "  _name=\"$1\"\n";
    script += "  shift\n";
    script += "  \"$@\" >>\"$LOG\" 2>&1\n";
    script += "  _code=$?\n";
    script += "  echo \"RESULT ${_name} ${_code}\" >>\"$LOG\" 2>/dev/null || true\n";
    script += "  return 0\n";
    script += "}\n";
    takeoverAppendRun(script, "spotlight_off", "mdutil -i off /");
    takeoverAppendRun(script, "spotlight_data_off", "mdutil -i off /System/Volumes/Data");
    takeoverAppendRun(script, "timemachine_off", "tmutil disable");
    takeoverAppendRun(script, "updates_download_off", "defaults write /Library/Preferences/com.apple.SoftwareUpdate AutomaticDownload -bool NO");
    takeoverAppendRun(script, "updates_install_off", "defaults write /Library/Preferences/com.apple.SoftwareUpdate AutomaticallyInstallMacOSUpdates -bool NO");
    takeoverAppendRun(script, "updates_schedule_off", "softwareupdate --schedule off");
    takeoverAppendRun(script, "pmset_sleep", "pmset -a sleep 0");
    takeoverAppendRun(script, "pmset_disk", "pmset -a disksleep 0");
    takeoverAppendRun(script, "pmset_display", "pmset -a displaysleep 0");
    takeoverAppendRun(script, "pmset_nap", "pmset -a powernap 0");
    takeoverAppendRun(script, "pmset_disable", "pmset -a disablesleep 1");
    if (input.saved.wifiKnown && input.saved.wifiWasOn && takeoverInterfaceToken(input.saved.wifiPort))
    {
        takeoverAppendRun(script, "wifi_off", "networksetup -setairportpower " + input.saved.wifiPort + " off");
    }
    const auto daemonCount = std::min(input.daemonLabels.size(), input.daemonPlists.size());
    for (std::size_t index = 0; index < daemonCount; ++index)
    {
        const auto& label = input.daemonLabels[index];
        if (label.empty() || label.find('/') != std::string::npos || label.find(' ') != std::string::npos)
            continue;
        takeoverAppendRun(script, "daemon_" + std::to_string(index), "launchctl bootout system/" + label);
    }
    if (input.blockNetwork && ! input.pfRulesPath.empty())
    {
        script += "yh_run pf_enable pfctl -E\n";
        script += "yh_run pf_load pfctl -a com.apple/ambientaudio.takeover -f ";
        script += takeoverShellQuote(input.pfRulesPath);
        script += "\n";
    }
    if (! input.bootScriptPath.empty() && ! input.plistPath.empty() && ! input.restorePath.empty())
    {
        script += "mkdir -p \"/Library/Application Support/Ambient Audio/Takeover\" || true\n";
        script += "mkdir -p \"/Library/LaunchDaemons\" || true\n";
        script += "cat > ";
        script += takeoverShellQuote(input.bootScriptPath);
        script += " <<'END'\n#!/bin/bash\n";
        script += "PIDFILE=";
        script += takeoverShellQuote(input.pidPath);
        script += "\nFLAG=";
        script += takeoverShellQuote(input.releaseFlagPath);
        script += "\nREQ=";
        script += takeoverShellQuote(input.requestDir);
        script += "\nLOG=";
        script += takeoverShellQuote(input.logPath.empty() ? std::string("/tmp/youhost-takeover-admin.log") : input.logPath);
        script += "\n";
        script += "yh_pid_alive() {\n";
        script += "  [ -f \"$PIDFILE\" ] || return 1\n";
        script += "  _pid=$(cat \"$PIDFILE\" 2>/dev/null || true)\n";
        script += "  [ -n \"$_pid\" ] || return 1\n";
        script += "  kill -0 \"$_pid\" 2>/dev/null\n";
        script += "}\n";
        script += "yh_run_requests() {\n";
        script += "  [ -d \"$REQ\" ] || return 0\n";
        script += "  for _req in \"$REQ\"/*.sh; do\n";
        script += "    [ -f \"$_req\" ] || continue\n";
        script += "    /bin/bash \"$_req\" >>\"$LOG\" 2>&1 || true\n";
        script += "    rm -f \"$_req\" || true\n";
        script += "  done\n";
        script += "}\n";
        script += "if yh_pid_alive && [ ! -f \"$FLAG\" ]; then\n";
        script += "  while yh_pid_alive; do\n";
        script += "    if [ -f \"$FLAG\" ]; then break; fi\n";
        script += "    yh_run_requests\n";
        script += "    sleep 2\n";
        script += "  done\n";
        script += "fi\n";
        script += "yh_run_requests\n";
        script += "/bin/bash ";
        script += takeoverShellQuote(input.restorePath);
        script += " >>\"$LOG\" 2>&1 || true\n";
        script += "launchctl bootout system/";
        script += kTakeoverDaemonLabel;
        script += " >>\"$LOG\" 2>&1 || true\n";
        script += "rm -f ";
        script += takeoverShellQuote(input.plistPath);
        script += " || true\n";
        script += "exit 0\nEND\n";
        script += "chmod 755 ";
        script += takeoverShellQuote(input.bootScriptPath);
        script += " || true\n";
        script += "cat > ";
        script += takeoverShellQuote(input.plistPath);
        script += " <<'END'\n";
        script += "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n";
        script += "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\" \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n";
        script += "<plist version=\"1.0\"><dict>\n";
        script += "<key>Label</key><string>";
        script += kTakeoverDaemonLabel;
        script += "</string>\n";
        script += "<key>RunAtLoad</key><true/>\n";
        script += "<key>ProgramArguments</key><array><string>/bin/bash</string><string>";
        script += input.bootScriptPath;
        script += "</string></array>\n";
        script += "</dict></plist>\nEND\n";
    }
    script += "cat > ";
    script += takeoverShellQuote(input.restorePath.empty() ? std::string("/tmp/youhost-restore.sh") : input.restorePath);
    script += " <<'END'\n#!/bin/bash\n";
    if (input.saved.spotlightWasOn)
    {
        script += "mdutil -i on / >/dev/null 2>&1 || true\n";
        script += "mdutil -i on /System/Volumes/Data >/dev/null 2>&1 || true\n";
    }
    if (input.saved.timeMachineWasOn)
        script += "tmutil enable >/dev/null 2>&1 || true\n";
    if (input.saved.updatesWereOn)
    {
        script += "defaults write /Library/Preferences/com.apple.SoftwareUpdate AutomaticDownload -bool YES >/dev/null 2>&1 || true\n";
        script += "defaults write /Library/Preferences/com.apple.SoftwareUpdate AutomaticallyInstallMacOSUpdates -bool YES >/dev/null 2>&1 || true\n";
        script += "softwareupdate --schedule on >/dev/null 2>&1 || true\n";
    }
    if (input.saved.sleepMinutes >= 0)
        script += "pmset -a sleep " + std::to_string(input.saved.sleepMinutes) + " >/dev/null 2>&1 || true\n";
    if (input.saved.diskSleepMinutes >= 0)
        script += "pmset -a disksleep " + std::to_string(input.saved.diskSleepMinutes) + " >/dev/null 2>&1 || true\n";
    if (input.saved.displaySleepMinutes >= 0)
        script += "pmset -a displaysleep " + std::to_string(input.saved.displaySleepMinutes) + " >/dev/null 2>&1 || true\n";
    if (input.saved.powerNap >= 0)
        script += "pmset -a powernap " + std::to_string(input.saved.powerNap) + " >/dev/null 2>&1 || true\n";
    script += "pmset -a disablesleep 0 >/dev/null 2>&1 || true\n";
    if (input.saved.wifiKnown && input.saved.wifiWasOn && takeoverInterfaceToken(input.saved.wifiPort))
        script += "networksetup -setairportpower " + input.saved.wifiPort + " on >/dev/null 2>&1 || true\n";
    if (input.blockNetwork)
        script += "pfctl -a com.apple/ambientaudio.takeover -F all >/dev/null 2>&1 || true\n";
    for (std::size_t index = 0; index < daemonCount; ++index)
    {
        const auto& label = input.daemonLabels[index];
        const auto& plist = input.daemonPlists[index];
        if (label.empty() || label.find('/') != std::string::npos)
            continue;
        script += "launchctl enable system/" + label + " >/dev/null 2>&1 || true\n";
        script += "launchctl bootstrap system " + takeoverShellQuote(plist) + " >/dev/null 2>&1 || true\n";
    }
    script += "exit 0\nEND\n";
    script += "chmod 755 ";
    script += takeoverShellQuote(input.restorePath.empty() ? std::string("/tmp/youhost-restore.sh") : input.restorePath);
    script += " || true\n";
    if (! input.bootScriptPath.empty() && ! input.plistPath.empty())
    {
        takeoverAppendRun(script, "daemon_bootout_old", std::string("launchctl bootout system/") + kTakeoverDaemonLabel);
        takeoverAppendRun(script, "daemon_install", "launchctl bootstrap system " + takeoverShellQuote(input.plistPath));
    }
    script += "exit 0\n";
    return script;
}

inline std::string takeoverAdminScript(const TakeoverSaved& saved, int youHostPid, const std::string& restorePath)
{
    TakeoverAdminInput input;
    input.saved = saved;
    input.pid = youHostPid;
    input.restorePath = restorePath;
    input.logPath = "/tmp/youhost-takeover-admin.log";
    return takeoverAdminScript(input);
}

inline bool takeoverScriptLeavesBluetoothOn(const std::string& script) noexcept
{
    if (script.find("bluetooth") != std::string::npos || script.find("Bluetooth") != std::string::npos)
        return false;
    if (script.find("blueutil") != std::string::npos)
        return false;
    return true;
}

inline bool takeoverScriptIgnoresCommandFailures(const std::string& script) noexcept
{
    return script.find("set -e") == std::string::npos && script.find("\nexit 0\n") != std::string::npos
           && script.find("return 0") != std::string::npos;
}

struct TakeoverResult
{
    bool engaged = false;
    bool adminGranted = false;
    std::string note;
};

struct TakeoverOptions
{
    std::string keepApp = "YouHost";
    std::string selectedDevice;
    std::string statusTitle = "Take over";
};

struct TakeoverMenuItem
{
    std::string id;
    std::string title;
    bool header = false;
    bool enabled = true;
};

struct TakeoverAppInfo
{
    std::string name;
    std::string path;
    int pid = 0;
    bool menuBar = false;
};

std::vector<TakeoverAppInfo> takeoverListRunningApps();
void takeoverQuitApp(int pid, bool force);
bool takeoverRunAdminScript(const std::string& scriptPath, std::string& error, int& appleError);
void takeoverApplyBlackDesktop(std::vector<std::pair<int, std::string>>& saved);
void takeoverRestoreDesktop(const std::vector<std::pair<int, std::string>>& saved);
void takeoverHideChrome(bool hide);
std::vector<std::string> takeoverListAudioDeviceNames();
void takeoverHogDevices(const std::vector<std::string>& names);
void takeoverReleaseAllHogs();
void takeoverReleaseHog(const std::string& name);
void takeoverShowStatusItem(const std::string& title);
void takeoverHideStatusItem();
void takeoverLaunchApp(const std::string& pathOrName);
std::string takeoverPickApplication();

std::vector<TakeoverMenuItem> takeoverMenuItems();
void takeoverMenuActivated(const std::string& id);

void restoreTakeoverIfAbandoned() noexcept;
void releaseTakeover() noexcept;
bool takeoverIsActive() noexcept;
TakeoverResult engageTakeover(const TakeoverOptions& options);
TakeoverResult engageTakeover(const std::string& selectedDevice);

} // namespace youhost
