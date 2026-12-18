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

    internal TrayMenuWindow(nint owner, int x, int y, Action showSettings, Action showAbout)
    {
        this.owner = owner;
        this.x = x;
        this.y = y;
        InitializeComponent();
        var micMute = NativeTray.GetMicMute();
        Commands.ItemsSource = new MenuEntry[]
        {
            micMute < 0
                ? new MenuEntry(() => { }, "Microphone unavailable", "\uE720", Available: false)
                : new MenuEntry(() =>
                {
                    // Another app may have already performed the requested action.
                    if (NativeTray.GetMicMute() == micMute)
                        NativeTray.ExecuteTrayCommand(owner, TrayCommand.ToggleMicMute, x, y);
                    NativeTray.FocusTrayIcon();
                }, NativeTray.GetTrayOptions().HasFlag(TrayOptions.AllMicrophones)
                    ? (micMute == 0 ? "Mute all microphones" : "Unmute microphones")
                    : micMute == 0 ? "Mute microphone" : "Unmute microphone", "\uE720"),
            new MenuEntry(OpenMicPrivacy, "Microphone privacy settings", "\uE72E", External: true),
            Command(TrayCommand.Configure, "Set balance…", "\uE9E9", startsGroup: true),
            Command(TrayCommand.Restore, "Restore balance", "\uE72C"),
            new MenuEntry(showSettings, "Settings…", "\uE713", StartsGroup: true),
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
        bool startsGroup = false) => new(() =>
        {
            NativeTray.ExecuteTrayCommand(owner, command, x, y);
            if (command is not (TrayCommand.Configure or TrayCommand.Exit))
                NativeTray.FocusTrayIcon();
        }, label, icon, startsGroup);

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
        bool StartsGroup = false, bool External = false, bool Available = true);
}
