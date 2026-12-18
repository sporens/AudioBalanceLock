using System.Runtime.InteropServices;

[assembly: DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]

namespace AudioBalanceLock;

// Keep these values aligned with the native tray contract in native/main.cpp.
internal enum ApplyBalanceResult
{
    Success,
    DeviceUnavailable,
    SaveFailed
}

[System.Flags]
internal enum TrayOptions : uint
{
    MicrophoneIcon = 1,
    Notify = 2,
    Startup = 4,
    PanWindows = 8,
    MicRing = 16,
    AutoMute = 32,
    SpeakerIcon = 64,
    UnmutePrompts = 128
}

internal enum ShortcutResult { Success, Unavailable, SaveFailed }

internal enum TrayCommand : uint
{
    Restore = 1,
    Configure = 2,
    Exit = 4,
    SelectSpeaker = 5,
    ToggleNotifications = 6,
    ToggleStartup = 7,
    ToggleWindowBalance = 8,
    ToggleMicMute = 9,
    ToggleMicRing = 10,
    ToggleAutoMute = 11,
    SelectMicrophone = 12,
    SelectBoth = 13,
    ToggleUnmutePrompts = 14
}

internal static class NativeTray
{
    private const string Library = "AudioBalanceNative.dll";

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate void ShowPopupCallback(nint owner, int x, int y);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate void ShowNoticeCallback(nint owner);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate void ShowMoveNoticeCallback(nint owner,
        [MarshalAs(UnmanagedType.LPWStr)] string title, int pan);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate void AppCallback();

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int RunBalanceTray(bool startup, ShowPopupCallback show,
        AppCallback run, AppCallback shutdown, ShowNoticeCallback showNotice, ShowPopupCallback showMenu,
        ShowMoveNoticeCallback showMoveNotice, AppCallback micChanged);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern TrayOptions GetTrayOptions();

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern bool GetMuteShortcut(out uint modifiers, out uint key);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern ShortcutResult SetMuteShortcut(uint modifiers, uint key);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern uint PendingMicPrompt();

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int MicPromptProcesses(uint token, [Out] uint[] ids, int capacity);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void AcceptMicPrompt(uint token);

    // Borrowed on the tray thread. The native tray owns the icon.
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern nint CurrentMicIcon();

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int ActiveMicMute();

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void SetMicDecorated(bool decorated);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void MicRingClick(bool menu, int x, int y);

    // Returns -1 when there is no active default microphone, otherwise 0 (unmuted) or 1 (muted).
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int GetMicMute();

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void ExecuteTrayCommand(nint owner, TrayCommand command, int x, int y);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int BeginBalanceEdit();

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int BalanceDeviceCount();

    // The returned string belongs to the native list and is valid until EndBalanceEdit.
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern nint BalanceDeviceName(int index);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern bool ReadBalanceDevice(int index, out int position, out int rearBalance, out int fade);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void PreviewBalanceDevice(int index, int position, int rearBalance, int fade);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern ApplyBalanceResult ApplyBalanceDevice(nint owner, int index, int position,
        int rearBalance, int fade);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void EndBalanceEdit();

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl, CharSet = CharSet.Unicode, ExactSpelling = true)]
    internal static extern bool ConfirmAction(nint owner, string instruction, string details, string action, bool warning);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern bool IsBalanceTrayIconPoint(int x, int y);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void FocusTrayIcon();

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void PositionBalancePopup(nint window, int x, int y);
}
