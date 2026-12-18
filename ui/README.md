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

## Check window panning

On Windows, play stereo audio in an app with a visible window and enable **Balance by window position** under **Settings… → Audio balance**. Move the window to either side of the primary display's center and listen for the shift. Change the primary display in Windows Settings and check that the neutral point follows it. Turn the setting off and confirm that playback returns to its previous balance.

## Accessibility requirements

Verify these behaviors on Windows for changes to the tray or balance controls.

- **Settings.** Switch between Speaker, Microphone, and Both. Confirm the selected icons appear, including after restarting Explorer. Confirm the left click opens balance controls for Speaker and toggles mute for Microphone. Check the selection after restarting. Toggle notifications with Space, close with Escape, and reopen to verify the saved setting. Restore the original setting.
- **Global shortcut.** Set a free shortcut, restart, and test with another window focused. Holding the key should toggle mute once. Try a shortcut reserved by another app and check the old binding still works. Turn it off and confirm the combination is free.
- **Keyboard.** Open the balance panel and commands from the notification area without a mouse. Reach every enabled control with Tab, activate commands with Enter or Space, and dismiss a popup with Escape. Applying or canceling a balance edit should return focus to the tray icon when it is visible.
- **Screen readers.** With Narrator, verify that controls expose their purpose, sliders expose their values and direction, and tray settings announce their on or off state. Tray commands should expose the UI Automation Invoke pattern.
- **Status messages.** Trigger an unavailable-output message, a balance restore, and an applied window pan. Verify that the messages are announced without moving focus and that actionable errors stay visible in the balance panel.
- **Visual access.** Check light, dark, and Windows contrast themes at 100% and 200% display scaling. Verify that keyboard focus, slider values, and setting states are visible and text remains readable.

Use Narrator and [Accessibility Insights for Windows](https://accessibilityinsights.io/docs/windows/overview/) to check the keyboard workflow and UI Automation properties.
