# Audio Balance Lock

Keep your left and right speaker levels in proportion as the volume changes. Mute all connected microphones or just the Windows default input from the tray or with a global shortcut. Both features use Windows notifications, so the app can wait for changes without continuously polling your devices.

[Download the latest release](https://github.com/sporens/AudioBalanceLock/releases/latest) · [Build and test](ui/README.md) · [Troubleshooting](#troubleshooting)

## Get started

1. Download one executable for your PC. Choose **x64** for most Intel and AMD PCs, **ARM64** for Windows on Arm, or **x86** for 32-bit Windows. The standard edition includes .NET. **Compact** needs the matching .NET 10 Desktop Runtime.
2. Run the file from a folder where you can save changes. The app stores preferences in `bal.txt` beside the executable. It opens in the notification area.
3. Click the **Balance** icon. Choose an output, adjust the slider while listening, and select **Apply**. Choose **Windows default output** to follow output changes.
4. Click the **microphone** to toggle mute. Right-click either icon for **Settings…**, **Microphone privacy settings**, or **Exit**.
5. Under **Settings → Microphone**, choose **Mute all microphones** if you use different inputs for different apps. New installations have it on. Upgrades keep the previous default-only behaviour until you turn it on.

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

**Mute all microphones** controls every active Windows recording device, including virtual inputs. For example, one shortcut can mute a USB headset in Discord and a webcam microphone in a game. An app’s own mute button may still show a different state.

- **Mute** remembers which inputs were live. While muted, the app also mutes devices as Windows connects or reactivates them.
- **Unmute** restores the connected inputs that were live and leaves previously muted inputs alone. A device that reconnects during the same mute cycle keeps its original state. If all previously live inputs are disconnected, reconnect one before unmuting.
- The app keeps this history in memory until unmute, a scope change, or exit. If every microphone starts muted and there is no history of a live input, an explicit unmute opens only the Windows default input.
- Turning the setting off leaves other inputs in their current state. **Default-only mode** follows the Windows default multimedia recording device. Switching while unmuted can unmute the new default. Apps using another device are outside this scope.

| Tray appearance | Meaning |
| --- | --- |
| Hollow microphone | No active capture session on the monitored inputs |
| Solid red microphone | An app has an active capture session, even if muted |
| Diagonal slash | All monitored inputs are confirmed muted |
| Gray microphone | Capture status is unknown |

### How mute protection works

With auto-mute off, the app reads the current mute states at startup. If any monitored input is live, the tray shows an unslashed microphone. A new external mute on a monitored input engages the mute lock across the selected scope. When Windows reports an outside unmute, Audio Balance Lock reapplies mute. Use the tray, the global shortcut, or **Unmute** in the prompt to release the lock.

**A software mute lock cannot guarantee silence.** Audio can pass in the interval between an outside unmute and the notification that lets the app restore mute. The app cannot detect capture requests that Windows blocks before a session starts.

| New recording on a muted microphone | External unmute attempt |
| --- | --- |
| <img src="docs/images/prompt-light.png" width="350" alt="Prompt to keep the microphone muted or unmute when recording starts"> | <img src="docs/images/prompt-dark.png" width="350" alt="Prompt after mute protection restores the muted state"> |

The prompt appears above other windows. **Keep muted**, **Esc**, or closing it leaves the microphone muted. **Unmute** can let several apps hear you through different inputs. When available, the names describe active recording sessions. They may identify a browser or a helper process and do not establish which app attempted to unmute. Repeated attempts less than 15 seconds apart share one prompt.

### Microphone settings

Right-click a tray icon and choose **Settings… → Microphone**.

| Setting | Default | What it does |
| --- | --- | --- |
| Mute all microphones | On for new installations | Control all active recording devices. Turn off for the Windows default microphone only. |
| Auto-mute on startup and idle | Off | Mutes immediately when enabled, at startup, and when the last recording session across monitored inputs ends. This can interrupt an active call. If no input is available, mute takes effect when an input becomes available. Turning this off leaves the current state unchanged. |
| Show unmute prompts | On | Asks when recording starts on a muted input or an external unmute is reversed. Turning it off also dismisses an open prompt. Mute protection stays active. |
| Global mute shortcut | Off | Choose **Set…**, select a combination such as **Ctrl+Alt+M**, and choose **Save**. It works while another app has focus. Use **Change… → Turn off** to remove it. |
| Red glow during muted recording | Off | Show a click-through red glow fading upward from the bottom of each display only while an app is using a monitored input and all monitored inputs are muted. It disappears on unmute or when capture ends. |
| Red mic overlay (experimental) | Off | Places the clickable red microphone over Windows 11 microphone privacy and call buttons during capture. |

**Gaming with the red glow.** Choose windowed or borderless fullscreen for the best chance of seeing the glow. [Exclusive fullscreen](https://devblogs.microsoft.com/directx/demystifying-full-screen-optimizations/) can hide desktop windows, including this glow. The app draws the glow without hooking into the game. A missing glow does not tell you whether the microphone is live.

The experimental overlay recognizes the Windows microphone privacy indicator and call controls such as Teams on English Windows 11 taskbars. For a consistent position, use [Show mic next to system controls](#show-the-microphone-next-to-the-system-controls) once while idle.

When Windows switches between the two controls in one slot, the app reuses one overlay. If Windows displays separate microphone buttons, each gets the same master mute controls. The Balance icon stays visible if selected. The app leaves ambiguous controls and indicators shared with camera or location activity alone.

The app keeps its own microphone registered but hidden while an overlay is visible. When capture ends, the overlay switches to the idle artwork until the last matching Windows button disappears. The ordinary tray icon then returns. [Windows placement test and limitations](docs/windows-tray-investigation.md)

### Show the microphone next to the system controls

On Windows 11, choose **Settings → Application → Tray icons → Microphone** or **Both**, then **Show mic next to system controls**. End any recording that activates the red overlay first.

This experimental action asks Explorer to show the microphone even if it is in the hidden icons menu. It sets the current user's `IsPromoted` preference only when the executable path and microphone icon ID uniquely identify the tray entry. This Windows setting is undocumented. If the microphone stays hidden, drag it onto the taskbar and try again.

The app briefly focuses the taskbar and uses **Alt+Shift+Right** to move the microphone to the rightmost app position. Leave the keyboard and mouse idle until it finishes. Explorer controls the final spacing and order. You can move or hide the icon afterward. The app never runs this action in the background.

## Tray and keyboard controls

In **Settings → Application**, choose **Balance**, **Microphone**, or **Both**. Both are visible by default. If you previously hid the Balance icon, the app keeps the microphone-only layout. Enable **Start at sign-in** to run automatically for your Windows account.

Hover over **Balance** to see the measured balance and current left and right playback levels. When both levels are zero, the tooltip shows the slider position. For example, **Right 50%** means the left channel plays at half the right channel’s level. At 80% master volume, the tooltip shows **Left 40%** and **Right 80%**. Scrolling over the icon leaves the volume unchanged.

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
| Mute is unavailable or the icon is gray | Check the monitored recording devices in Windows Sound settings. After a monitoring error, restart the app and verify mute directly in Windows. |
| Settings do not save | Exit and move the executable and `bal.txt` together to a writable folder. Check that another program has not locked the file. |
| Rear controls are missing | The output must report a supported rear speaker pair. A stereo device shows one slider. |
| Update and restart fails | Note the step in the error. Close other copies, verify the folder is writable, and retry. If needed, exit the app and replace the executable manually with the matching [release download](https://github.com/sporens/AudioBalanceLock/releases/latest). Keep `bal.txt` and the same executable name. |
| The old balance returns after a change | Apply the new ratio in Audio Balance Lock or use **Exit** to stop the lock. |

## Updates and removal

<picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/update-dark.png"><img src="docs/images/update-light.png" width="432" alt="Update available dialog with Update and restart and Cancel buttons"></picture>

Published builds check GitHub for updates at startup. Choose **About… → Check for updates** to check manually. **Update and restart** downloads the matching architecture and edition, verifies its SHA-256 checksum, and keeps the prior executable with a `.previous` suffix. The installer retries temporary file locks for about ten seconds per operation. A checksum mismatch stops the update. If the new app exits before confirming startup, the installer attempts to restore the previous version. If startup is still unconfirmed after 30 seconds and the app is running, the installer shows the backup location. Check the tray and microphone mute state. The release’s `SHA256SUMS.txt` lists all six downloads.

Update and restart confirmations default to **Cancel**. Press **Tab** to switch buttons and **Enter** or **Space** to activate the focused button. **Esc** and **Alt+F4** dismiss the dialog. **Alt+U** updates, **Alt+R** restarts from the balance error dialog, and **Alt+C** cancels or closes. **Ctrl+C** copies the dialog text.

To remove the app, turn off **Start at sign-in**, choose **Exit**, then remove the executable, its backup, and `bal.txt` if you no longer need the preferences. To move it, disable startup before moving the files and re-enable it from the new location.

## Development

See the [build guide](ui/README.md) for LLVM-MinGW builds, automated checks, screenshot generation, and release verification. The app is available under the [MIT license](LICENSE).
