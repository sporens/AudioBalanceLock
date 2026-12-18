namespace AudioBalanceLock;

// Keep these values aligned with the native tray contract in native/main.cpp.
internal enum ApplyBalanceResult
{
    Success,
    DeviceUnavailable,
    SaveFailed
}

[System.Flags]
internal enum TrayOptions : uint
{
    MicrophoneIcon = 1,
    Notify = 2,
    Startup = 4,
    PanWindows = 8,
    MicRing = 16,
    AutoMute = 32,
    SpeakerIcon = 64,
    UnmutePrompts = 128,
    AllMicrophones = 256,
    MuteOutline = 512
}

internal enum ShortcutResult { Success, Unavailable, SaveFailed }

internal enum TrayCommand : uint
{
    Restore = 1,
    Configure = 2,
    Exit = 4,
    SelectSpeaker = 5,
    ToggleNotifications = 6,
    ToggleStartup = 7,
    ToggleWindowBalance = 8,
    ToggleMicMute = 9,
    ToggleMicRing = 10,
    ToggleAutoMute = 11,
    SelectMicrophone = 12,
    SelectBoth = 13,
    ToggleUnmutePrompts = 14,
    ToggleAllMicrophones = 15,
    ToggleMuteOutline = 16
}
