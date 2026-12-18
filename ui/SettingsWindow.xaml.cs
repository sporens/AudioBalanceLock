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
            (UnmutePrompts, TrayOptions.UnmutePrompts, TrayCommand.ToggleUnmutePrompts),
            (MicOverlay, TrayOptions.MicRing, TrayCommand.ToggleMicRing),
            (PanWindows, TrayOptions.PanWindows, TrayCommand.ToggleWindowBalance),
            (Notify, TrayOptions.Notify, TrayCommand.ToggleNotifications),
            (Startup, TrayOptions.Startup, TrayCommand.ToggleStartup)
        };

        bool refreshing = false;
        void Refresh()
        {
            var options = NativeTray.GetTrayOptions();
            refreshing = true;
            try
            {
                bool microphone = options.HasFlag(TrayOptions.MicrophoneIcon);
                bool speaker = options.HasFlag(TrayOptions.SpeakerIcon);
                Microphone.IsChecked = microphone && !speaker;
                Speaker.IsChecked = speaker && !microphone;
                Both.IsChecked = speaker && microphone;
                TrayAction.Text = speaker && microphone ? "Speaker adjusts balance. Microphone toggles mute."
                    : microphone ? "Click the icon to mute or unmute the microphone."
                                 : "Click the icon to adjust audio balance.";
                foreach (var (control, flag, _) in settings)
                    control.IsChecked = options.HasFlag(flag);
            }
            finally
            {
                refreshing = false;
            }
        }

        void SwitchTrayIcon(object sender, RoutedEventArgs e)
        {
            if (refreshing) return;
            var command = sender == Speaker ? TrayCommand.SelectSpeaker :
                sender == Microphone ? TrayCommand.SelectMicrophone : TrayCommand.SelectBoth;
            NativeTray.ExecuteTrayCommand(owner, command, 0, 0);
            Refresh();
        }
        Both.Checked += SwitchTrayIcon;
        Speaker.Checked += SwitchTrayIcon;
        Microphone.Checked += SwitchTrayIcon;

        foreach (var (control, _, command) in settings)
        {
            // UI Automation can change IsChecked without raising Click.
            void Changed(object sender, RoutedEventArgs e)
            {
                if (refreshing) return;
                NativeTray.ExecuteTrayCommand(owner, command, 0, 0);
                // A failed save leaves the previous option in effect.
                Refresh();
                if (command == TrayCommand.ToggleMicRing) applyMicOverlay();
            }
            control.Checked += Changed;
            control.Unchecked += Changed;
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
