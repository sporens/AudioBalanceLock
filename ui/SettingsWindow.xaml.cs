using System;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;

namespace AudioBalanceLock;

public partial class SettingsWindow : Window
{
    internal SettingsWindow(nint owner, Action applyMicOverlay)
    {
        InitializeComponent();
        MaxHeight = SystemParameters.WorkArea.Height;
        var settings = new (CheckBox Control, TrayOptions Flag, TrayCommand Command)[]
        {
            (AutoMute, TrayOptions.AutoMute, TrayCommand.ToggleAutoMute),
            (MicOverlay, TrayOptions.MicRing, TrayCommand.ToggleMicRing),
            (PanWindows, TrayOptions.PanWindows, TrayCommand.ToggleWindowBalance),
            (Notify, TrayOptions.Notify, TrayCommand.ToggleNotifications),
            (ShowIcon, TrayOptions.ShowIcon, TrayCommand.ToggleIcon),
            (Startup, TrayOptions.Startup, TrayCommand.ToggleStartup)
        };

        void Refresh()
        {
            var options = NativeTray.GetTrayOptions();
            foreach (var (control, flag, _) in settings)
                control.IsChecked = options.HasFlag(flag);
        }

        foreach (var (control, _, command) in settings)
        {
            control.Click += (_, _) =>
            {
                NativeTray.ExecuteTrayCommand(owner, command, 0, 0);
                // A failed save leaves the previous option in effect.
                Refresh();
                if (command == TrayCommand.ToggleMicRing) applyMicOverlay();
            };
        }
        Loaded += (_, _) => AutoMute.Focus();
        Activated += (_, _) => Refresh();
        Refresh();
    }

    private void Done(object sender, RoutedEventArgs e) => Close();

    private void HandleKey(object sender, KeyEventArgs e)
    {
        if (e.Key != Key.Escape) return;
        e.Handled = true;
        Close();
    }
}
