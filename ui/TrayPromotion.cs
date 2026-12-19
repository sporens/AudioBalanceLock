using System;
using System.IO;
using System.Runtime.InteropServices;
using System.Security;
using Microsoft.Win32;

namespace AudioBalanceLock;

// Windows 11 Explorer stores non-GUID icons by executable path and numeric UID.
// This is private shell state. Never create an icon entry or edit UIOrderList.
internal static class TrayPromotion
{
    private const string Settings = @"Control Panel\NotifyIconSettings";

    [DllImport("shell32.dll", ExactSpelling = true)]
    private static extern int SHGetKnownFolderPath(in Guid folder, uint flags, nint token,
        [MarshalAs(UnmanagedType.LPWStr)] out string path);

    private static string? ResolveFolder(Guid id) =>
        SHGetKnownFolderPath(in id, 0x4000 /* KF_FLAG_DONT_VERIFY */, 0, out var path) == 0 ? path : null;

    internal static bool Matches(string? path, string executable, Func<Guid, string?> resolve)
    {
        if (string.IsNullOrEmpty(path)) return false;
        // Explorer may replace a known folder prefix with its GUID.
        if (path.Length > 39 && path[38] == '\\' && Guid.TryParseExact(path[..38], "B", out var id))
        {
            if (resolve(id) is not string prefix) return false;
            path = prefix.TrimEnd('\\') + path[38..];
        }
        return string.Equals(path, executable, StringComparison.OrdinalIgnoreCase);
    }

    private static bool IsMatchingIcon(RegistryKey? icon, int uid, string executable) =>
        icon != null && icon.GetValue("UID") is int value && value == uid &&
        icon.GetValue("IconGuid") == null &&
        Matches(icon.GetValue("ExecutablePath") as string, executable, ResolveFolder);

    internal static bool TryPromote(int uid)
    {
        if (uid <= 0 || !OperatingSystem.IsWindowsVersionAtLeast(10, 0, 22000) ||
            Environment.ProcessPath is not string executable) return false;
        try
        {
            using var root = Registry.CurrentUser.OpenSubKey(Settings);
            return root != null && Promote(root, uid, executable);
        }
        catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or SecurityException)
        {
            // A visible icon can still be moved if Explorer's settings are inaccessible.
            return false;
        }
    }

    internal static bool Promote(RegistryKey root, int uid, string executable)
    {
        string? match = null;
        foreach (var name in root.GetSubKeyNames())
        {
            using var icon = root.OpenSubKey(name);
            if (!IsMatchingIcon(icon, uid, executable)) continue;
            if (match != null) return false;
            match = name;
        }
        if (match == null) return false;

        using var target = root.OpenSubKey(match, writable: true);
        if (target == null || !IsMatchingIcon(target, uid, executable)) return false;
        // An absent value is Explorer's default for some newly registered icons.
        if (target.GetValue("IsPromoted") is not (null or 0)) return false;
        target.SetValue("IsPromoted", 1, RegistryValueKind.DWord);
        return true;
    }
}
