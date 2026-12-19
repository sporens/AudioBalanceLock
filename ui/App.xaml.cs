using System;
using System.Diagnostics;
using System.IO;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Interop;

namespace AudioBalanceLock;

public partial class App : Application
{
    private MicRing? micRing;
    private MicPrompt? micPrompt;
    private uint lastPrompt;
    private BalanceWindow? balanceWindow;
    private BalanceNotice? restoreNotice;
    private BalanceNotice? moveNotice;
    private TrayMenuWindow? trayMenu;
    private AboutWindow? aboutWindow;
    private SettingsWindow? settingsWindow;
    private bool showingBalanceError;
    private bool restartRequested;
    // Only the dispatcher can assign ownership of the next launch.
    private bool installingUpdate = false;

    [STAThread]
    public static int Start(string[] args)
    {
        var app = new App();
        app.InitializeComponent();
        bool startup = args.Length == 1 && args[0].Equals("--startup", StringComparison.OrdinalIgnoreCase);
        app.Startup += (_, _) => app.ApplyMicRingSetting();
        int result = NativeTray.RunBalanceTray(startup, app.ShowBalance, () => app.Run(),
            app.RequestShutdown, app.ShowRestoreNotice, app.ShowTrayMenu, app.ShowMoveNotice,
            app.MicrophoneChanged, app.ShowNativeWarning,
            () => app.Dispatcher.BeginInvoke(new Action(TrayPlacement.OnFirstDisplay)), app.PlaybackChanged);
        // The tray has finished cleaning up and released the single-instance mutex.
        if (result != 0 || !app.restartRequested) return result;
        int exitCode = Relaunch();
        app.Shutdown();
        System.Windows.Threading.Dispatcher.Run();
        return exitCode;
    }

    private void ShowNativeWarning(string heading, string message, bool urgent)
    {
        // Finish the native command and any Settings refresh before showing UI.
        // Startup warnings are also queued until WPF starts its dispatcher.
        if (Dispatcher.HasShutdownStarted) return;
        Dispatcher.BeginInvoke(new Action(() =>
        {
            if (Dispatcher.HasShutdownStarted) return;
            // Closing Settings must never dismiss a microphone safety warning.
            var owner = !urgent && settingsWindow is { IsActive: true } ? settingsWindow : null;
            AppDialog.Warn(heading, message, owner, urgent);
        }));
    }

    private void PlaybackChanged(int steps)
    {
        var window = balanceWindow;
        if (window == null || Dispatcher.HasShutdownStarted) return;
        Dispatcher.BeginInvoke(new Action(() =>
        {
            if (window == balanceWindow && window.IsVisible) window.PlaybackChanged(steps);
        }));
    }

    private void MicrophoneChanged()
    {
        if (Dispatcher.HasShutdownStarted) return;
        try
        {
            uint token = NativeTray.PendingMicPrompt();
            // Dismiss stale consent even if refreshing Explorer's overlay fails.
            if (token != lastPrompt)
            {
                lastPrompt = token;
                micPrompt?.Close();
                if (token != 0) ShowMicPrompt(token);
            }
            micRing?.Refresh();
        }
        catch (Exception error)
        {
            Trace.TraceError("Could not update the microphone UI: {0}", error);
        }
    }

    private void ShowMicPrompt(uint token)
    {
        var prompt = new MicPrompt(token, () => NativeTray.AcceptMicPrompt(token));
        prompt.Closed += (_, _) => micPrompt = null;
        micPrompt = prompt;
        prompt.Show();
    }

    internal void ApplyMicRingSetting()
    {
        try
        {
            if (NativeTray.GetTrayOptions().HasFlag(TrayOptions.MicRing))
                (micRing ??= new MicRing()).Start();
            else
                micRing?.Stop();
        }
        catch (Exception error)
        {
            Trace.TraceWarning("Could not initialize the optional microphone overlay: {0}", error);
            micRing?.Stop();
        }
    }

