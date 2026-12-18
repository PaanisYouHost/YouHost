#pragma once

namespace youhost
{

// English help. Stored as UTF-8. The window must use juce::String::fromUTF8.
inline constexpr const char* kHelpManual = R"YH(YOUHOST – HELP
==============

YouHost is a live plugin host and multitrack recorder for Mac. Two main pages: REC (recording, key 1) and HOST (plugins, key 2).

Two basic rules
- HOST never affects the recording. Recording is always the raw input, before the plugins.
- Nothing you do on HOST (plugins, bypass, gain, groups, names, colours) stops recording.

What's new
----------
- 1.0.26: Opening a plugin window no longer crashes. Take over's administrator script uses Unix line endings, so the password step runs. Recording prepares each WAV on the drive and flushes only when the take stops. An exFAT recording drive warns you to use APFS or the internal SSD.
- 1.0.25: Take over's administrator step no longer fails with a script error after the password. The Mac stays unchanged if that step does not start. Shift-click a plugin slot opens that plugin in its own window and leaves every window that is already open alone, so you can open the ones you want side by side. A normal click is unchanged. Option-click a plugin slot closes every open plugin window and leaves YouHost running. Nothing opens by itself. Quitting asks "Are you sure you want to quit YouHost?" Cancel is the default. A hidden, minimised, or covered plugin window stops its Metal drawing so Waves cannot stall the main thread. A stall longer than 250 ms is written to the log with the plugin window name. A plugin editor is hosted at the size it reports, at scale 1, so clicks land on the control that is drawn. De-Feedback's Mute is no longer under the strength meter.
- 1.0.24: Take over asks for the administrator password before anything changes. Cancel changes nothing. When it is on, YouHost stays and other apps, menu-bar helpers, and background services are turned off. An app you open yourself stays open. The Take over menu turns services, Wi-Fi, internet, and audio devices back on. The CPU window's thread bars and Plugins update live. Waves F6's window is opened on the message thread and the open time is written to the log. Option-click a plugin slot closes every open plugin window.
- 1.0.22: Plugin chains that fit the buffer stay on the audio thread, and the audio thread does not sleep while a helper runs. The transport shows recorded time and disk time left, as hours and minutes. Take over (7, and the Windows menu after Markers) is offered after a session is created and changes the Mac only after you press it. A locked recording does not change the timeline size. A closed group can be dragged left or right and opens where you left it.
- 1.0.17: While a card is open, YouHost joins that card's audio workgroup and turns App Nap and idle sleep off. A plugin is warmed up with silent blocks before it is heard, which does not add latency. GIG lists Spotlight, Time Machine, updates, Wi-Fi, and Bluetooth, each with one hint. The big SYNC LOST button opens an explanation, and OK closes it completely. A small blinking box appears only when the card comes back by itself. A plugin window that fails says what happened and what to do, and the slot shows the same short note.
- 1.0.6: a channel with no input, and any channel past the card, does not run its plugins. The DSP meter follows the audio callback, and a dropout line names the slowest plugin. Choosing any plugin loads it in any slot. If that plugin crashed last time, the slot shows a small note: this plugin crashed last time. The crash journal keeps older crashes. A stall on the message thread does not bypass the plugins, and a card that briefly reports fewer channels keeps the plugins on the channels that were open. A plugin window opens at the plugin's own size and scale. A VST3 window on the Mac uses the same point size as its Audio Unit. The Retina backing scale is not applied a second time. Clicks land on the control that is drawn. A mono VST3 settles its buses once at load. The audio block does not renegotiate them. Every load, including an Audio Unit that does not open, is written to the log with its format and slot. A one-input, two-output device runs plugins only on the channel that has the input. Built-in audio at buffer 32 can log a late wakeup while DSP stays under 100. That reading is a weak baseline for plugin speed. 1.0.7: the device callback does not hold its lock while a plugin runs, a mono plugin is processed in place, and Core Audio gives the callback the whole buffer period.
- 1.0.5: VST3 plugins are prepared on the message thread and processed only on the audio thread, the same way as an Audio Unit. A plugin that reports silence during load stays loaded. Opening an editor does not pause the plugin, so audio and recording keep going.
- 1.0.4: a sidechain plugin is processed on its full layout, with the sidechain fed silence.
- 1.0.3: after a crash, the next launch offers Open session without this plugin. The plugin that was active or loading stays out. Its slot stays in the session file. Recording is not stopped.
- A sidechain plugin keeps the stereo bus it opened with. Its editor opens after the load has finished.
- The plugin is activated on the message thread. Only the audio thread runs it. A slow editor does not pause that audio.

1. Quick start – first recording in 5 steps
-------------------------------------------
1. In the startup window, choose your audio card (YouHost always starts in Offline).
2. Check the sample rate and buffer in Audio setup.
3. Leave the channels you want to record in REC mode (the default).
4. Press Record (the button blinks red: REC ARMED).
5. Press Play or Space – recording starts. (Cmd+Space records immediately.) Stop with Space or Stop.

2. Before a gig – best performance
----------------------------------
- Quit other apps.
- Pause cloud sync.
- Turn Wi-Fi off. Leave Bluetooth on if you use a Bluetooth keyboard or mouse.
- Turn notifications off, or turn Focus on.
- Plug in the power adapter. Disable sleep.
- Close unused plugin servers.
- Set the buffer to 32. Raise it to 64 if dropouts appear.
- Waves LV1: lower the SoundGrid driver buffer and the network buffer (e.g. 12 ms → 3.6 ms).
- Don't scan plugins during a show.
- GIG opens the gig check: workgroup, App Nap, sleep, and heavy background tasks.
- Take over (7) is offered after a session is created, and it is also in the Windows menu after Markers. Nothing changes until you press Take over and the administrator password is allowed. Cancel leaves the Mac as it was. When it is on, YouHost stays. Other apps, menu-bar helpers, cloud sync, updaters, and background services are turned off. Wi-Fi and other internet are turned off. Other audio devices are blocked. The menu bar and Dock hide, and the desktop goes black. Bluetooth stays on. Open any normal app from the Applications folder and it stays open. The Take over menu lists the hidden services, helpers, network, and audio devices. Click one to turn it back on. Restore, Turn off, quit, a crash, or a restart puts the Mac back. A restart does not ask for the password again. Recording is not stopped.

3. Audio card and settings
--------------------------
- The device menu is in the startup window and in Audio setup (next to sample rate and buffer).
- Real hardware is listed first (USB, Thunderbolt, AVB, Dante, SoundGrid), then Virtual / aggregate devices, then the MacBook built-in, and Offline last.
- YouHost never opens a card by itself. Opening a session restores its card, sample rate, bit depth and buffer. If the card is not found, YouHost stays Offline. A later switch happens only when you pick a card, or when a session file names one. YouHost does not move to another card on its own. The MacBook microphone and speakers stay one entry, MacBook Pro (mic + speakers).
- Switching cards keeps channel names, plugins and groups.
- A session always has 128 channels. Channels beyond the card's count are hidden. Plugins on a hidden channel, or a channel with no input, do not run. A one-input, two-output device runs plugins only on the channel that has the input.
- The channel mode button cycles: REC (plugins + recording) → HOST (plugins, not recorded) → OFF (channel fully off).
- ALL REC / ALL HOST / ALL OFF set every visible channel.

4. Recording (REC)
------------------
- Record arms, Play/Space starts, Cmd+Space records immediately.
- Cmd+Space only works if Spotlight is not using that shortcut.
- Each channel is recorded as its own mono WAV: channel_name_take.wav, e.g. 1_BD_1.wav.
- Record lock (padlock next to Record): click to arm it, even before the take. While locked, Stop, Space, Record, New, Open, Import, device/sample rate/buffer changes and REC/HOST/OFF are blocked. Only another click on the padlock unlocks it. Red = locked (RECORDING LOCKED). The timeline keeps its size.
- The transport shows how much has been recorded and how much recording time is left on the disk, in hours and minutes, for example 2 h 35 min.
- Changing a channel mode while recording asks twice.
- If recording doesn't start, you get an alert and the reason is written to youhost.log.

5. HOST and plugins
-------------------
- Open the scanner: S. Scanning may cause dropouts.
- VST3 folders: /Library/Audio/Plug-Ins/VST3 and ~/Library/Audio/Plug-Ins/VST3.
- Audio Units are found through the macOS registry.
- Waves shells are scanned. Each plugin inside the shell is listed on its own. Instruments stay off unless "Show instruments in inserts" is on. "Rescan selected" scans the selected plugins again.
- The plugin list marks each plugin M, ST or M/ST.
- Right-click a plugin slot: Open, Bypass, Remove, Vaihda plugin, and for a stereo plugin on a mono channel: Use L / Use R / Sum (L+R)/2.
- If a plugin crashed last time, its slot shows a small note: this plugin crashed last time. Choosing it still loads it. Open session without this plugin leaves it out of this launch only. The slot stays empty, and any plugin can be loaded there. A click on that empty slot opens the plugin list, including channel 1 slot 1. The session file keeps that plugin until you save a change.
- If a stereo plugin won't open on a mono channel (some stereo-only AU plugins), use the VST3 or mono version.
- Stereo link: right-click > Stereo link with ch N+1, or click LINK on the odd channel (1–2, 3–4…). Recording stays one mono WAV per channel.
- Drag = move a plugin. Option+drag = copy it with its settings.
- Shift-click a plugin slot: open that plugin's window. Windows that are already open stay open, so you can open exactly the plugins you want side by side. Nothing else opens. A normal click is unchanged.
- Option-click a plugin slot: close every open plugin window. YouHost stays open. Option applies to all.
- Output gain (dB box): −9 to +9 dB. Option-click resets to 0. Not written to the WAV.
- ALL PLUGIN BYPASS bypasses every plugin (lights amber).
- LATENCY (5): Global (default) or Per group.

6. Groups
---------
- Select channels (click, Shift+click, Cmd+click, Cmd+A).
- Cmd+G or the Group button: name + colour, Enter creates and folds the group.
- Click the group bar to open it. Double-click it to rename. Drag a closed group left or right so it does not sit between channels. It opens where you left it.
- Groups are visual by default and do not affect audio or recording. Exception: with LATENCY set to Per group, delay is aligned per group.

7. Markers
----------
- M drops a marker at the playhead – recording keeps going.
- 6 opens the MARKERS list. Select a marker and press Space to play from it.
- Delete: Cmd+Backspace, or right-click > Delete.

8. Virtual soundcheck / playback
--------------------------------
1. Don't arm Record.
2. Press Play: the recorded tracks run through the HOST plugin chain instead of the live input.
3. Stop returns the live input.
- The switch is a short crossfade, no click.
- The recorder never records the playback.

9. Import
---------
File > Import Recording Folder...
1. Save the session first.
2. Put the mono WAVs in one folder.
3. Name them channel_name_take.wav, e.g. 1_BD_1.wav, 2_Sn_1.wav.
4. All files must share one sample rate.
5. Choose the folder.
- Not available while recording or while the record lock is on.
- Reaper: Render > stems (mono), then name the files as above.

10. Sessions
------------
- New: clean session (device settings stay). Named by date, DD.MM.YYYY.
- Open... / Open Recent: open a session.
- Save (Cmd+S): writes session.youhost. The first save asks for a name and a folder.
- Save As (Cmd+Shift+S): copies the whole session, including audio, to a new folder and continues there. Not while recording.
- A backup is written every 5 minutes to the Backups folder (10 newest kept).
- You are always asked about unsaved changes.

11. Keyboard shortcuts
----------------------
Key                   Action
1 / 2                 REC page / HOST page
3 or D                DROPOUTS
4                     CPU
5                     LATENCY
6                     MARKERS
7                     Take over
Shift+click slot      Open that plugin and keep the other plugin windows open
Option+click slot     Close every open plugin window (YouHost stays open)
S                     Scanner (SCAN)
Space                 Play / Stop
Cmd+Space             Record immediately
M                     Marker
Cmd+Backspace         Delete selected marker
Left / Right          Previous / next take
Shift+Left / Right    5 s back / forward
T / R                 Zoom in / out
F or Option+R         Fit the whole session
Cmd+[ / Cmd+]         Taller / shorter lanes
G                     Go to channel (number + Return)
Cmd+A or A            Select all channels
Cmd+G                 Make group from selection
Cmd+S / Cmd+Shift+S   Save / Save As
Cmd+Z / Cmd+Shift+Z   Undo / redo (takes and WAVs are kept)
Enter / Esc           Commit / cancel a name
Tab / Shift+Tab       Next / previous channel name

Shortcuts do nothing while a text field has focus.

12. Troubleshooting
-------------------
- SYNC LOST: the card in use disappeared. Press the big SYNC LOST button to read what happened. OK closes it completely. A small blinking box appears at the bottom left only when the card comes back by itself. Click that box for the same explanation. OK closes it completely. It does not stop audio or recording.
- Sample rate mismatch: a red line names both rates, for example "Sample rate mismatch: session 48 kHz, audio device 44.1 kHz". youhost.log records it. Audio and recording keep going.
- Dropouts: open DROPOUTS (3). Raise the buffer to 64; see section 2. Built-in audio at buffer 32 can log a late wakeup while DSP stays under 100. That reading is a weak baseline for plugin speed.
- CPU: open CPU (4). DSP 100% = the buffer is full and the next callback drops out. You can see each plugin's share.
- Plugin won't load: scan it again (S > Rescan selected). After a crash, the next launch offers Open session without this plugin. The slot stays in the session file.
- "Damaged" / macOS blocks the app: right-click YouHost.app > Open, or System Settings > Privacy & Security > Open Anyway, or in Terminal:
  xattr -dr com.apple.quarantine /Applications/YouHost.app
- Logs: Application Support > Ambient Audio > YouHost (youhost.log, crash-journal.txt).
)YH";

inline const char* helpButtonTip() noexcept
{
    return "Open YouHost help.";
}

} // namespace youhost
