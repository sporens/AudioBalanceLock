using System;
using System.Collections.Generic;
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
        Modifiers.ItemsSource = ModifierNames;
        ShortcutKey.ItemsSource = KeyNames;
        RefreshShortcut();
        var settings = new (CheckBox Control, TrayOptions Flag, TrayCommand Command)[]
        {
            (AllMicrophones, TrayOptions.AllMicrophones, TrayCommand.ToggleAllMicrophones),
            (AutoMute, TrayOptions.AutoMute, TrayCommand.ToggleAutoMute),
            (UnmutePrompts, TrayOptions.UnmutePrompts, TrayCommand.ToggleUnmutePrompts),
            (MuteGlow, TrayOptions.MuteGlow, TrayCommand.ToggleMuteGlow),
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
                Balance.IsChecked = speaker && !microphone;
                Both.IsChecked = speaker && microphone;
                Placement.Visibility = microphone ? Visibility.Visible : Visibility.Collapsed;
                TrayAction.Text = speaker && microphone ? "Balance opens the audio controls. Microphone toggles mute."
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
            MoveStatus.Text = "";
            var command = sender == Balance ? TrayCommand.SelectSpeaker :
                sender == Microphone ? TrayCommand.SelectMicrophone : TrayCommand.SelectBoth;
            NativeTray.ExecuteTrayCommand(owner, command, 0, 0);
            Refresh();
        }
        Both.Checked += SwitchTrayIcon;
        Balance.Checked += SwitchTrayIcon;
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
        Loaded += (_, _) => AllMicrophones.Focus();
        Activated += (_, _) => Refresh();
        Refresh();
    }

    private async void MoveMicrophone(object sender, RoutedEventArgs e)
    {
        MoveMic.IsEnabled = false;
        MoveStatus.Text = "Moving microphone…";
        try
        {
            MoveStatus.Text = await TrayPlacement.MoveAsync(this);
            LiveRegion.Announce(MoveStatus);
        }
        finally
        {
            MoveMic.IsEnabled = true;
        }
    }

    private static readonly Dictionary<uint, string> ModifierNames = new()
    {
        [3] = "Ctrl + Alt", [6] = "Ctrl + Shift", [5] = "Alt + Shift", [7] = "Ctrl + Alt + Shift"
    };

    private static readonly Dictionary<uint, string> KeyNames = BuildKeyNames();

    private static Dictionary<uint, string> BuildKeyNames()
    {
        var names = new Dictionary<uint, string>();
        for (char c = 'A'; c <= 'Z'; c++) names[c] = c.ToString();
        for (char c = '0'; c <= '9'; c++) names[c] = c.ToString();
        for (uint n = 1; n <= 11; n++) names[0x6F + n] = $"F{n}";
        return names;
    }

    private void RefreshShortcut()
    {
        bool active = NativeTray.GetMuteShortcut(out uint modifiers, out uint key);
        Modifiers.SelectedValue = ModifierNames.ContainsKey(modifiers) ? modifiers : 3u;
        ShortcutKey.SelectedValue = KeyNames.ContainsKey(key) ? key : (uint)'M';
        ShortcutStatus.Text = key == 0 ? "Off" : active
            ? $"{ModifierNames[modifiers]} + {KeyNames[key]}" : "Unavailable";
        EditShortcut.Content = key == 0 ? "Set…" : "Change…";
        DisableShortcut.Visibility = key == 0 ? Visibility.Collapsed : Visibility.Visible;
        ShortcutEditor.Visibility = Visibility.Collapsed;
        EditShortcut.Visibility = Visibility.Visible;
    }

    private void BeginShortcut(object sender, RoutedEventArgs e)
    {
        ShortcutError.Visibility = Visibility.Collapsed;
        EditShortcut.Visibility = Visibility.Collapsed;
        ShortcutEditor.Visibility = Visibility.Visible;
        Modifiers.Focus();
        ShortcutEditor.BringIntoView();
    }

    private void SaveShortcut(object sender, RoutedEventArgs e)
    {
        if (Modifiers.SelectedValue is uint modifiers && ShortcutKey.SelectedValue is uint key)
            ApplyShortcut(modifiers, key);
    }

    private void RemoveShortcut(object sender, RoutedEventArgs e) => ApplyShortcut(0, 0);

    private void ApplyShortcut(uint modifiers, uint key)
    {
        var result = NativeTray.SetMuteShortcut(modifiers, key);
        if (result == ShortcutResult.Success)
        {
            RefreshShortcut();
            EditShortcut.Focus();
            return;
        }
        ShortcutError.Text = result == ShortcutResult.Unavailable
            ? "This shortcut is unavailable. Choose another combination."
            : "Could not save the shortcut. Check write access to the app folder.";
        ShortcutError.Visibility = Visibility.Visible;
        LiveRegion.Announce(ShortcutError);
    }

    private void CancelShortcut(object sender, RoutedEventArgs e)
    {
        RefreshShortcut();
        EditShortcut.Focus();
    }

    private void Done(object sender, RoutedEventArgs e) => Close();

    private void HandleKey(object sender, KeyEventArgs e)
    {
        if (e.Key != Key.Escape) return;
        if (Modifiers.IsDropDownOpen || ShortcutKey.IsDropDownOpen) return;
        e.Handled = true;
        if (ShortcutEditor.IsVisible) CancelShortcut(sender, e);
        else Close();
    }
}
