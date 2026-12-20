using System;

namespace AudioBalanceLock;

internal static class MicButtonChecks
{
    internal static void Run()
    {
        const string button = "SystemTray.IconView";
        static void Check(MicTarget expected, string name, string help = "", string id = MicButton.SystemIcon,
                          string className = button)
        {
            if (MicButton.Identify(className, id, name, help, "") != expected)
                throw new Exception($"Unexpected microphone match for {className} {id} {name} {help}");
        }

        Check(MicTarget.Privacy, "Privacy");
        Check(MicTarget.Privacy, "Microphone in use");
        // The Windows 11 ARM64 privacy button uses AccentText.
        Check(MicTarget.Privacy, "Privacy Microphone in use by:\nABLTrayProbe", className: "SystemTray.AccentText");
        Check(MicTarget.Privacy, "Privacy", "Microphone in use", className: "SystemTray.AccentText");
        Check(MicTarget.None, "Privacy", "Camera and microphone in use", className: "SystemTray.AccentText");
        Check(MicTarget.Call, "Mute your microphone", id: "");
        Check(MicTarget.Call, "Microsoft Teams", "Unmute microphone");
        Check(MicTarget.Privacy, "Microsoft Teams is using your microphone");
        Check(MicTarget.Call, "Mute in Microsoft Teams", className: "SystemTray.AccentButton");
        Check(MicTarget.Call, "Unmute", "Win + Alt + K");
        Check(MicTarget.Call, "", className: MicButton.MicrophoneButton);
        Check(MicTarget.None, "Mute microphone", id: "NotifyItemIcon");
        Check(MicTarget.None, "Mute microphone", className: "Taskbar.TaskListButton");
        Check(MicTarget.None, "Microsoft Teams");
        Check(MicTarget.None, "Mute speakers");
        Check(MicTarget.None, "Mute microphone", "Camera in use");
        Check(MicTarget.None, "Privacy", "Location and microphone");
        // Keep the entire hit rectangle independently of the centred glyph size.
        if (MicButton.ButtonArea(8, 7, 38, 45, 16) != (8, 7, 30, 38, 16) ||
            MicButton.ButtonArea(-50.5, 8.5, -10.5, 40.5, 24) != (-51, 8, 41, 33, 24) ||
            MicButton.ButtonArea(0, 0, 18, 32, 24) != (0, 0, 18, 32, 18))
            throw new Exception("Unexpected microphone overlay size or position.");
        if (!MicButton.Fits(MicTarget.Call, 40, 32) || MicButton.Fits(MicTarget.Call, 80, 32)
            || MicButton.Fits(MicTarget.Privacy, 40, 32) || MicButton.Fits(MicTarget.None, 24, 24))
            throw new Exception("Unexpected microphone bounds match.");
    }
}
