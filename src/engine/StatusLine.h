#pragma once

#include "CpuMeter.h"

#include <string>

namespace youhost
{

// Fixed character columns. A changing digit stays inside its column.
// The last two characters of every column are a gap, so a full field cannot
// run into the next one. The device column fits
// "Offline (no audio) - 128 channels" (33) plus that gap.
inline constexpr int kStatusColumnGap = 2;
inline constexpr int kStatusDeviceChars = 35;
inline constexpr int kStatusIoChars = 18;
inline constexpr int kStatusRateChars = 11;
inline constexpr int kStatusBitsChars = 14;
inline constexpr int kStatusCpuChars = 10;
inline constexpr int kStatusSessionChars = 24;

inline int statusLineChars() noexcept
{
    return kStatusDeviceChars + kStatusIoChars + kStatusRateChars + kStatusBitsChars
         + kStatusCpuChars + kStatusSessionChars;
}

// Fit text into the column and keep a trailing gap. A value that still does
// not fit ends with "..." inside the content area, never against the next field.
inline std::string fitStatusColumn(std::string text, int width)
{
    if (width < 0)
        width = 0;
    const int gap = width < kStatusColumnGap ? width : kStatusColumnGap;
    const int content = width - gap;
    if (static_cast<int>(text.size()) > content)
    {
        if (content <= 0)
            text.clear();
        else if (content < 4)
            text.resize(static_cast<std::size_t>(content));
        else
        {
            text.resize(static_cast<std::size_t>(content - 3));
            text += "...";
        }
    }
    if (static_cast<int>(text.size()) < width)
        text.append(static_cast<std::size_t>(width - static_cast<int>(text.size())), ' ');
    return text;
}

// 'DSP   7%', 'DSP  42%', 'DSP 100%'. 100% is full. 'DSP 100%' is 8 characters
// and fits the 10-wide column with its 2-character gap.
inline std::string formatCpuField(int percent)
{
    percent = clampCpuPercent(percent);
    std::string digits = std::to_string(percent);
    while (digits.size() < 3)
        digits.insert(digits.begin(), ' ');
    return "DSP " + digits + "%";
}

// "2 h 35 min". Hours stay even when they are zero so the two fields read the same way.
inline std::string formatHoursMinutes(int totalMinutes)
{
    if (totalMinutes < 0)
        totalMinutes = 0;
    if (totalMinutes > 99999)
        totalMinutes = 99999;
    const int hours = totalMinutes / 60;
    const int minutes = totalMinutes % 60;
    return std::to_string(hours) + " h " + std::to_string(minutes) + " min";
}

// Used is the audio already in the session. Left is the free space on that disk,
// both as recording time at this rate, channel count, and bit depth.
inline std::string formatDiskRecordingTime(int usedMinutes, int leftMinutes)
{
    return "Recorded " + formatHoursMinutes(usedMinutes) + "    Disk left " + formatHoursMinutes(leftMinutes);
}

inline int recordingMinutesFromSamples(std::int64_t samples, double sampleRate) noexcept
{
    if (samples <= 0 || ! (sampleRate > 0.0))
        return 0;
    const double minutes = static_cast<double>(samples) / sampleRate / 60.0;
    if (minutes >= 100000.0)
        return 99999;
    return static_cast<int>(minutes);
}

// Minutes of recording left on the disk at this rate, bit depth, and channel count.
// 24-bit is 3 bytes, 32-bit float is 4. The audio thread does not call this.
inline int recordingMinutesRemaining(std::int64_t freeBytes, double sampleRate, int channels, int bitsPerSample) noexcept
{
    if (freeBytes <= 0 || ! (sampleRate > 0.0) || channels <= 0 || bitsPerSample < 8)
        return 0;
    const double bytesPerSecond = sampleRate * static_cast<double>(channels) * (static_cast<double>(bitsPerSample) / 8.0);
    if (! (bytesPerSecond > 0.0))
        return 0;
    const double minutes = static_cast<double>(freeBytes) / bytesPerSecond / 60.0;
    if (minutes >= 100000.0)
        return 99999;
    return static_cast<int>(minutes);
}

inline std::string formatStatusLine(std::string device,
                                    std::string io,
                                    std::string rate,
                                    std::string bits,
                                    int cpuPercent,
                                    std::string session)
{
    std::string line = fitStatusColumn(std::move(device), kStatusDeviceChars);
    line += fitStatusColumn(std::move(io), kStatusIoChars);
    line += fitStatusColumn(std::move(rate), kStatusRateChars);
    line += fitStatusColumn(std::move(bits), kStatusBitsChars);
    line += fitStatusColumn(formatCpuField(cpuPercent), kStatusCpuChars);
    line += fitStatusColumn(std::move(session), kStatusSessionChars);
    return line;
}

inline int statusCpuColumnIndex() noexcept
{
    return kStatusDeviceChars + kStatusIoChars + kStatusRateChars + kStatusBitsChars;
}

} // namespace youhost
