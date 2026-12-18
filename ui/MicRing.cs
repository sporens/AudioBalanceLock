using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Shapes;

namespace AudioBalanceLock;

// Experimental. Explorer's XAML names are private and may change between builds.
internal sealed class MicRing : Window
{
    private readonly Grid slash = new()
    {
        Children =
        {
            new Line { X1 = 4, Y1 = 4, X2 = 24, Y2 = 24, Stroke = Brushes.Black, StrokeThickness = 6 },
            new Line { X1 = 4, Y1 = 4, X2 = 24, Y2 = 24, Stroke = Brushes.White, StrokeThickness = 3 }
        }
    };
    private bool enabled;
    private TaskbarWatch? watch;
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
        Closed += (_, _) => watch?.Stop();
    }

    internal void Start()
    {
        enabled = true;
        Refresh();
    }

    internal void Stop()
    {
        enabled = false;
        Refresh();
    }

    internal void Refresh()
    {
        if (Dispatcher.HasShutdownStarted) return;
        int mute = enabled ? NativeTray.ActiveMicMute() : -1;
        if (mute < 0)
        {
            watch?.Stop();
            watch = null;
            RestoreIcon();
            return;
        }
        slash.Visibility = mute == 1 ? Visibility.Visible : Visibility.Hidden;
        if (watch == null) watch = new TaskbarWatch(this);
        else watch.Signal();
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

    private void UpdateRing(TaskbarWatch source, Rect bounds)
    {
        if (source != watch || Dispatcher.HasShutdownStarted) return;
        try
        {
            int mute = NativeTray.ActiveMicMute();
            if (bounds.IsEmpty || mute < 0)
            {
                RestoreIcon();
                return;
            }
            slash.Visibility = mute == 1 ? Visibility.Visible : Visibility.Hidden;
            if (IsVisible && bounds == target)
            {
                NativeTray.SetMicDecorated(true);
                return;
            }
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

    }

    internal static bool Matches(string className, string name) =>
        (className == "SystemTray.PrivacyButton" || className == "SystemTray.MicrophoneButton")
        && name.Contains("microphone", StringComparison.OrdinalIgnoreCase)
        && !name.Contains("location", StringComparison.OrdinalIgnoreCase)
        && !name.Contains("camera", StringComparison.OrdinalIgnoreCase);

    private static Rect FindMicButton(AutomationElement bar)
    {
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

    // UI Automation subscriptions must be added and removed on the same MTA
    // thread. Wait for notifications, coalescing bursts of Explorer layout events.
    private sealed class TaskbarWatch
    {
        private readonly MicRing ring;
        private readonly AutoResetEvent changed = new(true);
        private volatile bool stopped;
        private AutomationElement? bar;
        private nint handle;

        internal TaskbarWatch(MicRing owner)
        {
            ring = owner;
            new Thread(Run) { IsBackground = true, Name = "Microphone taskbar events" }.Start();
        }

        internal void Signal()
        {
            try { changed.Set(); }
            catch (ObjectDisposedException) { } // Late UI Automation callback.
        }

        internal void Stop()
        {
            stopped = true;
            Signal();
        }

        private void LayoutChanged(object sender, StructureChangedEventArgs args) => Signal();

        private void ButtonChanged(object sender, AutomationPropertyChangedEventArgs args)
        {
            try
            {
                if (sender is AutomationElement element &&
                    element.Current.ClassName is "SystemTray.PrivacyButton" or "SystemTray.MicrophoneButton")
                    Signal();
            }
            catch (ElementNotAvailableException) { Signal(); }
            catch (COMException) { Signal(); }
        }

        private void Detach()
        {
            if (bar == null) return;
            try { Automation.RemoveStructureChangedEventHandler(bar, LayoutChanged); }
            catch (Exception e) { Trace.TraceWarning(e.Message); }
            try { Automation.RemoveAutomationPropertyChangedEventHandler(bar, ButtonChanged); }
            catch (Exception e) { Trace.TraceWarning(e.Message); }
            bar = null;
        }

        private void Run()
        {
            try
            {
                while (changed.WaitOne() && !stopped)
                {
                    Rect bounds = Rect.Empty;
                    try
                    {
                        nint hwnd = FindWindowW("Shell_TrayWnd", null);
                        if (hwnd != handle || bar == null)
                        {
                            Detach();
                            handle = hwnd;
                            if (hwnd != 0)
                            {
                                bar = AutomationElement.FromHandle(hwnd);
                                Automation.AddStructureChangedEventHandler(bar, TreeScope.Subtree, LayoutChanged);
                                Automation.AddAutomationPropertyChangedEventHandler(bar, TreeScope.Subtree,
                                    ButtonChanged, AutomationElement.BoundingRectangleProperty,
                                    AutomationElement.NameProperty, AutomationElement.IsOffscreenProperty);
                            }
                        }
                        if (bar != null) bounds = FindMicButton(bar);
                    }
                    catch (Exception e)
                    {
                        Trace.TraceWarning("Taskbar unavailable: {0}", e.Message);
                        Detach();
                    }
                    if (!stopped && !ring.Dispatcher.HasShutdownStarted)
                        ring.Dispatcher.BeginInvoke(new Action(() => ring.UpdateRing(this, bounds)));
                }
            }
            finally
            {
                Detach();
                changed.Dispose();
            }
        }
    }

    [DllImport("user32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    private static extern nint FindWindowW(string className, string? title);

    [DllImport("user32.dll")]
    private static extern bool SetWindowPos(nint hwnd, nint after, int x, int y, int cx, int cy, uint flags);
}
