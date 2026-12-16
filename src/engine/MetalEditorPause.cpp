#include "MetalEditorPause.h"

#include <cstring>

#if ! defined(__APPLE__)

namespace youhost
{

void syncPluginEditorDrawing(void* nativeView, const char* title, bool, bool) noexcept
{
    (void) nativeView;
    (void) title;
}

void pausePluginEditorDrawing(void* nativeView, const char* title) noexcept
{
    (void) nativeView;
    (void) title;
}

void copyDrawingEditorTitles(char* dest, int capacity) noexcept
{
    if (dest != nullptr && capacity > 0)
        dest[0] = '\0';
}

} // namespace youhost

#endif
