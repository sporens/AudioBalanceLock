using System;
using System.Runtime.InteropServices;

namespace AudioBalanceLock;

// Only the test project sees this implementation. Rendering never touches real
// endpoints, hooks, sign-in preferences, or the user's configuration.
internal static class NativeTray
{
    internal static bool Rear;
    internal static bool Muted;
    internal static TrayOptions Options = TrayOptions.SpeakerIcon | TrayOptions.MicrophoneIcon |
        TrayOptions.AllMicrophones | TrayOptions.Notify | TrayOptions.UnmutePrompts | TrayOptions.AutoMute;
    internal static ShortcutResult ShortcutResult;
    private static nint deviceName;

    [DllImport("user32.dll", ExactSpelling = true)]
    private static extern nint LoadIconW(nint module, nint resource);

    internal static int OverlayState = -1;
    internal static bool Decorated;
    internal static bool RejectOverlay;
    internal static int MicOverlayState() => OverlayState;
    internal static nint CurrentMicIcon() => LoadIconW(0, 32512);
    internal static bool SetMicDecorated(bool visible)
    {
        if (visible && RejectOverlay) return false;
        Decorated = visible;
        return true;
    }
    internal static (bool Menu, int X, int Y)? LastMicClick;
    internal static void MicRingClick(bool menu, int x, int y) => LastMicClick = (menu, x, y);

    internal static int GetMicMute() => Muted ? 1 : 0;
    internal static TrayOptions GetTrayOptions() => Options;
    internal static bool TrayIconCenter(int uid, out int x, out int y) { x = y = 0; return false; }
    internal static bool MoveTrayIconRight(int uid, nint bar, int x, int y, uint lastInput) => throw new InvalidOperationException();
    internal static void FocusTrayIcon() { }
    internal static void ExecuteTrayCommand(nint owner, TrayCommand command, int x, int y)
    {
        if (command == TrayCommand.ToggleUnmutePrompts) Options ^= TrayOptions.UnmutePrompts;
        else if (command == TrayCommand.ToggleAllMicrophones) Options ^= TrayOptions.AllMicrophones;
        else if (command == TrayCommand.ToggleMuteGlow) Options ^= TrayOptions.MuteGlow;
        else throw new InvalidOperationException($"Unexpected command {command}");
    }

    internal static bool GetMuteShortcut(out uint modifiers, out uint key)
    {
        modifiers = 3;
        key = 'M';
        return true;
    }

    internal static ShortcutResult SetMuteShortcut(uint modifiers, uint key) => ShortcutResult;
    internal static int MicPromptProcesses(uint token, uint[] ids, int capacity) => 0;
    internal static uint PendingMicPrompt() => 0;
    internal static bool Headphones;
    private static bool displayedHeadphones;
    internal static int BeginBalanceEdit() { displayedHeadphones = Headphones; return 0; }
    internal static bool RefreshBalanceDevices(int selected)
    {
        if (selected != 0 || displayedHeadphones == Headphones) return false;
        displayedHeadphones = Headphones;
        return true;
    }
    internal static int BalanceDeviceCount() => 3;
    internal static nint BalanceDeviceName(int index)
    {
        Marshal.FreeCoTaskMem(deviceName);
        string name = index switch
        {
            0 => "Automatic · " + (Headphones ? "Headphones" : Rear ? "Speakers (Surround)" : "Speakers"),
            1 => "Windows default output",
            _ => "Speakers"
        };
        return deviceName = Marshal.StringToCoTaskMemUni(name);
    }
    internal static void EndBalanceEdit()
    {
        Marshal.FreeCoTaskMem(deviceName);
        deviceName = 0;
    }
    internal static bool ReadBalanceDevice(int index, out int front, out int rear, out int fade)
    {
        front = index == 0 && Headphones ? 35 : Rear ? 18 : -25;
        rear = Rear ? -32 : 101;
        fade = Rear ? 12 : 0;
        return true;
    }
    internal static bool IsBalanceTrayIconPoint(int x, int y) => false;
    internal static (int Index, int Position)? Preview;
    internal static void PreviewBalanceDevice(int index, int front, int rear, int fade) =>
        Preview = (index, front);
    internal static ApplyBalanceResult ApplyBalanceDevice(nint owner, int index, int front, int rear, int fade) =>
        throw new InvalidOperationException("Unexpected balance write.");
}
