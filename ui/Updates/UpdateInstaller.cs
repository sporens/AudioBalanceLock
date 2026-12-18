using System;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Security.Cryptography;
using System.Threading;
using System.Threading.Tasks;

namespace AudioBalanceLock.Updates;

internal static class UpdateInstaller
{
    private const string ApplyArgument = "--apply-release";
    private const string CleanupArgument = "--updated-release";

    internal static async Task<PreparedUpdate> PrepareAsync(GitHubReleases.Release update, CancellationToken cancellation)
    {
        string target = Environment.ProcessPath ?? throw new InvalidOperationException("The executable path is unavailable.");
        string token = Guid.NewGuid().ToString("N");
        string staged = UpdatePath(target, token) + ".download";
        string helper = UpdatePath(target, token) + ".exe";
        try
        {
            string expectedHash = await GitHubReleases.DownloadAsync(update, staged, cancellation).ConfigureAwait(false);
            if (!HashMatches(staged, expectedHash)) throw new InvalidDataException("The release checksum did not match.");

            cancellation.ThrowIfCancellationRequested();
            File.Copy(target, helper);
            return new PreparedUpdate(target, token, expectedHash);
        }
        catch
        {
            TryDelete(staged);
            TryDelete(helper);
            throw;
        }
    }

    internal sealed class PreparedUpdate(string target, string token, string expectedHash) : IDisposable
    {
        private bool started;

        internal void Start()
        {
            var launch = new ProcessStartInfo(UpdatePath(target, token) + ".exe");
            launch.ArgumentList.Add(ApplyArgument);
            launch.ArgumentList.Add(target);
            launch.ArgumentList.Add(token);
            launch.ArgumentList.Add(Environment.ProcessId.ToString(CultureInfo.InvariantCulture));
            launch.ArgumentList.Add(expectedHash);
            using var process = Process.Start(launch) ?? throw new InvalidOperationException("The updater could not start.");
            started = true;
        }

        public void Dispose()
        {
            if (started) return;
            string prefix = UpdatePath(target, token);
            TryDelete(prefix + ".download");
            TryDelete(prefix + ".exe");
        }
    }

    internal static bool IsSha256(string value) => value.Length == 64 && value.AsSpan().IndexOfAnyExcept(
        "0123456789abcdefABCDEF") < 0;

    private static bool HashMatches(string path, string expected)
    {
        using var file = File.OpenRead(path);
        return Convert.ToHexString(SHA256.HashData(file)).Equals(expected, StringComparison.OrdinalIgnoreCase);
    }

    internal static bool IsApplyCommand(string[] args) => args.Length != 0 && args[0] == ApplyArgument;

    internal static int Apply(string[] args)
    {
        if (args.Length != 5 || !Path.IsPathFullyQualified(args[1]) || !IsToken(args[2]) ||
            !int.TryParse(args[3], NumberStyles.None, CultureInfo.InvariantCulture, out int parentId) || parentId <= 0 ||
            !IsSha256(args[4]))
            return 1;

        string target = args[1];
        string token = args[2];
        string prefix = UpdatePath(target, token);
        string staged = prefix + ".download";
        string helper = prefix + ".exe";
        string backup = $"{target}.{token}.previous";
        if (!string.Equals(Environment.ProcessPath, helper, StringComparison.OrdinalIgnoreCase))
            return 1;

        string? originalHash = null;
        bool parentExited = false;
        bool backedUp = false;
        bool replaced = false;
        using var installLock = new Mutex(false, @"Local\AudioBalanceLock.ReleaseUpdate");
        bool ownsLock = false;
        try
        {
            WaitForParent(parentId);
            parentExited = true;
            using var ownExecutable = File.OpenRead(helper);
            originalHash = Convert.ToHexString(SHA256.HashData(ownExecutable));
            try { ownsLock = installLock.WaitOne(30000); }
            catch (AbandonedMutexException) { ownsLock = true; }
            if (!ownsLock) throw new TimeoutException("Another update is still in progress.");
            if (!HashMatches(target, originalHash))
                throw new InvalidDataException("The original executable changed while the update was being prepared.");
            if (!HashMatches(staged, args[4])) throw new InvalidDataException("The staged release checksum did not match.");
            File.Copy(target, backup);
            backedUp = true;
            // Both paths are in the same directory. Rename the verified file over the original.
            File.Move(staged, target, overwrite: true);
            replaced = true;
            StartInstalled(target, token, args[4]);
            KeepPreviousVersion(backup, target + ".previous");
            return 0;
        }
        catch (Exception error)
        {
            string message = $"Could not install the update.\n\n{error.Message}";
            if (parentExited)
            {
                try
                {
                    if (backedUp && (replaced || !File.Exists(target)))
                        File.Move(backup, target, overwrite: true);
                    else if (backedUp)
                        TryDelete(backup);
                }
                catch (Exception recoveryError)
                {
                    message += $"\n\nCould not restore the previous executable. {recoveryError.Message}";
                }
            }
            if (ownsLock)
            {
                installLock.ReleaseMutex();
                ownsLock = false;
            }
            UpdateInteraction.ShowError(message);
            if (parentExited && originalHash != null && File.Exists(target))
            {
                try { StartInstalled(target, token, originalHash); }
                catch (Exception recoveryError)
                {
                    UpdateInteraction.ShowError($"Could not reopen Audio Balance Lock.\n\n{recoveryError.Message}");
                }
            }
            return 1;
        }
        finally
        {
            if (ownsLock) installLock.ReleaseMutex();
            TryDelete(staged);
        }
    }

