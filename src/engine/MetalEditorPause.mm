#include "MetalEditorPause.h"

#import <AppKit/AppKit.h>
#import <MetalKit/MetalKit.h>
#import <QuartzCore/QuartzCore.h>
#import <objc/runtime.h>

#include <atomic>
#include <cstring>

namespace
{

struct DrawingSlot
{
    void* view = nullptr;
    char title[48] {};
    bool drawing = false;
};

std::atomic<std::uint32_t> drawingSeq { 0 };
DrawingSlot drawingSlots[16];
char drawingJoined[160] {};

void copyTitle(char* dest, int capacity, const char* title)
{
    if (dest == nullptr || capacity <= 0)
        return;
    if (title == nullptr)
        title = "";
    int length = 0;
    while (title[length] != '\0' && length + 1 < capacity)
        ++length;
    std::memcpy(dest, title, static_cast<std::size_t>(length));
    dest[length] = '\0';
}

void publishDrawingTitles()
{
    char joined[160] {};
    int used = 0;
    for (const auto& slot : drawingSlots)
    {
        if (! slot.drawing || slot.title[0] == '\0')
            continue;
        const int length = static_cast<int>(std::strlen(slot.title));
        if (used > 0 && used + 1 < static_cast<int>(sizeof(joined)))
            joined[used++] = ',';
        const int room = static_cast<int>(sizeof(joined)) - used - 1;
        const int copy = length < room ? length : room;
        if (copy <= 0)
            break;
        std::memcpy(joined + used, slot.title, static_cast<std::size_t>(copy));
        used += copy;
        joined[used] = '\0';
    }
    drawingSeq.fetch_add(1, std::memory_order_release);
    std::memcpy(drawingJoined, joined, sizeof(drawingJoined));
    drawingSeq.fetch_add(1, std::memory_order_release);
}

void setDrawingSlot(void* view, const char* title, bool drawing)
{
    if (! drawing)
    {
        bool changed = false;
        for (auto& slot : drawingSlots)
        {
            const bool sameView = view != nullptr && slot.view == view;
            const bool sameTitle = title != nullptr && title[0] != '\0' && std::strcmp(slot.title, title) == 0;
            if (! sameView && ! sameTitle)
                continue;
            slot.view = nullptr;
            slot.title[0] = '\0';
            slot.drawing = false;
            changed = true;
        }
        if (changed)
            publishDrawingTitles();
        return;
    }
    if (view == nullptr)
        return;
    DrawingSlot* found = nullptr;
    DrawingSlot* empty = nullptr;
    for (auto& slot : drawingSlots)
    {
        if (view != nullptr && slot.view == view)
            found = &slot;
        else if (empty == nullptr && slot.view == nullptr)
            empty = &slot;
    }
    if (found == nullptr)
        found = empty;
    if (found == nullptr)
        found = &drawingSlots[0];
    found->view = drawing ? view : nullptr;
    copyTitle(found->title, static_cast<int>(sizeof(found->title)), drawing ? title : "");
    found->drawing = drawing && found->title[0] != '\0';
    publishDrawingTitles();
}

} // namespace

namespace youhost
{

void copyDrawingEditorTitles(char* dest, int capacity) noexcept
{
    if (dest == nullptr || capacity <= 0)
        return;
    dest[0] = '\0';
    for (int attempt = 0; attempt < 4; ++attempt)
    {
        const auto first = drawingSeq.load(std::memory_order_acquire);
        if ((first & 1u) != 0u)
            continue;
        copyTitle(dest, capacity, drawingJoined);
        if (drawingSeq.load(std::memory_order_acquire) == first)
            return;
    }
    dest[0] = '\0';
}

} // namespace youhost

@interface YHMetalPauseRecord : NSObject
@property (nonatomic, strong) NSHashTable<NSView*>* pausedViews;
@property (nonatomic, strong) NSHashTable<NSView*>* hiddenViews;
@end

