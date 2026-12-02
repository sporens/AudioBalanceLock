using System;
using System.Diagnostics;
using System.Windows;
using System.Windows.Interop;
using System.Windows.Threading;

namespace AudioBalanceLock;

public partial class App : Application
{
    private BalanceWindow? balanceWindow;
    private RestoreNotice? restoreNotice;
    private RestoreNotice? moveNotice;
    private TrayMenuWindow? trayMenu;

    [STAThread]
    public static int Start(string[] args)
    {
        var app = new App();
        app.InitializeComponent();
        bool startup = args.Length == 1 && args[0].Equals("--startup", StringComparison.OrdinalIgnoreCase);
        return NativeTray.RunBalanceTray(startup, app.ShowBalance, () => app.Run(),
            app.RequestShutdown, app.ShowRestoreNotice, app.ShowTrayMenu, app.ShowMoveNotice);
    }

    private void RequestShutdown() => Dispatcher.BeginInvoke(new Action(() => Shutdown()));

    private void ShowRestoreNotice(nint owner)
    {
        if (restoreNotice != null || Dispatcher.HasShutdownStarted) return;

        // Keep managed exceptions inside the callback boundary.
        try
        {
            var notice = new RestoreNotice();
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

    private void ShowMoveNotice(nint owner, string title, int pan, bool succeeded)
    {
        if (Dispatcher.HasShutdownStarted) return;

        try
        {
            string window = string.IsNullOrWhiteSpace(title) ? "Untitled window" : title;
            string target = pan switch
            {
                < 0 => $"{-pan}% left",
                > 0 => $"{pan}% right",
                _ => "centered"
            };
            string status = succeeded ? $"Target pan is {target}." : $"Could not set target pan to {target}.";
            string message = $"{window}\n{status}";

            if (moveNotice != null)
            {
                moveNotice.UpdateMessage("Audio window moved", message);
                return;
            }

            var notice = new RestoreNotice();
            new WindowInteropHelper(notice).Owner = owner;
            notice.UpdateMessage("Audio window moved", message);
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
        if (Dispatcher.HasShutdownStarted) return;

        try
        {
            balanceWindow?.Close();
            if (trayMenu != null)
            {
                trayMenu.Activate();
                return;
            }

            var menu = new TrayMenuWindow(owner, x, y);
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

    private void ShowBalance(nint owner, int x, int y)
    {
        if (Dispatcher.HasShutdownStarted) return;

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
                window.FocusBalance();
                window.WatchOutsideClicks(interop.Handle);
            };
            window.Closed += (_, _) => balanceWindow = null;
            balanceWindow = window;
            window.Show();
        }
        catch (Exception error)
        {
            balanceWindow = null;
            NativeTray.EndBalanceEdit();
            Trace.TraceError("Could not open the balance window: {0}", error);
            MessageBox.Show("Could not open the balance window.", "Audio Balance Lock",
                MessageBoxButton.OK, MessageBoxImage.Warning);
        }
    }
}

internal static class Program
{
    [STAThread]
    public static int Main(string[] args) => App.Start(args);
}
