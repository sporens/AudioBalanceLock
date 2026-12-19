using System;

namespace AudioBalanceLock;

internal enum MicTarget { None, Privacy, Call }

internal static class MicButton
{
    internal const string PrivacyButton = "SystemTray.PrivacyButton";
    internal const string MicrophoneButton = "SystemTray.MicrophoneButton";
    internal const string SystemIcon = "SystemTrayIcon";
    private const StringComparison IgnoreCase = StringComparison.OrdinalIgnoreCase;

    internal static bool SharedIndicator(string text) =>
        text.Contains("location", IgnoreCase) || text.Contains("camera", IgnoreCase) ||
        text.Contains("screen capture", IgnoreCase);

    // An application icon can mention a microphone too. Match Explorer controls only.
    internal static MicTarget Identify(string className, string id, string name, string help, string status)
    {
        if (id == "NotifyItemIcon") return MicTarget.None;
        bool dedicated = className is PrivacyButton or MicrophoneButton;
        if (!dedicated && !className.StartsWith("SystemTray.", StringComparison.Ordinal))
            return MicTarget.None;

        string details = $"{name} {help} {status}";
        if (SharedIndicator(details)) return MicTarget.None;

        if (className == MicrophoneButton || IsCallAction(name) || IsCallAction(help) || IsCallAction(status))
            return MicTarget.Call;
        if (!dedicated && id != SystemIcon) return MicTarget.None;
        string label = name.Trim();
        if (details.Contains("microphone", IgnoreCase))
            return dedicated || label.Length == 0 || label.StartsWith("Privacy", IgnoreCase)
                || label.StartsWith("Microphone", IgnoreCase) || label.StartsWith("Apps using your microphone", IgnoreCase)
                || label.EndsWith(" is using your microphone", IgnoreCase)
                ? MicTarget.Privacy : MicTarget.None;
        return label.Equals("Privacy", IgnoreCase) && string.IsNullOrWhiteSpace(help)
            && string.IsNullOrWhiteSpace(status) ? MicTarget.Privacy : MicTarget.None;
    }

    private static bool IsCallAction(string text)
    {
        text = text.Trim();
        if (text.Contains("Win+Alt+K", IgnoreCase) || text.Contains("Win + Alt + K", IgnoreCase))
            return true;
        if (text.StartsWith("Microsoft Teams", IgnoreCase) || text.StartsWith("Teams", IgnoreCase))
            return text.Contains("mute", IgnoreCase) && text.Contains("microphone", IgnoreCase);
        if (!text.StartsWith("Mute ", IgnoreCase) && !text.StartsWith("Unmute ", IgnoreCase))
            return false;
        return text.Contains("microphone", IgnoreCase) || text.EndsWith(" mic", IgnoreCase)
            || text.Contains(" mic ", IgnoreCase) || text.Contains(" in Microsoft Teams", IgnoreCase);
    }

    internal static (int X, int Y, int Width, int Height, int Glyph) ButtonArea(
        double left, double top, double right, double bottom, int iconPixels)
    {
        int x = (int)Math.Floor(left), y = (int)Math.Floor(top);
        int width = (int)Math.Ceiling(right) - x, height = (int)Math.Ceiling(bottom) - y;
        return (x, y, width, height, Math.Min(iconPixels, Math.Min(width, height)));
    }

    // Some call buttons include horizontal padding. Exclude wide compound controls.
    internal static bool Fits(MicTarget kind, double width, double height) =>
        kind != MicTarget.None && width >= 16 && height >= 16 &&
        width <= (kind == MicTarget.Call ? 1.5 : 1) * height;
}
