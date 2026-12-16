#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <memory>

namespace youtakeover
{

class YouTakeoverApplication : public juce::JUCEApplication
{
public:
    YouTakeoverApplication();
    ~YouTakeoverApplication() override;

    const juce::String getApplicationName() override;
    const juce::String getApplicationVersion() override;
    bool moreThanOneInstanceAllowed() override;
    void initialise(const juce::String&) override;
    void shutdown() override;
    void systemRequestedQuit() override;

private:
    class Window;
    std::unique_ptr<juce::LookAndFeel> lookAndFeel_;
    std::unique_ptr<Window> window_;
};

} // namespace youtakeover