@implementation YHMetalPauseRecord
- (instancetype)init
{
    self = [super init];
    if (self != nil)
    {
        // JUCE builds .mm as MRC. weakObjectsHashTable is autoreleased, and a
        // direct ivar store does not retain. Without this retain the tables
        // die at the next pool drain and applyMetalPause messages whatever
        // reused the memory (OS_dispatch_group, NSTrackingArea).
#if __has_feature(objc_arc)
        _pausedViews = [NSHashTable weakObjectsHashTable];
        _hiddenViews = [NSHashTable weakObjectsHashTable];
#else
        _pausedViews = (NSHashTable<NSView*>*) [[NSHashTable weakObjectsHashTable] retain];
        _hiddenViews = (NSHashTable<NSView*>*) [[NSHashTable weakObjectsHashTable] retain];
#endif
    }
    return self;
}

- (void)dealloc
{
#if ! __has_feature(objc_arc)
    [_pausedViews release];
    _pausedViews = nil;
    [_hiddenViews release];
    _hiddenViews = nil;
    [super dealloc];
#endif
}
@end

@interface YHEditorMetalWatch : NSObject
@property (nonatomic, assign) NSView* view;
@property (nonatomic, copy) NSString* title;
@property (nonatomic, assign) NSWindow* observed;
- (void)rebind;
- (void)windowChanged:(NSNotification*)note;
@end

static char yhMetalPauseKey;
static char yhMetalWatchKey;