    private void RequestShutdown() => Dispatcher.BeginInvoke(new Action(() => Shutdown()));

    private static int Relaunch()
    {
        try
        {
            var launch = new ProcessStartInfo(Environment.ProcessPath
                ?? throw new InvalidOperationException("The executable path is unavailable."));
            string entryPath = Environment.GetCommandLineArgs()[0];
            if (Path.GetFileName(launch.FileName).Equals("dotnet.exe", StringComparison.OrdinalIgnoreCase) &&
                entryPath.EndsWith(".dll", StringComparison.OrdinalIgnoreCase))
            {
                launch.ArgumentList.Add(entryPath);
            }

            using var process = Process.Start(launch) ?? throw new InvalidOperationException("Windows did not start the app.");
            return 0;
        }
        catch (Exception error)
        {
            Trace.TraceError("Could not restart Audio Balance Lock: {0}", error);
            const string heading = "Could not restart Audio Balance Lock";
            try { new AppDialog(heading, error.Message).ShowDialog(); }
            catch (Exception dialogError) { AppDialog.EmergencyWarning(heading, error.Message, dialogError); }
            return 1;
        }
    }

    private void ShowRestoreNotice(nint owner)
    {
        if (restoreNotice != null || Dispatcher.HasShutdownStarted) return;

        // Keep managed exceptions inside the callback boundary.
        try
        {
            var notice = new BalanceNotice("Balance restored", "Your saved left/right balance is active.");
            new WindowInteropHelper(notice).Owner = owner;
            notice.Closed += (_, _) => restoreNotice = null;
            restoreNotice = notice;
            notice.Show();
        }
        catch (Exception error)
        {
            restoreNotice = null;
            Trace.TraceError("Could not show the balance notification: {0}", error);
        }
    }

    private void ShowMoveNotice(nint owner, string title, int pan)
    {
        if (Dispatcher.HasShutdownStarted) return;

        try
        {
            string window = string.IsNullOrWhiteSpace(title) ? "Untitled window" : title;
            string position = pan switch
            {
                < 0 => $"{-pan}% left",
                > 0 => $"{pan}% right",
                _ => "centered"
            };
            const string heading = "Window balance adjusted";
            string message = $"{window}\nApplied pan is {position}.";

            if (moveNotice != null)
            {
                moveNotice.UpdateMessage(heading, message);
                return;
            }

            var notice = new BalanceNotice(heading, message);
            new WindowInteropHelper(notice).Owner = owner;
            notice.Closed += (_, _) => moveNotice = null;
            moveNotice = notice;
            notice.Show();
        }
        catch (Exception error)
        {
            moveNotice = null;
            Trace.TraceError("Could not show the window movement notification: {0}", error);
        }
    }

    private void ShowTrayMenu(nint owner, int x, int y)
    {
        if (showingBalanceError || restartRequested || Dispatcher.HasShutdownStarted) return;

        try
        {
            balanceWindow?.Close();
            if (trayMenu != null)
            {
                trayMenu.Activate();
                return;
            }

            var menu = new TrayMenuWindow(owner, x, y, () => ShowSettings(owner), () => ShowAbout(owner));
            var interop = new WindowInteropHelper(menu) { Owner = owner };
            menu.Loaded += (_, _) =>
            {
                NativeTray.PositionBalancePopup(interop.Handle, x, y);
                menu.Activate();
                menu.BeginInteraction(interop.Handle);
            };
            menu.Closed += (_, _) => trayMenu = null;
            trayMenu = menu;
            menu.Show();
        }
        catch (Exception error)
        {
            trayMenu = null;
            Trace.TraceError("Could not open the tray menu: {0}", error);
        }
    }

