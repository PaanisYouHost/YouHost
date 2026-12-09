#pragma once

#include "AppSettings.h"
#include "engine/AudioEngine.h"

#include <juce_gui_basics/juce_gui_basics.h>

namespace youhost
{

class TakeoverWindow : public juce::DocumentWindow
{
public:
    TakeoverWindow(AudioEngine& engine, AppSettings& settings);
    ~TakeoverWindow() override;

    void showOffer();
    void toggle();
    void closeButtonPressed() override;

private:
    class Content;
    AppSettings& settings_;
    Content* content_ = nullptr;
};

} // namespace youhost
