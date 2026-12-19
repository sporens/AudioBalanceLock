using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Interop;

namespace AudioBalanceLock;

// Explicit, one-time Windows 11 taskbar action. Explorer owns the icon order.
internal static class TrayPlacement
{
    private const string Unavailable = "Stop recording and drag the microphone from hidden icons to the main taskbar if needed.";
    private const string Stopped = "Move stopped. You can drag the microphone next to the system controls.";

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    private static extern nint FindWindowW(string name, string? title);
    [DllImport("user32.dll")]
    private static extern nint GetForegroundWindow();
    [DllImport("user32.dll")]
    private static extern bool SetForegroundWindow(nint window);
    [DllImport("user32.dll")]
    private static extern bool GetLastInputInfo(ref LastInput info);

    [StructLayout(LayoutKind.Sequential)]
    private struct LastInput { public uint Size, Time; }

    private static uint? InputTime()
    {
        var info = new LastInput { Size = 8 };
        return GetLastInputInfo(ref info) ? info.Time : null;
    }

    // Perform all accessibility calls on an MTA thread. Only consider app
    // icons in the same row, never the overflow chevron or privacy button.
    private static (int Remaining, Rect Next) Inspect(nint bar, int x, int y, uint input)
    {
        var taskbar = AutomationElement.FromHandle(bar);
        var bounds = taskbar.Current.BoundingRectangle;
        if (!bounds.Contains(x, y) || bounds.Width <= bounds.Height) return (-1, default);
        var icons = taskbar.FindAll(TreeScope.Descendants, new OrCondition(
            new PropertyCondition(AutomationElement.AutomationIdProperty, "NotifyItemIcon"),
            new PropertyCondition(AutomationElement.ClassNameProperty, "SystemTray.NotifyIconView")));
        var visible = new List<AutomationElement>();
        var rectangles = new List<Rect>();
        foreach (AutomationElement icon in icons)
        {
            if (icon.Current.IsOffscreen) continue;
            visible.Add(icon);
            rectangles.Add(icon.Current.BoundingRectangle);
        }
        var (index, remaining, next) = Plan(bounds, rectangles, x, y);
        if (index < 0 || remaining == 0) return (remaining, next);
        var mic = visible[index];
        if (GetForegroundWindow() != bar || InputTime() != input) return (-1, default);
        if (!mic.Current.HasKeyboardFocus) mic.SetFocus();
        return mic.Current.HasKeyboardFocus ? (remaining, next) : (-1, default);
    }

    internal static (int Index, int Remaining, Rect Next) Plan(
        Rect bounds, IReadOnlyList<Rect> icons, int x, int y)
    {
        int index = -1, remaining = 0;
        Rect next = Rect.Empty;
        for (int i = 0; i < icons.Count; ++i)
        {
            var rect = icons[i];
            if (rect.IsEmpty || !bounds.Contains(rect) || y < rect.Top || y > rect.Bottom) continue;
            if (rect.Contains(x, y))
            {
                if (index >= 0) return (-1, -1, Rect.Empty);
                index = i;
            }
            else if (rect.Left > x)
            {
                ++remaining;
                if (rect.Left < next.Left) next = rect;
            }
        }
        return index < 0 ? (-1, -1, Rect.Empty) : (index, remaining, next);
    }

    internal static async Task<string> MoveAsync(Window settings)
    {
        int uid = NativeTray.RegisteredMicTrayId();
        if (uid == 0) return Unavailable;
        var owner = new WindowInteropHelper(settings).Handle;
        nint bar = FindWindowW("Shell_TrayWnd", null);
        if (bar == 0 || GetForegroundWindow() != owner) return Stopped;

        // Promotion is a one-time request. Give Explorer time to update the
        // taskbar before fetching coordinates, which may still point at overflow.
        bool promoted = await Task.Run(() => TrayPromotion.TryPromote(uid));
        if (promoted) await Task.Delay(350);
        if (!settings.IsVisible || GetForegroundWindow() != owner ||
            bar != FindWindowW("Shell_TrayWnd", null)) return Stopped;
        if (!NativeTray.MicTrayCenter(out int x, out int y)) return Unavailable;
        if (!SetForegroundWindow(bar)) return Stopped;
        try
        {
            int? expected = null;
            for (int step = 0; step <= 64; ++step)
            {
                if (!settings.IsVisible || GetForegroundWindow() != bar || InputTime() is not uint input)
                    return Stopped;
                var (remaining, next) = await Task.Run(() => Inspect(bar, x, y, input));
                if (!settings.IsVisible || GetForegroundWindow() != bar ||
                    !NativeTray.MicTrayCenter(out int cx, out int cy) || cx != x || cy != y)
                    return Stopped;
                if (expected.HasValue && remaining != expected) return Stopped;
                if (remaining < 0) return Unavailable;
                if (remaining == 0) return step == 0 && !promoted
                    ? "Microphone already in position." : "Microphone shown next to system controls.";
                if (remaining > 64 || !NativeTray.MoveMicRight(bar, x, y, input)) return Stopped;
                expected = remaining - 1;

                // Allow Explorer's reorder animation to finish before rechecking.
                await Task.Delay(250);
                if (!settings.IsVisible || !NativeTray.MicTrayCenter(out x, out y)
                    || !next.Contains(x, y)) return Stopped;
            }
            return Stopped;
        }
        catch (Exception ex) when (ex is InvalidOperationException or ElementNotAvailableException
                                   or COMException or ArgumentException or UnauthorizedAccessException
                                   or ElementNotEnabledException or System.TimeoutException)
        {
            return Stopped;
        }
        finally
        {
            if (settings.IsVisible && GetForegroundWindow() == bar) SetForegroundWindow(owner);
        }
    }
}
