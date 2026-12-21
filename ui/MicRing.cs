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
using System.Windows.Threading;
using static AudioBalanceLock.MicButton;

namespace AudioBalanceLock;

// Experimental. Explorer's XAML names are private and may change between builds.
internal sealed class MicRing : DispatcherObject
{
    private readonly Overlay primary = new();
    private Overlay? secondary;
    private int displayedState = -1;
    private bool enabled;
    private bool captured;
    private TaskbarWatch? watch;

    internal MicRing() => primary.Closed += (_, _) => watch?.Stop();

    private sealed class Overlay : Window
    {
        private Rect target = Rect.Empty;
        private readonly Image icon = new()
        {
            Stretch = Stretch.Uniform,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false
        };

        internal Overlay()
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
        }

        internal BitmapSource Artwork
        {
            get => (BitmapSource)icon.Source;
            set => icon.Source = value;
        }

        internal bool Place(Rect bounds, int size)
        {
            var area = ButtonArea(bounds.Left, bounds.Top, bounds.Right, bounds.Bottom, size);
            var handle = new WindowInteropHelper(this).EnsureHandle();
            if (!SetWindowPos(handle, -1, area.X, area.Y, area.Width, area.Height, 0x0010)) return false;
            var scale = VisualTreeHelper.GetDpi(this);
            icon.Width = area.Glyph / scale.DpiScaleX;
            icon.Height = area.Glyph / scale.DpiScaleY;
            target = bounds;
            if (!IsVisible) Show();
            return true;
        }

        private void ClickRing(bool menu)
        {
            if (!IsVisible || target.IsEmpty) return;
            NativeTray.MicRingClick(menu, (int)target.Right, (int)target.Top);
        }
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
        int state = enabled ? NativeTray.MicOverlayState() : -1;
        if (state < 0)
        {
            StopWatching();
            RestoreIcon();
            return;
        }
        try
        {
            UpdateIcon(state);
            if (watch == null) watch = new TaskbarWatch(this);
            else watch.Signal();
        }
        catch (Exception error)
        {
            Trace.TraceWarning("Microphone overlay unavailable: {0}", error);
            StopWatching();
            RestoreIcon();
        }
    }

    private void StopWatching()
    {
        watch?.Stop();
        watch = null;
    }

    private void UpdateIcon(int state)
    {
        if (displayedState == state) return;
        primary.Artwork = Imaging.CreateBitmapSourceFromHIcon(NativeTray.CurrentMicIcon(),
            Int32Rect.Empty, BitmapSizeOptions.FromEmptyOptions());
        if (secondary != null) secondary.Artwork = primary.Artwork;
        displayedState = state;
    }

    private void RestoreIcon()
    {
        if (secondary?.IsVisible == true) secondary.Hide();
        if (primary.IsVisible)
        {
            NativeTray.SetMicDecorated(false);
            primary.Hide();
        }
        captured = false;
        if (NativeTray.MicOverlayState() < 0) StopWatching();
    }

    internal void ApplyTargets(MicTargets targets)
    {
        try
        {
            int state = NativeTray.MicOverlayState();
            // Before capture only a call button qualifies. After capture keep
            // covering the lingering privacy button until Explorer removes it.
            bool active = state >= 2;
            var (bounds, extra) = targets.Resolve(includePrivacy: active || captured);
            if (state < 0 || bounds.IsEmpty)
            {
                RestoreIcon();
                return;
            }
            captured = active || (captured && targets.Buttons.Privacy);
            UpdateIcon(state);
            // Explorer's button includes padding. Match the tray glyph at the taskbar DPI.
            const int smallIconWidth = 49; // SM_CXSMICON
            uint dpi = GetDpiForWindow(FindWindowW("Shell_TrayWnd", null));
            int size = dpi == 0 ? primary.Artwork.PixelWidth : GetSystemMetricsForDpi(smallIconWidth, dpi);
            // Reuse one window when Explorer swaps buttons in the same slot.
            // Allocate a second only when there are two distinct hit targets.
            if (extra.IsEmpty && secondary?.IsVisible == true) secondary.Hide();
            if (!extra.IsEmpty) secondary ??= new Overlay { Artwork = primary.Artwork };
            if (!primary.Place(bounds, size) || (!extra.IsEmpty && !secondary!.Place(extra, size)) ||
                !NativeTray.SetMicDecorated(true))
                RestoreIcon();
        }
        catch (Exception error)
        {
            Trace.TraceWarning("Microphone ring unavailable: {0}", error.Message);
            if (!Dispatcher.HasShutdownStarted) RestoreIcon();
        }
    }

    private static MicTargets FindMicButtons(AutomationElement bar)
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
        var targets = new MicTargets();
        Rect taskbar = bar.Current.BoundingRectangle;
        if (taskbar.IsEmpty) return targets;
        // Explorer can round the button and its parent to different physical
        // pixels on scaled displays. Still exclude overflow and off-screen items.
        taskbar.Inflate(1, 1);
        foreach (AutomationElement button in buttons)
        {
            var info = button.Cached;
            if (info.IsOffscreen || !taskbar.Contains(info.BoundingRectangle)) continue;
            targets.Add(Identify(info.ClassName, info.AutomationId, info.Name, info.HelpText, info.ItemStatus),
                info.BoundingRectangle);
        }
        return targets;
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
                    (info.AutomationId == SystemIcon && args.NewValue is string label && SharedIndicator(label)) ||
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
            // Explorer can create the privacy button after the audio notification,
            // or invalidate its UIA tree while we subscribe. Give the layout a
            // bounded chance to settle, then go back to waiting for events.
            var retry = new MicLookupRetry();
            int delay = Timeout.Infinite;
            try
            {
                while (!stopped)
                {
                    if (!changed.WaitOne(delay)) retry.OnTimeout();
                    if (stopped) break;
                    MicTargets targets = default;
                    try
                    {
                        nint hwnd = FindWindowW("Shell_TrayWnd", null);
                        if (hwnd != handle || bar == null)
                        {
                            if (hwnd != handle) retry = default;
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
                        if (bar != null) targets = FindMicButtons(bar);
                    }
                    catch (Exception e)
                    {
                        Trace.TraceWarning("Taskbar unavailable: {0}", e.Message);
                        Detach();
                    }
                    delay = retry.AfterLookup(bar != null, targets);
                    if (!stopped && !ring.Dispatcher.HasShutdownStarted)
                        ring.Dispatcher.BeginInvoke(new Action(() =>
                        {
                            if (this == ring.watch && !ring.Dispatcher.HasShutdownStarted)
                                ring.ApplyTargets(targets);
                        }));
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
