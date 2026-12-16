#include "Takeover.h"

#include <unistd.h>
#include <signal.h>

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

std::vector<std::string>& hoggedNames()
{
    static std::vector<std::string> names;
    return names;
}

} // namespace

std::vector<TakeoverAppInfo> takeoverListRunningApps()
{
    std::vector<TakeoverAppInfo> apps;
    @autoreleasepool
    {
        NSArray<NSRunningApplication*>* running = [[NSWorkspace sharedWorkspace] runningApplications];
        for (NSRunningApplication* app in running)
        {
            if (app.processIdentifier == getpid())
                continue;
            const auto policy = app.activationPolicy;
            if (policy != NSApplicationActivationPolicyRegular && policy != NSApplicationActivationPolicyAccessory)
                continue;
            TakeoverAppInfo info;
            if (app.localizedName != nil)
                info.name = app.localizedName.UTF8String;
            if (app.bundleURL != nil && app.bundleURL.path != nil)
                info.path = app.bundleURL.path.UTF8String;
            info.pid = static_cast<int>(app.processIdentifier);
            info.menuBar = policy == NSApplicationActivationPolicyAccessory;
            if (! info.name.empty())
                apps.push_back(std::move(info));
        }
    }
    return apps;
}

void takeoverQuitApp(int pid, bool force)
{
    @autoreleasepool
    {
        NSRunningApplication* app = [NSRunningApplication runningApplicationWithProcessIdentifier:pid];
        if (app == nil)
            return;
        if (! force)
        {
            [app terminate];
            return;
        }
        [app forceTerminate];
        if (! app.terminated)
            kill(pid, SIGKILL);
    }
}

bool takeoverRunAdminScript(const std::string& script, std::string& error, int& appleError)
{
    appleError = 0;
    @autoreleasepool
    {
        NSString* path = [NSString stringWithUTF8String:script.c_str()];
        if (path == nil)
        {
            error = "The administrator script could not be written.";
            appleError = 1;
            return false;
        }
        NSString* escaped = [path stringByReplacingOccurrencesOfString:@"\\" withString:@"\\\\"];
        escaped = [escaped stringByReplacingOccurrencesOfString:@"\"" withString:@"\\\""];
        // ~/Library/Ambient Audio contains a space. quoted form of keeps it one argument.
        // /bin/bash, not /bin/sh: sh rejected yh_run's predecessor `run() {` (error 2).
        NSString* source = [NSString stringWithFormat:@"do shell script (\"/bin/bash \" & quoted form of \"%@\") with administrator privileges", escaped];
        NSAppleScript* apple = [[NSAppleScript alloc] initWithSource:source];
        NSDictionary* failure = nil;
        NSAppleEventDescriptor* result = [apple executeAndReturnError:&failure];
#if ! __has_feature(objc_arc)
        [apple release];
#endif
        if (result != nil)
            return true;
        NSNumber* number = failure != nil ? failure[NSAppleScriptErrorNumber] : nil;
        appleError = number != nil ? number.intValue : 1;
        NSString* message = failure != nil ? failure[NSAppleScriptErrorMessage] : nil;
        error = "AppleScript error " + std::to_string(appleError);
        if (message != nil)
        {
            error += ": ";
            error += message.UTF8String;
        }
        NSLog(@"YouTakeover admin script failed %d %@", appleError, message);
        return false;
    }
}

