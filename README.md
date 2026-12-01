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
