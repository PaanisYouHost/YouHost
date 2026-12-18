#include "Takeover.h"
#include "TakeoverText.h"

#include <juce_core/juce_core.h>
#include <juce_events/juce_events.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <sstream>

#if defined(__APPLE__)
#include <unistd.h>
#else
#include <unistd.h>
#endif

namespace youhost
{
namespace
{

std::atomic<bool> active_ { false };

struct Service : private juce::Timer
{
    struct Entry
    {
        std::string id;
        std::string title;
        std::string group;
        std::string path;
        int pid = 0;
        bool allowed = false;
    };

    TakeoverOptions options;
    TakeoverSaved saved;
    std::vector<Entry> entries;
    std::vector<std::string> passInterfaces;
    std::vector<std::pair<int, std::string>> wallpapers;
    std::vector<std::string> userAgentLabels;
    std::vector<std::string> userAgentPlists;
    std::string pfRulesPath;
    bool blockNetwork = false;
    bool initialSweep = true;
    std::uint32_t sweepAtMs = 0;
    std::mutex mutex;

    juce::File root() const
    {
        auto dir = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                       .getChildFile("Ambient Audio")
                       .getChildFile("Takeover");
        dir.createDirectory();
        return dir;
    }

    void log(const juce::String& line) const
    {
        root().getChildFile("takeover.log").appendText(juce::Time::getCurrentTime().formatted("%Y-%m-%d %H:%M:%S ") + line + "\n");
    }

    std::string run(const juce::String& command) const
    {
        juce::ChildProcess process;
        juce::StringArray args;
        args.add("/bin/sh");
        args.add("-c");
        args.add(command);
        if (! process.start(args))
            return {};
        if (! process.waitForProcessToFinish(2500))
        {
            process.kill();
            return {};
        }
        return process.readAllProcessOutput().toStdString();
    }

    void rememberAllowed(const std::string& id)
    {
        if (id.empty())
            return;
        auto file = root().getChildFile("last-allowed.txt");
        auto text = file.loadFileAsString().toStdString();
        if (text.find(id + "\n") != std::string::npos)
            return;
        file.appendText(juce::String(id) + "\n");
    }

    Entry* findEntry(const std::string& id)
    {
        for (auto& entry : entries)
            if (entry.id == id)
                return &entry;
        return nullptr;
    }

    bool isAllowed(const std::string& id)
    {
        if (auto* entry = findEntry(id))
            return entry->allowed;
        return false;
    }

    void allow(const std::string& id, bool remember)
    {
        if (auto* entry = findEntry(id))
            entry->allowed = true;
        if (remember)
            rememberAllowed(id);
    }

    void addEntry(Entry entry)
    {
        if (findEntry(entry.id) != nullptr)
            return;
        entries.push_back(std::move(entry));
    }

