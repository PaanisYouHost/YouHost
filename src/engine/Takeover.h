#pragma once

#include <string>
#include <string_view>

namespace youhost
{

// Take over runs only after the button and the administrator prompt.
// Bluetooth stays on. Nothing here runs on the audio thread.

inline bool takeoverDisablesBluetooth() noexcept
{
    return false;
}

inline constexpr const char* kTakeoverShortcut = "7";

inline constexpr const char* kTakeoverTitle = "Take over";

inline constexpr const char* kTakeoverBody =
    "Take over this Mac for the show.\n\n"
    "YouHost will hide other apps and ask them to quit, block every audio device except the one that is open, "
    "turn off Spotlight indexing, Time Machine, automatic updates, App Nap, and power saving, and turn Wi-Fi off.\n\n"
    "Bluetooth stays on, so a Bluetooth keyboard and mouse keep working.\n\n"
    "Nothing changes until you press Take over and allow the administrator password. "
    "Everything is put back when you press Restore, or when YouHost quits or crashes. "
    "Recording is not stopped and no latency is added.";

// Finder, Dock, and anything the live card or Bluetooth needs is left running.
inline bool processMayBeSuspended(std::string_view name) noexcept
{
    if (name.empty())
        return false;
    auto same = [&](const char* keep)
    {
        return name == keep;
    };
    if (same("YouHost") || same("Finder") || same("Dock") || same("System Settings")
        || same("System Preferences") || same("Control Center") || same("ControlCenter")
        || same("coreaudiod") || same("bluetoothd") || same("Bluetooth")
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

// Root steps. Bluetooth is not in the script. Wi-Fi is turned off only.
// Each line restores the saved value, so a second run is harmless.
inline std::string takeoverAdminScript(const TakeoverSaved& saved, int youHostPid, const std::string& restorePath)
{
    std::string script;
    script += "#!/bin/sh\nset -u\n";
    script += "mdutil -i off / >/dev/null 2>&1 || true\n";
    script += "mdutil -i off /System/Volumes/Data >/dev/null 2>&1 || true\n";
    script += "tmutil disable >/dev/null 2>&1 || true\n";
    script += "defaults write /Library/Preferences/com.apple.SoftwareUpdate AutomaticDownload -bool NO >/dev/null 2>&1 || true\n";
    script += "defaults write /Library/Preferences/com.apple.SoftwareUpdate AutomaticallyInstallMacOSUpdates -bool NO >/dev/null 2>&1 || true\n";
    script += "softwareupdate --schedule off >/dev/null 2>&1 || true\n";
    script += "pmset -a sleep 0 disksleep 0 displaysleep 0 powernap 0 disablesleep 1 >/dev/null 2>&1 || true\n";
    if (saved.wifiKnown && saved.wifiWasOn && ! saved.wifiPort.empty())
        script += "networksetup -setairportpower " + saved.wifiPort + " off >/dev/null 2>&1 || true\n";
    script += "RESTORE=\"" + restorePath + "\"\n";
    script += "cat > \"$RESTORE\" <<'END'\n#!/bin/sh\n";
    if (saved.spotlightWasOn)
    {
        script += "mdutil -i on / >/dev/null 2>&1 || true\n";
        script += "mdutil -i on /System/Volumes/Data >/dev/null 2>&1 || true\n";
    }
    if (saved.timeMachineWasOn)
        script += "tmutil enable >/dev/null 2>&1 || true\n";
    if (saved.updatesWereOn)
    {
        script += "defaults write /Library/Preferences/com.apple.SoftwareUpdate AutomaticDownload -bool YES >/dev/null 2>&1 || true\n";
        script += "defaults write /Library/Preferences/com.apple.SoftwareUpdate AutomaticallyInstallMacOSUpdates -bool YES >/dev/null 2>&1 || true\n";
        script += "softwareupdate --schedule on >/dev/null 2>&1 || true\n";
    }
    if (saved.sleepMinutes >= 0)
        script += "pmset -a sleep " + std::to_string(saved.sleepMinutes) + " >/dev/null 2>&1 || true\n";
    if (saved.diskSleepMinutes >= 0)
        script += "pmset -a disksleep " + std::to_string(saved.diskSleepMinutes) + " >/dev/null 2>&1 || true\n";
    if (saved.displaySleepMinutes >= 0)
        script += "pmset -a displaysleep " + std::to_string(saved.displaySleepMinutes) + " >/dev/null 2>&1 || true\n";
    if (saved.powerNap >= 0)
        script += "pmset -a powernap " + std::to_string(saved.powerNap) + " >/dev/null 2>&1 || true\n";
    script += "pmset -a disablesleep 0 >/dev/null 2>&1 || true\n";
    if (saved.wifiKnown && saved.wifiWasOn && ! saved.wifiPort.empty())
        script += "networksetup -setairportpower " + saved.wifiPort + " on >/dev/null 2>&1 || true\n";
    script += "END\nchmod 755 \"$RESTORE\"\n";
    script += "PID=" + std::to_string(youHostPid) + "\n";
    script += "FLAG=$(dirname \"$RESTORE\")/release\n";
    script += "export PID RESTORE FLAG\n";
    script += "nohup sh -c 'while kill -0 \"$PID\" 2>/dev/null; do if [ -f \"$FLAG\" ]; then break; fi; sleep 1; done; ";
    script += "if [ -f \"$RESTORE\" ]; then sh \"$RESTORE\"; rm -f \"$RESTORE\"; fi' >/dev/null 2>&1 &\n";
    return script;
}

inline bool takeoverScriptLeavesBluetoothOn(const std::string& script) noexcept
{
    if (script.find("bluetooth") != std::string::npos || script.find("Bluetooth") != std::string::npos)
        return false;
    if (script.find("blueutil") != std::string::npos)
        return false;
    return true;
}

struct TakeoverResult
{
    bool engaged = false;
    bool adminGranted = false;
    std::string note;
};

// Message thread. Restores a takeover that was still on when YouHost last exited.
void restoreTakeoverIfAbandoned() noexcept;
void releaseTakeover() noexcept;
bool takeoverIsActive() noexcept;
TakeoverResult engageTakeover(const std::string& selectedDevice);

} // namespace youhost
