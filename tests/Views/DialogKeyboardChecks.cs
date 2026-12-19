using System;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Input;
using System.Windows.Threading;

namespace AudioBalanceLock;

internal static partial class Program
{
    private static async Task CheckDialogKeyboard()
    {
        foreach (var key in new[] { "U", "C", "R", "\r", "\x1b" })
        {
            var dialog = key == "R"
                ? new AppDialog("Balance unavailable", "An error occurred.", "Restart Audio Balance Lock")
                : AppDialog.Update(new Version(2, 0));
            dialog.ShowInTaskbar = dialog.ShowActivated = false;
            dialog.WindowStartupLocation = WindowStartupLocation.Manual;
            dialog.Left = dialog.Top = -4000;
            var result = dialog.PresentAsync();
            await dialog.Dispatcher.InvokeAsync(dialog.UpdateLayout, DispatcherPriority.ApplicationIdle);
            if (!ApplicationCommands.Copy.CanExecute(null, dialog.Dismiss) ||
                !dialog.CopyText.Contains(dialog.Heading.Text) || !dialog.CopyText.Contains(dialog.Details.Text) ||
                dialog.CopyText.Contains('_') || !dialog.CopyText.EndsWith("Cancel"))
                throw new Exception("Missing dialog copy command or content.");
            var scope = PresentationSource.FromVisual(dialog);
            if (!AccessKeyManager.IsKeyRegistered(scope, key))
                throw new Exception($"Dialog access key missing: {(int)key[0]}");
            AccessKeyManager.ProcessKey(scope, key, false);
            if (await result.WaitAsync(TimeSpan.FromSeconds(2)) != (key is "U" or "R"))
                throw new Exception("Unexpected dialog keyboard action.");
        }
        var warning = new AppDialog("Output unavailable", "Check your device.")
        {
            ShowActivated = false, ShowInTaskbar = false, WindowStartupLocation = WindowStartupLocation.Manual,
            Left = -4000, Top = -4000
        };
        var dismissed = warning.PresentAsync();
        await warning.Dispatcher.InvokeAsync(warning.UpdateLayout, DispatcherPriority.ApplicationIdle);
        AccessKeyManager.ProcessKey(PresentationSource.FromVisual(warning), "C", false);
        if (await dismissed.WaitAsync(TimeSpan.FromSeconds(2))) throw new Exception("Warning accepted an action.");
        Console.WriteLine("Dialog keyboard checks passed.");
    }
}