    private void ShowSettings(nint owner)
    {
        if (Dispatcher.HasShutdownStarted) return;
        if (settingsWindow != null)
        {
            settingsWindow.Activate();
            return;
        }

        try
        {
            var window = new SettingsWindow(owner, ApplyMicRingSetting);
            new WindowInteropHelper(window).Owner = owner;
            window.Closed += (_, _) => settingsWindow = null;
            settingsWindow = window;
            window.Show();
        }
        catch (Exception error)
        {
            settingsWindow = null;
            Trace.TraceError("Could not open Settings: {0}", error);
            AppDialog.Warn("Could not open Settings", error.GetBaseException().Message);
        }
    }

    private void ShowAbout(nint owner)
    {
        if (Dispatcher.HasShutdownStarted) return;

        try
        {
            if (aboutWindow != null)
            {
                aboutWindow.Activate();
                return;
            }

            Func<Window, Action<string>, Task>? checkForUpdates = null;
            ConfigureAboutUpdates(ref checkForUpdates);
            var window = new AboutWindow(checkForUpdates);
            new WindowInteropHelper(window).Owner = owner;
            window.Closed += (_, _) => aboutWindow = null;
            aboutWindow = window;
            window.Show();
        }
        catch (Exception error)
        {
            aboutWindow = null;
            Trace.TraceError("Could not open the About window: {0}", error);
            AppDialog.Warn("Could not open About", error.GetBaseException().Message);
        }
    }

    partial void ConfigureAboutUpdates(ref Func<Window, Action<string>, Task>? checkForUpdates);

    private void ShowBalance(nint owner, int x, int y)
    {
        if (showingBalanceError || restartRequested || Dispatcher.HasShutdownStarted) return;

        try
        {
            trayMenu?.Close();
            if (balanceWindow != null)
            {
                balanceWindow.Close();
                return;
            }

            var window = new BalanceWindow(owner);
            var interop = new WindowInteropHelper(window) { Owner = owner };
            window.Loaded += (_, _) =>
            {
                NativeTray.PositionBalancePopup(interop.Handle, x, y);
                // A switch to surround sound can add two rows below the visible work area.
                window.SizeChanged += (_, change) =>
                {
                    if (change.HeightChanged && window.IsVisible)
                        NativeTray.PositionBalancePopup(interop.Handle, x, y);
                };
                window.FocusBalance();
                window.WatchOutsideClicks(interop.Handle);
            };
            window.Closed += (_, _) => balanceWindow = null;
            balanceWindow = window;
            window.Show();
        }
        catch (Exception error)
        {
            HandleBalanceError(error);
        }
    }

    private async void HandleBalanceError(Exception error)
    {
        Trace.TraceError("Could not open the balance window: {0}", error);
        showingBalanceError = true;
        try
        {
            CleanUpBalanceEdit();
            var dialog = new AppDialog("Could not open audio balance", error.GetBaseException().Message,
                installingUpdate ? null : "Restart Audio Balance Lock");
            restartRequested = await dialog.PresentAsync();
            // Leave the tray loop to release the instance mutex, keeping WPF
            // available until we know whether the replacement process started.
            if (restartRequested)
            {
                micRing?.Stop();
                System.Windows.Threading.Dispatcher.ExitAllFrames();
            }
        }
        catch (Exception dialogError)
        {
            AppDialog.EmergencyWarning("Could not open audio balance", error.GetBaseException().Message, dialogError);
        }
        finally
        {
            showingBalanceError = false;
        }
    }

    private void CleanUpBalanceEdit()
    {
        try
        {
            if (balanceWindow != null)
                balanceWindow.Close(); // OnClosed ends the balance edit.
            else
                NativeTray.EndBalanceEdit();
        }
        catch (Exception error)
        {
            Trace.TraceError("Could not clean up the balance window: {0}", error);
        }
        finally
        {
            balanceWindow = null;
        }
    }
}

internal static partial class Program
{
    [STAThread]
    public static int Main(string[] args)
    {
        int? exitCode = null;
        HandleStartupCommand(args, ref exitCode);
        return exitCode ?? App.Start(args);
    }

    static partial void HandleStartupCommand(string[] args, ref int? exitCode);
}
