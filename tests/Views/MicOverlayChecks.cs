using System;
using System.Linq;
using System.Windows;
using System.Windows.Input;

namespace AudioBalanceLock;

internal static partial class Program
{
    private static void CheckMicOverlays()
    {
        // Use real offscreen WPF windows and simulated Explorer snapshots.
        // No microphone, live tray icon, or UI Automation subscription is needed.
        Rect privacy = new(-6000, -4000, 32, 48);
        Rect call = new(-6040, -4000, 40, 48);
        var existing = Application.Current.Windows.Cast<Window>().ToArray();
        Window[] Overlays() => Application.Current.Windows.Cast<Window>().Except(existing).ToArray();
        var ring = new MicRing();
        void Verify(MicTargets targets, Rect first, Rect second)
        {
            if (targets.Resolve() != (first, second))
                throw new Exception("Unexpected call and privacy target selection.");
            ring.ApplyTargets(targets);
            int expected = first.IsEmpty ? 0 : second.IsEmpty ? 1 : 2;
            if (Overlays().Count(w => w.IsVisible) != expected ||
                NativeTray.Decorated != (expected > 0))
                throw new Exception("Incorrect number of microphone overlays or tray visibility.");
        }

        NativeTray.OverlayState = 3;
        var targets = new MicTargets();
        targets.Add(MicTarget.Privacy, privacy);
        Verify(targets, privacy, Rect.Empty);
        targets.Add(MicTarget.Call, privacy);
        Verify(targets, privacy, Rect.Empty);
        targets = new MicTargets();
        targets.Add(MicTarget.Call, call);
        targets.Add(MicTarget.Privacy, privacy);
        targets.Add(MicTarget.Call, call);
        Verify(targets, call, privacy);
        NativeTray.RejectOverlay = true;
        ring.ApplyTargets(targets);
        if (NativeTray.Decorated || Overlays().Any(w => w.IsVisible))
            throw new Exception("Tray registration failure left an overlay covering Explorer.");
        NativeTray.RejectOverlay = false;
        Verify(targets, call, privacy);
        var anchors = new System.Collections.Generic.HashSet<int>();
        foreach (var window in Overlays().Where(w => w.IsVisible))
        {
            foreach (var menu in new[] { false, true })
            {
                NativeTray.LastMicClick = null;
                window.RaiseEvent(new MouseButtonEventArgs(Mouse.PrimaryDevice, 0,
                    menu ? MouseButton.Right : MouseButton.Left)
                {
                    RoutedEvent = menu ? UIElement.MouseRightButtonUpEvent : UIElement.MouseLeftButtonUpEvent
                });
                if (NativeTray.LastMicClick is not { } click || click.Menu != menu || click.Y != call.Top)
                    throw new Exception("Microphone overlay routed a click incorrectly.");
                if (menu) anchors.Add(click.X);
            }
        }
        if (!anchors.SetEquals(new[] { (int)call.Right, (int)privacy.Right }))
            throw new Exception("Call and privacy menus must open at their own buttons.");
        targets.Add(MicTarget.Privacy, new Rect(-6100, -4000, 32, 48));
        Verify(targets, call, Rect.Empty);
        targets.Add(MicTarget.Call, privacy);
        Verify(targets, Rect.Empty, Rect.Empty);

        targets = new MicTargets();
        targets.Add(MicTarget.Call, call);
        Verify(targets, call, Rect.Empty);
        NativeTray.OverlayState = 1;
        targets = new MicTargets();
        targets.Add(MicTarget.Privacy, privacy);
        Verify(targets, privacy, Rect.Empty);
        Verify(default, Rect.Empty, Rect.Empty);
        NativeTray.OverlayState = -1;
        ring.Stop();
        Console.WriteLine("Call and privacy overlay checks passed.");
        foreach (var window in Overlays())
            window.Close();
    }
}
