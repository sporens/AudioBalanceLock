using System.Runtime.InteropServices;

[assembly: DefaultDllImportSearchPaths(DllImportSearchPath.AssemblyDirectory | DllImportSearchPath.System32)]

namespace AudioBalanceLock;

internal enum ApplyBalanceResult
{
    Success,
    DeviceUnavailable,
    SaveFailed
}

internal static class NativeTray
{
    private const string Library = "AudioBalanceNative.dll";

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate void ShowBalanceCallback(nint owner, int x, int y);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate void ShowNoticeCallback(nint owner);

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    internal delegate void AppCallback();

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int RunBalanceTray(bool startup, ShowBalanceCallback show,
        AppCallback run, AppCallback shutdown, ShowNoticeCallback showNotice);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int BeginBalanceEdit();

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int BalanceDeviceCount();

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern nint BalanceDeviceName(int index);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern int SavedBalancePosition();

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern bool ReadBalanceDevice(int index, out int position);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void PreviewBalanceDevice(int index, int position);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern ApplyBalanceResult ApplyBalanceDevice(nint owner, int index, int position);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void EndBalanceEdit();

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern bool IsBalanceTrayIconPoint(int x, int y);

    [DllImport(Library, CallingConvention = CallingConvention.Cdecl)]
    internal static extern void PositionBalancePopup(nint window, int x, int y);
}
