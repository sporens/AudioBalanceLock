using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using static AudioBalanceLock.MicButton;

namespace AudioBalanceLock;

// Experimental. Explorer's XAML names are private and may change between builds.
internal sealed class MicRing : Window
{
    private readonly Image icon = new()
    {
        Stretch = Stretch.Uniform,
        HorizontalAlignment = HorizontalAlignment.Center,
        VerticalAlignment = VerticalAlignment.Center,
        IsHitTestVisible = false
    };
    private int displayedMute = -1;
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
        Width = Height = SystemParameters.SmallIconWidth;
        // Fully transparent pixels in a layered window pass clicks through to
        // Explorer. Keep the entire button, including its corners, hit-testable.
        Content = new Grid
        {
            Background = new SolidColorBrush(Color.FromArgb(1, 0, 0, 0)),
            Children = { icon }
        };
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
        UpdateIcon(mute);
        if (watch == null) watch = new TaskbarWatch(this);
        else watch.Signal();
    }

    private void UpdateIcon(int mute)
    {
        if (displayedMute == mute) return;
        icon.Source = Imaging.CreateBitmapSourceFromHIcon(NativeTray.CurrentMicIcon(),
            Int32Rect.Empty, BitmapSizeOptions.FromEmptyOptions());
        displayedMute = mute;
    }

    private void ClickRing(bool menu)
    {
        if (!IsVisible || target.IsEmpty) return;
        NativeTray.MicRingClick(menu, (int)target.Right, (int)target.Top);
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
            UpdateIcon(mute);
            // Explorer's button includes padding. Match the tray glyph at the taskbar DPI.
            const int smallIconWidth = 49; // SM_CXSMICON
            uint dpi = GetDpiForWindow(FindWindowW("Shell_TrayWnd", null));
            int size = dpi == 0 ? ((BitmapSource)icon.Source).PixelWidth : GetSystemMetricsForDpi(smallIconWidth, dpi);
            var area = ButtonArea(bounds.Left, bounds.Top, bounds.Right, bounds.Bottom, size);
            // Explorer can swap the privacy glyph for a call button in the
            // same rectangle and raise the taskbar above our previous window.
            var handle = new WindowInteropHelper(this).EnsureHandle();
            if (!SetWindowPos(handle, -1, area.X, area.Y, area.Width, area.Height, 0x0010))
            {
                RestoreIcon();
                return;
            }
            // UI Automation and SetWindowPos use pixels. WPF sizes the image in DIPs.
            var scale = VisualTreeHelper.GetDpi(this);
            icon.Width = area.Glyph / scale.DpiScaleX;
            icon.Height = area.Glyph / scale.DpiScaleY;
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

    private static Rect FindMicButton(AutomationElement bar)
    {
        // Get the properties in one UI Automation request instead of crossing
        // the process boundary for each property of every system tray button.
        var cache = new CacheRequest { TreeScope = TreeScope.Element };
        cache.Add(AutomationElement.ClassNameProperty);
        cache.Add(AutomationElement.AutomationIdProperty);
        cache.Add(AutomationElement.NameProperty);
        cache.Add(AutomationElement.HelpTextProperty);
        cache.Add(AutomationElement.ItemStatusProperty);
        cache.Add(AutomationElement.IsOffscreenProperty);
        cache.Add(AutomationElement.BoundingRectangleProperty);
        AutomationElementCollection buttons;
        using (cache.Activate())
        {
            buttons = bar.FindAll(TreeScope.Descendants, new OrCondition(
                new PropertyCondition(AutomationElement.ClassNameProperty, PrivacyButton),
                new PropertyCondition(AutomationElement.ClassNameProperty, MicrophoneButton),
                new PropertyCondition(AutomationElement.AutomationIdProperty, SystemIcon),
                new PropertyCondition(AutomationElement.ControlTypeProperty, ControlType.Button)));
        }
        Rect match = Rect.Empty;
        Rect taskbar = bar.Current.BoundingRectangle;
        MicTarget best = MicTarget.None;
        bool ambiguous = false;
        foreach (AutomationElement button in buttons)
        {
            var info = button.Cached;
            if (info.IsOffscreen) continue;
            var kind = Identify(info.ClassName, info.AutomationId, info.Name, info.HelpText, info.ItemStatus);
            Rect bounds = info.BoundingRectangle;
            if (kind < best || !Fits(kind, bounds.Width, bounds.Height) || !taskbar.Contains(bounds))
                continue;
            if (kind == best)
            {
                ambiguous |= bounds != match;
                continue;
            }
            // Prefer a dedicated call control over a generic privacy indicator.
            best = kind;
            match = bounds;
            ambiguous = false;
        }
        return ambiguous ? Rect.Empty : match;
    }

    // UI Automation subscriptions must be added and removed on the same MTA
    // thread. Wait for notifications, coalescing bursts of Explorer layout events.
    private sealed class TaskbarWatch
    {
        // UI Automation can deadlock when one thread removes event handlers
        // while another registers them during a rapid stop/start.
        private static readonly object SubscriptionLock = new();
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
                if (sender is not AutomationElement element) return;
                var info = element.Cached;
                // Help text alone can change when a call starts or ends.
                if (info.AutomationId == "NotifyItemIcon" ||
                    !info.ClassName.StartsWith("SystemTray.", StringComparison.Ordinal)) return;
                if (info.ClassName is PrivacyButton or MicrophoneButton ||
                    Identify(info.ClassName, info.AutomationId, info.Name, info.HelpText, info.ItemStatus) != MicTarget.None ||
                    (args.OldValue is string old && Identify(info.ClassName, info.AutomationId, old, "", "") != MicTarget.None))
                    Signal();
            }
            catch (ElementNotAvailableException) { Signal(); }
            catch (InvalidOperationException) { Signal(); }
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
            lock (SubscriptionLock) Watch();
        }

        private void Watch()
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
                                // Cache the sender metadata so callbacks never query Explorer synchronously.
                                var metadata = new CacheRequest { TreeScope = TreeScope.Element };
                                metadata.Add(AutomationElement.ClassNameProperty);
                                metadata.Add(AutomationElement.AutomationIdProperty);
                                metadata.Add(AutomationElement.NameProperty);
                                metadata.Add(AutomationElement.HelpTextProperty);
                                metadata.Add(AutomationElement.ItemStatusProperty);
                                using var cache = metadata.Activate();
                                Automation.AddAutomationPropertyChangedEventHandler(bar, TreeScope.Subtree,
                                    ButtonChanged, AutomationElement.BoundingRectangleProperty,
                                    AutomationElement.NameProperty, AutomationElement.HelpTextProperty,
                                    AutomationElement.ItemStatusProperty, AutomationElement.IsOffscreenProperty);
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

    [DllImport("user32.dll")]
    private static extern uint GetDpiForWindow(nint hwnd);

    [DllImport("user32.dll")]
    private static extern int GetSystemMetricsForDpi(int index, uint dpi);

    [DllImport("user32.dll", CharSet = CharSet.Unicode, ExactSpelling = true)]
    private static extern nint FindWindowW(string className, string? title);

    [DllImport("user32.dll")]
    private static extern bool SetWindowPos(nint hwnd, nint after, int x, int y, int cx, int cy, uint flags);
}
