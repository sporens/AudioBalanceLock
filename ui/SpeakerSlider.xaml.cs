using System;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Input;

namespace AudioBalanceLock;

public partial class SpeakerSlider : UserControl
{
    private const int WheelDeltaPerNotch = 120;
    private const int StepPerNotch = 5;
    private int pendingWheelDelta;

    public SpeakerSlider() => InitializeComponent();

    public string Heading { get => HeadingText.Text; set => HeadingText.Text = value; }
    public string LowLabel { get => LowText.Text; set => LowText.Text = value; }
    public string HighLabel { get => HighText.Text; set => HighText.Text = value; }
    internal int Position => (int)TrackSlider.Value;
    public event EventHandler? PositionChanged;

    internal void SetPosition(int position, bool available)
    {
        pendingWheelDelta = 0;
        IsEnabled = available;
        double previous = TrackSlider.Value;
        TrackSlider.Value = position;
        AutomationProperties.SetHelpText(TrackSlider,
            $"Negative values favor {LowLabel.ToLowerInvariant()}. Positive values favor {HighLabel.ToLowerInvariant()}. Zero is centered.");
        // ValueChanged already refreshed the readout when the slider moved.
        if (TrackSlider.Value == previous) UpdateReadout();
    }

    internal void FocusTrack() => TrackSlider.Focus();

    private void UpdateValue(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        UpdateReadout();
        PositionChanged?.Invoke(this, EventArgs.Empty);
    }

    private void UpdateReadout()
    {
        Readout.Text = !IsEnabled ? "Unavailable" : Position switch
        {
            < 0 => $"{LowLabel} {-Position}%",
            > 0 => $"{HighLabel} {Position}%",
            _ => "Center"
        };
        AutomationProperties.SetItemStatus(TrackSlider, Readout.Text);
    }

    private void Scroll(object sender, MouseWheelEventArgs e)
    {
        if (!IsEnabled) return;

        pendingWheelDelta += e.Delta;
        int notches = pendingWheelDelta / WheelDeltaPerNotch;
        pendingWheelDelta %= WheelDeltaPerNotch;
        MoveByNotches(notches);
        e.Handled = true;
    }

    internal void MoveByNotches(int notches)
    {
        if (IsEnabled && notches != 0)
            TrackSlider.Value = Math.Clamp(TrackSlider.Value + notches * StepPerNotch,
                                           TrackSlider.Minimum, TrackSlider.Maximum);
    }
}
