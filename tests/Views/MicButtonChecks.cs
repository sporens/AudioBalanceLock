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
        Check(MicTarget.Call, "Mute your microphone", id: "");
        Check(MicTarget.Call, "Microsoft Teams", "Unmute microphone");
        Check(MicTarget.Call, "Unmute", "Win + Alt + K");
        Check(MicTarget.Call, "", className: MicButton.MicrophoneButton);
        Check(MicTarget.None, "Mute microphone", id: "NotifyItemIcon");
        Check(MicTarget.None, "Mute microphone", className: "Taskbar.TaskListButton");
        Check(MicTarget.None, "Microsoft Teams");
        Check(MicTarget.None, "Mute speakers");
        Check(MicTarget.None, "Mute microphone", "Camera in use");
        Check(MicTarget.None, "Privacy", "Location and microphone");
        if (!MicButton.Fits(MicTarget.Call, 40, 32) || MicButton.Fits(MicTarget.Call, 80, 32)
            || MicButton.Fits(MicTarget.Privacy, 40, 32) || MicButton.Fits(MicTarget.None, 24, 24))
            throw new Exception("Unexpected microphone bounds match.");
    }
}
