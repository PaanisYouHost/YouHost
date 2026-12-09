#pragma once

#include "ChannelListen.h"
#include "DisplayLayout.h"
#include "HostLimits.h"
#include "SessionFormat.h"
#include "TakePlan.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace youhost
{

struct SessionSlot
{
    bool occupied = false;
    bool bypassed = false;
    bool protectedMode = false;
    int stereoFold = 0;
    juce::PluginDescription description;
    juce::MemoryBlock state;
};

struct SessionGroup
{
    bool used = false;
    juce::String name;
    int color = 0;
    bool collapsed = false;
    // Visual rank of a closed group. -1 keeps the default place at its first channel.
    int place = -1;
};

struct SessionMarker
{
    std::int64_t sample = 0;
    juce::String name;
};

struct SessionChannel
{
    bool excludeFromCompensation = false;
    bool recordEnabled = true;
    ChannelListen listen = ChannelListen::record;
    float outputDb = 0.0f;
    int color = 0;
    bool colorOwn = false;
    int group = -1;
    juce::String name;
    bool stereoLink = false;
    std::array<SessionSlot, kSlotsPerChannel> slots {};
};

struct SessionTake
{
    std::int64_t startSample = 0;
    std::int64_t lengthSamples = 0;
    std::array<juce::String, kMaxChannels> files {};
    std::vector<WavePeak> peaks;
    std::array<std::vector<WavePeak>, kMaxChannels> channelPeaks {};
};

struct SessionData
{
    bool peakMeter = false;
    int rmsReferenceDb = kDefaultRmsReferenceDb;
    int wavBitDepth = kDefaultWavBitDepth;
    int page = 1;
    float waveformGain = 1.0f;
    int alignGroup = 0;
    double sampleRate = 0.0;
    int bufferSamples = 0;
    int cardChannels = 0;
    bool explicitOffline = false;
    juce::String inputDevice;
    juce::String outputDevice;
    int channelCount = kMaxChannels;
    SessionTimelineState timeline {};
    std::unique_ptr<juce::XmlElement> device;
    std::array<SessionChannel, kMaxChannels> channels {};
    std::array<SessionGroup, kMaxDisplayGroups> groups {};
    std::vector<SessionTake> takes;
    std::vector<SessionMarker> markers;
    juce::String savedWith;
    SessionNode preserved {};
    bool hasPreserved = false;
};

// Writes session.youhost. The caller creates the sibling audio/ folder.
bool writeSessionFile(const juce::File& file, const SessionData& data);
bool readSessionFile(const juce::File& file, SessionData& data);

} // namespace youhost
