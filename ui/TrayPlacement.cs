using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Automation;
using System.Diagnostics;

namespace AudioBalanceLock;

// One-time Windows 11 taskbar action. Explorer owns the icon order.
internal static class TrayPlacement
{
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
    private static (int Remaining, Rect Next) Inspect(nint bar, int x, int y, uint? input)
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
        if (index < 0 || remaining == 0 || input == null) return (remaining, next);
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

    private static int attempt;

    internal static async void OnFirstDisplay()
    {
        if (!OperatingSystem.IsWindowsVersionAtLeast(10, 0, 22000)) return;
        try
        {
            await PlaceAsync(++attempt);
        }
        catch (Exception error)
        {
            // Explorer can disappear between any two UI Automation calls.
            Trace.TraceWarning("Microphone placement unavailable: {0}", error);
        }
    }

    private static async Task PlaceAsync(int currentAttempt)
    {
        var dispatcher = Application.Current.Dispatcher;
        int uid = NativeTray.RegisteredMicTrayId();
        nint bar = FindWindowW("Shell_TrayWnd", null);
        nint owner = GetForegroundWindow();
        uint? input = InputTime();
        if (uid == 0 || bar == 0) return;

        bool Available() => currentAttempt == attempt && !dispatcher.HasShutdownStarted && bar == FindWindowW("Shell_TrayWnd", null)
            && NativeTray.RegisteredMicTrayId() == uid;

        // Give Explorer time to create the entry and settle any overflow animation.
        await Task.Delay(250);
        if (!Available()) return;
        if (await Task.Run(() => TrayPromotion.TryPromote(uid))) await Task.Delay(350);
        if (!Available() || owner == 0 || input == null || !NativeTray.MicTrayCenter(out int x, out int y)) return;

        // Avoid taking focus at all when the icon is already next to system controls.
        var plan = await Task.Run(() => Inspect(bar, x, y, null));
        if (plan.Remaining is <= 0 or > 64 || !Available() || GetForegroundWindow() != owner ||
            InputTime() != input || !SetForegroundWindow(bar)) return;
        try
        {
            for (int expected = plan.Remaining; expected > 0; --expected)
            {
                if (!Available() || GetForegroundWindow() != bar || InputTime() != input) return;
                var (remaining, next) = await Task.Run(() => Inspect(bar, x, y, input));
                if (!Available() || remaining != expected || !NativeTray.MoveMicRight(bar, x, y, input.Value)) return;
                input = InputTime();
                if (input == null) return;
                await Task.Delay(250);
                if (!Available() || !NativeTray.MicTrayCenter(out x, out y) || !next.Contains(x, y)) return;
            }
        }
        finally
        {
            if (owner != bar && GetForegroundWindow() == bar && InputTime() == input) SetForegroundWindow(owner);
        }
    }
}