    TakeoverSaved readSaved()
    {
        TakeoverSaved next;
        const auto ports = run("networksetup -listallhardwareports");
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
                while (! token.empty() && (token.front() == ' ' || token.front() == '\t'))
                    token.erase(token.begin());
                while (! token.empty() && (token.back() == ' ' || token.back() == '\r'))
                    token.pop_back();
                if (takeoverInterfaceToken(token))
                    port = token;
            }
        }
        next.wifiPort = port;
        const auto power = run("networksetup -getairportpower " + juce::String(port));
        if (power.find("On") != std::string::npos || power.find("on") != std::string::npos)
        {
            next.wifiKnown = true;
            next.wifiWasOn = true;
        }
        else if (power.find("Off") != std::string::npos || power.find("off") != std::string::npos)
        {
            next.wifiKnown = true;
            next.wifiWasOn = false;
        }
        const auto spotlight = run("mdutil -s /");
        next.spotlightWasOn = spotlight.find("disabled") == std::string::npos;
        const auto tm = run("tmutil status");
        next.timeMachineWasOn = tm.find("Running = 1") != std::string::npos || tm.find("AutoBackup") != std::string::npos;
        if (tm.find("Running = 0") != std::string::npos)
            next.timeMachineWasOn = false;
        const auto tmPref = run("defaults read /Library/Preferences/com.apple.TimeMachine AutoBackup");
        if (tmPref.find('1') != std::string::npos)
            next.timeMachineWasOn = true;
        const auto updates = run("defaults read /Library/Preferences/com.apple.SoftwareUpdate AutomaticDownload");
        next.updatesWereOn = updates.find('1') != std::string::npos;
        const auto nap = run("defaults read NSGlobalDomain NSAppSleepDisabled");
        next.appNapKnown = ! nap.empty();
        next.appNapWasDisabled = nap.find('1') != std::string::npos;
        const auto pm = run("pmset -g");
        auto field = [&](const char* key) -> int
        {
            const auto found = pm.find(key);
            if (found == std::string::npos)
                return -1;
            auto cursor = found + std::strlen(key);
            while (cursor < pm.size() && (pm[cursor] == ' ' || pm[cursor] == '\t'))
                ++cursor;
            int value = 0;
            bool any = false;
            while (cursor < pm.size() && pm[cursor] >= '0' && pm[cursor] <= '9')
            {
                any = true;
                value = value * 10 + (pm[cursor] - '0');
                ++cursor;
            }
            return any ? value : -1;
        };
        next.sleepMinutes = field(" sleep ");
        if (next.sleepMinutes < 0 && pm.rfind("sleep", 0) == 0)
            next.sleepMinutes = field("sleep");
        next.diskSleepMinutes = field("disksleep");
        next.displaySleepMinutes = field("displaysleep");
        next.powerNap = field("powernap");
        return next;
    }

    void collectDaemons(std::vector<std::string>& labels, std::vector<std::string>& plists) const
    {
        const juce::File dir("/Library/LaunchDaemons");
        for (const auto& child : dir.findChildFiles(juce::File::findFiles, false, "*.plist"))
        {
            const auto label = child.getFileNameWithoutExtension().toStdString();
            const auto path = child.getFullPathName().toStdString();
            if (! launchdLabelMayStop(label, path))
                continue;
            labels.push_back(label);
            plists.push_back(path);
        }
    }

    void collectUserAgents()
    {
        userAgentLabels.clear();
        userAgentPlists.clear();
        const auto home = juce::File::getSpecialLocation(juce::File::userHomeDirectory)
                              .getChildFile("Library")
                              .getChildFile("LaunchAgents");
        juce::Array<juce::File> files;
        files.addArray(home.findChildFiles(juce::File::findFiles, false, "*.plist"));
        files.addArray(juce::File("/Library/LaunchAgents").findChildFiles(juce::File::findFiles, false, "*.plist"));
        for (const auto& child : files)
        {
            const auto label = child.getFileNameWithoutExtension().toStdString();
            const auto path = child.getFullPathName().toStdString();
            if (! launchdLabelMayStop(label, path))
                continue;
            userAgentLabels.push_back(label);
            userAgentPlists.push_back(path);
        }
    }

    std::vector<std::string> networkPasses() const
    {
        std::vector<std::string> passes;
        if (! deviceNeedsNetworkAudio(options.selectedDevice))
            return passes;
        const auto ports = run("networksetup -listallhardwareports");
        std::string currentName;
        std::istringstream lines(ports);
        std::string line;
        while (std::getline(lines, line))
        {
            if (line.rfind("Hardware Port:", 0) == 0)
                currentName = line.substr(15);
            else if (line.rfind("Device:", 0) == 0)
            {
                auto token = line.substr(7);
                while (! token.empty() && token.front() == ' ')
                    token.erase(token.begin());
                while (! token.empty() && (token.back() == '\r' || token.back() == ' '))
                    token.pop_back();
                if (takeoverInterfaceToken(token) && ! takeoverNameContains(currentName, "wi-fi")
                    && ! takeoverNameContains(currentName, "airport"))
                    passes.push_back(token);
            }
        }
        return passes;
    }

