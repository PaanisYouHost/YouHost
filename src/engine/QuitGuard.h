#pragma once

namespace youhost
{

void noteQuitLogPath(const char* path) noexcept;
void noteQuitMarkDirectory(const char* path) noexcept;
void armUserQuit() noexcept;
void installCommandQuitMonitor() noexcept;
void allowProcessExit() noexcept;
void revokeProcessExit() noexcept;
bool consumeUserQuit() noexcept;
bool macCurrentEventIsUserQuit() noexcept;
// True when macOS is logging out, restarting, or shutting down.
// A normal Quit, Command-Q, or window close is false.
bool macQuitIsSystemShutdown() noexcept;
// Modal. Cancel is the default. Returns true only when Quit is chosen.
bool confirmQuitYouHost() noexcept;

// True when this quit did not come from the user. The caller must not quit.
// A quit that is allowed also arms process exit so a later exit() can finish.
bool shouldRefuseQuitRequest() noexcept;

} // namespace youhost
