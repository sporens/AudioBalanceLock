using System;
using System.Diagnostics;
using System.Runtime.InteropServices;

namespace AudioBalanceLock;

internal sealed class OutsideClickMonitor : IDisposable
{
    private const int LowLevelMouseHook = 14;
    private const uint LeftButtonDown = 0x0201;
    private const uint RightButtonDown = 0x0204;
    private const uint MiddleButtonDown = 0x0207;
    private const uint ExtraButtonDown = 0x020B;
    private const uint RootWindow = 2;

    private readonly Action<nint, int, int, bool> onClick;
    private readonly HookCallback callback;
    private nint hook;

    internal OutsideClickMonitor(Action<nint, int, int, bool> onClick)
    {
        this.onClick = onClick;
        callback = HandleMouse;
        hook = SetWindowsHookExW(LowLevelMouseHook, callback, GetModuleHandleW(null), 0);
    }

    internal bool IsInstalled => hook != 0;

    public void Dispose()
    {
        if (hook == 0) return;
        UnhookWindowsHookEx(hook);
        hook = 0;
    }

    private nint HandleMouse(int code, nuint message, nint data)
    {
        if (code == 0 && message is LeftButtonDown or RightButtonDown or MiddleButtonDown or ExtraButtonDown)
        {
            // An exception must never escape a Win32 hook callback.
            try
            {
                // The first field of MSLLHOOKSTRUCT is a screen-coordinate POINT.
                var point = Marshal.PtrToStructure<ScreenPoint>(data);
                nint window = GetAncestor(WindowFromPoint(point), RootWindow);
                onClick(window, point.X, point.Y, message == LeftButtonDown);
            }
            catch (Exception error)
            {
                Debug.WriteLine(error);
            }
        }

        return CallNextHookEx(0, code, message, data);
    }

    [StructLayout(LayoutKind.Sequential)]
    private struct ScreenPoint
    {
        internal int X;
        internal int Y;
    }

    [UnmanagedFunctionPointer(CallingConvention.Winapi)]
    private delegate nint HookCallback(int code, nuint message, nint data);

    [DllImport("kernel32.dll", ExactSpelling = true, CharSet = CharSet.Unicode)]
    private static extern nint GetModuleHandleW(string? moduleName);

    [DllImport("user32.dll", ExactSpelling = true)]
    private static extern nint SetWindowsHookExW(int id, HookCallback callback, nint module, uint threadId);

    [DllImport("user32.dll", ExactSpelling = true)]
    private static extern bool UnhookWindowsHookEx(nint hook);

    [DllImport("user32.dll", ExactSpelling = true)]
    private static extern nint CallNextHookEx(nint hook, int code, nuint message, nint data);

    [DllImport("user32.dll", ExactSpelling = true)]
    private static extern nint WindowFromPoint(ScreenPoint point);

    [DllImport("user32.dll", ExactSpelling = true)]
    private static extern nint GetAncestor(nint window, uint flags);
}
