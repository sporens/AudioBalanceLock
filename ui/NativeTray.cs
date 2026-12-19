using System.Runtime.InteropServices;

[assembly: DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]

namespace AudioBalanceLock;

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

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate void PlaybackCallback(int steps);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate void WarningCallback([MarshalAs(UnmanagedType.LPWStr)] string heading,
        [MarshalAs(UnmanagedType.LPWStr)] string message, bool urgent);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int RunBalanceTray(bool startup, ShowPopupCallback show,
        AppCallback run, AppCallback shutdown, ShowNoticeCallback showNotice, ShowPopupCallback showMenu,
        ShowMoveNoticeCallback showMoveNotice, AppCallback micChanged, WarningCallback showWarning, AppCallback placeIcons,
        PlaybackCallback playback);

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

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern bool TrayIconCenter(int uid, out int x, out int y);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern bool MoveTrayIconRight(int uid, nint bar, int x, int y, uint lastInput);

    // Borrowed on the tray thread. The native tray owns the icon.
    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern nint CurrentMicIcon();

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int MicOverlayState(); // -1 unavailable, bit 0 muted, bit 1 capturing

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern bool SetMicDecorated(bool decorated);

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
    internal static extern bool RefreshBalanceDevices(int selected);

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

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern bool IsBalanceTrayIconPoint(int x, int y);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void FocusTrayIcon();

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void PositionBalancePopup(nint window, int x, int y);
}
