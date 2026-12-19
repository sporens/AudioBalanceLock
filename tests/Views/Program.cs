using System;
using System.IO;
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
                    var settings = new SettingsWindow(0, () => { });
                    var menu = new TrayMenuWindow(0, 0, 0, () => { }, () => { });
                    var balance = new BalanceWindow(0);
                    var prompt = new MicPrompt(dark ? 0x80000001u : 1u, () => { });
                    foreach (var (name, window) in new (string, Window)[] {
                        ("balance", balance), ("tray", menu), ("settings", settings), ("prompt", prompt) })
                    {
                        window.WindowStartupLocation = WindowStartupLocation.Manual;
                        window.Left = window.Top = -4000;
                        window.ShowActivated = false;
                        window.Show();
                        await window.Dispatcher.InvokeAsync(window.UpdateLayout, DispatcherPriority.ApplicationIdle);
                        if (args.Length == 1)
                            Capture(window, Path.Combine(args[0], $"{name}-{(dark ? "dark" : "light")}.png"));
                        if (window == settings) CheckSettings(settings);
                        if (window == menu && menu.Commands.Items.Count != 7) throw new Exception("Tray command count");
                        if (window == balance && balance.RearControls.IsVisible != dark) throw new Exception("Rear controls");
                        if (window == prompt && (prompt.Attempt.Text.Length > 0) != dark) throw new Exception("Prompt reason");
                        window.Close();
                    }
                }
                Console.WriteLine("Light and dark view checks passed.");
                app.Shutdown(0);
            }
            catch (Exception error)
            {
                Console.Error.WriteLine(error);
                app.Shutdown(1);
            }
        };
        return app.Run();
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
        if (TrayPlacement.Plan(bar, icons, 565, 74).Index >= 0 ||
            TrayPlacement.Plan(bar, [icons[1], icons[1]], 475, 124).Index >= 0)
            throw new Exception("Hidden or ambiguous icons must not receive keyboard input.");
    }

    private static void CheckSettings(SettingsWindow settings)
    {
        if (settings.Both.IsChecked != true || settings.UnmutePrompts.IsChecked != true)
            throw new Exception("Failed to read tray preferences.");
        if (settings.AllMicrophones.IsChecked != true) throw new Exception("Missing microphone scope.");
        settings.AllMicrophones.IsChecked = false;
        if (NativeTray.Options.HasFlag(TrayOptions.AllMicrophones)) throw new Exception("Scope was not saved.");
        settings.AllMicrophones.IsChecked = true;
        settings.MoveMic.RaiseEvent(new RoutedEventArgs(Button.ClickEvent));
        if (!settings.MoveMic.IsEnabled || !settings.MoveStatus.Text.Contains("main taskbar"))
            throw new Exception("Missing icon should give placement guidance.");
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
