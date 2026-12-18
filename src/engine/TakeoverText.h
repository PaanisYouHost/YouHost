#pragma once

#include <juce_core/juce_core.h>

#include <string>

namespace youhost
{

// JUCE File::replaceWithText writes "\r\n" unless line endings are passed.
// macOS /bin/bash 3.2 then rejects `yh_run() {\r`. Every generated script and
// config file goes through here so the bytes on disk are LF only.
inline bool writeTakeoverTextFile(const juce::File& file, const juce::String& text)
{
    const auto lf = text.replace("\r\n", "\n").replace("\r", "");
    return file.replaceWithText(lf, false, false, "\n");
}

inline bool writeTakeoverTextFile(const juce::File& file, const char* text)
{
    return writeTakeoverTextFile(file, juce::String::fromUTF8(text == nullptr ? "" : text));
}

inline bool writeTakeoverTextFile(const juce::File& file, const std::string& text)
{
    return writeTakeoverTextFile(file, juce::String::fromUTF8(text.data(), static_cast<int>(text.size())));
}

} // namespace youhost