    void queueRoot(const std::string& body) const
    {
        auto dir = root().getChildFile("requests");
        dir.createDirectory();
        auto file = dir.getChildFile("req-" + juce::String(juce::Time::getMillisecondCounterHiRes()) + ".sh");
        writeTakeoverTextFile(file, "#!/bin/sh\n" + juce::String::fromUTF8(body.c_str()) + "\nexit 0\n");
        file.setExecutePermission(true);
    }

    void stopUserAgents()
    {
        const auto uid = juce::String(static_cast<int>(::getuid()));
        for (std::size_t index = 0; index < userAgentLabels.size(); ++index)
        {
            const auto& label = userAgentLabels[index];
            if (isAllowed("agent:" + label))
                continue;
            run("launchctl bootout gui/" + uid + "/" + juce::String(label) + " >/dev/null 2>&1 || true");
            Entry entry;
            entry.id = "agent:" + label;
            entry.title = takeoverReadableServiceName(label);
            entry.group = takeoverHelperRelaunches(label) ? "Cloud sync and updaters" : "Background services";
            entry.path = userAgentPlists[index];
            addEntry(std::move(entry));
        }
    }

    void recheckAgents()
    {
        const auto listed = run("launchctl list");
        const auto uid = juce::String(static_cast<int>(::getuid()));
        std::istringstream lines(listed);
        std::string line;
        while (std::getline(lines, line))
        {
            if (line.empty())
                continue;
            std::string pid;
            std::string status;
            std::string label;
            std::istringstream row(line);
            row >> pid >> status >> label;
            if (label.empty() || pid == "-" || pid == "PID")
                continue;
            if (isAllowed("agent:" + label))
                continue;
            const auto pathHint = std::string("/Library/LaunchAgents/") + label + ".plist";
            if (! launchdLabelMayStop(label, pathHint) && ! launchdLabelMayStop(label, userAgentPath(label)))
                continue;
            run("launchctl bootout gui/" + uid + "/" + juce::String(label) + " >/dev/null 2>&1 || true");
            Entry entry;
            entry.id = "agent:" + label;
            entry.title = takeoverReadableServiceName(label);
            entry.group = "Background services";
            entry.path = userAgentPath(label);
            addEntry(std::move(entry));
        }
        std::string body;
        for (const auto& entry : entries)
        {
            if (entry.id.rfind("daemon:", 0) != 0 || entry.allowed)
                continue;
            const auto label = entry.id.substr(7);
            body += "launchctl bootout system/" + label + " >/dev/null 2>&1 || true\n";
        }
        if (! body.empty())
            queueRoot(body);
    }

    std::string userAgentPath(const std::string& label) const
    {
        for (std::size_t index = 0; index < userAgentLabels.size(); ++index)
            if (userAgentLabels[index] == label)
                return userAgentPlists[index];
        auto home = juce::File::getSpecialLocation(juce::File::userHomeDirectory)
                        .getChildFile("Library")
                        .getChildFile("LaunchAgents")
                        .getChildFile(juce::String(label) + ".plist");
        if (home.existsAsFile())
            return home.getFullPathName().toStdString();
        return {};
    }

    void stopApps(bool force)
    {
        for (const auto& app : takeoverListRunningApps())
        {
            const auto kind = classifyTakeoverApp(app.name, app.menuBar, options.keepApp);
            const auto id = std::string("app:") + app.name;
            if (! takeoverShouldStopApp(kind, initialSweep, isAllowed(id)))
            {
                if (kind == TakeoverAppClass::normal && ! initialSweep && ! isAllowed(id))
                    allow(id, false);
                continue;
            }
            takeoverQuitApp(app.pid, force);
            Entry entry;
            entry.id = id;
            entry.title = app.name;
            entry.path = app.path;
            entry.pid = app.pid;
            if (kind == TakeoverAppClass::menuBar)
                entry.group = "Menu-bar helpers";
            else if (kind == TakeoverAppClass::backgroundHelper)
                entry.group = "Cloud sync and updaters";
            else
                entry.group = "Apps";
            addEntry(std::move(entry));
        }
    }

