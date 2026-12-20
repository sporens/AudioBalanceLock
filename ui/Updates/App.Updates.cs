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
    private CancellationTokenSource? updateOperation;
    private bool startupLookup;

    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);
        if (!UpdateInstaller.CompleteRestart(e.Args) && GitHubReleases.CanCheck)
            _ = CheckForUpdatesAsync();
    }

    protected override void OnExit(ExitEventArgs e)
    {
        updateCancellation.Cancel();
        base.OnExit(e);
    }

    partial void ConfigureAboutUpdates(ref Func<Window, Action<string>, Task>? checkForUpdates)
    {
        if (GitHubReleases.CanCheck) checkForUpdates = CheckForUpdatesAsync;
    }

    private async Task CheckForUpdatesAsync(Window? owner = null, Action<string>? report = null)
    {
        bool manual = owner != null;
        if (updateOperation != null && !(manual && startupLookup))
        {
            report?.Invoke("An update check is already in progress.");
            return;
        }

        // A manual check supersedes only a background metadata request.
        // Never interrupt a confirmation dialog, download or installation.
        using var operation = CancellationTokenSource.CreateLinkedTokenSource(updateCancellation.Token);
        updateOperation?.Cancel();
        updateOperation = operation;
        startupLookup = !manual;
        var cancellation = operation.Token;
        bool preparingUpdate = false;
        try
        {
            report?.Invoke("Checking for updates…");
            var release = await GitHubReleases.CheckAsync(manual, cancellation);
            if (cancellation.IsCancellationRequested || restartRequested || owner is { IsVisible: false }) return;
            startupLookup = false;
            if (release == null)
            {
                report?.Invoke($"Version {AppInfo.Version} is up to date.");
                return;
            }
            if (showingBalanceError)
            {
                report?.Invoke($"Version {release.Version} is available. Close the error dialog and check again.");
                return;
            }

            report?.Invoke($"Version {release.Version} is available.");
            if (!await AppDialog.Update(release.Version).PresentAsync(owner) ||
                cancellation.IsCancellationRequested || restartRequested) return;

            preparingUpdate = true;
            report?.Invoke("Downloading and verifying the update…");
            using var update = await UpdateInstaller.PrepareAsync(release, cancellation);
            if (cancellation.IsCancellationRequested || restartRequested) return;

            // A balance error may have appeared during confirmation or download.
            // Do not race its restart action against the installer's relaunch.
            if (showingBalanceError)
                throw new InvalidOperationException("Close the audio balance error dialog and try again.");
            installingUpdate = true;
            report?.Invoke("Starting the update installer…");
            await update.StartAsync(cancellation);
            Shutdown();
        }
        catch (Exception error)
        {
            if (cancellation.IsCancellationRequested) return;
            installingUpdate = false;
            string message = preparingUpdate ? "Could not prepare the update." : "Could not check GitHub for updates.";
            if (preparingUpdate && (owner == null || !owner.IsVisible))
                UpdateInteraction.ShowError($"{message}\n\n{error.Message}");
            else
            {
                Trace.TraceWarning("{0} {1}", message, error);
                report?.Invoke($"{message} {error.Message}");
            }
        }
        finally
        {
            if (updateOperation == operation)
            {
                updateOperation = null;
                startupLookup = false;
            }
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
