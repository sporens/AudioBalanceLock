using System;
using System.Diagnostics;
using System.Threading;
using System.Threading.Tasks;
using System.Windows;
using AudioBalanceLock.Updates;

namespace AudioBalanceLock;

public partial class App
{
    private readonly CancellationTokenSource updateCancellation = new();

    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);
        if (!UpdateInstaller.CompleteRestart(e.Args))
            _ = OfferUpdateAsync(updateCancellation.Token);
    }

    protected override void OnExit(ExitEventArgs e)
    {
        updateCancellation.Cancel();
        base.OnExit(e);
    }

    private async Task OfferUpdateAsync(CancellationToken cancellation)
    {
        GitHubReleases.Release? release;
        try
        {
            release = await GitHubReleases.CheckAsync(cancellation);
        }
        catch (OperationCanceledException) when (cancellation.IsCancellationRequested)
        {
            return;
        }
        catch (Exception error)
        {
            Trace.TraceWarning("Could not check GitHub for an update: {0}", error);
            return;
        }

        if (release == null || cancellation.IsCancellationRequested || restartRequested || showingBalanceError)
            return;

        try
        {
            if (!UpdateInteraction.Confirm(release.Version)) return;
            using var update = await UpdateInstaller.PrepareAsync(release, cancellation);
            if (cancellation.IsCancellationRequested || restartRequested) return;

            update.Start();
            Shutdown();
        }
        catch (Exception error)
        {
            if (!cancellation.IsCancellationRequested)
                UpdateInteraction.ShowError($"Could not prepare the update.\n\n{error.Message}");
        }
    }
}

internal static partial class Program
{
    static partial void HandleStartupCommand(string[] args, ref int? exitCode)
    {
        if (UpdateInstaller.IsApplyCommand(args))
            exitCode = UpdateInstaller.Apply(args);
    }
}