void takeoverApplyBlackDesktop(std::vector<std::pair<int, std::string>>& saved)
{
    saved.clear();
    @autoreleasepool
    {
        NSString* folder = [NSHomeDirectory() stringByAppendingPathComponent:@"Library/Application Support/Ambient Audio/Takeover"];
        [[NSFileManager defaultManager] createDirectoryAtPath:folder withIntermediateDirectories:YES attributes:nil error:nil];
        NSString* file = [folder stringByAppendingPathComponent:@"black-desktop.tiff"];
        NSImage* image = [[NSImage alloc] initWithSize:NSMakeSize(32, 32)];
        [image lockFocus];
        [[NSColor blackColor] setFill];
        NSRectFill(NSMakeRect(0, 0, 32, 32));
        [image unlockFocus];
        NSData* tiff = [image TIFFRepresentation];
        [tiff writeToFile:file atomically:YES];
#if ! __has_feature(objc_arc)
        [image release];
#endif
        NSURL* black = [NSURL fileURLWithPath:file];
        int index = 0;
        for (NSScreen* screen in [NSScreen screens])
        {
            NSURL* previous = [[NSWorkspace sharedWorkspace] desktopImageURLForScreen:screen];
            std::string path;
            if (previous != nil && previous.path != nil)
                path = previous.path.UTF8String;
            saved.emplace_back(index, path);
            [[NSWorkspace sharedWorkspace] setDesktopImageURL:black forScreen:screen options:@{} error:nil];
            ++index;
        }
    }
}

void takeoverRestoreDesktop(const std::vector<std::pair<int, std::string>>& saved)
{
    @autoreleasepool
    {
        NSArray<NSScreen*>* screens = [NSScreen screens];
        for (const auto& item : saved)
        {
            if (item.second.empty() || item.first < 0 || item.first >= static_cast<int>(screens.count))
                continue;
            NSURL* url = [NSURL fileURLWithPath:[NSString stringWithUTF8String:item.second.c_str()]];
            if (url == nil)
                continue;
            [[NSWorkspace sharedWorkspace] setDesktopImageURL:url forScreen:screens[static_cast<NSUInteger>(item.first)] options:@{} error:nil];
        }
    }
}

void takeoverHideChrome(bool hide)
{
    @autoreleasepool
    {
        if (NSApp == nil)
            return;
        if (hide)
            [NSApp setPresentationOptions:(NSApplicationPresentationAutoHideMenuBar | NSApplicationPresentationAutoHideDock)];
        else
            [NSApp setPresentationOptions:NSApplicationPresentationDefault];
    }
}

std::vector<std::string> takeoverListAudioDeviceNames()
{
    std::vector<std::string> names;
    AudioObjectPropertyAddress address {
        kAudioHardwarePropertyDevices,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    UInt32 size = 0;
    if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &address, 0, nullptr, &size) != noErr || size == 0)
        return names;
    const auto count = size / sizeof(AudioDeviceID);
    std::vector<AudioDeviceID> devices(count);
    if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &address, 0, nullptr, &size, devices.data()) != noErr)
        return names;
    for (auto device : devices)
    {
        const auto name = deviceName(device);
        if (! name.empty())
            names.push_back(name);
    }
    return names;
}

void takeoverHogDevices(const std::vector<std::string>& names)
{
    if (names.empty())
        return;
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
        bool wanted = false;
        for (const auto& blocked : names)
            if (blocked == name)
                wanted = true;
        if (! wanted)
            continue;
        UInt32 hogSize = sizeof(self);
        if (AudioObjectSetPropertyData(device, &hogAddress, 0, nullptr, hogSize, &self) != noErr)
            continue;
        hogged().push_back(device);
        hoggedNames().push_back(name);
    }
}

void takeoverReleaseAllHogs()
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
    hoggedNames().clear();
}

void takeoverReleaseHog(const std::string& name)
{
    AudioObjectPropertyAddress hogAddress {
        kAudioDevicePropertyHogMode,
        kAudioObjectPropertyScopeGlobal,
        kAudioObjectPropertyElementMain
    };
    const pid_t none = -1;
    std::vector<AudioDeviceID> keep;
    std::vector<std::string> keepNames;
    for (std::size_t index = 0; index < hogged().size(); ++index)
    {
        const bool match = index < hoggedNames().size() && hoggedNames()[index] == name;
        if (! match)
        {
            keep.push_back(hogged()[index]);
            if (index < hoggedNames().size())
                keepNames.push_back(hoggedNames()[index]);
            continue;
        }
        UInt32 hogSize = sizeof(none);
        AudioObjectSetPropertyData(hogged()[index], &hogAddress, 0, nullptr, hogSize, &none);
    }
    hogged().swap(keep);
    hoggedNames().swap(keepNames);
}

