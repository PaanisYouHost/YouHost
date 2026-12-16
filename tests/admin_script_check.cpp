#include "engine/Takeover.h"

#include <fstream>
#include <iostream>
#include <string>

// Writes the administrator script the app writes, using a path that contains
// a space, then prints any embedded shell scripts so CI can run bash -n.

int main(int argc, char** argv)
{
    if (argc < 2)
        return 2;

    youhost::TakeoverAdminInput input;
    input.saved.wifiWasOn = true;
    input.saved.wifiKnown = true;
    input.saved.wifiPort = "en0";
    input.saved.spotlightWasOn = true;
    input.saved.timeMachineWasOn = true;
    input.saved.updatesWereOn = true;
    input.saved.sleepMinutes = 10;
    input.saved.diskSleepMinutes = 10;
    input.saved.displaySleepMinutes = 10;
    input.saved.powerNap = 1;
    input.pid = 42;
    input.userId = 501;
    const std::string root = "/Users/MP/Library/Ambient Audio/Takeover";
    input.restorePath = root + "/root-restore.sh";
    input.logPath = root + "/admin.log";
    input.requestDir = root + "/requests";
    input.bootScriptPath = "/Library/Application Support/Ambient Audio/Takeover/boot-restore.sh";
    input.plistPath = "/Library/LaunchDaemons/fi.ambientaudio.takeover.restore.plist";
    input.pfRulesPath = root + "/pf.rules";
    input.pidPath = root + "/pid";
    input.releaseFlagPath = root + "/release";
    input.blockNetwork = true;
    input.passInterfaces.push_back("en5");
    input.daemonLabels.push_back("com.example.Helper");
    input.daemonPlists.push_back("/Library/LaunchDaemons/com.example.Helper.plist");

    const auto script = youhost::takeoverAdminScript(input);
    {
        std::ofstream out(argv[1], std::ios::binary);
        if (! out)
            return 3;
        out << script;
    }

    const std::string text = script;
    std::size_t search = 0;
    int part = 0;
    while (true)
    {
        const auto at = text.find("<<'END'\n", search);
        if (at == std::string::npos)
            break;
        const auto body = at + 8;
        const auto end = text.find("\nEND\n", body);
        if (end == std::string::npos)
            return 4;
        const auto chunk = text.substr(body, end - body);
        if (chunk.rfind("#!/bin/bash", 0) == 0)
        {
            const auto path = std::string(argv[1]) + ".part" + std::to_string(part++) + ".sh";
            std::ofstream nested(path, std::ios::binary);
            if (! nested)
                return 5;
            nested << chunk << "\n";
            std::cout << path << "\n";
        }
        search = end + 5;
    }
    return 0;
}
