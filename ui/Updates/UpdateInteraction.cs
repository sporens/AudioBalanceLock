using System.Diagnostics;

namespace AudioBalanceLock.Updates;

internal static class UpdateInteraction
{
    internal static void ShowError(string message)
    {
        Trace.TraceError("{0}", message);
        AppDialog.Warn("Update failed", message);
    }
}
