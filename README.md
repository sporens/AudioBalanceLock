# Audio Balance Lock

Keep your left and right speaker levels in proportion as the volume changes. Mute the default microphone from the Windows tray or with a global shortcut. Both features use Windows notifications, so the app can wait for changes without continuously polling your devices.

[Download the latest release](https://github.com/sporens/AudioBalanceLock/releases/latest) · [Build and test](ui/README.md) · [Troubleshooting](#troubleshooting)

## Get started

1. Download one executable for your PC. Choose **x64** for most Intel and AMD PCs, **ARM64** for Windows on Arm, or **x86** for 32-bit Windows. The standard edition includes .NET. **Compact** needs the matching .NET 10 Desktop Runtime.
2. Run the file from a folder where you can save changes. The app stores preferences in `bal.txt` beside the executable. It opens in the notification area.
3. Click the **speaker** to set balance. Choose an output, adjust the slider while listening, and select **Apply**. Choose **Windows default output** to follow output changes.
4. Click the **microphone** to mute or unmute the default input. Right-click either icon for **Settings…**, **Microphone privacy settings**, or **Exit**.

> **Before switching microphones**
>
> The new default input inherits the app’s current mute state. Switching while unmuted can unmute the new microphone. Mute first if you want the new device to stay muted.

| Tray menu | Settings |
| --- | --- |
| <picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/tray-dark.png"><img src="docs/images/tray-light.png" width="272" alt="Tray menu with microphone, privacy, balance, settings, about and exit commands"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/settings-dark.png"><img src="docs/images/settings-light.png" width="400" alt="Settings with microphone options, the global shortcut, audio balance options, and tray icon choices"></picture> |

Screenshots show the app’s Windows controls with sample settings. In this example, auto-mute and a shortcut are enabled. Both are off on a fresh installation.

## Set speaker balance

The app saves a ratio. For example, with the left speaker at half the right speaker’s level, an 80% master volume gives you 40% left and 80% right. Lowering the master to 30% gives you 15% left and 30% right.

| Stereo output | Output with a supported rear pair |
| --- | --- |
| <img src="docs/images/balance-light.png" width="390" alt="Light balance panel with the stereo slider 25 percent left of center"> | <img src="docs/images/balance-dark.png" width="390" alt="Dark balance panel with separate front, rear and fade controls"> |

- Drag a slider, press the arrow keys, or scroll over it. Each wheel notch moves five points. **Home** and **End** select the limits.
- **Apply** saves the preview. **Cancel**, **Esc**, or clicking outside the panel discards it while keeping your current master volume.
- Choose **Restore balance** to reapply the saved ratio manually. Turn off **Settings → Audio balance → Notify when balance is restored** to silence restore notices.
- If a selected output disconnects, the app waits for it to become available again. To use another output, choose **Set balance…** from the tray menu.

### Balance by window position

Enable **Settings → Audio balance → Balance by window position** to pan stereo apps as you move their windows. The center of the primary display is neutral. Move a window left and its right channel gets quieter. Move it right and its left channel gets quieter. This adjustment works on top of the saved output balance.

The app tracks one window per audio session. Windows sharing a session also share its balance. Turning the feature off or exiting normally restores the session levels. Window movement tracking runs only while this option is enabled.

For a subtler effect, exit the app and change `windowPanStrength=75` in `bal.txt`, then relaunch. Use a whole number from 0 to 100. At the far edge, 0 leaves the opposite channel unchanged and 100 silences it.

## Control the microphone

The app follows the **Windows default multimedia recording device**. An app can use another input or its own internal mute control. Those separate controls can differ from the tray state.

| Tray appearance | Meaning |
| --- | --- |
| Hollow microphone | No active capture session on the default input |
| Solid red microphone | An app has an active capture session, even if muted |
| Diagonal slash | The default input is muted |
| Gray microphone | Capture status is unknown |

### How mute protection works

With auto-mute off, Audio Balance Lock starts with the first available microphone’s mute state. Muting that device from Windows or another app also locks it muted. When Windows reports an outside unmute, Audio Balance Lock reapplies mute. Use the tray, the global shortcut, or **Unmute** in the prompt to release the lock.

**A software mute lock cannot guarantee silence.** Audio can pass in the interval between an outside unmute and the notification that lets the app restore mute. The app cannot detect capture requests that Windows blocks before a session starts.

| New recording on a muted microphone | External unmute attempt |
| --- | --- |
| <img src="docs/images/prompt-light.png" width="350" alt="Prompt to keep the microphone muted or unmute when recording starts"> | <img src="docs/images/prompt-dark.png" width="350" alt="Prompt after mute protection restores the muted state"> |

The prompt appears above other windows. **Keep muted**, **Esc**, or closing it leaves the microphone muted. **Unmute** applies to all apps using that input. When available, the names describe active recording sessions. They may identify a browser or a helper process and do not establish which app attempted to unmute. Repeated attempts less than 15 seconds apart share one prompt.

### Microphone settings

Right-click a tray icon and choose **Settings… → Microphone**.

| Setting | Default | What it does |
| --- | --- | --- |
| Auto-mute on startup and idle | Off | Mutes immediately when enabled, at startup, and when the last recording session ends. This can interrupt an active call. If no input is available, the first available default input is muted. Turning this off leaves the current state unchanged. |
| Show unmute prompts | On | Asks when recording starts on a muted input or an external unmute is reversed. Turning it off also dismisses an open prompt. Mute protection stays active. |
| Global mute shortcut | Off | Choose **Set…**, select a combination such as **Ctrl+Alt+M**, and choose **Save**. It works while another app has focus. Use **Change… → Turn off** to remove it. |
| Red mic overlay (experimental) | Off | Places the clickable red microphone over a matching Windows 11 privacy indicator during capture. |

The overlay uses Explorer’s accessibility information on English Windows taskbars. It temporarily hides the separate microphone icon while it covers a matching indicator. The speaker stays visible if selected. If the match is ambiguous, missing, or shared with camera or location activity, the app keeps its normal tray icons. Windows controls its own privacy indicator, so both icons may appear.

## Tray and keyboard controls

In **Settings → Application**, choose **Speaker**, **Microphone**, or **Both**. Both are visible by default. If you previously hid the speaker, the app keeps the microphone-only layout. Enable **Start at sign-in** to run automatically for your Windows account.

| Keys | Action |
| --- | --- |
| **Win+B**, then arrows | Select a tray icon |
| **Enter** or **Space** | Open balance or toggle mute, depending on the icon |
| **Shift+F10** | Open the tray menu |
| **Tab**, **Shift+Tab**, arrows | Move between controls or menu items |
| **Space** | Change a focused switch |
| **Esc** | Close a popup or cancel shortcut editing |

Switches and icon choices save immediately. The shortcut editor has its own **Save** button. The global shortcut uses Windows hotkey registration and ignores key repeat.

## Troubleshooting

| Symptom | What to check |
| --- | --- |
| I cannot find the app | Open the taskbar overflow and drag an icon onto the taskbar. Running the executable again opens the existing instance’s menu. |
| The shortcut is unavailable | Another app or Windows may own the combination. Pick another one. If a change fails, the previous working shortcut stays registered. |
| Mute is unavailable or the icon is gray | Check the default recording device in Windows Sound settings. After a monitoring error, restart the app and verify mute directly in Windows. |
| Settings do not save | Exit and move the executable and `bal.txt` together to a writable folder. Check that another program has not locked the file. |
| Rear controls are missing | The output must report a supported rear speaker pair. A stereo device shows one slider. |
| Update and restart fails | Note the step in the error. Close other copies, verify the folder is writable, and retry. If needed, exit the app and replace the executable manually with the matching [release download](https://github.com/sporens/AudioBalanceLock/releases/latest). Keep `bal.txt` and the same executable name. |
| The old balance returns after a change | Apply the new ratio in Audio Balance Lock or use **Exit** to stop the lock. |

## Updates and removal

Published builds check GitHub for updates at startup. Choose **About… → Check for updates** to check manually. **Update and restart** downloads the matching architecture and edition, verifies its SHA-256 checksum, and keeps the prior executable with a `.previous` suffix. The installer retries temporary file locks for about ten seconds per operation. A checksum mismatch stops the update. The release’s `SHA256SUMS.txt` lists all six downloads.

To remove the app, turn off **Start at sign-in**, choose **Exit**, then remove the executable, its backup, and `bal.txt` if you no longer need the preferences. To move it, disable startup before moving the files and re-enable it from the new location.

## Development

See the [build guide](ui/README.md) for LLVM-MinGW builds, automated checks, screenshot generation, and release verification. The app is available under the [MIT license](LICENSE).
