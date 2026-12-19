using System;
using System.IO;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Threading;

namespace AudioBalanceLock;

internal static partial class Program
{
    static partial void CheckUpdates();

    [STAThread]
    private static int Main(string[] args)
    {
        CheckInstallerDialog();
        var app = new Application { ShutdownMode = ShutdownMode.OnExplicitShutdown };
        app.Startup += async (_, _) =>
        {
            try
            {
                CheckUpdates();
                MicButtonChecks.Run();
                CheckMicOverlays();
                CheckTrayPlacement();
                CheckTrayPromotion();
                if (args.Length == 1) Directory.CreateDirectory(args[0]);
                foreach (bool dark in new[] { false, true })
                {
#pragma warning disable WPF0001
                    app.ThemeMode = dark ? ThemeMode.Dark : ThemeMode.Light;
#pragma warning restore WPF0001
                    NativeTray.Muted = NativeTray.Rear = dark;
                    var update = AppDialog.Update(new Version(1, 8, 5));
                    var warning = new AppDialog("Could not mute all microphones",
                        "Windows could not mute every requested input. A microphone may still be live.") { Topmost = true };
                    var settings = new SettingsWindow(0, () => { });
                    var menu = new TrayMenuWindow(0, 0, 0, () => { }, () => { });
                    var balance = new BalanceWindow(0);
                    var prompt = new MicPrompt(dark ? 0x80000001u : 1u, () => { });
                    foreach (var (name, window) in new (string, Window)[] {
                        ("balance", balance), ("tray", menu), ("settings", settings), ("prompt", prompt),
                        ("update", update), ("warning", warning) })
                    {
                        window.WindowStartupLocation = WindowStartupLocation.Manual;
                        window.Left = window.Top = -4000;
                        window.ShowActivated = false;
                        window.Show();
                        await window.Dispatcher.InvokeAsync(window.UpdateLayout, DispatcherPriority.ApplicationIdle);
                        if (args.Length == 1)
                            Capture(window, Path.Combine(args[0], $"{name}-{(dark ? "dark" : "light")}.png"));
                        if (window == settings) CheckSettings(settings);
                        if (window == update && (!update.Accept.IsVisible || !update.Dismiss.IsDefault ||
                            !update.Dismiss.IsCancel || update.Accept.IsDefault ||
                            !update.Details.Text.Contains("1.8.5") || update.ActionLabel.Text != "_Update and restart"))
                            throw new Exception("Update confirmation must require an explicit action.");
                        if (window == warning && (warning.Accept.IsVisible || !warning.Dismiss.IsVisible || !warning.Topmost))
                            throw new Exception("Unexpected warning actions.");
                        if (window == menu && menu.Commands.Items.Count != 7) throw new Exception("Tray command count");
                        if (window == balance)
                        {
                            if (balance.RearControls.IsVisible != dark) throw new Exception("Rear controls");
                            CheckPlaybackSwitch(balance);
                        }
                        if (window == prompt && (prompt.Attempt.Text.Length > 0) != dark) throw new Exception("Prompt reason");
                        window.Close();
                    }
                }
                await CheckDialogActions();
                await CheckDialogKeyboard();
                Console.WriteLine("Light and dark view checks passed.");
                Dispatcher.ExitAllFrames();
            }
            catch (Exception error)
            {
                Console.Error.WriteLine(error);
                app.Shutdown(1);
            }
        };
        int result = app.Run();
        if (result == 0)
        {
            // The tray releases its mutex before relaunch. XAML must still load.
            CheckInstallerDialog();
            app.Shutdown();
            Dispatcher.Run();
        }
        return result;
    }

    // The update helper runs on an STA without an Application or App.xaml.
    private static void CheckInstallerDialog()
    {
        var dialog = new AppDialog("Update failed", "Could not install the update.")
        {
            WindowStartupLocation = WindowStartupLocation.Manual, Left = -4000, Top = -4000,
            ShowInTaskbar = false, Opacity = 0
        };
        bool themed = false;
        dialog.ContentRendered += (_, _) =>
        {
            themed = dialog.Background != null && dialog.Details.Foreground != null;
            dialog.Dismiss.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
        };
        dialog.ShowDialog();
        if (!themed) throw new Exception("Installer warning has no theme.");
    }

