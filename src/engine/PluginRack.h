#pragma once

#include "ChannelEnable.h"
#include "LatencyCompensation.h"
#include "Passthrough.h"
#include "PluginLoadPace.h"
#include "RepaintCoalesce.h"
#include "SessionDocument.h"
#include "PluginNotice.h"
#include "PluginProtect.h"
#include "PluginBridge.h"

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>

namespace youhost
{

class AppSettings;
class PluginCatalogue;

struct SlotSnapshot
{
    bool occupied = false;
    bool bypassed = false;
    bool loading = false;
    bool crashParked = false;
    // True only while this slot has a plugin instance. A crash leave-off does not.
    bool liveInstance = false;
    int latencySamples = 0;
    int inputChannels = 0;
    int outputChannels = 0;
    int stereoFold = 0;
    juce::String name;
    juce::String error;
    // Non-blocking crash note. Empty when this plugin has no warning.
    juce::String note;
};

struct ChannelSnapshot
{
    bool excluded = false;
    int chainSamples = 0;
    int delaySamples = 0;
    std::array<SlotSnapshot, kSlotsPerChannel> slots {};
};

// Message thread sets pause before it calls into a plugin. The audio thread
// sees pause and skips that plugin instead of waiting. depth counts threads
// currently inside processBlock so the message thread can wait until they leave.
struct PluginGate
{
    std::atomic<int> depth { 0 };
    std::atomic<int> pause { 0 };
    std::atomic<std::uint64_t> cpuNs { 0 };
    std::atomic<std::uint32_t> blocks { 0 };
    // Whole-percent EMA written on the audio thread. Readers never exchange it.
    std::atomic<int> shownPercent { 0 };
};

struct DspLoadLine
{
    int channel = 0;
    int slot = 0;
    float percent = 0.0f;
    char name[40] {};
};

struct DspLoad
{
    float callbackPercent = 0.0f;
    float pluginPercent = 0.0f;
    int count = 0;
    std::array<DspLoadLine, 8> lines {};
};

struct CpuMeters
{
    float callbackPercent = 0.0f;
    int workers = 0;
    std::array<float, 8> percent {};
};

// Four in-process slots per channel. The audio thread only reads a published
// graph of raw processors and never takes a lock. A later sandbox can publish
// the same graph shape.
class PluginRack : private juce::Timer,
                   private juce::AudioProcessorListener
{
public:
    PluginRack(PluginCatalogue& catalogue, std::atomic<int>& compensationSamples, AppSettings* settings);
    ~PluginRack() override;

    PluginRack(const PluginRack&) = delete;
    PluginRack& operator=(const PluginRack&) = delete;

    void process(float* const* outputs,
                 int numOutputs,
                 int numSamples,
                 const Routing& routing,
                 std::uint64_t enabledLow,
                 std::uint64_t enabledHigh,
                 int activeChannels,
                 std::int64_t hostTimeNs);
    // Join the device workgroup once, for this callback thread.
    void joinAudioThread();
    void setActiveChannels(int count);
    void prepare(double sampleRate, int blockSize, const Routing& routing, const juce::AudioWorkgroup& workgroup);
    DspLoad dspLoad() const;
    CpuMeters cpuMeters() const;
    int livePluginPercent() const noexcept { return livePluginPercent_.load(std::memory_order_relaxed); }
    std::uint64_t graphPublishSerial() const noexcept { return graphPublishSerial_.load(std::memory_order_relaxed); }
    void setAlignMode(int perGroup);
    void setChannelGroups(const int* groups, int count);
    void copyLatencyInputs(ChannelLatencyInput* out, int count) const;
    void deviceStopped();
    void updateRouting(const Routing& routing);

    void loadPlugin(int channel,
                    int slot,
                    const juce::PluginDescription& description,
                    const juce::MemoryBlock& state,
                    bool bypassed,
                    bool markDirty,
                    bool openWhenReady = false,
                    int stereoFold = 0);
    void setStereoFold(int channel, int slot, int fold);
    void setStereoLink(int leftChannel, bool linked);
    bool stereoLink(int leftChannel) const noexcept;
    void requestChannelReset(int channel) noexcept;
    bool takeNaNFault(int& channel, int& slot) noexcept;
    // Zeros meters' partner memory: delay lines, per-slot scratch, and the
    // feed rings. Resets prepared plugins once the audio thread is outside
    // the callback. New, Open, and Offline call this.
    void silencePublished();
    void clearAll(bool markDirty);
    void removePlugin(int channel, int slot);
    void transferPlugin(int fromChannel, int fromSlot, int toChannel, int toSlot, bool copy);
    void setBypassed(int channel, int slot, bool bypassed);
    void setBypassAll(bool bypass) noexcept;
    bool bypassAll() const noexcept;
    void setExcluded(int channel, bool excluded);
    void setAudible(int channel, bool audible);
    void setAudibleAll(const std::array<bool, kMaxChannels>& audible);
    void openEditor(int channel, int slot);
    void openEditorsOnChannel(int channel);
    void toggleEditor(int channel, int slot);
    void closeEveryEditor();
    bool isEditorOpen(int channel, int slot) const;
    bool hasOpenEditor() const noexcept;
    const PluginNoticeModel& pluginNotice() const noexcept { return notice_; }
    bool channelProtected(int channel) const;
    // 1 OK, 2 Cancel, 3 Retry, 4 Bypass plugin, 5 dismiss the restored box.
    void respondPluginNotice(int action);

    ChannelSnapshot snapshot(int channel) const;
    int alignmentSamples() const;
    void captureSession(SessionData& data);
    void restoreSession(const SessionData& data);
    // Starts the queued session plugins after the device is open again.
    // One plugin per later message-loop turn. Audio keeps running.
    void pumpSessionLoads();
    bool isLoadingPlugins() const noexcept { return ! loadCursor_.done(); }
    juce::String pluginLoadProgress() const;
    // channel >= 0: that row changed. -2: batch is about to start. -1: batch finished.
    void setPluginSlotHandler(std::function<void(int channel)> handler);
    void setDirtyHandler(std::function<void()> handler);
    void setGlobalKeyListener(juce::KeyListener* listener);
    struct CrashBlock
    {
        int channel = -1;
        int slot = -1;
        juce::String identifier;
        // Two activation crashes. The next launch leaves this slot off.
        bool repeatedActivation = false;
    };

    // Filled by the audio thread during process(). Read on that same thread
    // before the callback returns, then copied into the timing ring.
    struct BlockPluginNote
    {
        int prepared = 0;
        int reprepare = 0;
        int waitNs = 0;
        int vst3Inline = 0;
        int channel = -1;
        int slot = -1;
        int nanoseconds = 0;
        // processBlock only. nanoseconds includes the scratch copy and sanitize.
        int blockNs = 0;
        char name[40] {};
    };

    void setBlockedIdentifiers(const juce::StringArray& identifiers);
    void setBlockedSlots(const std::vector<CrashBlock>& slots);
    // Warning only. Remembering a crash does not stop a later load.
    void rememberCrashedPlugins(const juce::StringArray& identifiers);
    // Skipped on the automatic restore for this launch. A manual choice still loads.
    void omitFromNextRestore(const std::vector<CrashBlock>& slots);
    BlockPluginNote blockPluginNote() const noexcept;
    void setPluginTrace(std::function<void(int channel, int slot, const juce::String& phase, const juce::String& name, const juce::String& identifier, const juce::String& reason, const juce::String& format)> trace);
    void releaseForQuit();
    void disableCrashedPlugin(int channel, int slot);
    // Message-thread plugin fault. The slot stays, the instance is released,
    // and the notice is shown once. Recording is not stopped.
    void recoverFromMessageFault();
    static void destroyInstance(PluginRack* rack, juce::AudioPluginInstance* instance);

private:
    std::vector<PluginGate*> widenLinkedPair(int leftChannel);
    struct EditorWindow;
    struct LiveGraph;
    struct RealtimePool;

    struct HostedPlugin
    {
        std::shared_ptr<juce::AudioPluginInstance> instance;
        std::shared_ptr<PluginGate> gate = std::make_shared<PluginGate>();
        juce::PluginDescription description;
        juce::MemoryBlock state;
        bool bypassed = false;
        int inputChannels = 1;
        int outputChannels = 1;
        int totalInputs = 1;
        int totalOutputs = 1;
        int processChannels = 1;
        bool prepared = false;
        int latencySamples = 0;
        int stereoFold = 0;
        std::shared_ptr<ProtectBridge> bridge;
    };

    struct EditorOpen
    {
        int channel = -1;
        int slot = -1;
        std::uint64_t ticket = 0;
        std::uint64_t createMs = 0;
        std::shared_ptr<HostedPlugin> plugin;
        juce::AudioProcessorEditor* editor = nullptr;
        std::atomic<bool> finished { false };
        std::atomic<bool> attached { false };
        std::atomic<bool> noticed { false };
        std::function<void()> deliver;
        std::function<void()> notice;
    };

    struct SlotModel
    {
        std::shared_ptr<HostedPlugin> plugin;
        std::uint64_t ticket = 0;
        bool loading = false;
        juce::String error;
        juce::String note;
    };

    void timerCallback() override;
    void audioProcessorParameterChanged(juce::AudioProcessor* processor, int parameterIndex, float newValue) override;
    void audioProcessorChanged(juce::AudioProcessor* processor, const juce::AudioProcessorListener::ChangeDetails& details) override;

    void finishLoad(int channel,
                    int slot,
                    std::uint64_t ticket,
                    bool markDirty,
                    bool bypassed,
                    bool openWhenReady,
                    int stereoFold,
                    juce::PluginDescription description,
                    juce::MemoryBlock state,
                    std::unique_ptr<juce::AudioPluginInstance> instance,
                    const juce::String& error,
                    std::uint64_t restoreGeneration);
    void publishUnlocked();
    void reapUnlocked();
    std::unique_ptr<LiveGraph> buildGraph();
    void refreshLatency();
    bool pauseGate(PluginGate& gate);
    void resumeGate(PluginGate& gate) noexcept;
    void processJob(int index);
    void processOneChannel(LiveGraph& graph, int channel, float* output, float* partner, int numSamples);
    void clearChannelMemory(LiveGraph& graph, int channel) noexcept;
    void noteNaN(int channel, int slot) noexcept;
    void rememberActiveNames();
    void addCoreNs(int core, std::uint64_t ns) noexcept;
    bool waitUntilOutsideCallback();
    std::vector<std::shared_ptr<juce::AudioPluginInstance>> collectInstances() const;
    void removePluginNow(int channel, int slot);
    void closeEditor(int channel, int slot);
    void closeAllEditors();
    void beginLoad(int channel,
                   int slot,
                   juce::PluginDescription description,
                   juce::MemoryBlock state,
                   bool bypassed,
                   bool markDirty,
                   bool openWhenReady,
                   int stereoFold,
                   std::uint64_t restoreGeneration);
    void scheduleNextRestore();
    void startNextRestore();
    void completeRestoreStep(std::uint64_t generation);
    void finishRestore();
    void noteSlot(int channel);
    void markSlotNote(int channel, int slot, const juce::String& note);
    void scheduleDeferredEditor(int channel, int slot);
    void pumpBackgroundQueue();
    void launchBackgroundLoad();
    void deliverOffThreadInstance();
    class BackgroundInstantiate;
    void enqueueChannel(int channel, std::function<void()> work, bool asynchronous);
    void pumpChannel(int channel);
    void finishChannelWork(int channel, std::uint64_t ticket);
    bool channelBusy(int channel) const;
    void detachEditor(int channel, int slot);
    void placeEditor(int channel, int slot);
    void bury(std::shared_ptr<HostedPlugin> plugin, std::unique_ptr<EditorWindow> window);
    void scheduleGraves();
    void pumpGraves();
    void scheduleCondemn();
    void pumpCondemned();
    void flushDeferred();
    void notifyDirty();
    bool isBlocked(const juce::PluginDescription& description) const;
    bool crashedBefore(const juce::PluginDescription& description) const;
    bool omittedFromThisLaunch(int channel, int slot, std::string_view identifier) const;
    bool repeatedActivationOmit(int channel, int slot, std::string_view identifier) const;
    void releaseCrashedHolding();
    void claimSlotForManualLoad(int channel, int slot);
    void keepPluginInSessionFile(int channel,
                                 int slot,
                                 const juce::PluginDescription& description,
                                 const juce::MemoryBlock& state,
                                 bool bypassed,
                                 int stereoFold);
    void dropKeptPlugin(int channel, int slot);
    bool isSlotBlocked(int channel, int slot) const;
    void tracePlugin(int channel, int slot, const juce::String& phase, const juce::String& name, const juce::String& identifier, const juce::String& reason = {}, const juce::String& format = {});
    bool validSlot(int channel, int slot) const noexcept;

    PluginCatalogue& catalogue_;
    std::atomic<int>& compensationSamples_;
    AppSettings* settings_ = nullptr;
    std::function<void()> dirtyHandler_;
    juce::KeyListener* commandKeys_ = nullptr;
    std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);

