using System;
using System.IO;
using System.Net;
using System.Net.Http;
using System.Threading.Tasks;
using System.Diagnostics;
using System.Security.Cryptography;
using System.Text.Json;
using System.Threading;
using AudioBalanceLock.Updates;

namespace AudioBalanceLock.Updates
{
    internal static class UpdateInteraction
    {
        internal static void ShowError(string message) => throw new Exception(message);
    }
}

namespace AudioBalanceLock
{
    internal static partial class Program
    {
        static partial void CheckUpdates()
        {
            const string asset = "AudioBalanceLock-x64-Compact.exe";
            using var release = JsonDocument.Parse("""
                {"tag_name":"v1.8.0","draft":false,"prerelease":false,"assets":[
                  {"name":"AudioBalanceLock-x64-Compact.exe","state":"uploaded","size":100},
                  {"name":"SHA256SUMS.txt","state":"uploaded","size":120}
                ]}
                """);
            var current = new Version(1, 7, 13);
            var next = GitHubReleases.SelectUpdate(release.RootElement, current, asset);
            if (next?.Version != new Version(1, 8, 0) ||
                GitHubReleases.SelectUpdate(release.RootElement, next.Version, asset) != null)
                throw new Exception("Incorrect update selection.");
            CheckReleaseRequests(release.RootElement.GetRawText(), current, asset);

            string path = Path.GetTempFileName();
            try
            {
                File.WriteAllText(path, "verified");
                var hash = Convert.ToHexString(SHA256.HashData(File.ReadAllBytes(path)));
                var expected = GitHubReleases.ReadChecksum($"{hash}  {asset}", asset);
                using (UpdateInstaller.OpenVerifiedExecutable(path, expected))
                {
                    try
                    {
                        File.WriteAllText(path, "unexpected");
                        throw new Exception("Executable was writable during launch.");
                    }
                    catch (IOException) { }
                }
                File.WriteAllText(path, "changed");
                try
                {
                    using var changed = UpdateInstaller.OpenVerifiedExecutable(path, expected);
                    throw new Exception("A changed executable passed verification.");
                }
                catch (InvalidDataException) { }
            }
            finally { File.Delete(path); }
            CheckFileContention();
            CheckStartupConfirmation();
            Console.WriteLine("Offline update checks passed.");
        }

        private sealed class ReleaseHandler(params (HttpStatusCode Status, string Json)[] replies) : HttpMessageHandler
        {
            internal int Requests { get; private set; }
            private string? previousQuery;

            protected override Task<HttpResponseMessage> SendAsync(HttpRequestMessage request, CancellationToken token)
            {
                var uri = request.RequestUri!;
                if (uri.GetLeftPart(UriPartial.Path) != $"https://api.github.com/repos/{AppInfo.GitHubRepository}/releases/latest")
                    throw new Exception("Incorrect release endpoint.");
                if (uri.Query.Length == 0 || uri.Query == previousQuery || request.Headers.CacheControl?.NoCache != true)
                    throw new Exception("Manual check reused a cache key or omitted revalidation.");
                previousQuery = uri.Query;
                var reply = replies[Requests++];
                return Task.FromResult(new HttpResponseMessage(reply.Status) { Content = new StringContent(reply.Json) });
            }
        }

        private static void CheckReleaseRequests(string json, Version current, string asset)
        {
            GitHubReleases.Release? Check(ReleaseHandler handler)
            {
                using var client = new HttpClient(handler);
                return GitHubReleases.CheckAsync(client, current, asset, true, CancellationToken.None)
                    .GetAwaiter().GetResult();
            }

            var complete = (HttpStatusCode.OK, json);
            var missing = (HttpStatusCode.NotFound, "");
            var incomplete = (HttpStatusCode.OK, json.Replace("SHA256SUMS.txt", "other.txt"));
            foreach (var temporary in new[] { missing, incomplete, (HttpStatusCode.ServiceUnavailable, "") })
            {
                var handler = new ReleaseHandler(temporary, complete);
                if (Check(handler)?.Version != new Version(1, 8, 0) || handler.Requests != 2)
                    throw new Exception("Manual check did not recover from a temporary release error.");
            }

            foreach (var invalid in new[] { missing, incomplete, (HttpStatusCode.OK, json.Replace(asset, "other.exe")) })
            {
                var handler = new ReleaseHandler(invalid, invalid);
                try
                {
                    Check(handler);
                    throw new Exception("An unavailable update was reported as up to date.");
                }
                catch (InvalidDataException) when (handler.Requests == 2) { }
            }

            var cancelled = new ReleaseHandler(missing, complete);
            using (var client = new HttpClient(cancelled))
            using (var stop = new CancellationTokenSource())
            {
                var task = GitHubReleases.CheckAsync(client, current, asset, true, stop.Token);
                stop.Cancel();
                try
                {
                    task.GetAwaiter().GetResult();
                    throw new Exception("A cancelled check continued.");
                }
                catch (OperationCanceledException) when (cancelled.Requests == 1) { }
            }

            var limited = new ReleaseHandler((HttpStatusCode.TooManyRequests, ""));
            try
            {
                Check(limited);
                throw new Exception("A rate limit was ignored.");
            }
            catch (HttpRequestException error) when (error.StatusCode == HttpStatusCode.TooManyRequests &&
                                                      limited.Requests == 1) { }
        }

        private static void CheckStartupConfirmation()
        {
            using var current = Process.GetCurrentProcess();
            using var ready = new ManualResetEvent(false);
            if (UpdateInstaller.WaitForStartup(current, ready, TimeSpan.Zero))
                throw new Exception("Unconfirmed startup was accepted.");
            ready.Set();
            if (!UpdateInstaller.WaitForStartup(current, ready, TimeSpan.FromSeconds(1)))
                throw new Exception("Startup signal was ignored.");

            foreach (int code in new[] { 0, 1 })
            {
                ready.Reset();
                using var exited = Process.Start(new ProcessStartInfo(
                    Path.Combine(Environment.SystemDirectory, "cmd.exe"), $"/d /c exit {code}") { CreateNoWindow = true })!;
                if (!exited.WaitForExit(5000)) throw new Exception("Test process did not exit.");
                try
                {
                    UpdateInstaller.WaitForStartup(exited, ready, TimeSpan.Zero);
                    throw new Exception("Early exit did not trigger recovery.");
                }
                catch (InvalidOperationException) when (exited.ExitCode == code) { }
            }
        }

        private static void CheckFileContention()
        {
            string original = Path.GetTempFileName();
            string staged = Path.GetTempFileName();
            try
            {
                File.WriteAllText(staged, "replacement");
                using var reader = File.OpenRead(original);
                int attempts = 0;
                UpdateInstaller.RetryFileAccessAsync(() =>
                {
                    // Simulate a Windows reader releasing the old EXE after the first move.
                    if (++attempts == 2) reader.Dispose();
                    File.Move(staged, original, overwrite: true);
                }, CancellationToken.None).GetAwaiter().GetResult();
                if (attempts < 2 || File.ReadAllText(original) != "replacement")
                    throw new Exception("Replacement did not recover from a temporary file lock.");

                attempts = 0;
                try
                {
                    UpdateInstaller.RetryFileAccessAsync(() =>
                    {
                        attempts++;
                        throw new InvalidDataException("Bad checksum");
                    }, CancellationToken.None).GetAwaiter().GetResult();
                    throw new Exception("An integrity failure was ignored.");
                }
                catch (InvalidDataException) when (attempts == 1) { }
            }
            finally
            {
                File.Delete(staged);
                File.Delete(original);
            }
        }
    }
}