    private static async Task CheckDialogActions()
    {
        var owner = new Window { ShowActivated = false, ShowInTaskbar = false, Left = -4000, Top = -4000 };
        owner.Show();
        foreach (var action in new[] { "cancel", "close", "accept" })
        {
            var dialog = AppDialog.Update(new Version(2, 0));
            dialog.ShowActivated = false;
            dialog.Opacity = 0;
            var result = dialog.PresentAsync(owner);
            if (owner.IsEnabled || dialog.Owner != owner) throw new Exception("Missing confirmation owner.");
            if (action == "close") dialog.Close();
            else (action == "accept" ? dialog.Accept : dialog.Dismiss).RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
            if (await result != (action == "accept") || !owner.IsEnabled)
                throw new Exception("Incorrect update decision or owner state.");
        }
        var confirmation = AppDialog.Update(new Version(2, 0));
        confirmation.ShowActivated = false;
        confirmation.Opacity = 0;
        var pending = confirmation.PresentAsync(owner);
        owner.Close();
        if (await pending.WaitAsync(TimeSpan.FromSeconds(3)))
            throw new Exception("Closing About cannot authorize an update.");
    }

    private static void CheckTrayPromotion()
    {
        const string exe = @"C:\Apps\AudioBalanceLock.exe";
        var folder = Guid.NewGuid();
        if (!TrayPromotion.Matches($@"{folder:B}\audiobalancelock.exe", exe,
                id => id == folder ? @"C:\Apps" : null) ||
            TrayPromotion.Matches($@"{folder:B}\AudioBalanceLock.exe", exe, _ => null))
            throw new Exception("Known folder matching failed.");

        // Never exercise this test against the user's real notification area.
        string path = $@"Software\AudioBalanceLock.Tests.{Guid.NewGuid():N}";
        using var user = Microsoft.Win32.Registry.CurrentUser;
        try
        {
            using var root = user.CreateSubKey(path);
            Microsoft.Win32.RegistryKey Add(string name, string executable, int uid)
            {
                var icon = root.CreateSubKey(name);
                icon.SetValue("ExecutablePath", executable);
                icon.SetValue("UID", uid);
                return icon;
            }
            using var speaker = Add("1", exe, 1);
            using var other = Add("2", @"C:\Other\AudioBalanceLock.exe", 2);
            using var mic = Add("3", exe, 2);
            using var readOnly = user.OpenSubKey(path)!;
            if (!TrayPromotion.Promote(readOnly, 2, exe) || mic.GetValue("IsPromoted") is not 1 ||
                speaker.GetValue("IsPromoted") != null || other.GetValue("IsPromoted") != null ||
                TrayPromotion.Promote(readOnly, 2, exe))
                throw new Exception("Only the microphone should be promoted, once.");
            mic.SetValue("IsPromoted", 0);
            if (!TrayPromotion.Promote(readOnly, 2, exe)) throw new Exception("Hidden mic was skipped.");
            if (!TrayPromotion.Promote(readOnly, 1, exe) || speaker.GetValue("IsPromoted") is not 1 ||
                mic.GetValue("IsPromoted") is not 1 || other.GetValue("IsPromoted") != null ||
                TrayPromotion.Promote(readOnly, 1, exe))
                throw new Exception("Balance should be promoted independently, once.");
            mic.SetValue("IsPromoted", 0);
            using var duplicate = Add("4", exe, 2);
            if (TrayPromotion.Promote(readOnly, 2, exe) || mic.GetValue("IsPromoted") is not 0 ||
                duplicate.GetValue("IsPromoted") != null)
                throw new Exception("Ambiguous tray identities must be left alone.");
        }
        finally
        {
            user.DeleteSubKeyTree(path, throwOnMissingSubKey: false);
        }
    }

    private static void CheckTrayPlacement()
    {
        Rect bar = new(0, 100, 800, 48);
        Rect[] icons = [new(520, 100, 30, 48), new(460, 100, 30, 48),
                        new(490, 100, 30, 48), new(550, 50, 30, 48)];
        if (TrayPlacement.Plan(bar, icons, 475, 124) != (1, 2, icons[2]))
            throw new Exception("Move should target the closest visible icon to the right.");
        if (TrayPlacement.Plan(bar, icons, 535, 124).Remaining != 0)
            throw new Exception("The rightmost icon should stay in place.");
        var mic = new Point(535, 124);
        if (TrayPlacement.Plan(bar, icons, 475, 124, mic) != (1, 1, icons[2]) ||
            TrayPlacement.Plan(bar, icons, 505, 124, mic) != (2, 0, Rect.Empty))
            throw new Exception("Balance should stop immediately to the left of Microphone.");
        if (TrayPlacement.Plan(bar, icons, 475, 124, new Point(505, 124)).Index >= 0 ||
            TrayPlacement.Plan(bar, icons, 475, 124, new Point(565, 124)).Index >= 0)
            throw new Exception("Do not move Balance when the reserved microphone slot is invalid.");
        if (TrayPlacement.Plan(bar, icons, 565, 74).Index >= 0 ||
            TrayPlacement.Plan(bar, [icons[1], icons[1]], 475, 124).Index >= 0)
            throw new Exception("Hidden or ambiguous icons must not receive keyboard input.");
    }

