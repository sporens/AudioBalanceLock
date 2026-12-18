# Audio Balance Lock

Audio Balance Lock is a Windows tray utility that keeps your preferred left/right audio balance on one output device. It gives you a slider in the system tray and reapplies the saved balance when Windows reports a volume change. It can also pan stereo apps as you move their windows across the desktop.

## Why use a balance lock?
This is what Windows does today.
<img width="870" height="720" alt="n2X34rqFpk" src="https://github.com/user-attachments/assets/6c724a18-3173-4eb8-8f16-1031a041cb5e" />

Windows lets you adjust individual channel levels, but its built-in volume controls have no option to lock a preferred left/right ratio. The master volume and channel levels are separate controls for each output device. Windows, other apps, and device software can update those levels, so a manual balance adjustment can drift or be reset. The behavior can vary with the output device and its driver. [Microsoft Core Audio endpoint volume documentation](https://learn.microsoft.com/en-us/windows/win32/api/endpointvolume/nn-endpointvolume-iaudioendpointvolume)

Audio Balance Lock saves your preferred ratio and listens for volume changes on the selected output. When the channel levels no longer match, it calculates them again using the current master volume. For example, a 1:2 left/right ratio gives channel settings of 40% and 80% at 80% master volume. At 30% master volume, the same ratio gives 15% and 30%. This lets you change the overall volume while keeping the same balance. [Microsoft Core Audio volume notifications](https://learn.microsoft.com/en-us/windows/win32/api/endpointvolume/nn-endpointvolume-iaudioendpointvolumecallback)

## Downloads and builds

Audio Balance Lock uses WPF and follows the Windows light or dark theme. Both the self-contained and compact editions are available for ARM64, x64, and 32-bit x86.

- For a published version, open [GitHub Releases](https://github.com/sporens/AudioBalanceLock/releases).
- For a recent build, open a successful run of [XAML Windows builds](https://github.com/sporens/AudioBalanceLock/actions/workflows/build-xaml.yml) and download the ZIP under **Artifacts**. Choose the package for your architecture. Each package contains the self-contained and compact executables plus SHA-256 checksums.
- The self-contained executable includes .NET. The compact executable requires the .NET 10 Desktop Runtime for the same architecture.

Versioned release builds check GitHub on normal startup. **Update and restart** installs a verified download for the same architecture and edition. The executable keeps its current name and location, and the update keeps the preceding executable as a `.previous` file. Close the prompt to continue using the current version.

The workflow runs for relevant changes pushed to main and for pull requests targeting main. You can also start it from **Actions → XAML Windows builds → Run workflow**. For local build commands and exact filenames, see the [build guide](ui/README.md).

## Screenshots

| Light theme · stereo output | Dark theme · rear speaker controls |
| --- | --- |
| <img src="docs/images/balance-light.png" width="360" alt="Audio Balance Lock in light mode with a centered-fill left and right balance slider"> | <img src="docs/images/balance-dark.png" width="360" alt="Audio Balance Lock in dark mode with white labels and separate front balance, rear balance, and front to rear fade sliders"> |

The screenshots show sample balance settings. Rear balance and fade appear only on supported outputs.

## Use Audio Balance Lock

1. Run `AudioBalanceLock.exe` from a folder you can write to.
2. Right-click the tray icon and choose **Set balance…**.
3. Select an output device with at least two channels. Move the slider to preview the balance, then click **Apply** to save it. **Cancel** restores the balance from before the preview at the current master volume.
4. Leave the app running to keep the balance locked. To launch it when you sign in, enable **Settings… → Application → Start at sign-in**.

Choose **Settings… → Application → Tray icons** to show **Speaker**, **Microphone**, or **Both**. Click the speaker with the balance slider to adjust audio balance. Click the microphone to toggle mute. Both icons appear by default. If you previously hid the balance icon, the app keeps just the microphone. If Windows puts an icon in overflow, drag it onto the taskbar near the speaker. Windows controls the exact position.

Click the microphone icon to mute or unmute the default Windows recording device. A solid red microphone means an app has an active capture session. A hollow microphone means idle. A solid gray microphone means activity is unknown. A white slash with a dark outline means muted. The app listens for Windows notifications about mute, capture sessions, and default microphone changes. It cannot detect requests denied before capture starts or capture on a different input. Right-click the icon to open the same menu. The first command reads **Mute microphone** or **Unmute microphone** depending on the current state. The command is disabled when the default microphone is unavailable.

**Global mute shortcut** is off by default. In **Settings… → Microphone**, choose **Set…** and save **Ctrl+Alt+M** or select another combination. Press the shortcut anywhere to toggle the default microphone while Audio Balance Lock is running. Choose **Change… → Turn off** to release it. If Windows rejects a new shortcut, the previous one stays active.

**Microphone mute lock** applies while Audio Balance Lock runs. With auto-mute off, the app starts with the first available default microphone’s mute state. A different default microphone inherits the current state, so switching while unmuted can unmute the new device.

Muting the default microphone in Windows or another app also locks it muted. If another app tries to unmute it, Audio Balance Lock reapplies mute when Windows reports the change. After restoring mute, the app asks whether you want to unmute. Repeated attempts within 15 seconds of each other share one prompt. Any apps listed are using the microphone. Windows may not identify which app changed mute. Use the tray controls or accept the unmute prompt to release the lock. A brief interval of audio may pass before Windows delivers the notification. The lock applies to the recording device, not an app’s internal mute button.

Right-click the tray icon and choose **Settings…** to change preferences. Changes take effect immediately. Press **Done** or **Esc** to close the dialog.

Under **Microphone**, **Auto-mute on startup and idle** mutes the default microphone as soon as you enable it, each time Audio Balance Lock starts, and when the last app stops capturing audio. This also applies during an active call. If no microphone is available at startup or when you enable the option, the app mutes the first default microphone that becomes available. You can still unmute manually while idle. Turning the option off leaves the current mute state unchanged. The option is off by default and saved in `bal.txt`.

Turn off **Settings… → Microphone → Show unmute prompts** to dismiss the current prompt and silence prompts for both new recordings and external unmute attempts. The mute lock and auto-mute setting stay in effect. You can unmute from the tray. Prompts are on by default.

When prompts are enabled and an app starts capturing audio on a muted, previously idle default microphone, Audio Balance Lock shows a prompt above other windows. It names the app that started capture when Windows can identify it. For web calls, the name may be the browser rather than the website. Choose **Unmute** to let all apps using that microphone hear you. **Keep muted**, Escape, or closing the prompt leaves it muted. The prompt closes when capture ends, the device changes, or you unmute through Audio Balance Lock.

**Experimental Windows 11 mode** — Right-click the tray icon and choose **Settings… → Microphone → Red mic overlay (experimental)**. Your existing setting carries over. During capture, Audio Balance Lock displays its solid red microphone over the matching Windows indicator and temporarily hides its own microphone tray icon. The speaker stays visible when selected. A slash indicates mute. Click the red icon to toggle mute. Right-click it for the full app menu. Choose **Microphone privacy settings** from the tray menu to go directly to the Windows microphone permissions page. The surrounding Windows button remains accessible.

This option is off by default. It uses Explorer’s accessibility information on English Windows taskbars. If the match is missing or ambiguous, or the button reports location or camera use, your selected tray icons stay visible. Windows can still show both icons. Turning the overlay off restores the original Windows appearance.

Choose **Restore balance** from the tray menu to reapply the saved ratio manually. In **Settings… → Audio balance**, you can toggle **Notify when balance is restored**. Choose **Exit** to stop the lock. To stop launching at sign-in, turn off **Start at sign-in** before removing or moving the executable.

The app listens for audio device changes and reconnects when the selected output becomes available. Microphone and playback monitoring use Windows notifications without periodic scans.

The app saves settings in `bal.txt` next to the executable. With **Windows default output** selected, the app follows changes to the default output.

Choose **About…** from the tray menu to see your app version, edition, architecture, and .NET runtime. The window links to the GitHub repository and lets you check for updates. Builds without in-app updates link directly to GitHub Releases.

### Balance audio by window position

Right-click the tray icon and enable **Settings… → Audio balance → Balance by window position**. This setting is off by default and applies to stereo audio sessions on the selected output.

Audio Balance Lock reads the display layout from Windows and uses the center of the primary display as the neutral point. Move a window to the left of that point and its sound shifts left. Move it to the right and its sound shifts right. For example, if your primary display is on the right, a window on the other display pans left. Changes to the primary display are picked up automatically.

Window panning layers on top of your saved output balance by reducing the app's opposite channel. At the neutral point, you hear the saved output balance with the app's original channel levels. Turning the feature off or exiting normally restores those levels.

To adjust the effect, exit the tray app and edit `windowPanStrength=75` in `bal.txt` next to the executable, then relaunch. The number is the maximum percentage reduction of the opposite channel. Use a whole number from `0` for no change to `100` to mute the opposite channel at the far edge. The default is `75`.

The feature follows one window per audio session. It can match hosted windows and audio helper processes to their app window. Windows that share a session also share its balance. Windows notifies the app when playback sessions start or stop. Audio Balance Lock watches window movement and creation only while this option is enabled.

### Popup controls

- Use `Win+B` and the arrow keys to reach the tray icon. Press `Enter` or `Space` to activate the selected icon, or `Shift+F10` to open the commands menu.
- Use `Tab` and `Shift+Tab` to move between controls and `Esc` to dismiss the popup. In the commands menu, you can also use the arrow keys. Sliders accept arrow keys for fine adjustments and `Home` or `End` for either limit.
- Drag a slider or scroll while hovering over it. Each wheel notch moves the slider by five points. The fill extends from center toward the selected side.
- Rear left/right balance and front/rear fade appear when the selected output reports a supported rear speaker pair. Stereo outputs show only channel balance.
- The popup stays on top. Clicking outside dismisses it and rolls back unapplied changes, just like **Cancel**.
- When notifications are enabled, **Balance restored** appears in the upper-right corner and dismisses itself after 3.5 seconds.

## Build from source

See the [build guide](ui/README.md) for the required tools, local build commands, and output paths.

## License

[MIT](LICENSE)
