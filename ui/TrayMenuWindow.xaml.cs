using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Threading;

namespace AudioBalanceLock;

public partial class TrayMenuWindow : Window
{
    private const string Checkmark = "\uE73E";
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
        var entries = new List<MenuEntry>
        {
            new MenuEntry(OpenMicPrivacy, "Open microphone privacy settings", "\uE72E"),
            Command(TrayCommand.Restore, "Restore balance", "\uE72C", startsGroup: true),
            Command(TrayCommand.Configure, "Set balance…", "\uE713"),
            Setting(TrayCommand.ToggleIcon, "Show balance tray icon", options.HasFlag(TrayOptions.ShowIcon), true),
            Setting(TrayCommand.ToggleNotifications, "Notify when balance is restored",
                options.HasFlag(TrayOptions.Notify)),
            Setting(TrayCommand.ToggleStartup, "Start at sign-in", options.HasFlag(TrayOptions.Startup)),
            Setting(TrayCommand.ToggleWindowBalance, "Balance audio by window position",
                options.HasFlag(TrayOptions.PanWindows))
        };
        if (micMute != -1)
            entries.Add(Setting(TrayCommand.ToggleMicMute, "Mute microphone", micMute != 0));
        else
            entries.Add(new MenuEntry(() => { }, "Microphone unavailable", "", Available: false));
        entries.Add(Setting(TrayCommand.ToggleAutoMute, "Auto-mute when mic goes idle",
            options.HasFlag(TrayOptions.AutoMute)));
        entries.Add(Setting(TrayCommand.ToggleMicRing, "Red mic overlay (experimental)",
            options.HasFlag(TrayOptions.MicRing)));
        entries.Add(new MenuEntry(showAbout, "About…", "\uE946", StartsGroup: true));
        entries.Add(Command(TrayCommand.Exit, "Exit", "\uE8BB"));
        Commands.ItemsSource = entries;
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

    private MenuEntry Setting(TrayCommand command, string label, bool enabled, bool startsGroup = false)
        => Command(command, label, enabled ? Checkmark : "", startsGroup, enabled);

    private MenuEntry Command(TrayCommand command, string label, string icon,
        bool startsGroup = false, bool? enabled = null) => new(() =>
        {
            NativeTray.ExecuteTrayCommand(owner, command, x, y);
            if (command == TrayCommand.ToggleMicRing) ((App)Application.Current).ApplyMicRingSetting();
            if (command is not (TrayCommand.Configure or TrayCommand.Exit))
                NativeTray.FocusTrayIcon();
        }, label, icon, startsGroup, enabled);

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
        bool StartsGroup = false, bool? Enabled = null, bool Available = true)
    {
        public string AccessibleName => Enabled switch
        {
            true => Label + ", on",
            false => Label + ", off",
            null => Label
        };
    }
}
