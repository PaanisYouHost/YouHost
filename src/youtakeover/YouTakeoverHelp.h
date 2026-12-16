#pragma once

namespace youtakeover
{

inline constexpr const char* kYouTakeoverHelp = R"YT(YOU TAKEOVER – HELP
===================

YouTakeover turns a Mac into a quiet machine for one job, then puts it back.

Press ON. macOS asks for the administrator password before anything changes. Cancel, or a denied password, changes nothing.

When it is on, YouTakeover stays. Other apps, menu-bar helpers, cloud sync, updaters, and background services are turned off. Wi-Fi and other internet are turned off. Other audio devices are blocked. The menu bar and Dock hide, and the desktop goes black. Bluetooth stays on, so a keyboard and mouse keep working.

Open any normal app yourself from the Applications folder. It is allowed and is not closed again.

The YouTakeover menu at the top of the screen (move the pointer to the top if the bar is hidden) lists the hidden things you cannot reach from the Applications folder:

- Network: Wi-Fi, and Internet for streaming
- Audio devices
- System: Spotlight, Time Machine, updates, power saving, App Nap, the menu bar, and the desktop picture
- Menu-bar helpers, cloud sync, updaters, and other background services

Click one item to turn that thing back on. It stays on. Everything else stays off, and a helper that relaunches is stopped again. Closed apps are listed too, as a convenience.

Restore all, or OFF, puts the Mac back. Quit, a crash, or a restart also puts it back. A restart does not ask for the password again.

Live recording and plugins
--------------------------
Press ON. Open YouHost, or another host, from the Applications folder. In the YouTakeover menu, turn on the audio device you need. If that device uses SoundGrid, Dante, or another network, also turn on Internet or the wired network listed there. Leave Wi-Fi off unless you need it.

Projector, video, and still images
----------------------------------
Press ON. Open the video or image player from the Applications folder. The desktop is black, so the picture is what the audience sees. Turn the desktop picture back on from the menu only if you need it.

Streaming with OBS
------------------
Press ON. In the menu, turn on Internet (streaming). Then open OBS from the Applications folder, or choose Allow another app. Turn on the audio device OBS should hear. Wi-Fi can stay off if a cable is carrying the stream.

YouTakeover does not need the internet to run.
)YT";

} // namespace youtakeover
