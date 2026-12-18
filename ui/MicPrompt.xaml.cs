using System;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Input;

namespace AudioBalanceLock;

public partial class MicPrompt : Window
{
    private readonly Action accept;

    internal MicPrompt(uint token, Action accept)
    {
        this.accept = accept;
        InitializeComponent();
        if (NativeTray.GetTrayOptions().HasFlag(TrayOptions.AllMicrophones))
        {
            Question.Text = "Unmute microphones?";
            UnmuteEffect.Text = "This can let apps hear you through more than one microphone.";
        }
        const uint unmuteAttempt = 0x80000000; // AudioMonitor::UnmuteAttempt
        bool attempted = (token & unmuteAttempt) != 0;
        if (attempted)
        {
            Attempt.Text = "Audio Balance Lock restored mute after an external unmute attempt.";
            AppNames.Text = Reason.Text = "";
        }
        Loaded += async (_, _) =>
        {
            var ids = new uint[3];
            int count = NativeTray.MicPromptProcesses(token, ids, ids.Length);
            if (count == 0) return;
            var names = await Task.Run(() => DescribeApps(ids, count));
            if (!IsVisible || NativeTray.PendingMicPrompt() != token) return;
            // Active sessions identify listeners, not the source of a mute change.
            if (attempted) Attempt.Text += " Microphone in use by ";
            AppNames.Text = names;
            if (attempted) Reason.Text = ".";
            LiveRegion.Announce(Request);
        };
    }

    internal static string DescribeApps(uint[] ids, int count)
    {
        var names = ids.Take(count).Select(AppName).Distinct(StringComparer.OrdinalIgnoreCase).ToArray();
        if (count > ids.Length) return string.Join(", ", names) + " and other apps";
        return names.Length switch
        {
            0 => "An app",
            1 => names[0],
            2 => names[0] + " and " + names[1],
            _ => string.Join(", ", names[..^1]) + ", and " + names[^1]
        };
    }

    private static string AppName(uint id)
    {
        const string unknown = "An unidentified app";
        if (id == 0) return unknown;
        string name = unknown;
        try
        {
            using var process = Process.GetProcessById((int)id);
            name = process.ProcessName;
            var path = process.MainModule?.FileName;
            if (path != null && !new Uri(path).IsUnc)
            {
                name = Path.GetFileName(path);
                var description = FileVersionInfo.GetVersionInfo(path).FileDescription?.Trim();
                if (!string.IsNullOrWhiteSpace(description) && description.Length <= 64 &&
                    !description.Any(char.IsControl)) return description;
            }
        }
        catch (Exception error)
        {
            // A protected process or one that just exited may have no readable metadata.
            Trace.TraceInformation("Microphone application lookup failed: {0}", error.Message);
        }
        return name;
    }

    private void KeepMuted(object sender, RoutedEventArgs e) => Close();

    private void Unmute(object sender, RoutedEventArgs e)
    {
        Close();
        accept();
    }

    protected override void OnKeyDown(KeyEventArgs e)
    {
        if (e.Key == Key.Escape)
        {
            e.Handled = true;
            Close();
        }
        else base.OnKeyDown(e);
    }
}
