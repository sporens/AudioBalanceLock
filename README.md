# Audio Balance Lock

Audio Balance Lock is a Windows tray utility that keeps your preferred left/right audio balance on one output device. It gives you a slider in the system tray and reapplies the saved balance when Windows reports a volume change.

## Use Audio Balance Lock

1. Run `AudioBalanceLock.exe` from a folder you can write to.
2. Click the tray icon, or right-click it and choose **Set Balance...**.
3. Select an output device with at least two channels. Move the slider to preview the balance, then click **Apply** to save it. **Cancel** restores the balance from before the preview at the current master volume.
4. Leave the app running to keep the balance locked. To launch it when you sign in, enable **Start at startup** in the tray menu.

Use **Restore Balance** to reapply the saved ratio manually. You can also toggle **Notify when balance is restored** or hide the tray icon. If you hide it, run the executable again to open the menu. Choose **Exit** to stop the lock. To stop launching at sign-in, turn off **Start at startup** before removing or moving the executable.

On `main`, the app scales the first two channels to the current Windows master volume using the saved left/right ratio. For example, a 1:2 ratio gives 40% left and 80% right at 80% master volume, then 15% left and 30% right at 30% master volume. The v1.0.0 release uses the earlier absolute channel level behavior. Builds with ratio locking are available under [GitHub Actions](https://github.com/sporens/AudioBalanceLock/actions/workflows/build.yml).

The app saves settings in `bal.txt` next to the executable. **Windows default output** selects the default device when the app opens that output. If you switch the Windows default while the app is running, reselect it in **Set Balance...** or restart the app.

## Build from source

Install Visual Studio or Visual Studio Build Tools with the Desktop development with C++ workload, Windows SDK, and the ARM64 C++ tools if targeting ARM64. Open the x64 Native Tools Command Prompt for x64, or the x64-to-ARM64 Cross Tools Command Prompt for ARM64, and run from the project directory.

```bat
if not exist build mkdir build
rc.exe /nologo /fo build\app.res app.rc
if errorlevel 1 exit /b 1
cl.exe /nologo /std:c++17 /EHsc /W4 /O2 /MT /GS /sdl /guard:cf /analyze /DNDEBUG /DUNICODE /D_UNICODE /DNOMINMAX /D_WIN32_WINNT=0x0A00 /Fobuild\main.obj /Febuild\AudioBalanceLock.exe main.cpp build\app.res /link /SUBSYSTEM:WINDOWS /MANIFEST:NO /DYNAMICBASE /HIGHENTROPYVA /NXCOMPAT /GUARD:CF ole32.lib shell32.lib uuid.lib comctl32.lib advapi32.lib user32.lib gdi32.lib
if errorlevel 1 exit /b 1
```

The executable is written to `build\AudioBalanceLock.exe`. MSVC links the C++ runtime statically and embeds the icon and application manifest from the resource file. GitHub Actions uses the preinstalled MSVC toolchain for x64 and ARM64, runs static analysis, and checks the executable architecture and security flags. Release assets are staged for security review.

## License

[MIT](LICENSE)