    mutable std::mutex lifeLock_;
    std::array<std::array<SlotModel, kSlotsPerChannel>, kMaxChannels> model_ {};
    std::array<bool, kMaxChannels> excluded_ {};
    std::array<bool, kMaxChannels> audible_ {};
    std::array<std::atomic<std::uint8_t>, kMaxChannels> stereoLink_ {};
    std::array<std::atomic<std::uint8_t>, kMaxChannels> channelReset_ {};
    std::atomic<int> nanFaultChannel_ { -1 };
    std::atomic<int> nanFaultSlot_ { -1 };
    std::atomic<int> nanFaultPending_ { 0 };
    std::array<int, kMaxChannels> groups_ {};
    int alignGroup_ = 0;
    std::atomic<int> activeChannels_ { kMaxChannels };
    mutable std::array<std::atomic<std::uint64_t>, 8> coreNs_ {};
    mutable std::array<std::atomic<std::uint32_t>, 8> coreBlocks_ {};
    std::array<std::atomic<int>, 8> coreShown_ {};
    std::atomic<int> pluginPercentScratch_ { 0 };
    std::atomic<int> livePluginPercent_ { 0 };
    std::array<int, kMaxChannels> chainSamples_ {};
    std::array<int, kMaxChannels> delaySamples_ {};
    std::array<std::vector<float>, kMaxChannels> delayLines_ {};
    std::array<int, kMaxChannels> delayCursor_ {};
    int faultChannel_ = -1;
    int faultSlot_ = -1;
    juce::String faultName_;
    juce::String faultId_;
    std::shared_ptr<HostedPlugin> crashedHolding_;
    bool crashNoticeShown_ = false;
    bool crashReleaseStarted_ = false;
    std::array<ChannelLatencyInput, kMaxChannels> latencyInputs_ {};
    int alignmentSamples_ = 0;
    Routing routing_ {};
    double sampleRate_ = 48000.0;
    int blockSize_ = 512;
    std::atomic<int> seenCallback_ { 0 };
    std::atomic<int> seenStreak_ { 0 };
    std::atomic<int> reprepareBlock_ { 0 };
    std::uint64_t ticketSource_ = 0;
    bool restoring_ = false;
    SessionLoadCursor loadCursor_ {};
    std::uint64_t restoreGeneration_ = 0;
    bool restorePosted_ = false;
    bool sessionLoadsReady_ = false;
    struct RestorePlugin
    {
        int channel = 0;
        int slot = 0;
        juce::PluginDescription description;
        juce::MemoryBlock state;
        bool bypassed = false;
        int stereoFold = 0;
        bool protectedMode = false;
    };
    std::vector<RestorePlugin> restoreQueue_;
    std::function<void(int)> slotHandler_;
    struct BackgroundJob
    {
        int channel = 0;
        int slot = 0;
        std::uint64_t ticket = 0;
        std::uint64_t generation = 0;
        bool markDirty = false;
        bool bypassed = false;
        bool open = false;
        int stereoFold = 0;
        juce::PluginDescription description;
        juce::MemoryBlock state;
        double rate = 48000.0;
        int block = 512;
    };
    std::vector<BackgroundJob> backgroundQueue_;
    bool backgroundBusy_ = false;
    std::unique_ptr<BackgroundInstantiate> backgroundInstantiate_;
    std::mutex offThreadMutex_;
    std::unique_ptr<juce::AudioPluginInstance> offThreadInstance_;
    juce::String offThreadError_;
    // The loader asks the message thread to run bus setup and prepareToPlay,
    // then reads this. The audio thread is the first processBlock.
    struct OffThreadBuses
    {
        bool ready = false;
        bool ok = false;
        int inputChannels = 0;
        int outputChannels = 0;
        int totalInputs = 0;
        int totalOutputs = 0;
        int openInputs = 0;
        int openOutputs = 0;
        bool supportMono = false;
        bool supportSide = false;
        bool supportStereo = false;
        bool openedStereo = false;
        bool hasExtraBuses = false;
        bool silent = false;
        int latencySamples = 0;
        juce::StringArray attempts;
    };
    OffThreadBuses offThreadBuses_;
    int jobChannel_ = 0;
    int jobSlot_ = 0;
    std::uint64_t jobTicket_ = 0;
    std::uint64_t jobGeneration_ = 0;
    bool jobMarkDirty_ = false;
    bool jobBypassed_ = false;
    bool jobOpen_ = false;
    int jobStereo_ = 0;
    juce::PluginDescription jobDescription_;
    juce::MemoryBlock jobState_;
    double jobRate_ = 48000.0;
    int jobBlock_ = 512;

