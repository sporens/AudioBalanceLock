using System;
using System.Windows;
using System.Windows.Threading;

namespace AudioBalanceLock;

public partial class RestoreNotice : Window
{
    private readonly DispatcherTimer dismissTimer;

    public RestoreNotice()
    {
        dismissTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(3.5) };
        dismissTimer.Tick += (_, _) => Close();
        InitializeComponent();
    }

    private void PositionNotice(object sender, RoutedEventArgs e)
    {
        const double margin = 16;
        Rect workArea = SystemParameters.WorkArea;
        Left = Math.Max(workArea.Left, workArea.Right - ActualWidth - margin);
        Top = Math.Max(workArea.Top, workArea.Bottom - ActualHeight - margin);
        dismissTimer.Start();
    }

    protected override void OnClosed(EventArgs e)
    {
        dismissTimer.Stop();
        base.OnClosed(e);
    }
}
