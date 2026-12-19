using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Input;

namespace AudioBalanceLock;

internal partial class AppDialog : Window
{
    private bool accepted;

    internal AppDialog(string heading, string details, string? action = null)
    {
        InitializeComponent();
        // The standalone update installer can run before App is created.
#pragma warning disable WPF0001
        if (Application.Current == null) ThemeMode = ThemeMode.System;
#pragma warning restore WPF0001
        MaxHeight = SystemParameters.WorkArea.Height;
        Heading.Text = heading;
        Details.Text = details;
        AutomationProperties.SetName(this, heading);
        AutomationProperties.SetHelpText(this, details);
        if (action != null)
        {
            ActionLabel.Text = "_" + action;
            AutomationProperties.SetName(Accept, action);
            Accept.Visibility = Visibility.Visible;
            DismissLabel.Text = "_Cancel";
        }
        AutomationProperties.SetName(Dismiss, action == null ? "Close" : "Cancel");
        Loaded += (_, _) => Dismiss.Focus();
        CommandBindings.Add(new CommandBinding(ApplicationCommands.Copy, CopyDialog));
    }

    internal static AppDialog Update(Version version)
    {
        var dialog = new AppDialog("Update available",
            $"Download version {version} from GitHub? Audio Balance Lock will verify the download and restart to install it.",
            "Update and restart");
        dialog.Symbol.Text = "\uE895";
        AutomationProperties.SetName(dialog.Symbol, "Update");
        dialog.Symbol.SetResourceReference(ForegroundProperty, "AccentFillColorDefaultBrush");
        return dialog;
    }

    internal string CopyText
    {
        get
        {
            string buttons = AutomationProperties.GetName(Dismiss);
            if (Accept.Visibility == Visibility.Visible)
                buttons = AutomationProperties.GetName(Accept) + "    " + buttons;
            return $"{Title}\r\n\r\n{Heading.Text}\r\n{Details.Text}\r\n\r\n{buttons}";
        }
    }

    private void CopyDialog(object sender, ExecutedRoutedEventArgs e)
    {
        try { Clipboard.SetText(CopyText); }
        catch (ExternalException error) { Trace.TraceWarning("Clipboard unavailable: {0}", error.Message); }
        e.Handled = true;
    }

    protected override void OnPreviewKeyDown(KeyEventArgs e)
    {
        if (Keyboard.Modifiers == ModifierKeys.None && e.Key is Key.PageUp or Key.PageDown)
        {
            if (e.Key == Key.PageUp) Body.PageUp();
            else Body.PageDown();
            e.Handled = true;
        }
        base.OnPreviewKeyDown(e);
    }

    private void AcceptAction(object sender, RoutedEventArgs e)
    {
        accepted = true;
        Close();
    }

    private void DismissAction(object sender, RoutedEventArgs e) => Close();

    // ShowDialog disables every window on this thread, including the microphone
    // controls. Limit modality to the window that requested the confirmation.
    internal async Task<bool> PresentAsync(Window? owner = null)
    {
        var closed = new TaskCompletionSource<bool>(TaskCreationOptions.RunContinuationsAsynchronously);
        Closed += (_, _) => closed.TrySetResult(accepted);
        if (owner is not { IsVisible: true, IsEnabled: true }) owner = null;
        if (owner != null)
        {
            Owner = owner;
            WindowStartupLocation = WindowStartupLocation.CenterOwner;
            ShowInTaskbar = false;
            owner.IsEnabled = false;
        }
        try
        {
            Show();
            return await closed.Task;
        }
        finally
        {
            if (owner != null) owner.IsEnabled = true;
        }
    }

    internal static async void Warn(string heading, string message, Window? owner = null, bool urgent = false)
    {
        try
        {
            var dialog = new AppDialog(heading, message) { Topmost = urgent };
            if (Application.Current == null) dialog.ShowDialog();
            else await dialog.PresentAsync(owner);
        }
        catch (Exception error)
        {
            EmergencyWarning(heading, message, error, urgent);
        }
    }

    // Independent of WPF resources, styles and the dispatcher. Never grant
    // consent or restart from a fallback notification.
    internal static void EmergencyWarning(string heading, string message, Exception error, bool urgent = false)
    {
        Trace.TraceError("Could not display warning {0}: {1}. {2}", heading, message, error);
        const uint warning = 0x30, topmost = 0x40000, foreground = 0x10000;
        if (MessageBoxW(0, message, heading, warning | (urgent ? topmost | foreground : 0)) == 0)
            Trace.TraceError("Windows could not display the emergency warning: {0}", Marshal.GetLastWin32Error());
    }

    [DllImport("user32.dll", CharSet = CharSet.Unicode, ExactSpelling = true, SetLastError = true)]
    private static extern int MessageBoxW(nint owner, string text, string caption, uint type);
}