    void blockAudio()
    {
        std::vector<std::string> block;
        for (const auto& name : takeoverListAudioDeviceNames())
        {
            const bool blockThis = options.selectedDevice.empty()
                                       ? (name != "Offline" && name != "Offline (no audio)" && ! name.empty())
                                       : deviceShouldBeBlocked(name, options.selectedDevice);
            if (! blockThis || isAllowed("audio:" + name))
                continue;
            block.push_back(name);
            Entry entry;
            entry.id = "audio:" + name;
            entry.title = name;
            entry.group = "Audio devices";
            addEntry(std::move(entry));
        }
        takeoverHogDevices(block);
    }

    void addWiredPorts()
    {
        const auto ports = run("networksetup -listallhardwareports");
        std::string currentName;
        std::istringstream lines(ports);
        std::string line;
        while (std::getline(lines, line))
        {
            if (line.rfind("Hardware Port:", 0) == 0)
            {
                currentName = line.substr(15);
                while (! currentName.empty() && currentName.front() == ' ')
                    currentName.erase(currentName.begin());
            }
            else if (line.rfind("Device:", 0) == 0)
            {
                auto token = line.substr(7);
                while (! token.empty() && token.front() == ' ')
                    token.erase(token.begin());
                while (! token.empty() && (token.back() == '\r' || token.back() == ' '))
                    token.pop_back();
                if (! takeoverInterfaceToken(token))
                    continue;
                if (takeoverNameContains(currentName, "wi-fi") || takeoverNameContains(currentName, "airport")
                    || takeoverNameContains(currentName, "bluetooth"))
                    continue;
                bool passed = false;
                for (const auto& iface : passInterfaces)
                    if (iface == token)
                        passed = true;
                if (passed)
                    continue;
                Entry entry;
                entry.id = "net:" + token;
                entry.title = currentName.empty() ? token : currentName;
                entry.group = "Network";
                addEntry(std::move(entry));
            }
        }
    }

    void addSystemEntries()
    {
        auto add = [&](const char* id, const char* title, const char* group)
        {
            Entry entry;
            entry.id = id;
            entry.title = title;
            entry.group = group;
            addEntry(std::move(entry));
        };
        add("sys:wifi", "Wi-Fi", "Network");
        if (blockNetwork)
            add("sys:internet", "Internet (streaming)", "Network");
        add("sys:spotlight", "Spotlight indexing", "System");
        add("sys:timemachine", "Time Machine", "System");
        add("sys:updates", "Automatic updates", "System");
        add("sys:power", "Power saving", "System");
        add("sys:appnap", "App Nap", "System");
        add("sys:menubar", "Menu bar and Dock", "System");
        add("sys:desktop", "Desktop picture", "System");
    }

    void writePf(bool allowInternet) const
    {
        if (pfRulesPath.empty())
            return;
        writeTakeoverTextFile(juce::File(pfRulesPath), takeoverPfRules(allowInternet, passInterfaces));
    }

    void reloadPf() const
    {
        if (pfRulesPath.empty())
            return;
        queueRoot("pfctl -a com.apple/ambientaudio.takeover -f " + takeoverShellQuote(pfRulesPath) + " >/dev/null 2>&1 || true\n");
    }

    void timerCallback() override
    {
        if (! active_.load())
            return;
        std::lock_guard<std::mutex> lock(mutex);
        const auto elapsed = juce::Time::getMillisecondCounter() - sweepAtMs;
        const bool force = elapsed > 1500u;
        stopApps(force);
        if (elapsed > 2500u)
            initialSweep = false;
        if (! initialSweep)
            recheckAgents();
    }

