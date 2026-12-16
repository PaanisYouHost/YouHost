#pragma once

namespace youhost
{

// A plugin editor must not draw while its window cannot show the result.
// Waves MTKView calls CAMetalLayer nextDrawable, which waits about a second
// when the window is hidden, minimised, or fully covered.
inline bool editorMetalShouldPause(bool windowVisible, bool minimised, bool occluded) noexcept
{
    return ! windowVisible || minimised || occluded;
}

// Message-thread stall log. Shorter than the stack-dump threshold so a
// drawable wait is named even when it ends before the watchdog's busy limit.
inline constexpr long long kMessageDrawStallLogNs = 250000000LL;

// nativeView is an NSView* on macOS and ignored elsewhere.
// title is the editor window name, copied for the stall log.
void syncPluginEditorDrawing(void* nativeView, const char* title, bool visible, bool minimised) noexcept;
void pausePluginEditorDrawing(void* nativeView, const char* title) noexcept;
void copyDrawingEditorTitles(char* dest, int capacity) noexcept;

} // namespace youhost
