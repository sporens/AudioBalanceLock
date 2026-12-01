using System;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Threading;

namespace AudioBalanceLock;

public partial class BalanceWindow : Window
{
    private const int WheelDeltaPerNotch = 120;
    private const int BalanceStepPerNotch = 5;

    private readonly nint trayOwner;
    private OutsideClickMonitor? outsideClicks;
    private bool loadingControls = true;
    private bool dismissQueued;
    private bool closed;
    private int pendingWheelDelta;
    private int Position => (int)BalanceSlider.Value;

    internal BalanceWindow(nint trayOwner)
    {
        this.trayOwner = trayOwner;
        InitializeComponent();
        int selected = NativeTray.BeginBalanceEdit();
        int count = NativeTray.BalanceDeviceCount();
        for (int index = 0; index < count; index++)
        {
            string? name = Marshal.PtrToStringUni(NativeTray.BalanceDeviceName(index));
            OutputPicker.Items.Add(name ?? "Unavailable output");
        }

        OutputPicker.SelectedIndex = selected;
        bool available = NativeTray.ReadBalanceDevice(selected, out _);
        UpdateControls(available, NativeTray.SavedBalancePosition());
    }

    internal void FocusBalance()
    {
        if (BalanceSlider.IsEnabled)
            BalanceSlider.Focus();
        else
            OutputPicker.Focus();
    }

    private void DragFromHeading(object sender, MouseButtonEventArgs e)
    {
        if (e.LeftButton == MouseButtonState.Pressed)
            DragMove();
    }

    internal void WatchOutsideClicks(nint handle)
    {
        outsideClicks = new OutsideClickMonitor((clickedWindow, x, y, leftButton) =>
        {
            if (clickedWindow == handle) return;

            if (OutputPicker.IsDropDownOpen &&
                OutputPicker.Template.FindName("PART_Popup", OutputPicker) is Popup { Child: { } child } &&
                PresentationSource.FromVisual(child) is HwndSource source &&
                source.Handle == clickedWindow)
                return;

            // The tray icon handles its own toggle on button release.
            if (leftButton && NativeTray.IsBalanceTrayIconPoint(x, y)) return;

            QueueDismiss();
        });
        if (!outsideClicks.IsInstalled)
            Deactivated += (_, _) => QueueDismiss();
    }

    private void QueueDismiss()
    {
        if (dismissQueued || closed) return;
        dismissQueued = true;
        Dispatcher.BeginInvoke(DispatcherPriority.Normal, new Action(() =>
        {
            dismissQueued = false;
            if (!closed && IsVisible) Close();
        }));
    }

    private void OutputChanged(object sender, SelectionChangedEventArgs e)
    {
        if (loadingControls) return;
        pendingWheelDelta = 0;
        bool available = NativeTray.ReadBalanceDevice(OutputPicker.SelectedIndex, out int position);
        UpdateControls(available, position);
    }

    private void UpdateControls(bool available, int position)
    {
        loadingControls = true;
        BalanceSlider.Value = position;
        BalanceSlider.IsEnabled = available;
        ApplyButton.IsEnabled = available;
        DeviceMessage.Text = "Choose an available output device with at least two channels.";
        DeviceMessage.Visibility = available ? Visibility.Collapsed : Visibility.Visible;
        UpdateBalanceValue();
        loadingControls = false;
    }

    private void BalanceChanged(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        if (loadingControls) return;
        UpdateBalanceValue();
        NativeTray.PreviewBalanceDevice(OutputPicker.SelectedIndex, Position);
    }

    private void ScrollBalance(object sender, MouseWheelEventArgs e)
    {
        if (!BalanceSlider.IsEnabled) return;

        pendingWheelDelta += e.Delta;
        int notches = pendingWheelDelta / WheelDeltaPerNotch;
        pendingWheelDelta %= WheelDeltaPerNotch;
        if (notches != 0)
        {
            BalanceSlider.Value = Math.Clamp(
                BalanceSlider.Value + notches * BalanceStepPerNotch,
                BalanceSlider.Minimum, BalanceSlider.Maximum);
        }
        e.Handled = true;
    }

    private void UpdateBalanceValue()
    {
        BalanceValue.Text = !BalanceSlider.IsEnabled ? "Unavailable" : Position switch
        {
            < 0 => $"Left {-Position}%",
            > 0 => $"Right {Position}%",
            _ => "Center"
        };
    }

    private void Apply(object sender, RoutedEventArgs e)
    {
        var result = NativeTray.ApplyBalanceDevice(trayOwner, OutputPicker.SelectedIndex, Position);
        if (result == ApplyBalanceResult.Success)
        {
            Close();
            return;
        }

        DeviceMessage.Text = result == ApplyBalanceResult.SaveFailed
            ? "Could not save the balance settings. Check write access to the app folder."
            : "The output device could not be updated. Check that it is still connected.";
        DeviceMessage.Visibility = Visibility.Visible;
    }

    private void Cancel(object sender, RoutedEventArgs e) => Close();

    protected override void OnClosed(EventArgs e)
    {
        closed = true;
        outsideClicks?.Dispose();
        NativeTray.EndBalanceEdit();
        base.OnClosed(e);
    }
}
