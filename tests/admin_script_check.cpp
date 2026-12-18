#include "engine/Takeover.h"
#include "engine/TakeoverText.h"

#include <iostream>
#include <string>

// Writes admin-apply.sh with the same JUCE helper the app uses, then rejects
// any CR byte and runs /bin/bash -n on the script and its nested shells.

namespace
{

bool bashSyntax(const juce::File& file)
{
    juce::ChildProcess bash;
    juce::StringArray args;
    args.add("/bin/bash");
    args.add("-n");
    args.add(file.getFullPathName());
    if (! bash.start(args))
    {
        std::cerr << "could not start /bin/bash -n " << file.getFullPathName() << "\n";
        return false;
    }
    if (! bash.waitForProcessToFinish(10000))
    {
        std::cerr << "/bin/bash -n timed out for " << file.getFullPathName() << "\n";
        return false;
    }
    const auto output = bash.readAllProcessOutput();
    if (bash.getExitCode() != 0)
    {
        std::cerr << "/bin/bash -n failed for " << file.getFullPathName() << "\n" << output << "\n";
        return false;
    }
    return true;
}

bool fileHasCr(const juce::File& file)
{
    juce::MemoryBlock bytes;
    if (! file.loadFileAsData(bytes))
        return true;
    const auto* data = static_cast<const unsigned char*>(bytes.getData());
    for (size_t index = 0; index < bytes.getSize(); ++index)
        if (data[index] == '\r')
            return true;
    return false;
}

} // namespace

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
    const auto scriptFile = juce::File(juce::String::fromUTF8(argv[1]));
    if (! youhost::writeTakeoverTextFile(scriptFile, script))
    {
        std::cerr << "writeTakeoverTextFile failed\n";
        return 3;
    }
    if (fileHasCr(scriptFile))
    {
        std::cerr << "CR byte in " << argv[1] << "\n";
        return 6;
    }
    if (! bashSyntax(scriptFile))
        return 7;

    juce::MemoryBlock bytes;
    if (! scriptFile.loadFileAsData(bytes))
        return 3;
    const std::string text(static_cast<const char*>(bytes.getData()), bytes.getSize());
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
            const auto nested = juce::File(juce::String::fromUTF8(path.c_str()));
            if (! youhost::writeTakeoverTextFile(nested, chunk + "\n"))
                return 5;
            if (fileHasCr(nested))
            {
                std::cerr << "CR byte in " << path << "\n";
                return 6;
            }
            if (! bashSyntax(nested))
                return 7;
            std::cout << path << "\n";
        }
        search = end + 5;
    }
    return 0;
}
