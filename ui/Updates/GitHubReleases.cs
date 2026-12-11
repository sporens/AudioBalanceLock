using System;
using System.IO;
using System.Net;
using System.Net.Http;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Threading;
using System.Threading.Tasks;

namespace AudioBalanceLock.Updates;

internal static class GitHubReleases
{
    private const string Repository = "sporens/AudioBalanceLock";
    private const long MaxAssetSize = 128 * 1024 * 1024;
    private static readonly HttpClient GitHub = new()
    {
        Timeout = TimeSpan.FromSeconds(15),
        MaxResponseContentBufferSize = 2 * 1024 * 1024
    };

    static GitHubReleases()
    {
        GitHub.DefaultRequestHeaders.UserAgent.ParseAdd("AudioBalanceLock");
    }

    internal sealed record Release(Version Version, Uri Asset, Uri Checksums, long Size);

    internal static async Task<Release?> CheckAsync(CancellationToken cancellation)
    {
        var assembly = typeof(GitHubReleases).Assembly;
        string? edition = null;
        foreach (var metadata in assembly.GetCustomAttributes<AssemblyMetadataAttribute>())
        {
            if (metadata.Key == "UpdateEdition") edition = metadata.Value;
        }

        string? architecture = RuntimeInformation.ProcessArchitecture switch
        {
            Architecture.Arm64 => "arm64",
            Architecture.X64 => "x64",
            Architecture.X86 => "x86",
            _ => null
        };

        if (architecture == null || edition is not ("Compact" or "SelfContained") ||
            assembly.GetName().Version is not Version current || Environment.ProcessPath is not string executable ||
            Path.GetFileName(executable).Equals("dotnet.exe", StringComparison.OrdinalIgnoreCase))
            return null;

        string suffix = edition == "Compact" ? "-Compact" : "";
        string assetName = $"AudioBalanceLock-{architecture}{suffix}.exe";
        using var response = await GitHub.GetAsync($"https://api.github.com/repos/{Repository}/releases/latest",
            cancellation).ConfigureAwait(false);
        if (response.StatusCode == HttpStatusCode.NotFound) return null;
        response.EnsureSuccessStatusCode();
        using var release = JsonDocument.Parse(await response.Content.ReadAsStringAsync(cancellation).ConfigureAwait(false));
        return SelectUpdate(release.RootElement, new Version(current.Major, current.Minor, current.Build), assetName);
    }

    private static Release? SelectUpdate(JsonElement release, Version current, string assetName)
    {
        string? tag = release.GetProperty("tag_name").GetString();
        if (release.GetProperty("draft").GetBoolean() || release.GetProperty("prerelease").GetBoolean() ||
            tag == null || !tag.StartsWith('v') || !Version.TryParse(tag.AsSpan(1), out var version) ||
            version.Build < 0 || version.Revision >= 0 || tag != $"v{version}" || version <= current)
            return null;

        long size = 0;
        bool hasChecksums = false;
        foreach (var asset in release.GetProperty("assets").EnumerateArray())
        {
            if (asset.GetProperty("state").GetString() != "uploaded") continue;
            string? name = asset.GetProperty("name").GetString();
            if (name == assetName) size = asset.GetProperty("size").GetInt64();
            if (name == "SHA256SUMS.txt") hasChecksums = true;
        }

        if (!hasChecksums || size <= 0 || size > MaxAssetSize) return null;
        string downloads = $"https://github.com/{Repository}/releases/download/{tag}/";
        return new Release(version, new Uri(downloads + assetName), new Uri(downloads + "SHA256SUMS.txt"), size);
    }

    internal static async Task<string> DownloadAsync(Release update, string destination, CancellationToken cancellation)
    {
        string checksums = await GitHub.GetStringAsync(update.Checksums, cancellation).ConfigureAwait(false);
        string expectedHash = ReadChecksum(checksums, Path.GetFileName(update.Asset.LocalPath));
        using var deadline = CancellationTokenSource.CreateLinkedTokenSource(cancellation);
        deadline.CancelAfter(TimeSpan.FromMinutes(2));
        await DownloadAssetAsync(update, destination, deadline.Token).ConfigureAwait(false);
        return expectedHash;
    }

    private static async Task DownloadAssetAsync(Release update, string destination, CancellationToken cancellation)
    {
        using var response = await GitHub.GetAsync(update.Asset, HttpCompletionOption.ResponseHeadersRead, cancellation)
            .ConfigureAwait(false);
        response.EnsureSuccessStatusCode();
        using var source = await response.Content.ReadAsStreamAsync(cancellation).ConfigureAwait(false);
        await using var output = new FileStream(destination, FileMode.CreateNew, FileAccess.Write, FileShare.None,
            bufferSize: 65536, useAsync: true);
        byte[] buffer = new byte[65536];
        long remaining = update.Size;
        int count;
        while ((count = await source.ReadAsync(buffer, cancellation).ConfigureAwait(false)) != 0)
        {
            remaining -= count;
            if (remaining < 0) throw new InvalidDataException("The release download exceeded its expected size.");
            await output.WriteAsync(buffer.AsMemory(0, count), cancellation).ConfigureAwait(false);
        }

        if (remaining != 0) throw new InvalidDataException("The release download was incomplete.");
    }

    private static string ReadChecksum(string checksums, string assetName)
    {
        using var reader = new StringReader(checksums);
        string? line;
        while ((line = reader.ReadLine()) != null)
        {
            var parts = line.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries);
            if (parts.Length == 2 && parts[1].TrimStart('*') == assetName && UpdateInstaller.IsSha256(parts[0]))
                return parts[0];
        }

        throw new InvalidDataException("The release does not contain a SHA-256 checksum for this executable.");
    }
}