    private static void WaitForParent(int parentId)
    {
        Process parent;
        try { parent = Process.GetProcessById(parentId); }
        catch (ArgumentException) { return; }

        using (parent)
        {
            if (!parent.WaitForExit(30000)) throw new TimeoutException("Audio Balance Lock is still running.");
        }
    }

    internal static FileStream OpenVerifiedExecutable(string path, string expectedHash)
    {
        var executable = File.OpenRead(path);
        try
        {
            string actual = Convert.ToHexString(SHA256.HashData(executable));
            if (!actual.Equals(expectedHash, StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("The executable changed before launch.");
            return executable;
        }
        catch
        {
            executable.Dispose();
            throw;
        }
    }

    private static void StartInstalled(string target, string token, string expectedHash)
    {
        using var ready = new EventWaitHandle(false, EventResetMode.ManualReset, ReadyEventName(token));
        var launch = new ProcessStartInfo(target);
        launch.ArgumentList.Add(CleanupArgument);
        launch.ArgumentList.Add(token);
        // Verify the final path, including on recovery. Hold a read-only share
        // until Windows has opened the executable so it cannot be swapped mid-launch.
        using var executable = OpenVerifiedExecutable(target, expectedHash);
        using var process = Process.Start(launch) ?? throw new InvalidOperationException("The updated executable could not start.");
        var wait = Stopwatch.StartNew();
        while (wait.Elapsed < TimeSpan.FromSeconds(10))
        {
            if (ready.WaitOne(100)) return;
            if (!process.HasExited) continue;
            if (process.ExitCode == 0) return; // Another tray instance may already be running.
            throw new InvalidOperationException($"The executable exited with error code {process.ExitCode}.");
        }
        // A slow startup or a build with updates disabled can leave the process running without a signal.
        Trace.TraceWarning("The relaunched executable did not confirm tray startup. The previous version is available for recovery.");
    }

    private static void KeepPreviousVersion(string backup, string destination)
    {
        try { File.Move(backup, destination, overwrite: true); }
        catch (IOException error) { Trace.TraceWarning("Previous version retained at {0}: {1}", backup, error.Message); }
        catch (UnauthorizedAccessException error)
        {
            Trace.TraceWarning("Previous version retained at {0}: {1}", backup, error.Message);
        }
    }

    internal static bool CompleteRestart(string[] args)
    {
        if (args.Length != 2 || args[0] != CleanupArgument || !IsToken(args[1]) ||
            Environment.ProcessPath is not string target)
            return false;

        string helper = UpdatePath(target, args[1]) + ".exe";
        if (EventWaitHandle.TryOpenExisting(ReadyEventName(args[1]), out var ready))
        {
            using (ready) ready.Set();
        }
        _ = Task.Run(async () =>
        {
            // The short-lived updater may still have its own executable open.
            for (int attempt = 0; attempt < 30; attempt++)
            {
                if (TryDelete(helper)) return;
                await Task.Delay(500).ConfigureAwait(false);
            }
        });
        return true;
    }

    private static bool IsToken(string value) => Guid.TryParseExact(value, "N", out _);
    private static string ReadyEventName(string token) => $@"Local\AudioBalanceLock.UpdateReady.{token}";
    private static string UpdatePath(string target, string token) => $"{target}.update-{token}";

    private static bool TryDelete(string path)
    {
        try { File.Delete(path); return true; }
        catch (IOException) { return false; }
        catch (UnauthorizedAccessException) { return false; }
    }
}
