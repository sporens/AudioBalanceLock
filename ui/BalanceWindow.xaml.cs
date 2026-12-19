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
    private const int NoRearBalance = 101;

    private readonly nint trayOwner;
    private OutsideClickMonitor? outsideClicks;
    private bool loadingControls = true;
    private bool dismissQueued;
    private bool closed;
    private int RearPosition => RearControls.Visibility == Visibility.Visible ? RearBalance.Position : NoRearBalance;

    internal BalanceWindow(nint trayOwner)
    {
        this.trayOwner = trayOwner;
        InitializeComponent();
        LoadOutputs(NativeTray.BeginBalanceEdit());
        RefreshControls();
    }

    private void LoadOutputs(int selected)
    {
        loadingControls = true;
        OutputPicker.Items.Clear();
        int count = NativeTray.BalanceDeviceCount();
        for (int index = 0; index < count; index++)
        {
            string? name = Marshal.PtrToStringUni(NativeTray.BalanceDeviceName(index));
            OutputPicker.Items.Add(name ?? "Unavailable output");
        }

        OutputPicker.SelectedIndex = selected;
        loadingControls = false;
    }

    internal void FocusBalance()
    {
        if (FrontBalance.IsEnabled)
            FrontBalance.FocusTrack();
        else
        {
            OutputPicker.Focus();
            LiveRegion.Announce(DeviceMessage);
        }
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

            // The output dropdown owns a separate HWND even though it belongs to this window.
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
        if (!loadingControls) RefreshControls();
    }

    internal void PlaybackChanged(int steps)
    {
        if (closed || loadingControls) return;
        if (RefreshControls(onlyIfChanged: true)) LiveRegion.Announce(OutputPicker);
        if (steps != 0) FrontBalance.MoveByNotches(steps);
    }

    private bool RefreshControls(bool onlyIfChanged = false)
    {
        int selected = OutputPicker.SelectedIndex;
        if (NativeTray.RefreshBalanceDevices(selected)) LoadOutputs(selected);
        else if (onlyIfChanged) return false;
        bool available = NativeTray.ReadBalanceDevice(OutputPicker.SelectedIndex,
            out int front, out int rear, out int fade);
        UpdateControls(available, front, rear, fade);
        return true;
    }

    private void UpdateControls(bool available, int front, int rear, int fade)
    {
        // Programmatic slider changes must not preview values on the newly selected device.
        loadingControls = true;
        bool supportsRear = available && rear != NoRearBalance;
        FrontBalance.Heading = supportsRear ? "Front balance" : "Channel balance";
        FrontBalance.SetPosition(front, available);
        RearBalance.SetPosition(supportsRear ? rear : 0, supportsRear);
        Fade.SetPosition(supportsRear ? fade : 0, supportsRear);
        RearControls.Visibility = supportsRear ? Visibility.Visible : Visibility.Collapsed;
        ApplyButton.IsEnabled = available;
        ShowDeviceMessage(available ? null : "Choose an available output device with at least two channels.");
        loadingControls = false;
    }

    private void BalanceChanged(object? sender, EventArgs e)
    {
        if (loadingControls) return;
        NativeTray.PreviewBalanceDevice(OutputPicker.SelectedIndex, FrontBalance.Position,
            RearPosition, Fade.Position);
    }

    private void Apply(object sender, RoutedEventArgs e)
    {
        var result = NativeTray.ApplyBalanceDevice(trayOwner, OutputPicker.SelectedIndex,
            FrontBalance.Position, RearPosition, Fade.Position);
        if (result == ApplyBalanceResult.Success)
        {
            CloseAndFocusTray();
            return;
        }

        ShowDeviceMessage(result == ApplyBalanceResult.SaveFailed
            ? "Could not save the balance settings. Check write access to the app folder."
            : "The output device could not be updated. Check that it is still connected.");
    }

    private void ShowDeviceMessage(string? message)
    {
        DeviceMessage.Text = message ?? "";
        DeviceMessage.Visibility = message == null ? Visibility.Collapsed : Visibility.Visible;
        if (message != null) LiveRegion.Announce(DeviceMessage);
    }

    private void Cancel(object sender, RoutedEventArgs e) => CloseAndFocusTray();

    private void CloseAndFocusTray()
    {
        Close();
        NativeTray.FocusTrayIcon();
    }

    protected override void OnClosed(EventArgs e)
    {
        closed = true;
        outsideClicks?.Dispose();
        NativeTray.EndBalanceEdit();
        base.OnClosed(e);
    }
}
