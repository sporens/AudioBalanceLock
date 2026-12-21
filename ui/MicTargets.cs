using System.Windows;

namespace AudioBalanceLock;

// Explorer can expose two controls during a call, or describe one button
// twice during the handoff. Keep ambiguity local to each kind of control.
internal struct MicTargets
{
    private Rect? privacy, call;
    private bool ambiguousPrivacy, ambiguousCall;

    internal void Add(MicTarget kind, Rect bounds)
    {
        if (!MicButton.Fits(kind, bounds.Width, bounds.Height)) return;
        if (kind == MicTarget.Call)
        {
            Include(ref call, ref ambiguousCall, bounds);
        }
        else if (kind == MicTarget.Privacy)
        {
            Include(ref privacy, ref ambiguousPrivacy, bounds);
        }
    }

    private static void Include(ref Rect? current, ref bool ambiguous, Rect bounds)
    {
        // Explorer can expose a button and the glyph inside it as separate
        // elements. Prefer the whole button, but never merge distinct controls.
        if (current is not Rect previous || bounds.Contains(previous)) current = bounds;
        else if (!previous.Contains(bounds)) ambiguous = true;
    }

    internal readonly (bool Privacy, bool Call) Buttons =>
        (privacy.HasValue && !ambiguousPrivacy, call.HasValue && !ambiguousCall);

    internal readonly (Rect Primary, Rect Secondary) Resolve(bool includePrivacy = true)
    {
        Rect first = ambiguousCall ? Rect.Empty : call ?? Rect.Empty;
        Rect second = !includePrivacy || ambiguousPrivacy ? Rect.Empty : privacy ?? Rect.Empty;
        if (first.IsEmpty) return (second, Rect.Empty);
        // Adjacent buttons can overlap by a physical pixel after DPI rounding.
        Rect overlap = Rect.Intersect(first, second);
        if (overlap.Width > 1 && overlap.Height > 1) second = Rect.Empty;
        return (first, second);
    }
}

// Teams can add a second button after the first one is already visible.
// Recheck after a handoff, even when Explorer omits the final layout event.
// Repeated events with the same buttons never renew the retry budget.
internal struct MicLookupRetry
{
    private int attempt;
    private bool attached;
    private (bool Privacy, bool Call) previous;

    internal int AfterLookup(bool subscribed, MicTargets targets)
    {
        if (previous != targets.Buttons || (attached && !subscribed)) attempt = 0;
        previous = targets.Buttons;
        attached = subscribed;
        return attempt switch
        {
            0 => 100,
            1 => 350,
            2 => 900,
            _ => System.Threading.Timeout.Infinite
        };
    }

    internal void OnTimeout() => attempt++;
}
