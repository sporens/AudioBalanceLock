using System;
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

    internal TrayMenuWindow(nint owner, int x, int y)
    {
        this.owner = owner;
        this.x = x;
        this.y = y;
        InitializeComponent();
        var options = NativeTray.GetTrayOptions();
        Commands.ItemsSource = new[]
        {
            new MenuEntry(TrayCommand.Restore, "Restore balance", "\uE72C"),
            new MenuEntry(TrayCommand.Configure, "Set balance…", "\uE713"),
            Setting(TrayCommand.ToggleIcon, "Show tray icon", options.HasFlag(TrayOptions.ShowIcon), true),
            Setting(TrayCommand.ToggleNotifications, "Notify when balance is restored",
                options.HasFlag(TrayOptions.Notify)),
            Setting(TrayCommand.ToggleStartup, "Start at sign-in", options.HasFlag(TrayOptions.Startup)),
            Setting(TrayCommand.ToggleWindowBalance, "Balance audio by window position",
                options.HasFlag(TrayOptions.PanWindows)),
            new MenuEntry(TrayCommand.Exit, "Exit", "\uE8BB", StartsGroup: true)
        };
    }

    private static MenuEntry Setting(TrayCommand command, string label, bool enabled, bool startsGroup = false)
        => new(command, label, enabled ? Checkmark : "", startsGroup, enabled);

    internal void BeginInteraction(nint handle)
    {
        Commands.SelectedIndex = 0;
        if (Commands.ItemContainerGenerator.ContainerFromIndex(0) is ListBoxItem item)
            item.Focus();
        else
            Commands.Focus();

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

    private void ChooseWithMouse(object sender, MouseButtonEventArgs e)
    {
        if (sender is ListBoxItem { DataContext: MenuEntry entry })
        {
            e.Handled = true;
            Execute(entry);
        }
    }

    private void HandleMenuKey(object sender, KeyEventArgs e)
    {
        if (e.Key == Key.Escape)
        {
            e.Handled = true;
            Close();
        }
        else if (e.Key is Key.Enter or Key.Space && Commands.SelectedItem is MenuEntry entry)
        {
            e.Handled = true;
            Execute(entry);
        }
    }

    private void Execute(MenuEntry entry)
    {
        if (closing) return;
        Close();
        NativeTray.ExecuteTrayCommand(owner, entry.Command, x, y);
    }

    protected override void OnClosed(EventArgs e)
    {
        closing = true;
        outsideClicks?.Dispose();
        base.OnClosed(e);
    }

    private sealed record MenuEntry(TrayCommand Command, string Label, string Icon,
        bool StartsGroup = false, bool? Enabled = null)
    {
        public string AccessibleName => Enabled switch
        {
            true => Label + ", on",
            false => Label + ", off",
            null => Label
        };
    }
}
