using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Shapes;
using System.Windows.Threading;

namespace AudioBalanceLock;

// Experimental. Explorer's XAML names are private and may change between builds.
internal sealed class MicRing : Window
{
    private readonly Line slash = new()
    {
        X1 = 4, Y1 = 4, X2 = 24, Y2 = 24, Stroke = Brushes.Red, StrokeThickness = 3
    };
    private readonly DispatcherTimer timer = new() { Interval = TimeSpan.FromMilliseconds(400) };
    private bool querying;
    private long lastMatch;
    private Rect target;

    internal MicRing()
    {
        WindowStyle = WindowStyle.None;
        ResizeMode = ResizeMode.NoResize;
        AllowsTransparency = true;
        Background = Brushes.Transparent;
        ShowActivated = false;
        ShowInTaskbar = false;
        Topmost = true;
        Width = Height = 28;
        // Only painted pixels take clicks. Leave the shell glyph and tooltip accessible.
        var grid = new Grid();
        grid.Children.Add(new Ellipse { Stroke = Brushes.Red, StrokeThickness = 4 });
        grid.Children.Add(slash);
        Content = new Viewbox { Child = grid };
        grid.Width = grid.Height = 28;
        MouseLeftButtonUp += (_, _) => ClickRing(false);
        MouseRightButtonUp += (_, _) => ClickRing(true);
        timer.Tick += (_, _) => UpdateRing();
        Closed += (_, _) => timer.Stop();
    }

    internal void Start()
    {
        timer.Start();
        UpdateRing();
    }

    internal void Stop()
    {
        timer.Stop();
        RestoreIcon();
    }

    private void ClickRing(bool menu)
    {
        if (!IsVisible || target.IsEmpty) return;
        NativeTray.MicRingClick(menu, (int)target.Right, (int)target.Top);
        slash.Visibility = NativeTray.ActiveMicMute() == 1 ? Visibility.Visible : Visibility.Hidden;
    }

    private void RestoreIcon()
    {
        if (!IsVisible) return;
        NativeTray.SetMicDecorated(false);
        Hide();
        target = Rect.Empty;
    }

    private async void UpdateRing()
    {
        if (NativeTray.ActiveMicMute() < 0 || Environment.TickCount64 - lastMatch > 1500)
            RestoreIcon();
        if (querying || NativeTray.ActiveMicMute() < 0) return;
        querying = true;
        try
        {
            // UI Automation can block on Explorer. Never query it on the tray thread.
            long started = Environment.TickCount64;
            Rect bounds = await Task.Run(FindMicButton);
            if (!timer.IsEnabled || Dispatcher.HasShutdownStarted) return;
            int mute = NativeTray.ActiveMicMute();
            if (bounds.IsEmpty || mute < 0 || Environment.TickCount64 - started > 1200)
            {
                RestoreIcon();
                return;
            }
            lastMatch = Environment.TickCount64;
            slash.Visibility = mute == 1 ? Visibility.Visible : Visibility.Hidden;
            if (IsVisible && bounds == target) return;
            int size = (int)Math.Min(bounds.Width, bounds.Height * 0.75);
            var handle = new WindowInteropHelper(this).EnsureHandle();
            if (!SetWindowPos(handle, -1, (int)bounds.X + ((int)bounds.Width - size) / 2,
                (int)bounds.Y + ((int)bounds.Height - size) / 2, size, size, 0x0010))
            {
                RestoreIcon();
                return;
            }
            target = bounds;
            if (!IsVisible) Show();
            NativeTray.SetMicDecorated(true);
        }
        catch (Exception error)
        {
            Trace.TraceWarning("Microphone ring unavailable: {0}", error.Message);
            if (!Dispatcher.HasShutdownStarted) RestoreIcon();
        }
        finally { querying = false; }
    }

    internal static bool Matches(string className, string name) =>
        (className == "SystemTray.PrivacyButton" || className == "SystemTray.MicrophoneButton")
        && name.Contains("microphone", StringComparison.OrdinalIgnoreCase)
        && !name.Contains("location", StringComparison.OrdinalIgnoreCase)
        && !name.Contains("camera", StringComparison.OrdinalIgnoreCase);

    private static Rect FindMicButton()
    {
        nint hwnd = FindWindowW("Shell_TrayWnd", null);
        if (hwnd == 0) return Rect.Empty;
        var bar = AutomationElement.FromHandle(hwnd);
        var buttons = bar.FindAll(TreeScope.Descendants,
            new OrCondition(
                new PropertyCondition(AutomationElement.ClassNameProperty, "SystemTray.PrivacyButton"),
                new PropertyCondition(AutomationElement.ClassNameProperty, "SystemTray.MicrophoneButton")));
        Rect match = Rect.Empty;
        foreach (AutomationElement button in buttons)
        {
            var info = button.Current;
            if (!Matches(info.ClassName, info.Name) || info.IsOffscreen) continue;
            Rect bounds = info.BoundingRectangle;
            if (!match.IsEmpty || bounds.Width < 20 || bounds.Height < 28 ||
                bounds.Width > bounds.Height || !bar.Current.BoundingRectangle.Contains(bounds))
                return Rect.Empty;
            match = bounds;
        }
        return match;
    }

    [DllImport("user32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    private static extern nint FindWindowW(string className, string? title);

    [DllImport("user32.dll")]
    private static extern bool SetWindowPos(nint hwnd, nint after, int x, int y, int cx, int cy, uint flags);
}
