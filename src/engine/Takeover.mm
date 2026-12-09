#include "Takeover.h"

#include <unistd.h>

#import <AppKit/AppKit.h>
#import <CoreAudio/CoreAudio.h>
#import <Foundation/Foundation.h>

#if ! defined(kAudioObjectPropertyElementMain)
#define kAudioObjectPropertyElementMain kAudioObjectPropertyElementMaster
#endif

#include <string>
#include <vector>

namespace youhost
{
namespace
{

std::string deviceName(AudioDeviceID device)
{
    CFStringRef name = nullptr;
    AudioObjectPropertyAddress address {
        kAudioDevicePropertyDeviceNameCFString,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    UInt32 size = sizeof(name);
    if (AudioObjectGetPropertyData(device, &address, 0, nullptr, &size, &name) != noErr || name == nullptr)
        return {};
    char buffer[256];
    const bool ok = CFStringGetCString(name, buffer, sizeof(buffer), kCFStringEncodingUTF8);
    CFRelease(name);
    return ok ? std::string(buffer) : std::string();
}

std::vector<AudioDeviceID>& hogged()
{
    static std::vector<AudioDeviceID> ids;
    return ids;
}

} // namespace

void takeoverHideAndCloseOtherApps()
{
    @autoreleasepool
    {
        NSArray<NSRunningApplication*>* apps = [[NSWorkspace sharedWorkspace] runningApplications];
        for (NSRunningApplication* app in apps)
        {
            if (app.processIdentifier == getpid())
                continue;
            if (app.activationPolicy != NSApplicationActivationPolicyRegular)
                continue;
            NSString* name = app.localizedName != nil ? app.localizedName : @"";
            if (! processMayBeSuspended(name.UTF8String))
                continue;
            [app hide];
            [app terminate];
        }
    }
}

void takeoverBlockOtherDevices(const std::string& selected, std::vector<std::string>& blocked)
{
    AudioObjectPropertyAddress address {
        kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &address, 0, nullptr, &size) != noErr || size == 0)
        return;
    const auto count = size / sizeof(AudioDeviceID);
    std::vector<AudioDeviceID> devices(count);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, 0, nullptr, &size, devices.data()) != noErr)
        return;
    AudioObjectPropertyAddress hogAddress {
        kAudioDevicePropertyHogMode,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    const pid_t self = getpid();
    for (auto device : devices)
    {
        const auto name = deviceName(device);
        if (! deviceShouldBeBlocked(name, selected))
            continue;
        UInt32 hogSize = sizeof(self);
        if (AudioObjectSetPropertyData(device, &hogAddress, 0, nullptr, hogSize, &self) != noErr)
            continue;
        hogged().push_back(device);
        blocked.push_back(name);
    }
}

void takeoverUnblockDevices()
{
    AudioObjectPropertyAddress hogAddress {
        kAudioDevicePropertyHogMode,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    const pid_t none = -1;
    for (auto device : hogged())
    {
        UInt32 hogSize = sizeof(none);
        AudioObjectSetPropertyData(device, &hogAddress, 0, nullptr, hogSize, &none);
    }
    hogged().clear();
}

bool takeoverRunAdminScript(const std::string& script, std::string& error)
{
    @autoreleasepool
    {
        NSString* path = [NSString stringWithUTF8String:script.c_str()];
        if (path == nil)
        {
            error = "The administrator script could not be written.";
            return false;
        }
        NSString* quoted = [path stringByReplacingOccurrencesOfString:@"\\" withString:@"\\\\"];
        quoted = [quoted stringByReplacingOccurrencesOfString:@"\"" withString:@"\\\""];
        NSString* source = [NSString stringWithFormat:@"do shell script \"/bin/sh \\\"%@\\\"\" with administrator privileges", quoted];
        NSAppleScript* apple = [[NSAppleScript alloc] initWithSource:source];
        NSDictionary* failure = nil;
        NSAppleEventDescriptor* result = [apple executeAndReturnError:&failure];
#if !__has_feature(objc_arc)
        [apple release];
#endif
        if (result == nil)
        {
            error = "Administrator permission was not granted. Spotlight, Time Machine, updates, and power settings were left as they were.";
            return false;
        }
        return true;
    }
}

} // namespace youhost
