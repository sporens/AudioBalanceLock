# Audio Balance Lock

Audio Balance Lock is a Windows tray utility that keeps your preferred left/right audio balance on one output device. It gives you a slider in the system tray and reapplies your saved channel levels when Windows reports a volume change.

## Use Audio Balance Lock

1. Run `AudioBalanceLock.exe` from a folder you can write to.
2. Click the tray icon, or right-click it and choose **Set Balance...**.
3. Select an output device with at least two channels. Move the slider to preview the balance, then click **Apply** to save it. **Cancel** restores the levels from before the preview.
4. Leave the app running to keep the balance locked. To launch it when you sign in, enable **Start at startup** in the tray menu.

Use **Restore Balance** to reapply the saved levels manually. You can also toggle **Notify when balance is restored** or hide the tray icon. If you hide it, run the executable again to open the menu. Choose **Exit** to stop the lock. To stop launching at sign-in, turn off **Start at startup** before removing or moving the executable.

The app saves settings in `bal.txt` next to the executable. It locks the first two channel levels at their saved values, so changing the Windows volume can trigger a restore. **Windows default output** selects the default device when the app opens that output. If you switch the Windows default while the app is running, reselect it in **Set Balance...** or restart the app.

## Build from source

Use PowerShell on Windows with LLVM-MinGW installed. Set `$toolchain` to the root of your LLVM-MinGW installation and run the following from the project directory. Use `aarch64` for ARM64 or `x86_64` for x64.

```powershell
$toolchain = 'C:\path\to\llvm-mingw'
$target = 'aarch64'
$bin = Join-Path $toolchain 'bin'
New-Item -ItemType Directory -Force build | Out-Null

& "$bin\llvm-rc.exe" /FO build\app.res app.rc
if ($LASTEXITCODE -ne 0) { throw 'Resource compilation failed.' }

& "$bin\$target-w64-mingw32-clang++.exe" -std=c++17 -Wall -Wextra -DUNICODE -D_UNICODE `
    -mwindows -static -Os -DNDEBUG -s main.cpp build\app.res `
    -o build\AudioBalanceLock.exe -lole32 -lshell32 -luuid -lcomctl32 -ladvapi32
if ($LASTEXITCODE -ne 0) { throw 'Build failed.' }
```

The executable is written to `build\AudioBalanceLock.exe`. The build embeds the icon and application manifest.

## License

[MIT](LICENSE)