    TakeoverResult engage(const TakeoverOptions& requested)
    {
        TakeoverResult result;
        if (active_.load())
        {
            result.engaged = true;
            result.adminGranted = true;
            result.note = "Take over is already on.";
            return result;
        }
        options = requested;
        if (options.keepApp.empty())
            options.keepApp = "YouHost";
        if (options.statusTitle.empty())
            options.statusTitle = "Take over";

        // Read-only until the password succeeds. Cancel leaves the Mac alone.
        saved = readSaved();
        collectUserAgents();
        std::vector<std::string> daemonLabels;
        std::vector<std::string> daemonPlists;
        collectDaemons(daemonLabels, daemonPlists);
        passInterfaces = networkPasses();
        blockNetwork = true;

        auto dir = root();
        dir.getChildFile("release").deleteFile();
        dir.getChildFile("requests").createDirectory();
        writeTakeoverTextFile(dir.getChildFile("pid"), juce::String(static_cast<int>(::getpid())));
        const auto nap = run("defaults read NSGlobalDomain NSAppSleepDisabled");
        saved.appNapWasDisabled = nap.find('1') != std::string::npos;
        saved.appNapKnown = true;

        TakeoverAdminInput input;
        input.saved = saved;
        input.pid = static_cast<int>(::getpid());
        input.userId = static_cast<int>(::getuid());
        input.restorePath = dir.getChildFile("root-restore.sh").getFullPathName().toStdString();
        input.logPath = dir.getChildFile("admin.log").getFullPathName().toStdString();
        input.requestDir = dir.getChildFile("requests").getFullPathName().toStdString();
        input.bootScriptPath = "/Library/Application Support/Ambient Audio/Takeover/boot-restore.sh";
        input.plistPath = std::string("/Library/LaunchDaemons/") + kTakeoverDaemonLabel + ".plist";
        input.pfRulesPath = dir.getChildFile("pf.rules").getFullPathName().toStdString();
        input.pidPath = dir.getChildFile("pid").getFullPathName().toStdString();
        input.releaseFlagPath = dir.getChildFile("release").getFullPathName().toStdString();
        input.journalPath = dir.getChildFile("journal.txt").getFullPathName().toStdString();
        input.daemonLabels = daemonLabels;
        input.daemonPlists = daemonPlists;
        input.passInterfaces = passInterfaces;
        input.blockNetwork = true;
        pfRulesPath = input.pfRulesPath;
        writePf(false);

        const auto script = takeoverAdminScript(input);
        auto scriptFile = dir.getChildFile("admin-apply.sh");
        writeTakeoverTextFile(scriptFile, script);
        scriptFile.setExecutePermission(true);

        int appleError = 0;
        std::string adminError;
        // Password first. The script exits 0 even when one setting command fails.
        // Only a real cancel or denial comes back as a denial.
        const bool granted = takeoverRunAdminScript(scriptFile.getFullPathName().toStdString(), adminError, appleError);
        log("admin result granted=" + juce::String(granted ? 1 : 0) + " appleError=" + juce::String(appleError)
            + " " + juce::String(adminError));
        if (! granted)
        {
            dir.getChildFile("pid").deleteFile();
            result.engaged = false;
            result.adminGranted = false;
            if (takeoverAdminErrorIsDenial(appleError))
                result.note = "Administrator permission was not granted. Nothing was changed. Take over stays off.";
            else if (! adminError.empty())
                result.note = "Take over did not start. Nothing was changed. " + adminError;
            else
                result.note = "Take over did not start. Nothing was changed. Take over stays off.";
            return result;
        }

        for (std::size_t index = 0; index < daemonLabels.size(); ++index)
        {
            Entry entry;
            entry.id = "daemon:" + daemonLabels[index];
            entry.title = takeoverReadableServiceName(daemonLabels[index]);
            entry.group = "Background services";
            entry.path = daemonPlists[index];
            addEntry(std::move(entry));
        }
        run("defaults write NSGlobalDomain NSAppSleepDisabled -bool YES");
        stopUserAgents();
        initialSweep = true;
        sweepAtMs = juce::Time::getMillisecondCounter();
        stopApps(false);
        blockAudio();
        takeoverApplyBlackDesktop(wallpapers);
        takeoverHideChrome(true);
        addSystemEntries();
        addWiredPorts();
        writeTakeoverTextFile(dir.getChildFile("active"), options.keepApp);
        active_.store(true);
        startTimer(1000);
        takeoverShowStatusItem(options.statusTitle);
        result.engaged = true;
        result.adminGranted = true;
        result.note = "Take over is on. Open any app you need from the Applications folder. "
                      "Use the Take over menu for services, network, and audio devices. Bluetooth stays on.";
        log("engaged keep=" + juce::String(options.keepApp));
        return result;
    }

