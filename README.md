# Audio Balance Lock

Keep your left and right speaker levels in proportion as the volume changes. Mute all connected microphones or just the Windows default input from the tray or with a global shortcut. Both features use Windows notifications, so the app can wait for changes without continuously polling your devices.

[Download the latest release](https://github.com/sporens/AudioBalanceLock/releases/latest) · [Build and test](ui/README.md) · [Troubleshooting](#troubleshooting)

## Get started

1. Download one executable for your PC. Choose **x64** for most Intel and AMD PCs, **ARM64** for Windows on Arm, or **x86** for 32-bit Windows. The standard edition includes .NET. **Compact** needs the matching .NET 10 Desktop Runtime.
2. Run the file from a folder where you can save changes. The app stores preferences in `bal.txt` beside the executable. It opens in the notification area.
3. Click **Balance**. Leave **Automatic** selected to follow playback, adjust the slider while listening, and select **Apply**.
4. Click the **microphone** to toggle mute. Right-click either icon for **Settings…**, **Microphone privacy settings**, or **Exit**.
5. Under **Settings → Microphone**, choose **Mute all microphones** if you use different inputs for different apps. New installations have it on. Upgrades keep the previous default-only behaviour until you turn it on.

| Tray menu | Settings |
| --- | --- |
| <picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/tray-dark.png"><img src="docs/images/tray-light.png" width="272" alt="Tray menu with microphone, privacy, balance, settings, about and exit commands"></picture> | <picture><source media="(prefers-color-scheme: dark)" srcset="docs/images/settings-dark.png"><img src="docs/images/settings-light.png" width="400" alt="Settings with microphone options, the global shortcut, audio balance options, and tray icon choices"></picture> |

Screenshots show the app’s Windows controls with sample settings. In this example, auto-mute and a shortcut are enabled. Both are off on a fresh installation.

## Set speaker balance

**Automatic** follows the output with an active Windows playback session. The device name appears in the dialog and the Balance tooltip. If several outputs are playing, the app prefers the foreground app’s device, then the Windows default if it is playing, then the current active output. With no playback it uses the Windows default. Windows system sounds are ignored. A stream can stay active during silence, and some apps play through a separate process that Windows cannot match to the foreground window.

Each device has its own saved balance, rear balance and fade. Automatic mode starts enabled on upgrade. To pin the balance controls to one device, choose it by name and select **Apply**. Choose **Windows default output** to follow the Windows output selector even if an app plays elsewhere.

The app saves a ratio. For example, with the left speaker at half the right speaker’s level, an 80% master volume gives you 40% left and 80% right. Lowering the master to 30% gives you 15% left and 30% right.

| Stereo output | Output with a supported rear pair |
| --- | --- |
| <img src="docs/images/balance-light.png" width="390" alt="Light balance panel with the stereo slider 25 percent left of center"> | <img src="docs/images/balance-dark.png" width="390" alt="Dark balance panel with separate front, rear and fade controls"> |

- Drag a slider, press the arrow keys, or scroll over it. Each wheel notch moves five points. **Home** and **End** select the limits.
- **Apply** saves the preview. **Cancel**, **Esc**, or clicking outside the panel discards it while keeping your current master volume.
- Choose **Restore balance** to reapply the saved ratio manually. Turn off **Settings → Audio balance → Notify when balance is restored** to silence restore notices.
- In Automatic mode, a playback change while the panel is open cancels any unsaved preview on the old device and loads the new device’s balance. A pinned device stays selected if disconnected.

### Linked stereo channels and Bluetooth headphones

Hover over **Balance**. If the tooltip includes **Session balance**, the slider and tray wheel adjust the left and right channels of each supported stereo playback session on the selected output. Windows can keep its device sliders linked. You can leave **Balance by window position** off.

On the first off-center adjustment for a stereo output, including a saved balance, the app checks whether the two channels move together. If they already differ, it uses the device controls directly. Otherwise it briefly lowers the left channel by one device step, reads both channels, restores the left level and verifies both. You might hear a brief dip. At minimum volume the test waits until volume rises.

The app saves confirmed results in `bal.txt` by Windows output ID, even if you cancel the balance preview. Switching outputs, reconnecting the same device or restarting the app reuses the result. When the output reconnects or Windows resumes, the app checks the saved volume range, step size, hardware support, reported driver version and Bluetooth Absolute Volume setting where available. If those details change, the next off-center adjustment checks the channels again. Older results acquire these details without another volume test. Windows may assign a new ID after re-pairing.

To force detection, exit the app, remove the relevant `linkedChannels=` line and reopen the app. The first number after the device ID is `1` for linked or `0` for independent. The remaining values describe the device capabilities.

If both channels move together, the app uses session balance. If the driver cannot demonstrate a step, the app falls back to checking for a Bluetooth Classic stereo (A2DP) adapter and the Windows Absolute Volume setting. If the volume changes unexpectedly during the test, the app leaves the new level alone. If the device disconnects mid-test and returns within 15 seconds, the app attempts to undo the test only when the output ID, volume step and both levels still match. The app never changes the Bluetooth setting.

When a player resets its channel levels, Windows notifies Audio Balance Lock so it can reapply the balance. A failed session refresh gets one retry after 250 milliseconds. There is no continuous polling.

Play stereo music, move the slider left and right, and listen for the opposite ear to get quieter. **Cancel** restores the previous balance. **Apply** saves it for that output and new playback sessions. Mono calls and exclusive-mode playback are outside the shared stereo mixer. Exiting normally restores the original session levels.

### Balance by window position

Enable **Settings → Audio balance → Balance by window position** to pan stereo apps as you move their windows. The center of the primary display is neutral. Move a window left and its right channel gets quieter. Move it right and its left channel gets quieter. This adjustment works on top of the saved output balance.

The app tracks one window per audio session. If several windows share a session, as can happen in Chrome, dragging another window from that app makes its position control the shared balance. Switching focus alone keeps the current balance. Turning the feature off removes the window adjustment and keeps the saved output balance. Window movement tracking runs only while this option is enabled.

For a subtler effect, exit the app and change `windowPanStrength=75` in `bal.txt`, then relaunch. Use a whole number from 0 to 100. At the far edge, 0 leaves the opposite channel unchanged and 100 silences it.

## Control the microphone

**Mute all microphones** controls every active Windows recording device, including virtual inputs. For example, one shortcut can mute a USB headset in Discord and a webcam microphone in a game. An app’s own mute button may still show a different state.

- **Mute** remembers which inputs were live. While muted, the app also mutes devices as Windows connects or reactivates them.
- **Unmute** restores the connected inputs that were live and leaves previously muted inputs alone. A device that reconnects during the same mute cycle keeps its original state. If all previously live inputs are disconnected, reconnect one before unmuting.
- The app keeps this history in memory until unmute, a scope change, or exit. If every microphone starts muted and there is no history of a live input, an explicit unmute opens only the Windows default input.
- Turning the setting off leaves other inputs in their current state. **Default-only mode** follows the Windows default multimedia recording device. Apps using another device are outside this scope.

| Tray appearance | Meaning |
| --- | --- |
| Hollow microphone | No active capture session on the monitored inputs |
| Solid red microphone | An app has an active capture session, even if muted |
| Diagonal slash | All monitored inputs are confirmed muted |
| Gray microphone | Capture status is unknown |

### How mute protection works

**Unmute** releases the mute lock. While the lock is off, switching or reconnecting microphones leaves each device’s mute state alone, even during a call. The tray shows the actual mute state, so a newly selected microphone can show a slash without engaging the lock. Starting capture later does not automatically unmute it.

With auto-mute off, the app reads the current mute states at startup. If any monitored input is live, the tray shows an unslashed microphone. A new external mute on a monitored input engages the mute lock across the selected scope. While the lock is on, Audio Balance Lock corrects outside unmute attempts. Use the tray, the global shortcut, or **Unmute** in the prompt to release the lock.

If Windows cannot confirm mute when an input connects, the app keeps the lock on and retries up to four times over about 1.1 seconds. The tray shows the reported state during recovery. If the tooltip says **microphone may be live**, check the microphone before speaking. A persistent failure triggers a warning. The app never retries an unmute.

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

The experimental overlay recognizes the Windows microphone privacy indicator and call controls such as Teams on English Windows 11 taskbars.

When Windows switches between the two controls in one slot, the app reuses one overlay. If Windows displays separate microphone buttons, each gets the same master mute controls. The Balance icon stays visible if selected. The app leaves ambiguous controls and indicators shared with camera or location activity alone.

The app keeps its own microphone registered but hidden while an overlay is visible. When capture ends, the overlay switches to the idle artwork until the last matching Windows button disappears. The ordinary tray icon then returns. [Windows placement test and limitations](docs/windows-tray-investigation.md)

### Tray icon placement

On Windows 11, the app asks Explorer to show each icon when you first enable it. With **Both** selected, the order from left to right is **Balance → Microphone → Windows system controls**. Upgrading from a version that only placed the microphone triggers one placement attempt for Balance if enabled.

To retry, open **Settings → Application → Tray icons**, select a single icon, then select **Both**. Keep the mouse and keyboard idle for a moment. You can drag either icon afterward. Restarting the app preserves your manual placement.

Placement uses Explorer’s undocumented `IsPromoted` preference for each matching entry. When a move is needed, the app briefly focuses the taskbar and uses **Alt+Shift+Right**. If focus changes or Windows prevents placement, you can drag the icons manually.

## Tray and keyboard controls

In **Settings → Application**, choose **Balance**, **Microphone**, or **Both**. Both are visible by default. If you previously hid the Balance icon, the app keeps the microphone-only layout. Enable **Start at sign-in** to run automatically for your Windows account.

Hover over **Balance** to see the output and balance, for example **Headphones · Right 25%**. Scroll up to move right or down to move left. Each notch changes the front balance by five points. Scrolling saves automatically when the panel is closed. With the panel open, scrolling previews the adjustment until you choose **Apply**. Master volume, rear balance and fade stay unchanged. At zero volume the tooltip shows the saved position.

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

Published builds check GitHub for updates at startup. Choose **About… → Check for updates** to request fresh release information. A manual check can take over an unfinished startup lookup. If GitHub temporarily fails or a release is missing files, the app retries once. If the files are still unavailable, the app reports the problem.

**Update and restart** downloads the matching architecture and edition, verifies its SHA-256 checksum, and keeps the prior executable with a `.previous` suffix. The installer retries temporary file locks for about ten seconds per operation. A checksum mismatch stops the update. If the new app exits before confirming startup, the installer attempts to restore the previous version. If startup is still unconfirmed after 30 seconds and the app is running, the installer shows the backup location. Check the tray and microphone mute state. The release’s `SHA256SUMS.txt` lists all six downloads.

Update and restart confirmations default to **Cancel**. Press **Tab** to switch buttons and **Enter** or **Space** to activate the focused button. **Esc** and **Alt+F4** dismiss the dialog. **Alt+U** updates, **Alt+R** restarts from the balance error dialog, and **Alt+C** cancels or closes. **Ctrl+C** copies the dialog text.

To remove the app, turn off **Start at sign-in**, choose **Exit**, then remove the executable, its backup, and `bal.txt` if you no longer need the preferences. To move it, disable startup before moving the files and re-enable it from the new location.

## Development

See the [build guide](ui/README.md) for LLVM-MinGW builds, automated checks, screenshot generation, and release verification. The app is available under the [MIT license](LICENSE).
