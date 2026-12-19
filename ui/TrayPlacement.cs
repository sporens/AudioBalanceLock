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
    private static (int Remaining, Rect Next) Inspect(nint bar, int x, int y, uint? input, Point? reserved)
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
        var (index, remaining, next) = Plan(bounds, rectangles, x, y, reserved);
        if (index < 0 || remaining == 0 || input == null) return (remaining, next);
        var iconToMove = visible[index];
        if (GetForegroundWindow() != bar || InputTime() != input) return (-1, default);
        if (!iconToMove.Current.HasKeyboardFocus) iconToMove.SetFocus();
        return iconToMove.Current.HasKeyboardFocus ? (remaining, next) : (-1, default);
    }

    internal static (int Index, int Remaining, Rect Next) Plan(
        Rect bounds, IReadOnlyList<Rect> icons, int x, int y, Point? reserved = null)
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
        if (index < 0) return (-1, -1, Rect.Empty);
        if (reserved is Point mic)
        {
            // Abort if the mic disappeared, changed rows or lost the rightmost slot.
            if (remaining == 0 || mic.X <= x || Plan(bounds, icons, (int)mic.X, (int)mic.Y).Remaining != 0 ||
                !icons[index].Contains(x, mic.Y)) return (-1, -1, Rect.Empty);
            --remaining;
        }
        return (index, remaining, remaining == 0 ? Rect.Empty : next);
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
        const int balance = 1, microphone = 2; // Native tray registration IDs
        const TrayOptions mask = TrayOptions.SpeakerIcon | TrayOptions.MicrophoneIcon;
        var icons = NativeTray.GetTrayOptions() & mask;
        if (icons == 0) return;
        bool both = icons == mask;
        int first = icons.HasFlag(TrayOptions.MicrophoneIcon) ? microphone : balance;
        nint bar = FindWindowW("Shell_TrayWnd", null);
        nint owner = GetForegroundWindow();
        uint? input = InputTime();
        if (bar == 0) return;

        Point? reserved = null;
        bool Available() => currentAttempt == attempt && !dispatcher.HasShutdownStarted
            && bar == FindWindowW("Shell_TrayWnd", null) && (NativeTray.GetTrayOptions() & mask) == icons
            && (reserved is not Point mic || (NativeTray.TrayIconCenter(microphone, out int x, out int y)
                && mic.X == x && mic.Y == y));

        // Promote both entries before measuring. Explorer can shift either slot.
        await Task.Delay(250);
        if (!Available()) return;
        bool promoted = await Task.Run(() =>
        {
            bool changed = TrayPromotion.TryPromote(first);
            if (both) changed |= TrayPromotion.TryPromote(balance);
            return changed;
        });
        if (promoted) await Task.Delay(350);
        if (owner == 0 || input == null) return;

        bool focused = false;
        async Task<bool> MoveAsync(int uid)
        {
            if (!Available() || !NativeTray.TrayIconCenter(uid, out int x, out int y)) return false;
            var plan = await Task.Run(() => Inspect(bar, x, y, null, reserved));
            if (plan.Remaining is < 0 or > 64 || !Available() || InputTime() != input ||
                GetForegroundWindow() != (focused ? bar : owner)) return false;
            if (plan.Remaining == 0) return true;
            if (!focused && !SetForegroundWindow(bar)) return false;
            focused = true;
            for (int expected = plan.Remaining; expected > 0; --expected)
            {
                if (!Available() || GetForegroundWindow() != bar || input is not uint last || InputTime() != last)
                    return false;
                var (remaining, next) = await Task.Run(() => Inspect(bar, x, y, last, reserved));
                if (!Available() || remaining != expected ||
                    !NativeTray.MoveTrayIconRight(uid, bar, x, y, last)) return false;
                input = InputTime();
                await Task.Delay(250);
                if (!Available() || !NativeTray.TrayIconCenter(uid, out x, out y) || !next.Contains(x, y))
                    return false;
            }
            return true;
        }

        try
        {
            // Pin the mic at the right first, then leave its slot untouched.
            if (!await MoveAsync(first) || !both || !Available() ||
                !NativeTray.TrayIconCenter(microphone, out int mx, out int my)) return;
            reserved = new Point(mx, my);
            await MoveAsync(balance);
        }
        finally
        {
            if (focused && owner != bar && GetForegroundWindow() == bar && InputTime() == input)
                SetForegroundWindow(owner);
        }
    }
}
