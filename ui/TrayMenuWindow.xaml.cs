using System;
using System.Diagnostics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Threading;

namespace AudioBalanceLock;

public partial class TrayMenuWindow : Window
{
    private readonly nint owner;
    private readonly int x;
    private readonly int y;
    private OutsideClickMonitor? outsideClicks;
    private bool closing;

    internal TrayMenuWindow(nint owner, int x, int y, Action showAbout)
    {
        this.owner = owner;
        this.x = x;
        this.y = y;
        InitializeComponent();
        var options = NativeTray.GetTrayOptions();
        var micMute = NativeTray.GetMicMute();
        Commands.ItemsSource = new MenuEntry[]
        {
            micMute < 0
                ? new MenuEntry(() => { }, "Microphone unavailable", "\uE720", Section: "Microphone", Available: false)
                : Command(TrayCommand.ToggleMicMute, "Mute microphone", "\uE720", micMute != 0, "Microphone"),
            Command(TrayCommand.ToggleAutoMute, "Auto-mute on startup and idle", "\uE823",
                options.HasFlag(TrayOptions.AutoMute)),
            Command(TrayCommand.ToggleMicRing, "Red mic overlay", "\uE7C8",
                options.HasFlag(TrayOptions.MicRing), experimental: true),
            new MenuEntry(OpenMicPrivacy, "Microphone privacy settings", "\uE72E", External: true),

            Command(TrayCommand.Configure, "Set balance…", "\uE9E9", section: "Audio balance"),
            Command(TrayCommand.Restore, "Restore balance", "\uE72C"),
            Command(TrayCommand.ToggleWindowBalance, "Balance by window position", "\uE7F4",
                options.HasFlag(TrayOptions.PanWindows)),
            Command(TrayCommand.ToggleNotifications, "Notify when balance is restored", "\uEA8F",
                options.HasFlag(TrayOptions.Notify)),

            Command(TrayCommand.ToggleIcon, "Show balance tray icon", "\uE70E",
                options.HasFlag(TrayOptions.ShowIcon), "Application"),
            Command(TrayCommand.ToggleStartup, "Start at sign-in", "\uE7E8",
                options.HasFlag(TrayOptions.Startup)),
            new MenuEntry(showAbout, "About…", "\uE946"),
            Command(TrayCommand.Exit, "Exit", "\uE8BB")
        };
    }

    private static void OpenMicPrivacy()
    {
        try
        {
            using var settings = Process.Start(new ProcessStartInfo("ms-settings:privacy-microphone")
            {
                UseShellExecute = true
            });
        }
        catch (Exception error)
        {
            Trace.TraceWarning("Could not open microphone settings: {0}", error);
            MessageBox.Show("Open Settings, then Privacy & security, then Microphone.",
                "Could not open microphone privacy settings", MessageBoxButton.OK, MessageBoxImage.Warning);
        }
    }

    private MenuEntry Command(TrayCommand command, string label, string icon,
        bool? isOn = null, string? section = null, bool experimental = false) => new(() =>
        {
            NativeTray.ExecuteTrayCommand(owner, command, x, y);
            if (command == TrayCommand.ToggleMicRing) ((App)Application.Current).ApplyMicRingSetting();
            if (command is not (TrayCommand.Configure or TrayCommand.Exit))
                NativeTray.FocusTrayIcon();
        }, label, icon, isOn, section, experimental);

    internal void BeginInteraction(nint handle)
    {
        Commands.MoveFocus(new TraversalRequest(FocusNavigationDirection.First));

        outsideClicks = new OutsideClickMonitor((clickedWindow, _, _, _) =>
        {
            if (clickedWindow != handle) QueueClose();
        });
        Deactivated += (_, _) => QueueClose();
    }

    private void QueueClose()
    {
        if (closing) return;
        closing = true;
        Dispatcher.BeginInvoke(DispatcherPriority.Normal, new Action(() =>
        {
            if (IsVisible) Close();
        }));
    }

    private void ChooseCommand(object sender, RoutedEventArgs e)
    {
        if (sender is Button { DataContext: MenuEntry entry }) Execute(entry);
    }

    private void HandleMenuKey(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Escape)
        {
            e.Handled = true;
            Close();
            NativeTray.FocusTrayIcon();
        }
    }

    private void Execute(MenuEntry entry)
    {
        if (closing) return;
        Close();
        entry.Invoke();
    }

    protected override void OnClosed(EventArgs e)
    {
        closing = true;
        outsideClicks?.Dispose();
        base.OnClosed(e);
    }

    private sealed record MenuEntry(Action Invoke, string Label, string Icon,
        bool? IsOn = null, string? Section = null, bool Experimental = false,
        bool External = false, bool Available = true)
    {
        public string AccessibleName => Label + (Experimental ? ", experimental" : "") +
            (IsOn switch { true => ", on", false => ", off", null => "" });
    }
}