    void restoreUserAgents()
    {
        const auto uid = juce::String(static_cast<int>(::getuid()));
        for (const auto& entry : entries)
        {
            if (entry.id.rfind("agent:", 0) != 0)
                continue;
            const auto label = entry.id.substr(6);
            auto path = entry.path.empty() ? userAgentPath(label) : entry.path;
            if (path.empty())
                continue;
            run("launchctl enable gui/" + uid + "/" + juce::String(label) + " >/dev/null 2>&1 || true");
            run("launchctl bootstrap gui/" + uid + " " + juce::String(takeoverShellQuote(path).c_str()) + " >/dev/null 2>&1 || true");
        }
    }

    void relaunchApps()
    {
        for (const auto& entry : entries)
        {
            if (entry.id.rfind("app:", 0) != 0 || entry.path.empty())
                continue;
            if (entry.group != "Apps" && entry.group != "Menu-bar helpers" && entry.group != "Cloud sync and updaters")
                continue;
            takeoverLaunchApp(entry.path);
        }
    }

    void release()
    {
        if (! active_.load() && ! root().getChildFile("active").existsAsFile() && ! root().getChildFile("pid").existsAsFile())
            return;
        stopTimer();
        {
            std::lock_guard<std::mutex> lock(mutex);
            writeTakeoverTextFile(root().getChildFile("release"), "1");
            takeoverRestoreDesktop(wallpapers);
            wallpapers.clear();
            takeoverHideChrome(false);
            takeoverReleaseAllHogs();
            restoreUserAgents();
            relaunchApps();
            if (saved.appNapKnown && ! saved.appNapWasDisabled)
                run("defaults delete NSGlobalDomain NSAppSleepDisabled >/dev/null 2>&1 || true");
            entries.clear();
            initialSweep = true;
        }
        takeoverHideStatusItem();
        root().getChildFile("active").deleteFile();
        root().getChildFile("pid").deleteFile();
        active_.store(false);
        log("released");
    }

    std::vector<TakeoverMenuItem> menu()
    {
        std::lock_guard<std::mutex> lock(mutex);
        std::vector<TakeoverMenuItem> items;
        auto header = [&](const char* title)
        {
            TakeoverMenuItem item;
            item.title = title;
            item.header = true;
            items.push_back(item);
        };
        auto row = [&](const Entry& entry)
        {
            TakeoverMenuItem item;
            item.id = entry.id;
            item.title = entry.allowed ? entry.title + " (on)" : entry.title;
            item.enabled = ! entry.allowed;
            items.push_back(item);
        };
        const char* groups[] = { "Network", "Audio devices", "System", "Menu-bar helpers",
                                 "Cloud sync and updaters", "Background services", "Apps" };
        for (const char* group : groups)
        {
            bool any = false;
            for (const auto& entry : entries)
                if (entry.group == group)
                    any = true;
            if (! any)
                continue;
            header(group);
            for (const auto& entry : entries)
                if (entry.group == group)
                    row(entry);
        }
        header("Take over");
        if (root().getChildFile("last-allowed.txt").existsAsFile())
        {
            TakeoverMenuItem last;
            last.id = "last";
            last.title = "Turn on what you allowed last time";
            items.push_back(last);
        }
        TakeoverMenuItem pick;
        pick.id = "pick-app";
        pick.title = "Allow another app…";
        items.push_back(pick);
        TakeoverMenuItem restore;
        restore.id = "restore";
        restore.title = "Restore all";
        items.push_back(restore);
        TakeoverMenuItem off;
        off.id = "off";
        off.title = "Turn off";
        items.push_back(off);
        return items;
    }

