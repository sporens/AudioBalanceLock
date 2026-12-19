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
            ambiguousCall |= call.HasValue && call.Value != bounds;
            call = bounds;
        }
        else if (kind == MicTarget.Privacy)
        {
            ambiguousPrivacy |= privacy.HasValue && privacy.Value != bounds;
            privacy = bounds;
        }
    }

    internal readonly (Rect Primary, Rect Secondary) Resolve()
    {
        Rect first = ambiguousCall ? Rect.Empty : call ?? Rect.Empty;
        Rect second = ambiguousPrivacy ? Rect.Empty : privacy ?? Rect.Empty;
        if (first.IsEmpty) return (second, Rect.Empty);
        // Adjacent buttons can share an edge. Only merge actual overlap.
        Rect overlap = Rect.Intersect(first, second);
        if (overlap.Width > 0 && overlap.Height > 0) second = Rect.Empty;
        return (first, second);
    }
}
