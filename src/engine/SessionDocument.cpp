#include "SessionDocument.h"
#include "VersionLabel.h"
#include "ChannelColor.h"
#include "MeterScale.h"
#include "SignalPath.h"
#include "X32Colours.h"

#include <algorithm>
#include <cmath>

namespace youhost
{
namespace
{

juce::XmlElement* addPlugin(juce::XmlElement& parent, const SessionSlot& slot)
{
    auto* plugin = slot.description.createXml().release();
    if (plugin == nullptr)
        return nullptr;
    parent.addChildElement(plugin);
    return plugin;
}

juce::String encodePeaks(const std::vector<WavePeak>& peaks)
{
    if (peaks.empty())
        return {};

    juce::MemoryBlock block;
    block.setSize(peaks.size() * sizeof(std::int16_t) * 2, true);
    auto* packed = static_cast<std::int16_t*>(block.getData());
    for (std::size_t index = 0; index < peaks.size(); ++index)
    {
        const auto clampSample = [](float value)
        {
            const float limited = std::max(-1.0f, std::min(1.0f, value));
            return static_cast<std::int16_t>(std::lround(limited * 32767.0f));
        };
        packed[index * 2] = clampSample(peaks[index].low);
        packed[index * 2 + 1] = clampSample(peaks[index].high);
    }
    return block.toBase64Encoding();
}

SessionNode sessionNodeFromXml(const juce::XmlElement& xml)
{
    SessionNode node;
    if (xml.isTextElement())
    {
        node.text = xml.getText().toStdString();
        return node;
    }

    node.name = xml.getTagName().toStdString();
    const int count = xml.getNumAttributes();
    node.attributes.reserve(static_cast<std::size_t>(std::max(0, count)));
    for (int index = 0; index < count; ++index)
        node.attributes.emplace_back(xml.getAttributeName(index).toStdString(), xml.getAttributeValue(index).toStdString());

    for (auto* child = xml.getFirstChildElement(); child != nullptr; child = child->getNextElement())
        node.children.push_back(sessionNodeFromXml(*child));
    return node;
}

std::unique_ptr<juce::XmlElement> xmlFromSessionNode(const SessionNode& node)
{
    if (node.name.empty())
        return nullptr;

    auto element = std::make_unique<juce::XmlElement>(juce::String::fromUTF8(node.name.c_str()));
    for (const auto& attribute : node.attributes)
        element->setAttribute(juce::String::fromUTF8(attribute.first.c_str()), juce::String::fromUTF8(attribute.second.c_str()));
    if (! node.text.empty())
        element->addTextElement(juce::String::fromUTF8(node.text.c_str()));
    for (const auto& child : node.children)
    {
        if (child.name.empty())
        {
            if (! child.text.empty())
                element->addTextElement(juce::String::fromUTF8(child.text.c_str()));
            continue;
        }
        if (auto childXml = xmlFromSessionNode(child))
            element->addChildElement(childXml.release());
    }
    return element;
}

std::vector<WavePeak> decodePeaks(const juce::String& encoded)
{
    std::vector<WavePeak> peaks;
    if (encoded.isEmpty())
        return peaks;

    juce::MemoryBlock block;
    if (! block.fromBase64Encoding(encoded) || block.getSize() < sizeof(std::int16_t) * 2)
        return peaks;

    const auto count = block.getSize() / (sizeof(std::int16_t) * 2);
    const auto* packed = static_cast<const std::int16_t*>(block.getData());
    peaks.reserve(count);
    for (std::size_t index = 0; index < count; ++index)
    {
        WavePeak peak;
        peak.low = static_cast<float>(packed[index * 2]) / 32767.0f;
        peak.high = static_cast<float>(packed[index * 2 + 1]) / 32767.0f;
        peaks.push_back(peak);
    }
    return peaks;
}

} // namespace

bool writeSessionFile(const juce::File& file, const SessionData& data)
{
    juce::XmlElement root("YouHostSession");
    root.setAttribute("version", kSessionFormatVersion);
    root.setAttribute("savedWith", data.savedWith.isNotEmpty() ? data.savedWith : juce::String(versionLabel()));
    root.setAttribute("bits", normaliseWavBitDepth(data.wavBitDepth));
    root.setAttribute("page", data.page == 2 ? 2 : 1);
    root.setAttribute("wave", data.waveformGain);
    root.setAttribute("align", data.alignGroup == 1 ? "group" : "all");
    if (data.sampleRate > 0.0)
        root.setAttribute("rate", data.sampleRate);
    if (data.bufferSamples >= 16)
        root.setAttribute("buffer", data.bufferSamples);
    if (data.cardChannels > 0)
        root.setAttribute("cardChannels", data.cardChannels);
    if (data.inputDevice.isNotEmpty())
        root.setAttribute("input", data.inputDevice);
    if (data.outputDevice.isNotEmpty())
        root.setAttribute("output", data.outputDevice);
    if (data.explicitOffline)
        root.setAttribute("offline", 1);

    auto* meters = root.createNewChildElement("Meters");
    meters->setAttribute("peak", data.peakMeter);
    meters->setAttribute("reference", normaliseRmsReferenceDb(data.rmsReferenceDb));

    if (data.device != nullptr)
        root.createNewChildElement("Device")->addChildElement(new juce::XmlElement(*data.device));

    for (int channel = 0; channel < kMaxChannels; ++channel)
    {
        const auto& source = data.channels[static_cast<std::size_t>(channel)];
        bool anySlot = false;
        for (const auto& slot : source.slots)
            anySlot = anySlot || slot.occupied;
        const bool named = source.name.isNotEmpty();
        const bool customArm = source.listen != ChannelListen::record;
        const bool customGain = std::fabs(source.outputDb) > 0.01f;
        const bool coloured = source.color != 0;
        const bool grouped = source.group >= 0;
        const bool linked = source.stereoLink;
        if (! anySlot && ! source.excludeFromCompensation && ! named && ! customArm && ! customGain && ! coloured && ! grouped && ! linked)
            continue;

        auto* element = root.createNewChildElement("Channel");
        element->setAttribute("index", channel);
        element->setAttribute("exclude", source.excludeFromCompensation);
        element->setAttribute("record", source.listen == ChannelListen::record);
        element->setAttribute("listen", channelListenName(source.listen));
        if (customGain)
            element->setAttribute("outputDb", source.outputDb);
        element->setAttribute("color", source.color);
        element->setAttribute("colorOwn", source.colorOwn ? 1 : 0);
        if (grouped)
            element->setAttribute("group", source.group);
        if (named)
            element->setAttribute("name", source.name);
        if (linked)
            element->setAttribute("link", 1);

        for (int slot = 0; slot < kSlotsPerChannel; ++slot)
        {
            const auto& sourceSlot = source.slots[static_cast<std::size_t>(slot)];
            if (! sourceSlot.occupied)
                continue;

            auto* slotElement = element->createNewChildElement("Slot");
            slotElement->setAttribute("index", slot);
            slotElement->setAttribute("bypass", sourceSlot.bypassed);
            if (sourceSlot.protectedMode)
                slotElement->setAttribute("protect", true);
            if (sourceSlot.stereoFold != 0)
                slotElement->setAttribute("fold", stereoFoldToken(stereoFoldFromInt(sourceSlot.stereoFold)));
            if (addPlugin(*slotElement, sourceSlot) == nullptr)
                continue;

            if (sourceSlot.state.getSize() > 0)
                slotElement->createNewChildElement("State")
                    ->setAttribute("data", sourceSlot.state.toBase64Encoding());
        }
    }

    for (int group = 0; group < kMaxDisplayGroups; ++group)
    {
        const auto& source = data.groups[static_cast<std::size_t>(group)];
        if (! source.used && source.name.isEmpty() && source.color == 0 && ! source.collapsed)
            continue;
        auto* element = root.createNewChildElement("Group");
        element->setAttribute("index", group);
        element->setAttribute("name", source.name);
        element->setAttribute("color", source.color);
        element->setAttribute("collapsed", source.collapsed);
        if (source.place >= 0)
            element->setAttribute("place", source.place);
    }

    for (int index = 0; index < static_cast<int>(data.markers.size()); ++index)
    {
        const auto& marker = data.markers[static_cast<std::size_t>(index)];
        auto* element = root.createNewChildElement("Marker");
        element->setAttribute("index", index);
        element->setAttribute("sample", juce::String(marker.sample));
        element->setAttribute("name", marker.name);
    }

    auto* timeline = root.createNewChildElement("Timeline");
    timeline->setAttribute("zoom", std::max(0, data.timeline.zoom));
    timeline->setAttribute("vertical", std::max(0, data.timeline.vertical));
    timeline->setAttribute("scroll", juce::String(std::max<std::int64_t>(0, data.timeline.scroll)));
    timeline->setAttribute("lanes", std::max(0, data.timeline.laneScroll));
    timeline->setAttribute("height", std::max(0, data.timeline.height));

    for (const auto& take : data.takes)
    {
        auto* element = root.createNewChildElement("Take");
        element->setAttribute("start", juce::String(take.startSample));
        element->setAttribute("length", juce::String(take.lengthSamples));
        const auto peaks = encodePeaks(take.peaks);
        if (peaks.isNotEmpty())
            element->setAttribute("peaks", peaks);

        for (int channel = 0; channel < kMaxChannels; ++channel)
        {
            const auto& name = take.files[static_cast<std::size_t>(channel)];
            if (name.isEmpty())
                continue;
            auto* fileElement = element->createNewChildElement("File");
            fileElement->setAttribute("channel", channel);
            fileElement->setAttribute("name", name);
            const auto channelPeaks = encodePeaks(take.channelPeaks[static_cast<std::size_t>(channel)]);
            if (channelPeaks.isNotEmpty())
                fileElement->setAttribute("peaks", channelPeaks);
        }
    }

    SessionNode written = sessionNodeFromXml(root);
    if (data.hasPreserved && data.preserved.name == "YouHostSession")
        mergeSessionNodes(data.preserved, written);
    const auto document = xmlFromSessionNode(written);
    if (document == nullptr)
        return false;

    file.getParentDirectory().createDirectory();
    return document->writeTo(file);
}

bool readSessionFile(const juce::File& file, SessionData& data)
{
    const std::unique_ptr<juce::XmlElement> root = juce::XmlDocument::parse(file);
    if (root == nullptr || ! root->hasTagName("YouHostSession"))
        return false;

    data = {};
    data.preserved = sessionNodeFromXml(*root);
    data.hasPreserved = data.preserved.name == "YouHostSession";
    data.timeline = timelineFromNode(data.preserved);
    data.page = root->getIntAttribute("page", 1) == 2 ? 2 : 1;
    data.sampleRate = root->getDoubleAttribute("rate", 0.0);
    data.bufferSamples = root->getIntAttribute("buffer", 0);
    data.cardChannels = root->getIntAttribute("cardChannels", 0);
    data.inputDevice = root->getStringAttribute("input");
    data.outputDevice = root->getStringAttribute("output");
    data.explicitOffline = root->getBoolAttribute("offline", false);
    data.savedWith = root->getStringAttribute("savedWith");
    data.channelCount = kMaxChannels;
    data.waveformGain = static_cast<float>(root->getDoubleAttribute("wave", 1.0));
    data.alignGroup = root->getStringAttribute("align") == "group" ? 1 : 0;
    data.wavBitDepth = normaliseWavBitDepth(root->getIntAttribute("bits", kDefaultWavBitDepth));
    if (auto* meters = root->getChildByName("Meters"))
    {
        data.peakMeter = meters->getBoolAttribute("peak", false);
        data.rmsReferenceDb = normaliseRmsReferenceDb(meters->getIntAttribute("reference", kDefaultRmsReferenceDb));
    }

    if (auto* device = root->getChildByName("Device"))
        if (auto* inner = device->getFirstChildElement())
            data.device = std::make_unique<juce::XmlElement>(*inner);

    for (auto* marker = root->getChildByName("Marker"); marker != nullptr; marker = marker->getNextElementWithTagName("Marker"))
    {
        SessionMarker stored;
        stored.sample = marker->getStringAttribute("sample").getLargeIntValue();
        stored.name = marker->getStringAttribute("name");
        data.markers.push_back(std::move(stored));
    }

    for (auto* channel = root->getChildByName("Channel"); channel != nullptr; channel = channel->getNextElementWithTagName("Channel"))
    {
        const int index = channel->getIntAttribute("index", -1);
        if (index < 0 || index >= kMaxChannels)
            continue;

        auto& destination = data.channels[static_cast<std::size_t>(index)];
        destination.excludeFromCompensation = channel->getBoolAttribute("exclude", false);
        destination.outputDb = static_cast<float>(channel->getDoubleAttribute("outputDb", 0.0));
        if (channel->hasAttribute("listen"))
            destination.listen = channelListenFromName(channel->getStringAttribute("listen").toStdString());
        else
            destination.listen = channel->getBoolAttribute("record", true) ? ChannelListen::record : ChannelListen::off;
        destination.recordEnabled = destination.listen == ChannelListen::record;
        destination.color = normaliseX32Colour(channel->getIntAttribute("color", 0));
        destination.colorOwn = colorIsOwnInSession(channel->hasAttribute("colorOwn"),
                                                   channel->getBoolAttribute("colorOwn", false),
                                                   destination.color);
        destination.group = channel->getIntAttribute("group", -1);
        if (destination.group < 0 || destination.group >= kMaxDisplayGroups)
            destination.group = -1;
        destination.name = channel->getStringAttribute("name");
        destination.stereoLink = channel->getBoolAttribute("link", false);

        for (auto* slot = channel->getChildByName("Slot"); slot != nullptr; slot = slot->getNextElementWithTagName("Slot"))
        {
            const int slotIndex = slot->getIntAttribute("index", -1);
            if (slotIndex < 0 || slotIndex >= kSlotsPerChannel)
                continue;

            auto* plugin = slot->getChildByName("PLUGIN");
            if (plugin == nullptr)
                continue;

            auto& destinationSlot = destination.slots[static_cast<std::size_t>(slotIndex)];
            if (! destinationSlot.description.loadFromXml(*plugin))
                continue;

            destinationSlot.occupied = true;
            destinationSlot.bypassed = slot->getBoolAttribute("bypass", false);
            destinationSlot.protectedMode = slot->getBoolAttribute("protect", false);
            destinationSlot.stereoFold = static_cast<int>(stereoFoldFromToken(slot->getStringAttribute("fold", "L").toRawUTF8()));
            if (auto* state = slot->getChildByName("State"))
                destinationSlot.state.fromBase64Encoding(state->getStringAttribute("data"));
        }
    }

    for (auto* group = root->getChildByName("Group"); group != nullptr; group = group->getNextElementWithTagName("Group"))
    {
        const int index = group->getIntAttribute("index", -1);
        if (index < 0 || index >= kMaxDisplayGroups)
            continue;
        auto& destination = data.groups[static_cast<std::size_t>(index)];
        destination.used = true;
        destination.name = group->getStringAttribute("name");
        destination.color = normaliseX32Colour(group->getIntAttribute("color", 0));
        destination.collapsed = group->getBoolAttribute("collapsed", false);
        destination.place = group->getIntAttribute("place", -1);
    }

    for (auto* take = root->getChildByName("Take"); take != nullptr; take = take->getNextElementWithTagName("Take"))
    {
        SessionTake stored;
        stored.startSample = take->getStringAttribute("start").getLargeIntValue();
        stored.lengthSamples = take->getStringAttribute("length").getLargeIntValue();
        stored.peaks = decodePeaks(take->getStringAttribute("peaks"));
        for (auto* fileElement = take->getChildByName("File"); fileElement != nullptr; fileElement = fileElement->getNextElementWithTagName("File"))
        {
            const int channel = fileElement->getIntAttribute("channel", -1);
            if (channel < 0 || channel >= kMaxChannels)
                continue;
            stored.files[static_cast<std::size_t>(channel)] = fileElement->getStringAttribute("name");
            stored.channelPeaks[static_cast<std::size_t>(channel)] = decodePeaks(fileElement->getStringAttribute("peaks"));
        }
        if (stored.lengthSamples > 0)
            data.takes.push_back(std::move(stored));
    }

    return true;
}

} // namespace youhost