    std::unique_ptr<LiveGraph> current_;
    std::vector<std::unique_ptr<LiveGraph>> retired_;
    std::atomic<LiveGraph*> published_ { nullptr };
    std::atomic<LiveGraph*> inUse_ { nullptr };
    std::atomic<std::uint32_t> callbackEpoch_ { 0 };
    std::atomic<bool> callbacksRunning_ { false };
    std::atomic<bool> blockProcessing_ { true };
    std::atomic<int> bypassAll_ { 0 };
    std::atomic<bool> latencyDirty_ { false };
    std::atomic<bool> stateDirty_ { false };
    std::int64_t stateDirtyAtMs_ = 0;
    PluginNoticeModel notice_ {};
    std::vector<ProtectedRecord> protectedPlugins_;
    std::vector<std::string> passedProof_;
    bool protectListLoaded_ = false;
    struct PendingProtect
    {
        bool active = false;
        int channel = 0;
        int slot = 0;
        juce::PluginDescription description;
        juce::MemoryBlock state;
        bool bypassed = false;
        bool markDirty = false;
        bool open = false;
        int stereoFold = 0;
        std::uint64_t generation = 0;
        std::string identifier;
        std::string version;
        std::uint64_t ticket = 0;
    };
    PendingProtect pendingProtect_;
    void loadProtectList();
    void saveProtectList();
    void adoptProtected(PendingProtect pending);
    void beginProof(PendingProtect pending);
    void finishProof(PendingProtect pending, ProofResult result);
    bool routeProtectedOrProof(const PendingProtect& pending);
    RepaintCoalescer uiRepaint_;
    std::uint64_t triggerLogNs_ = 0;
    int triggerLoggedNotes_ = 0;
    std::atomic<bool> capturing_ { false };
    std::atomic<std::uint64_t> lastCallbackNs_ { 0 };
    std::atomic<int> lastCallbackSamples_ { 0 };
    std::atomic<std::uint64_t> graphPublishSerial_ { 0 };

