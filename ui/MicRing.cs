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

namespace AudioBalanceLock;

// Experimental. Explorer's XAML names are private and may change between builds.
internal sealed class MicRing : Window
{
    private readonly Image icon = new() { Stretch = Stretch.Uniform };
    private int displayedMute = -1;
    private int displayedSize;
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
        // A nonzero alpha keeps gaps around the glyph clickable without a visible disc.
        Content = new Grid
        {
            Children =
            {
                new System.Windows.Shapes.Ellipse { Fill = new SolidColorBrush(Color.FromArgb(1, 0, 0, 0)) },
                icon
            }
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
            size = Math.Min(size, (int)Math.Min(bounds.Width, bounds.Height));
            if (IsVisible && bounds == target && size == displayedSize)
            {
                NativeTray.SetMicDecorated(true);
                return;
            }
            var handle = new WindowInteropHelper(this).EnsureHandle();
            if (!SetWindowPos(handle, -1, (int)bounds.X + ((int)bounds.Width - size) / 2,
                (int)bounds.Y + ((int)bounds.Height - size) / 2, size, size, 0x0010))
            {
                RestoreIcon();
                return;
            }
            displayedSize = size;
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

    private const string PrivacyButton = "SystemTray.PrivacyButton";
    private const string MicrophoneButton = "SystemTray.MicrophoneButton";
    private const string SystemIcon = "SystemTrayIcon";

    // Explorer can expose a generic button class and put the usage details in
    // HelpText or ItemStatus. Never match NotifyItemIcon (including our own).
    internal static bool Matches(string className, string id, string name, string help, string status)
    {
        if (id == "NotifyItemIcon") return false;
        bool dedicated = className is PrivacyButton or MicrophoneButton;
        if (!dedicated && (id != SystemIcon || !className.StartsWith("SystemTray.", StringComparison.Ordinal)))
            return false;

        const StringComparison ignoreCase = StringComparison.OrdinalIgnoreCase;
        string details = $"{name} {help} {status}";
        if (details.Contains("location", ignoreCase) || details.Contains("camera", ignoreCase)
            || details.Contains("screen capture", ignoreCase))
            return false;

        if (className == MicrophoneButton) return true;
        string label = name.Trim();
        if (details.Contains("microphone", ignoreCase))
            return dedicated || label.Length == 0 || IsMicLabel(label);
        // Some builds expose only the resource label "Privacy". Accept it
        // during confirmed capture only, with no conflicting usage details.
        return label.Equals("Privacy", ignoreCase)
            && string.IsNullOrWhiteSpace(help) && string.IsNullOrWhiteSpace(status);
    }

    private static bool IsMicLabel(string label) =>
        label.StartsWith("Privacy", StringComparison.OrdinalIgnoreCase)
        || label.StartsWith("Microphone", StringComparison.OrdinalIgnoreCase)
        || label.StartsWith("Apps using your microphone", StringComparison.OrdinalIgnoreCase);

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
                new PropertyCondition(AutomationElement.AutomationIdProperty, SystemIcon)));
        }
        Rect match = Rect.Empty;
        foreach (AutomationElement button in buttons)
        {
            var info = button.Cached;
            if (info.IsOffscreen || !Matches(info.ClassName, info.AutomationId, info.Name,
                info.HelpText, info.ItemStatus)) continue;
            Rect bounds = info.BoundingRectangle;
            if (bounds.IsEmpty || bounds.Width < 16 || bounds.Height < 16 ||
                bounds.Width > bounds.Height || !bar.Current.BoundingRectangle.Contains(bounds))
                continue;
            if (!match.IsEmpty && bounds != match) return Rect.Empty;
            match = bounds;
        }
        return match;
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
                if (info.ClassName is PrivacyButton or MicrophoneButton ||
                    (info.AutomationId == SystemIcon && (IsMicLabel(info.Name)
                        || args.OldValue is string old && IsMicLabel(old)
                        || args.NewValue is string current && IsMicLabel(current))))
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
