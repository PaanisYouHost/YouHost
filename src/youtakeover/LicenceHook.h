#pragma once

namespace youtakeover
{

// Paid-licence hook for a future check. Nothing here contacts the network,
// and the app does not ask to be paid. The app runs with no internet.
inline bool licenceAllowsUse() noexcept
{
    return true;
}

} // namespace youtakeover
