# Build Audio Balance Lock

Audio Balance Lock uses WPF on .NET 10 and the Windows Fluent theme. Both build formats produce one executable.

| Windows target | Architecture flag | Self-contained artifact file | Compact artifact file |
| --- | --- | --- | --- |
| Windows on ARM | `arm64` | `AudioBalanceLock-arm64.exe` | `AudioBalanceLock-arm64-Compact.exe` |
| 64-bit Intel or AMD Windows | `x64` | `AudioBalanceLock-x64.exe` | `AudioBalanceLock-x64-Compact.exe` |
| 32-bit x86 Windows | `x86` | `AudioBalanceLock-x86.exe` | `AudioBalanceLock-x86-Compact.exe` |

The self-contained build includes the .NET runtime. The compact build requires the **.NET 10 Desktop Runtime** for the architecture of the executable.

## Build with GitHub Actions

Open a successful **XAML Windows builds** run and select `AudioBalanceLock-XAML-arm64`, `AudioBalanceLock-XAML-x64`, or `AudioBalanceLock-XAML-x86` under **Artifacts**. Each ZIP contains both executables for that architecture and a `SHA256SUMS.txt` file. The workflow verifies that each build produces one executable for the intended Windows architecture. [XAML Windows builds](https://github.com/sporens/AudioBalanceLock/actions/workflows/build-xaml.yml)

The workflow runs when relevant build inputs change on `main` or in a pull request targeting `main`. To build on demand, choose **Run workflow** on the workflow page. Workflow artifacts are build outputs. For published downloads, use [GitHub Releases](https://github.com/sporens/AudioBalanceLock/releases).

## Build locally

Install the .NET 10 SDK and download the LLVM-MinGW UCRT archive for your build machine. From the repository root, pass the extracted toolchain's `bin` directory to the script. [LLVM-MinGW release used by CI](https://github.com/mstorsjo/llvm-mingw/releases/tag/20261117)

```powershell
$toolchain = 'C:\tools\llvm-mingw\bin'
.\ui\build.ps1 -Architecture x86 -ToolchainDirectory $toolchain
.\ui\build.ps1 -Architecture x86 -FrameworkDependent -ToolchainDirectory $toolchain
```

The first command writes `releases\xaml-single-x86\AudioBalanceLock.exe`. The second writes `releases\xaml-compact-x86\AudioBalanceLock.exe`. Replace `x86` with `x64` or `arm64` to target another architecture. Pass `-OutputDirectory` to choose a different destination.

The tray's native Windows library is bundled into the executable. Run the executable from the output directory for the architecture and edition you chose.

To prepare an official release, build a `vMAJOR.MINOR.PATCH` tag. The workflow embeds that version and the edition in each executable. Attach the six named executables and a single `SHA256SUMS.txt` that combines all three checksum files to the matching GitHub Release. Local builds can use `-ReleaseVersion MAJOR.MINOR.PATCH` to opt in to startup update checks.

The updater lives in `ui/Updates`. To omit it, pass `-DisableReleaseUpdates` to `build.ps1` or set `EnableReleaseUpdates=false` when publishing with MSBuild. The project also builds if the entire `ui/Updates` directory is removed.

## Automated checks

From the repository root on x64 Windows, run the same checks as the x64 GitHub Actions job with the .NET 10 SDK and LLVM-MinGW.

```powershell
.\tests\run.ps1 -ToolchainDirectory $toolchain
```

- The native microphone tests use simulated inputs to check mixed mute states, hot-plugging, reconnects, external unmute attempts, failed writes and unknown status. The builds also check the glow visibility and gradient.
- The native settings test uses a temporary directory. It exercises legacy files, missing and malformed options, round trips, and a failed save while the file is locked.
- The WPF test project links the application views and substitutes sample devices and preferences. It opens the views off-screen in light and dark mode. It checks tray commands, setting changes, shortcut conflicts, stereo and rear controls, and the two prompt messages.
- Offline updater checks cover version and edition matching, SHA-256 comparison, Windows file sharing during launch verification, and replacement after a temporary lock. They do not install a release or contact GitHub.
- All three native builds compile assertions for microphone state transitions, stale unmute requests, prompt timing, and hotkey validation.

### Refresh screenshots

Download the **Windows-screenshots** artifact from the x64 job or run the following from the repository root on Windows. Use a desktop with enough vertical space to show the entire Settings dialog. The output replaces the eight README images.

```powershell
dotnet run --project tests/Views -c Release -- docs/images
```

The renderer saves the WPF client area at twice its logical size. Sample data keeps real device names, process names, and account details out of the images. Check the PNGs for clipping and review the diff before committing them. Without the output directory argument, the same command runs the checks without writing images.

## Before publishing

1. Confirm the tag points at the intended commit. Check the x64 regression step and each architecture’s two build results. Use the tag artifacts for release downloads so the updater sees the correct version.
2. Verify each file against the artifact’s checksums. Keep the six original filenames and combine the three manifests into one ASCII `SHA256SUMS.txt` with one line per executable.
3. Test a copy in a writable folder with a disposable configuration. Confirm that both editions open, then check the interactions below. Use a dedicated test microphone and avoid live calls.
4. Exercise an update from the previous release in a test installation. Confirm the edition and architecture match, the process restarts, preferences survive, and a `.previous` backup remains. Test recovery with a corrupt staged download in an isolated environment.
5. Verify that the published release contains all seven assets and that their digests match the local files. Keep the previous release available until the new one passes verification.

### Microphone checks on Windows

- Use a fresh folder to check **Mute all microphones** starts enabled. Upgrade a previous configuration and confirm the switch stays off. Toggle and restart in both modes.
- With all inputs selected, mute one input before launching. Mute the group, connect a live headset and reconnect it. Confirm all inputs are muted in Windows. Unmute and verify the independently muted input stays muted. Try an external unmute while locked.
- Record from two devices at once. With auto-mute enabled, stopping only one session should leave the other live. Stop the second to engage mute.
- Enable **Red glow during muted recording**. Verify every display has a click-through red glow along the bottom during active muted capture. Check that the glow fades upwards and the top and sides have no border. Check that idle, unmute, unknown status and disabling the setting each remove the glow. Change the monitor layout during capture.
- During muted capture, click the desktop and open and dismiss Start on each monitor. Check that the glow stays above the primary and secondary taskbars, the taskbar buttons still respond, and the glow never takes focus. Repeat after unmuting and muting again.
- Turn off **Mute all microphones** before testing default device changes.
- Start with auto-mute off and check both initial mute states. Switch between two default inputs in each state. Verify a muted target always mutes the new input. With the lock released, switch to a muted input and then a live one. Each should keep its own state during idle and active capture, including when recording starts after the switch. Verify explicit unmute still works while idle. Verify a delayed unmute request for a previous input cannot unmute a newly connected device.
- Mute the default recording device in Windows. Try to unmute externally and check that the app reapplies mute. Repeated attempts should not flood the desktop. Check the actual device state in Windows, including when a physical switch is engaged.
- Start capture while muted. Check that **Keep muted** is the default, **Unmute** only applies to the same capture, and disconnecting the device dismisses the prompt. Disable prompts while one is open and confirm protection continues.
- Enable auto-mute while recording, unmute through the app, then stop capture. Check that mute returns. Repeat startup without an input, then connect one.
- Check that a monitoring failure clears stale microphone status and warns the user. Test sleep and resume and restarting Explorer. Confirm the optional overlay leaves shared camera and location indicators alone.

## Check window panning

On Windows, play stereo audio in an app with a visible window and enable **Balance by window position** under **Settings… → Audio balance**. Move the window to either side of the primary display's center and listen for the shift. Change the primary display in Windows Settings and check that the neutral point follows it. Turn the setting off and confirm that playback returns to its previous balance.

## Accessibility requirements

Verify these behaviors on Windows for changes to the tray or balance controls.

- **Settings.** Switch between Balance, Microphone, and Both. Confirm the selected icons appear, including after restarting Explorer. Confirm the left click opens balance controls for Balance and toggles mute for Microphone. Check the selection after restarting. Toggle notifications with Space, close with Escape, and reopen to verify the saved setting. Restore the original setting.
- **Tray placement.** On Windows 11, start with both icons in overflow. Confirm that Balance appears immediately left of Microphone and Microphone sits next to the system controls. Check upgrades with only the microphone placement flag saved. Drag either icon elsewhere and restart to verify placement persists. Switch from each single icon back to Both to retry placement. Switch apps during a move and check that it stops.
- **Active output.** Route playback to a non-default output. Confirm that Automatic follows it in the open dialog and tray tooltip, then returns to the default when the session ends. Play on two devices and switch foreground apps. Apply different balances and verify both survive a restart. Confirm that a pinned output stays selected.
- **Balance wheel.** With the panel closed, check five-point steps on the active output and persistence across restart. With the panel open, confirm that scrolling previews changes and Cancel restores the original balance. Switch playback during a preview and confirm the old values are discarded.
- **Global shortcut.** Set a free shortcut, restart, and test with another window focused. Holding the key should toggle mute once. Try a shortcut reserved by another app and check the old binding still works. Turn it off and confirm the combination is free.
- **Keyboard.** Open the balance panel and commands from the notification area without a mouse. Reach every enabled control with Tab, activate commands with Enter or Space, and dismiss a popup with Escape. Applying or canceling a balance edit should return focus to the tray icon when it is visible.
- **Screen readers.** With Narrator, verify that controls expose their purpose, sliders expose their values and direction, and tray settings announce their on or off state. Tray commands should expose the UI Automation Invoke pattern.
- **Status messages.** Trigger an unavailable-output message, a balance restore, and an applied window pan. Verify that the messages are announced without moving focus and that actionable errors stay visible in the balance panel.
- **Visual access.** Check light, dark, and Windows contrast themes at 100% and 200% display scaling. Verify that keyboard focus, slider values, and setting states are visible and text remains readable.

Use Narrator and [Accessibility Insights for Windows](https://accessibilityinsights.io/docs/windows/overview/) to check the keyboard workflow and UI Automation properties.