void takeoverLaunchApp(const std::string& pathOrName)
{
    if (pathOrName.empty())
        return;
    @autoreleasepool
    {
        NSString* text = [NSString stringWithUTF8String:pathOrName.c_str()];
        if (text == nil)
            return;
        if ([text hasSuffix:@".app"] || [text hasPrefix:@"/"])
            [[NSWorkspace sharedWorkspace] openURL:[NSURL fileURLWithPath:text]];
        else
            [[NSWorkspace sharedWorkspace] launchApplication:text];
    }
}

std::string takeoverPickApplication()
{
    @autoreleasepool
    {
        NSOpenPanel* panel = [NSOpenPanel openPanel];
        panel.canChooseFiles = YES;
        panel.canChooseDirectories = NO;
        panel.allowsMultipleSelection = NO;
        panel.directoryURL = [NSURL fileURLWithPath:@"/Applications"];
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
        panel.allowedFileTypes = @[ @"app" ];
#pragma clang diagnostic pop
        panel.prompt = @"Allow";
        panel.message = @"Choose an app to open and allow while Take over is on.";
        if ([panel runModal] != NSModalResponseOK || panel.URL == nil || panel.URL.path == nil)
            return {};
        return panel.URL.path.UTF8String;
    }
}

} // namespace youhost

@interface YHTakeoverMenu : NSObject <NSMenuDelegate>
- (void)fired:(id)sender;
@end

@implementation YHTakeoverMenu
- (void)fired:(id)sender
{
    NSString* ident = [sender representedObject];
    if (ident != nil)
        youhost::takeoverMenuActivated(ident.UTF8String);
}

- (void)menuNeedsUpdate:(NSMenu*)menu
{
    [menu removeAllItems];
    const auto items = youhost::takeoverMenuItems();
    for (const auto& item : items)
    {
        NSString* title = [NSString stringWithUTF8String:item.title.c_str()];
        if (title == nil)
            title = @"";
        if (item.header)
        {
            NSMenuItem* header = [[NSMenuItem alloc] initWithTitle:title action:nil keyEquivalent:@""];
            header.enabled = NO;
            [menu addItem:header];
#if ! __has_feature(objc_arc)
            [header release];
#endif
            continue;
        }
        NSMenuItem* row = [[NSMenuItem alloc] initWithTitle:title action:@selector(fired:) keyEquivalent:@""];
        row.target = self;
        row.enabled = item.enabled;
        if (! item.id.empty())
            row.representedObject = [NSString stringWithUTF8String:item.id.c_str()];
        [menu addItem:row];
#if ! __has_feature(objc_arc)
        [row release];
#endif
    }
}
@end

namespace youhost
{
namespace
{

NSStatusItem* statusItem = nil;
YHTakeoverMenu* menuTarget = nil;

} // namespace

void takeoverShowStatusItem(const std::string& title)
{
    @autoreleasepool
    {
        if (menuTarget == nil)
        {
            menuTarget = [YHTakeoverMenu new];
        }
        if (statusItem == nil)
        {
            statusItem = [[NSStatusBar systemStatusBar] statusItemWithLength:NSVariableStatusItemLength];
#if ! __has_feature(objc_arc)
            [statusItem retain];
#endif
        }
        NSString* label = [NSString stringWithUTF8String:title.c_str()];
        if (label == nil)
            label = @"Take over";
        statusItem.button.title = label;
        NSMenu* menu = [[NSMenu alloc] initWithTitle:label];
        menu.delegate = (id<NSMenuDelegate>) menuTarget;
        statusItem.menu = menu;
#if ! __has_feature(objc_arc)
        [menu release];
#endif
    }
}

void takeoverHideStatusItem()
{
    @autoreleasepool
    {
        if (statusItem != nil)
        {
            [[NSStatusBar systemStatusBar] removeStatusItem:statusItem];
#if ! __has_feature(objc_arc)
            [statusItem release];
#endif
            statusItem = nil;
        }
    }
}

} // namespace youhost
