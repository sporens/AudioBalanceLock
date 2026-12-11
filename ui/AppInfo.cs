using System;
using System.Reflection;

namespace AudioBalanceLock;

internal static class AppInfo
{
    internal const string GitHubRepository = "sporens/AudioBalanceLock";
    internal static readonly Uri RepositoryUrl = new($"https://github.com/{GitHubRepository}");
    internal static readonly Uri ReleasesUrl = new($"{RepositoryUrl}/releases");
    private static readonly Assembly AppAssembly = typeof(AppInfo).Assembly;

    internal static Version Version { get; } = AppAssembly.GetName().Version is { Build: >= 0 } version
        ? new Version(version.Major, version.Minor, version.Build) : new Version(0, 0, 0);
    internal static string? Edition { get; } = ReadMetadata("BuildEdition");
    internal static bool IsReleaseBuild { get; } = ReadMetadata("ReleaseBuild") == "true";

    private static string? ReadMetadata(string key)
    {
        foreach (var metadata in AppAssembly.GetCustomAttributes<AssemblyMetadataAttribute>())
        {
            if (metadata.Key == key) return metadata.Value;
        }
        return null;
    }
}