    private static void CheckPlaybackSwitch(BalanceWindow window)
    {
        NativeTray.Headphones = true;
        window.PlaybackChanged(0);
        if (NativeTray.Preview != null || window.OutputPicker.SelectedItem is not "Automatic · Headphones" || window.FrontBalance.Position != 35)
            throw new Exception("The dialog did not follow playback.");
        window.PlaybackChanged(-1);
        if (window.FrontBalance.Position != 30 || NativeTray.Preview is not (0, 30))
            throw new Exception("The tray wheel missed the active output.");
        NativeTray.Preview = null;
        window.OutputPicker.SelectedIndex = 2;
        NativeTray.Headphones = false;
        window.PlaybackChanged(0);
        if (window.OutputPicker.SelectedIndex != 2 || NativeTray.Preview != null)
            throw new Exception("Automatic routing replaced a manual selection.");
        window.OutputPicker.SelectedIndex = 0;
        if (window.FrontBalance.Position != (NativeTray.Rear ? 18 : -25) || NativeTray.Preview != null)
            throw new Exception("Returning to automatic mode should read the current device without previewing.");
    }

    private static void CheckSettings(SettingsWindow settings)
    {
        if (settings.Balance.Content is not "Balance" || !settings.TrayAction.Text.Contains("Balance"))
            throw new Exception("Unexpected tray icon label.");
        if (settings.Both.IsChecked != true || settings.UnmutePrompts.IsChecked != true)
            throw new Exception("Failed to read tray preferences.");
        if (settings.AllMicrophones.IsChecked != true) throw new Exception("Missing microphone scope.");
        settings.AllMicrophones.IsChecked = false;
        if (NativeTray.Options.HasFlag(TrayOptions.AllMicrophones)) throw new Exception("Scope was not saved.");
        settings.AllMicrophones.IsChecked = true;
        if (settings.MuteGlow.IsChecked != false) throw new Exception("Glow should start disabled.");
        settings.MuteGlow.IsChecked = true;
        if (!NativeTray.Options.HasFlag(TrayOptions.MuteGlow)) throw new Exception("Glow was not saved.");
        settings.MuteGlow.IsChecked = false;
        settings.UnmutePrompts.IsChecked = false;
        if (NativeTray.Options.HasFlag(TrayOptions.UnmutePrompts)) throw new Exception("Toggle was not saved.");
        settings.UnmutePrompts.IsChecked = true;
        settings.EditShortcut.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
        if (settings.Modifiers.SelectedValue is not 3u || settings.ShortcutKey.SelectedValue is not 77u)
            throw new Exception("Unexpected shortcut.");
        NativeTray.ShortcutResult = ShortcutResult.Unavailable;
        settings.SaveShortcutButton.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
        if (!settings.ShortcutError.IsVisible || !settings.ShortcutEditor.IsVisible)
            throw new Exception("Shortcut conflict not shown.");
        NativeTray.ShortcutResult = ShortcutResult.Success;
        settings.SaveShortcutButton.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
        if (settings.ShortcutEditor.IsVisible) throw new Exception("Shortcut editor did not close.");
    }

    private static void Capture(Window window, string path)
    {
        // Capture only WPF's client area, excluding native frames and desktop content.
        var root = (FrameworkElement)VisualTreeHelper.GetChild(window, 0);
        if (window is SettingsWindow)
        {
            // The runner's desktop can be shorter than the settings content.
            // Lay out the client visual independently of the HWND height limit.
            var width = root.RenderSize.Width;
            root.Measure(new Size(width, double.PositiveInfinity));
            root.Arrange(new Rect(0, 0, width, root.DesiredSize.Height));
        }
        var size = root.RenderSize;
        var bitmap = new RenderTargetBitmap((int)Math.Ceiling(size.Width * 2),
            (int)Math.Ceiling(size.Height * 2), 192, 192, PixelFormats.Pbgra32);
        bitmap.Render(root);
        var encoder = new PngBitmapEncoder();
        encoder.Frames.Add(BitmapFrame.Create(bitmap));
        using var file = File.Create(path);
        encoder.Save(file);
    }
}
