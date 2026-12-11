using System;
using System.Diagnostics;
using System.Windows;

namespace AudioBalanceLock.Updates;

internal static class UpdateInteraction
{
    internal static bool Confirm(Version version, nint owner) => NativeTray.ConfirmAction(owner,
        $"Audio Balance Lock {version} is available.",
        "Download the GitHub release and restart to install it.",
        "Update and restart", warning: false);

    internal static void ShowError(string message)
    {
        Trace.TraceError("{0}", message);
        MessageBox.Show(message, "Audio Balance Lock", MessageBoxButton.OK, MessageBoxImage.Warning);
    }
}