    std::unique_ptr<RealtimePool> pool_;
    juce::AudioWorkgroup workgroup_;
    juce::AudioWorkgroup joinedWorkgroup_;
    juce::WorkgroupToken audioToken_;
    bool audioJoined_ = false;
    std::atomic<bool> announceWorkgroup_ { true };
    juce::AudioPlayHead* blockPlayHead_ = nullptr;
    std::int64_t hostSamplePosition_ = 0;
    int jobChannels_[kMaxChannels] {};
    float* jobOutputs_[kMaxChannels] {};
    float* jobPartners_[kMaxChannels] {};
    LiveGraph* jobGraph_ = nullptr;
    int jobSamples_ = 0;
    // Smoothed cost of one plugin chain. The audio thread reads and writes it.
    int chainNsEma_ = 0;
    int editorCloseTries_[kMaxChannels][kSlotsPerChannel] {};

    std::array<std::array<std::unique_ptr<EditorWindow>, kSlotsPerChannel>, kMaxChannels> editors_ {};
    std::vector<std::shared_ptr<EditorOpen>> editorOpens_;

    struct DeferredPluginRelease;
    struct ChannelWork
    {
        bool inFlight = false;
        std::uint64_t ticket = 0;
        std::vector<std::function<void()>> pending;
    };
    struct CondemnedInstance
    {
        juce::AudioPluginInstance* instance = nullptr;
        int hops = 0;
    };

