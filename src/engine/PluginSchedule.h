#pragma once

#include <cstdint>

namespace youhost
{

// Nanoseconds in one device buffer. The audio thread uses this to decide
// whether a plugin chain still fits on the Core Audio thread.
inline int bufferPeriodNs(double sampleRate, int samples) noexcept
{
    if (! (sampleRate > 0.0) || samples <= 0)
        return 0;
    const double nanos = 1000000000.0 * static_cast<double>(samples) / sampleRate;
    if (nanos >= 2147483647.0)
        return 2147483647;
    return static_cast<int>(nanos + 0.5);
}

// One chain's cost, smoothed. A single block several times the recent cost
// (the 700 us helper stall) must not flip the next callbacks onto the pool.
inline int smoothChainNs(int emaNs, int sampleNs) noexcept
{
    if (sampleNs <= 0)
        return emaNs < 0 ? 0 : emaNs;
    if (emaNs <= 0)
        return sampleNs;
    if (sampleNs > emaNs * 2 && sampleNs > 400000)
        return emaNs;
    return emaNs - emaNs / 8 + sampleNs / 8;
}

// True when every plugin chain should run on the audio thread.
// Delay-only channels are not chains: they stay on the audio thread either way.
// One De-Feedback is about 210 us. Two or three still fit in a 32-sample
// period (666 us at 48 kHz) on the performance core that owns the callback.
// Waking a helper and sleeping until it finishes is slower on USB than doing
// the work here, and a helper that lands on an efficiency core stretches one
// 210 us chain past the period. Four or more chains that do not fit use the pool.
inline bool serialChainsFitPeriod(int pluginChains, int emaNs, int periodNs) noexcept
{
    if (pluginChains <= 1)
        return true;
    if (periodNs <= 0)
        return true;
    const int cost = emaNs > 0 ? emaNs : 220000;
    const long long need = static_cast<long long>(pluginChains) * static_cast<long long>(cost) + 30000LL;
    if (need <= static_cast<long long>(periodNs))
        return true;
    // A measured cost just over the period still stays here for two or three
    // chains. The pool's wake is larger than that slack on DN32-USB.
    if (pluginChains <= 3 && need <= static_cast<long long>(periodNs) + 80000LL)
        return true;
    return false;
}

// Helpers for a parallel split. The audio thread keeps one share, so the
// helper count is at most chains-1 and never includes an idle worker.
inline int parallelHelperCount(int pluginChains, int workers) noexcept
{
    if (pluginChains <= 1 || workers <= 0)
        return 0;
    const int cap = workers < 7 ? workers : 7;
    const int need = pluginChains - 1;
    return need < cap ? need : cap;
}

} // namespace youhost