static YHMetalPauseRecord* pauseRecord(NSView* root)
{
    if (root == nil)
        return nil;
    YHMetalPauseRecord* record = objc_getAssociatedObject(root, &yhMetalPauseKey);
    if (record == nil)
    {
        record = [[YHMetalPauseRecord alloc] init];
        objc_setAssociatedObject(root, &yhMetalPauseKey, record, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
#if ! __has_feature(objc_arc)
        [record release];
#endif
    }
    return record;
}

static void pauseTree(NSView* view, YHMetalPauseRecord* record)
{
    if (view == nil || record == nil || record.pausedViews == nil || record.hiddenViews == nil)
        return;
    if ([view isKindOfClass:[MTKView class]])
    {
        MTKView* metal = (MTKView*) view;
        // paused stops the display link. enableSetNeedsDisplay keeps a later
        // explicit draw from being dropped, and hidden stops AppKit calling
        // draw while the window cannot provide a drawable.
        if (! metal.paused)
        {
            metal.enableSetNeedsDisplay = YES;
            metal.paused = YES;
            [record.pausedViews addObject:metal];
        }
        if (! metal.hidden)
        {
            metal.hidden = YES;
            [record.hiddenViews addObject:metal];
        }
    }
    else if (view.layer != nil && [view.layer isKindOfClass:[CAMetalLayer class]])
    {
        if (! view.hidden)
        {
            view.hidden = YES;
            [record.hiddenViews addObject:view];
        }
    }
    for (NSView* sub in view.subviews)
        pauseTree(sub, record);
}

static void resumeTree(YHMetalPauseRecord* record)
{
    if (record == nil || record.pausedViews == nil || record.hiddenViews == nil)
        return;
    for (NSView* view in record.hiddenViews)
    {
        if (view != nil)
            view.hidden = NO;
    }
    for (NSView* view in record.pausedViews)
    {
        if ([view isKindOfClass:[MTKView class]])
            ((MTKView*) view).paused = NO;
    }
    [record.hiddenViews removeAllObjects];
    [record.pausedViews removeAllObjects];
}

static bool windowIsOccluded(NSWindow* window)
{
    if (window == nil)
        return true;
    return (window.occlusionState & NSWindowOcclusionStateVisible) == 0;
}

static void applyMetalPause(NSView* root, const char* title, bool pause)
{
    if (root == nil)
        return;
    YHMetalPauseRecord* record = pauseRecord(root);
    if (pause)
        pauseTree(root, record);
    else
        resumeTree(record);
    setDrawingSlot((__bridge void*) root, title, ! pause);
}

@implementation YHEditorMetalWatch
- (void)rebind
{
    NSView* view = self.view;
    NSWindow* window = view != nil ? view.window : nil;
    if (window == self.observed)
        return;
    NSNotificationCenter* center = [NSNotificationCenter defaultCenter];
    [center removeObserver:self];
    self.observed = window;
    if (window == nil)
        return;
    [center addObserver:self selector:@selector(windowChanged:) name:NSWindowDidChangeOcclusionStateNotification object:window];
    [center addObserver:self selector:@selector(windowChanged:) name:NSWindowDidMiniaturizeNotification object:window];
    [center addObserver:self selector:@selector(windowChanged:) name:NSWindowDidDeminiaturizeNotification object:window];
    [center addObserver:self selector:@selector(windowChanged:) name:NSWindowWillCloseNotification object:window];
}

- (void)windowChanged:(NSNotification*)note
{
    NSView* view = self.view;
    const char* title = self.title != nil ? self.title.UTF8String : nullptr;
    if (view == nil)
    {
        setDrawingSlot(nullptr, title, false);
        return;
    }
    if (note != nil && [[note name] isEqualToString:NSWindowWillCloseNotification])
    {
        [[NSNotificationCenter defaultCenter] removeObserver:self];
        self.observed = nil;
        applyMetalPause(view, title, true);
        return;
    }
    NSWindow* window = view.window;
    if (window == nil)
    {
        [[NSNotificationCenter defaultCenter] removeObserver:self];
        self.observed = nil;
        applyMetalPause(view, title, true);
        return;
    }
    const bool minimised = window.miniaturized;
    const bool visible = window.isVisible && ! minimised;
    const bool pause = youhost::editorMetalShouldPause(visible, minimised, windowIsOccluded(window));
    applyMetalPause(view, title, pause);
}

- (void)dealloc
{
    [[NSNotificationCenter defaultCenter] removeObserver:self];
    _observed = nil;
#if ! __has_feature(objc_arc)
    [_title release];
    _title = nil;
    [super dealloc];
#endif
}
@end

static void watchEditorView(NSView* view, const char* title)
{
    if (view == nil)
        return;
    YHEditorMetalWatch* watch = objc_getAssociatedObject(view, &yhMetalWatchKey);
    if (watch == nil)
    {
        watch = [[YHEditorMetalWatch alloc] init];
        objc_setAssociatedObject(view, &yhMetalWatchKey, watch, OBJC_ASSOCIATION_RETAIN_NONATOMIC);
#if ! __has_feature(objc_arc)
        [watch release];
#endif
    }
    watch.view = view;
    watch.title = title != nullptr ? [NSString stringWithUTF8String:title] : @"";
    [watch rebind];
}

namespace youhost
{

void syncPluginEditorDrawing(void* nativeView, const char* title, bool visible, bool minimised) noexcept
{
    @autoreleasepool
    {
        NSView* view = (__bridge NSView*) nativeView;
        if (view == nil)
        {
            setDrawingSlot(nativeView, title, false);
            return;
        }
        watchEditorView(view, title);
        NSWindow* window = view.window;
        const bool windowVisible = visible && window != nil && window.isVisible && ! window.miniaturized;
        const bool mini = minimised || (window != nil && window.miniaturized);
        const bool pause = editorMetalShouldPause(windowVisible, mini, windowIsOccluded(window));
        applyMetalPause(view, title, pause);
    }
}

void pausePluginEditorDrawing(void* nativeView, const char* title) noexcept
{
    @autoreleasepool
    {
        NSView* view = (__bridge NSView*) nativeView;
        if (view == nil)
        {
            setDrawingSlot(nativeView, title, false);
            return;
        }
        applyMetalPause(view, title, true);
    }
}

} // namespace youhost