    void activate(const std::string& id)
    {
        if (id == "off" || id == "restore")
        {
            release();
            return;
        }
        if (id == "pick-app")
        {
            const auto path = takeoverPickApplication();
            if (path.empty())
                return;
            std::lock_guard<std::mutex> lock(mutex);
            const auto name = juce::File(path).getFileNameWithoutExtension().toStdString();
            Entry entry;
            entry.id = "app:" + name;
            entry.title = name;
            entry.group = "Apps";
            entry.path = path;
            entry.allowed = true;
            if (auto* existing = findEntry(entry.id))
            {
                existing->allowed = true;
                existing->path = path;
            }
            else
            {
                entries.push_back(entry);
            }
            rememberAllowed(entry.id);
            takeoverLaunchApp(path);
            return;
        }
        if (id == "last")
        {
            auto text = root().getChildFile("last-allowed.txt").loadFileAsString();
            juce::StringArray lines;
            lines.addLines(text);
            for (const auto& line : lines)
                if (line.isNotEmpty())
                    activate(line.toStdString());
            return;
        }
        std::lock_guard<std::mutex> lock(mutex);
        auto* entry = findEntry(id);
        if (entry == nullptr || entry->allowed)
            return;
        entry->allowed = true;
        rememberAllowed(id);
        if (id == "sys:wifi" && takeoverInterfaceToken(saved.wifiPort))
            queueRoot("networksetup -setairportpower " + saved.wifiPort + " on >/dev/null 2>&1 || true\n");
        else if (id == "sys:internet")
        {
            writePf(true);
            reloadPf();
        }
        else if (id == "sys:spotlight")
            queueRoot("mdutil -i on / >/dev/null 2>&1 || true\nmdutil -i on /System/Volumes/Data >/dev/null 2>&1 || true\n");
        else if (id == "sys:timemachine")
            queueRoot("tmutil enable >/dev/null 2>&1 || true\n");
        else if (id == "sys:updates")
            queueRoot("softwareupdate --schedule on >/dev/null 2>&1 || true\ndefaults write /Library/Preferences/com.apple.SoftwareUpdate AutomaticDownload -bool YES >/dev/null 2>&1 || true\n");
        else if (id == "sys:power")
        {
            std::string body = "pmset -a disablesleep 0 >/dev/null 2>&1 || true\n";
            if (saved.sleepMinutes >= 0)
                body += "pmset -a sleep " + std::to_string(saved.sleepMinutes) + " >/dev/null 2>&1 || true\n";
            if (saved.diskSleepMinutes >= 0)
                body += "pmset -a disksleep " + std::to_string(saved.diskSleepMinutes) + " >/dev/null 2>&1 || true\n";
            if (saved.displaySleepMinutes >= 0)
                body += "pmset -a displaysleep " + std::to_string(saved.displaySleepMinutes) + " >/dev/null 2>&1 || true\n";
            if (saved.powerNap >= 0)
                body += "pmset -a powernap " + std::to_string(saved.powerNap) + " >/dev/null 2>&1 || true\n";
            queueRoot(body);
        }
        else if (id == "sys:appnap")
        {
            if (saved.appNapWasDisabled)
                run("defaults write NSGlobalDomain NSAppSleepDisabled -bool YES");
            else
                run("defaults delete NSGlobalDomain NSAppSleepDisabled >/dev/null 2>&1 || true");
        }
        else if (id == "sys:menubar")
            takeoverHideChrome(false);
        else if (id == "sys:desktop")
            takeoverRestoreDesktop(wallpapers);
        else if (id.rfind("audio:", 0) == 0)
            takeoverReleaseHog(id.substr(6));
        else if (id.rfind("app:", 0) == 0)
            takeoverLaunchApp(entry->path.empty() ? id.substr(4) : entry->path);
        else if (id.rfind("agent:", 0) == 0)
        {
            const auto label = id.substr(6);
            const auto uid = juce::String(static_cast<int>(::getuid()));
            auto path = entry->path.empty() ? userAgentPath(label) : entry->path;
            if (! path.empty())
            {
                run("launchctl enable gui/" + uid + "/" + juce::String(label) + " >/dev/null 2>&1 || true");
                run("launchctl bootstrap gui/" + uid + " " + juce::String(takeoverShellQuote(path).c_str()) + " >/dev/null 2>&1 || true");
            }
        }
        else if (id.rfind("daemon:", 0) == 0)
        {
            const auto label = id.substr(7);
            queueRoot("launchctl enable system/" + label + " >/dev/null 2>&1 || true\nlaunchctl bootstrap system "
                      + takeoverShellQuote(entry->path) + " >/dev/null 2>&1 || true\n");
        }
        else if (id.rfind("net:", 0) == 0)
        {
            const auto iface = id.substr(4);
            if (takeoverInterfaceToken(iface))
            {
                passInterfaces.push_back(iface);
                writePf(false);
                reloadPf();
            }
        }
    }
};

