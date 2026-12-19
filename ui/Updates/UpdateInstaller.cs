using System;
using System.ComponentModel;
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

    private static bool IsFileBusy(Exception error)
    {
        // A scanner or a mapped executable can temporarily prevent open, rename or launch.
        // ERROR_ACCESS_DENIED, ERROR_SHARING_VIOLATION, ERROR_LOCK_VIOLATION, ERROR_USER_MAPPED_FILE.
        int code = error is Win32Exception native ? native.NativeErrorCode : error.HResult & 0xffff;
        return (error is IOException or UnauthorizedAccessException or Win32Exception) &&
               code is 5 or 32 or 33 or 1224;
    }

    internal static async Task RetryFileAccessAsync(Action operation, CancellationToken cancellation)
    {
        var elapsed = Stopwatch.StartNew();
        int delay = 100;
        while (true)
        {
            cancellation.ThrowIfCancellationRequested();
            try
            {
                operation();
                return;
            }
            catch (Exception error) when (IsFileBusy(error) && elapsed.Elapsed < TimeSpan.FromSeconds(10))
            {
                await Task.Delay(delay, cancellation).ConfigureAwait(false);
                delay = Math.Min(delay * 2, 1000);
            }
        }
    }

    // The helper has no dispatcher. Keep ownership of its named mutex on this thread.
    private static void RetryFileAccess(Action operation) =>
        RetryFileAccessAsync(operation, CancellationToken.None).GetAwaiter().GetResult();

    internal static async Task<PreparedUpdate> PrepareAsync(GitHubReleases.Release update, CancellationToken cancellation)
    {
        string target = Environment.ProcessPath ?? throw new InvalidOperationException("The executable path is unavailable.");
        string token = Guid.NewGuid().ToString("N");
        string staged = UpdatePath(target, token) + ".download";
        string helper = UpdatePath(target, token) + ".exe";
        try
        {
            string expectedHash = await GitHubReleases.DownloadAsync(update, staged, cancellation).ConfigureAwait(false);
            await RetryFileAccessAsync(() =>
            {
                if (!HashMatches(staged, expectedHash))
                    throw new InvalidDataException("The release checksum did not match.");
            }, cancellation).ConfigureAwait(false);
            await RetryFileAccessAsync(() => File.Copy(target, helper), cancellation).ConfigureAwait(false);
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

        internal async Task StartAsync(CancellationToken cancellation)
        {
            var launch = new ProcessStartInfo(UpdatePath(target, token) + ".exe");
            launch.ArgumentList.Add(ApplyArgument);
            launch.ArgumentList.Add(target);
            launch.ArgumentList.Add(token);
            launch.ArgumentList.Add(Environment.ProcessId.ToString(CultureInfo.InvariantCulture));
            launch.ArgumentList.Add(expectedHash);
            await RetryFileAccessAsync(() =>
            {
                using var process = Process.Start(launch) ?? throw new InvalidOperationException("The updater could not start.");
                started = true;
            }, cancellation).ConfigureAwait(false);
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
        string step = "waiting for Audio Balance Lock to exit";
        try
        {
            WaitForParent(parentId);
            parentExited = true;
            step = "reading the current version";
            RetryFileAccess(() =>
            {
                using var ownExecutable = File.OpenRead(helper);
                originalHash = Convert.ToHexString(SHA256.HashData(ownExecutable));
            });
            if (originalHash == null) throw new InvalidDataException("Cannot verify the running version.");
            step = "waiting for another update";
            try { ownsLock = installLock.WaitOne(30000); }
            catch (AbandonedMutexException) { ownsLock = true; }
            if (!ownsLock) throw new TimeoutException("Another update is still in progress.");
            step = "verifying the download";
            RetryFileAccess(() =>
            {
                if (!HashMatches(staged, args[4]))
                    throw new InvalidDataException("The staged release checksum did not match.");
            });
            step = "backing up the current version";
            RetryFileAccess(() => File.Copy(target, backup));
            backedUp = true;
            RetryFileAccess(() =>
            {
                if (!HashMatches(backup, originalHash))
                    throw new InvalidDataException("The original executable changed while preparing the backup.");
            });
            step = "replacing the executable";
            RetryFileAccess(() =>
            {
                // Recheck the original on each attempt, including after a sharing violation.
                if (!HashMatches(target, originalHash))
                    throw new InvalidDataException("The original executable changed before replacement.");
                File.Move(staged, target, overwrite: true);
            });
            replaced = true;
            step = "starting the updated app";
            if (!StartInstalled(target, token, args[4]))
            {
                // A slow process may still become ready. Do not replace its image
                // or launch another copy. Keep the verified backup at its unique path.
                installLock.ReleaseMutex();
                ownsLock = false;
                UpdateInteraction.ShowError("The updated app is still running but did not confirm startup within 30 seconds. " +
                    "Check the tray and microphone mute state. The previous version is saved at:\n\n" + backup);
                return 1;
            }
            KeepPreviousVersion(backup, target + ".previous");
            return 0;
        }
        catch (Exception error)
        {
            string message = $"Update failed while {step}.\n\n{error.Message}";
            if (IsFileBusy(error))
                message += "\n\nCheck that no other copy is running and the app folder is writable.";
            if (parentExited)
            {
                try
                {
                    if (backedUp && (replaced || !File.Exists(target)))
                        RetryFileAccess(() => File.Move(backup, target, overwrite: true));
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
            // Resume protection before waiting for the user to dismiss the error.
            if (parentExited && originalHash != null && File.Exists(target))
            {
                try
                {
                    if (!StartInstalled(target, token, originalHash))
                        message += "\n\nThe previous version did not confirm startup. Check the tray and microphone mute state.";
                }
                catch (Exception recoveryError)
                {
                    message += $"\n\nCould not reopen Audio Balance Lock.\n\n{recoveryError.Message}";
                }
            }
            UpdateInteraction.ShowError(message);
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

    private static bool StartInstalled(string target, string token, string expectedHash)
    {
        using var ready = new EventWaitHandle(false, EventResetMode.ManualReset, ReadyEventName(token));
        var launch = new ProcessStartInfo(target);
        launch.ArgumentList.Add(CleanupArgument);
        launch.ArgumentList.Add(token);
        // Verify the final path, including on recovery. Hold a read-only share
        // until Windows has opened the executable so it cannot be swapped mid-launch.
        Process? launched = null;
        RetryFileAccess(() =>
        {
            using var executable = OpenVerifiedExecutable(target, expectedHash);
            launched = Process.Start(launch) ?? throw new InvalidOperationException("The executable could not start.");
        });
        using var process = launched!;
        return WaitForStartup(process, ready, TimeSpan.FromSeconds(30));
    }

    internal static bool WaitForStartup(Process process, WaitHandle ready, TimeSpan timeout)
    {
        // A second tray instance can exit successfully without starting the new version.
        // Only the per-installation signal from the running app confirms startup.
        var wait = Stopwatch.StartNew();
        while (true)
        {
            var remaining = timeout - wait.Elapsed;
            bool signaled = ready.WaitOne((int)Math.Clamp(remaining.TotalMilliseconds, 0, 100));
            if (process.HasExited)
                throw new InvalidOperationException($"The app exited before startup was confirmed (exit code {process.ExitCode}).");
            if (signaled) return true;
            if (wait.Elapsed >= timeout) return false;
        }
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
