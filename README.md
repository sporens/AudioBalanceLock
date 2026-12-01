# Audio Balance Lock

Audio Balance Lock is a Windows tray utility that keeps your preferred left/right audio balance on one output device. It gives you a slider in the system tray and reapplies the saved balance when Windows reports a volume change.

## Why use a balance lock?

Windows lets you adjust individual channel levels, but its built-in volume controls have no option to lock a preferred left/right ratio. The master volume and channel levels are separate controls for each output device. Windows, other apps, and device software can update those levels, so a manual balance adjustment can drift or be reset. The behavior can vary with the output device and its driver. [Microsoft Core Audio endpoint volume documentation](https://learn.microsoft.com/en-us/windows/win32/api/endpointvolume/nn-endpointvolume-iaudioendpointvolume)

Audio Balance Lock saves your preferred ratio and listens for volume changes on the selected output. When the channel levels no longer match, it calculates them again using the current master volume. For example, a 1:2 left/right ratio gives channel settings of 40% and 80% at 80% master volume. At 30% master volume, the same ratio gives 15% and 30%. This lets you change the overall volume while keeping the same balance. [Microsoft Core Audio volume notifications](https://learn.microsoft.com/en-us/windows/win32/api/endpointvolume/nn-endpointvolume-iaudioendpointvolumecallback)

## Choose an edition

- **XAML desktop edition** uses the Windows Fluent theme and follows the system light or dark setting. It is available as a single-file build for ARM64, x64, and 32-bit x86. The self-contained build includes .NET. The compact build requires the .NET 10 Desktop Runtime for the same architecture. See the [XAML build instructions](ui/README.md).
- **Native Win32 edition** is built by the existing GitHub Actions workflow for x64 and ARM64. See the [native build instructions](#build-the-native-win32-edition).

## Downloads and automated builds

- For a published version, open [GitHub Releases](https://github.com/sporens/AudioBalanceLock/releases).
- For a recent build, open a successful GitHub Actions run and download the ZIP under **Artifacts**.

| Workflow | Windows targets | Artifacts |
| --- | --- | --- |
| [XAML Windows builds](https://github.com/sporens/AudioBalanceLock/actions/workflows/build-xaml.yml) | ARM64, x64, 32-bit x86 | `AudioBalanceLock-XAML-<arch>` includes the self-contained and compact executables plus `SHA256SUMS.txt`. |
| [Windows build](https://github.com/sporens/AudioBalanceLock/actions/workflows/build.yml) | ARM64, x64 | `AudioBalanceLock-<arch>` includes the native Win32 executable. |

The XAML workflow runs for relevant changes pushed to `main` and pull requests targeting `main`. You can also start it from **Actions → XAML Windows builds → Run workflow**. For local builds and exact filenames, see the [XAML build guide](ui/README.md).

## Screenshots

| Light theme · stereo output | Dark theme · rear speaker controls |
| --- | --- |
| <img src="docs/images/balance-light.png" width="360" alt="Audio Balance Lock in light mode with a centered-fill left and right balance slider"> | <img src="docs/images/balance-dark.png" width="360" alt="Audio Balance Lock in dark mode with white labels and separate front balance, rear balance, and front to rear fade sliders"> |

The screenshots show sample balance settings. Rear balance and fade appear only on supported outputs.

## Use Audio Balance Lock

1. Run `AudioBalanceLock.exe` from a folder you can write to.
2. Click the tray icon, or right-click it and choose **Set Balance...**.
3. Select an output device with at least two channels. Move the slider to preview the balance, then click **Apply** to save it. **Cancel** restores the balance from before the preview at the current master volume.
4. Leave the app running to keep the balance locked. To launch it when you sign in, enable **Start at startup** in the tray menu.

Use **Restore Balance** to reapply the saved ratio manually. You can also toggle **Notify when balance is restored** or hide the tray icon. If you hide it, run the executable again to open the menu. Choose **Exit** to stop the lock. To stop launching at sign-in, turn off **Start at startup** before removing or moving the executable.

The app saves settings in `bal.txt` next to the executable. With **Windows default output** selected, the XAML edition follows changes to the default output. In the native Win32 edition, reselect the output or restart the app after changing the Windows default.

### XAML controls

- Drag a slider or scroll while hovering over it. Each wheel notch moves the slider by five points. The fill extends from center toward the selected side.
- Rear left/right balance and front/rear fade appear when the selected output reports a supported rear speaker pair. Stereo outputs show only channel balance.
- The popup stays on top. Clicking outside dismisses it and rolls back unapplied changes, just like **Cancel**.
- When notifications are enabled, **Balance restored** appears in the upper-right corner and dismisses itself after 3.5 seconds.

## Build the native Win32 edition

Install Visual Studio or Visual Studio Build Tools with the Desktop development with C++ workload, Windows SDK, and the ARM64 C++ tools if targeting ARM64. Open the x64 Native Tools Command Prompt for x64, or the x64-to-ARM64 Cross Tools Command Prompt for ARM64, and run from the project directory.

```bat
if not exist build mkdir build
rc.exe /nologo /fo build\app.res app.rc
if errorlevel 1 exit /b 1
cl.exe /nologo /std:c++17 /EHsc /W4 /O2 /MT /GS /sdl /guard:cf /analyze /DNDEBUG /DUNICODE /D_UNICODE /DNOMINMAX /D_WIN32_WINNT=0x0A00 /Fobuild\main.obj /Febuild\AudioBalanceLock.exe main.cpp build\app.res /link /SUBSYSTEM:WINDOWS /MANIFEST:NO /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /GUARD:CF ole32.lib shell32.lib uuid.lib comctl32.lib advapi32.lib user32.lib gdi32.lib
if errorlevel 1 exit /b 1
```

The executable is written to `build\AudioBalanceLock.exe`. MSVC links the C++ runtime statically and embeds the icon and application manifest from the resource file. [GitHub Actions](https://github.com/sporens/AudioBalanceLock/actions/workflows/build.yml) uses the preinstalled MSVC toolchain for x64 and ARM64, runs static analysis, and checks the executable architecture and security flags. Release assets are staged for security review.

## License

[MIT](LICENSE)