Service& service()
{
    static Service instance;
    return instance;
}

#if ! defined(__APPLE__)
std::vector<TakeoverAppInfo> takeoverListRunningApps() { return {}; }
void takeoverQuitApp(int, bool) {}
bool takeoverRunAdminScript(const std::string&, std::string& error, int& appleError)
{
    appleError = 1;
    error = "Administrator changes are only applied on macOS.";
    return false;
}
void takeoverApplyBlackDesktop(std::vector<std::pair<int, std::string>>&) {}
void takeoverRestoreDesktop(const std::vector<std::pair<int, std::string>>&) {}
void takeoverHideChrome(bool) {}
std::vector<std::string> takeoverListAudioDeviceNames() { return {}; }
void takeoverHogDevices(const std::vector<std::string>&) {}
void takeoverReleaseAllHogs() {}
void takeoverReleaseHog(const std::string&) {}
void takeoverShowStatusItem(const std::string&) {}
void takeoverHideStatusItem() {}
void takeoverLaunchApp(const std::string&) {}
std::string takeoverPickApplication() { return {}; }
#endif

} // namespace

std::vector<TakeoverMenuItem> takeoverMenuItems()
{
    return service().menu();
}

void takeoverMenuActivated(const std::string& id)
{
    service().activate(id);
}

void restoreTakeoverIfAbandoned() noexcept
{
    try
    {
        const auto legacy = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                                .getChildFile("Ambient Audio")
                                .getChildFile("YouHost")
                                .getChildFile("takeover");
        if (legacy.getChildFile("active").existsAsFile())
        {
            writeTakeoverTextFile(legacy.getChildFile("release"), "1");
            const auto userRestore = legacy.getChildFile("user-restore.sh");
            if (userRestore.existsAsFile())
            {
                juce::ChildProcess process;
                juce::StringArray args;
                args.add("/bin/sh");
                args.add(userRestore.getFullPathName());
                process.start(args);
                process.waitForProcessToFinish(2500);
            }
            legacy.getChildFile("active").deleteFile();
        }
        service().release();
    }
    catch (...)
    {
    }
}

void releaseTakeover() noexcept
{
    try
    {
        service().release();
    }
    catch (...)
    {
    }
}

bool takeoverIsActive() noexcept
{
    return active_.load();
}

TakeoverResult engageTakeover(const TakeoverOptions& options)
{
    return service().engage(options);
}

TakeoverResult engageTakeover(const std::string& selectedDevice)
{
    TakeoverOptions options;
    options.keepApp = "YouHost";
    options.selectedDevice = selectedDevice;
    options.statusTitle = "Take over";
    return engageTakeover(options);
}

} // namespace youhost
