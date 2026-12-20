# Windows microphone tray registration

The Windows call microphone and privacy indicator implement the same private WinRT interface, `IIconDataModel`. A compatible implementation would still need access to the running tray controller. I found no extension for individual icon providers or externally accessible reference to the live system stack in the paths examined.

## Evidence from the installed ARM64 build

I inspected the installed package manifest and disassembly with matching Microsoft public symbols. The registration analysis was static. The placement test below used a live Windows desktop and the standard notification area API.

| Component | File version | Public symbols |
| --- | --- | --- |
| SystemTray.dll | 2610.5000.200.0 | [SystemTray.pdb](https://msdl.microsoft.com/download/symbols/SystemTray.pdb/0CB9FF63B4A8468280E9A3CF824CAC561/SystemTray.pdb) |
| Taskbar.dll | 10.0.28000.3779 | [Taskbar.pdb](https://msdl.microsoft.com/download/symbols/Taskbar.pdb/BBDB84FE717AB5C6885111E0E634EF321/Taskbar.pdb) |

The installed manifest is at `C:\Windows\SystemApps\MicrosoftWindows.Client.Core_cw5n1h2txyewy\AppxManifest.xml`.

1. Lines 924–963 declare primary and secondary tray controllers under `com.microsoft.windows.extensions.xaml.systemtray` and a whole taskbar extension under `com.microsoft.windows.extensions.xaml.taskbar.extension`. The first category maps `WindowsUdk.UI.Shell.NotificationAreaControllerExtension` to `SystemTray.SystemTrayController` for the primary tray. The registration at line 1500 lists SystemTray.dll as an [in-process server](https://learn.microsoft.com/en-us/uwp/schemas/appxpackage/uapmanifestschema/element-f-inprocessserver).
2. In Taskbar.dll, `SystemTrayHost::TryLoadNotificationAreaFrameFromXamlExtension` calls `GetForCategory`, `GetFactoryFromExtension` and `CreateInstance`. This extension supplies a controller for the tray. I found no corresponding discovery loop for individual microphone providers in `InitializeMainStack`.
3. The `SystemTrayController` constructor takes a TaskbarModel, creates its own SystemTrayConfiguration and uses it to construct SystemTrayViewModel. A new controller would have separate state. A [WinRT activation factory](https://learn.microsoft.com/en-us/windows/win32/api/roapi/nf-roapi-rogetactivationfactory) alone gives no reference to the existing controller.
4. `InitializeMainStack` constructs `MicrophoneSystemTrayIconDataModel` and `PrivacySystemTrayIconDataModel` separately. For each, the observed code calls `TryMakeConfiguration` and `AppendIcon`. The privacy constructor accepts an IIconDataModel. Both OnMicIconDataModelChanged and OnCapabilityUsagechanged lead to UpdateUsageInfoAndRefreshIcon. The microphone model subscribes to capability usage and call state changes.
5. ISystemTrayController exposes Frame and View. INotificationAreaControllerExtension exposes View. The frame's GetStackViewModel calls TryLookupStack. IStackViewModel exposes the visual list and layout. The separate `IStackConfiguration` interface owns AppendIcon and InsertIconAt. I found no external getter for the live configuration. Inserting an entry would also leave Windows' existing privacy indicator in place.
6. ITaskbarModel3 and ITaskbarModel6 describe promoted and overflow application icon collections. ITaskbarModel5 exposes MoveNotificationAreaIcon. The inspected ITaskbarModel interfaces through version 8 do not expose a method accepting an IIconDataModel for the system controls. The ordinary [Win32 notification area API](https://learn.microsoft.com/en-us/windows/desktop/shell/taskbar) registers application icons.

## Live Windows 11 placement test

I ran a temporary ARM64 test process on Windows 11 build 28000 with the app's tray registration, positioning and overlay code. The primary display was 2560 × 1440 at 96 DPI. The process used a brief default-input WASAPI session without reading audio samples. It supplied the app's capture transitions directly, leaving production mute enforcement disabled.

Promotion alone put the test microphone at x = 2334. **Show mic next to system controls** moved the microphone one place right to x = 2366. Explorer remembered that order across test runs. The Windows privacy button was a `SystemTray.AccentText` element.

| Phase | Left, top | Width × height | Visible button |
| --- | --- | --- | --- |
| Idle before capture | 2350, 1392 | 32 × 48 | App |
| Active capture | 2350, 1392 | 32 × 48 | Windows with active overlay |
| 1.2 seconds after stopping | 2350, 1392 | 32 × 48 | Windows with idle overlay |
| Windows indicator removed | 2350, 1392 | 32 × 48 | App |

Before the handoff fix, the app showed its own button at x = 2334 while Windows still occupied x = 2366 after capture ended. The revised code keeps the app registration hidden using `NIS_HIDDEN`, changes the overlay to idle, and restores the app button when the Windows indicator disappears. This needs no fixed offset, polling timer or private registration API.

These measurements cover stable positions during an ordinary microphone session. They do not rule out transient animation frames. Repeat at other display scales and during a Teams call. Check that a shared camera or location indicator stays accessible and that a manually moved app icon keeps its new position.

## Teams and privacy handoff

Windows can replace the privacy button with a call button in the same rectangle, or expose two distinct microphone controls. The app evaluates each kind separately. It prefers the call control for overlapping rectangles and preserves separate hit targets for adjacent buttons. A camera or location label disqualifies that control. The app does not change the call application's own mute state.

During call setup the watcher rechecks the taskbar after 100, 350 and 900 ms in succession. A change in which buttons are present restarts that sequence so the second control can appear without another layout event. A lost subscription also triggers recovery. Once the layout settles the watcher waits for events. Nested glyphs count as part of the same button, and adjacent buttons can overlap by one physical pixel due to display scaling.

The Windows view tests use synthetic button coordinates and real offscreen WPF windows. They check one shared slot, two adjacent slots, duplicate and ambiguous controls, the call-to-privacy handoff, and left and right mouse events on both overlays. The live position measurements above were made with the single-button handoff before adding the second window. A live Teams call has not been tested.
