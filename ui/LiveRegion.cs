using System.Windows;
using System.Windows.Automation.Peers;

namespace AudioBalanceLock;

internal static class LiveRegion
{
    internal static void Announce(FrameworkElement element)
    {
        if (element.IsLoaded && element.IsVisible &&
            AutomationPeer.ListenerExists(AutomationEvents.LiveRegionChanged))
        {
            UIElementAutomationPeer.CreatePeerForElement(element)?.RaiseAutomationEvent(AutomationEvents.LiveRegionChanged);
        }
    }
}