    std::array<ChannelWork, kMaxChannels> channelWork_ {};
    std::unique_ptr<DeferredPluginRelease> deferred_;
    std::vector<CondemnedInstance> condemned_;
    bool gravesPosted_ = false;
    bool condemnPosted_ = false;
    bool quitting_ = false;
    bool releaseCrashedNow_ = false;
    struct MessageThreadJob;
    std::shared_ptr<MessageThreadJob> messageJob_;
    static void completeMessageJob(const std::shared_ptr<MessageThreadJob>& job);
    bool runOnMessageThread(const std::function<void()>& fn);
    juce::StringArray blocked_;
    std::vector<CrashBlock> blockedSlots_;
    juce::StringArray crashedWarned_;
    std::vector<CrashBlock> restoreOmit_;
    // A manual choice owns the slot for this launch. Automatic restore skips it.
    std::array<std::array<bool, kSlotsPerChannel>, kMaxChannels> userClaimedSlot_ {};
    // Written into the session file while the slot stays empty on screen.
    // "Open session without this plugin" keeps the plugin on disk until a save
    // replaces that slot. It is not a live plugin and it is not bypassed.
    struct KeptSessionPlugin
    {
        int channel = -1;
        int slot = -1;
        juce::PluginDescription description;
        juce::MemoryBlock state;
        bool bypassed = false;
        int stereoFold = 0;
    };
    std::vector<KeptSessionPlugin> keptInSessionFile_;
    void clearCrashBlock(int channel, int slot);
    BlockPluginNote blockNote_ {};
    std::atomic<int> slowestNs_ { 0 };
    std::atomic<int> slowestBlockNs_ { 0 };
    std::atomic<int> slowestChannel_ { -1 };
    std::atomic<int> slowestSlot_ { -1 };
    std::function<void(int, int, const juce::String&, const juce::String&, const juce::String&, const juce::String&, const juce::String&)> trace_;
};

} // namespace youhost
