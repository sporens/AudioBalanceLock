using System;
using System.Windows;
using System.Windows.Automation;
using System.Windows.Threading;

namespace AudioBalanceLock;

public partial class BalanceNotice : Window
{
    private readonly DispatcherTimer dismissTimer;

    internal BalanceNotice(string title, string message)
    {
        dismissTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(3.5) };
        dismissTimer.Tick += (_, _) => Close();
        InitializeComponent();
        UpdateMessage(title, message);
    }

    internal void UpdateMessage(string title, string message)
    {
        Title = title;
        NoticeHeading.Text = title;
        NoticeMessage.Text = message;
        AutomationProperties.SetName(NoticeMessage, $"{title}. {message}");
        if (IsLoaded)
        {
            // Repeated adjustments reuse the existing notice and restart its dismissal timer.
            dismissTimer.Stop();
            dismissTimer.Start();
            LiveRegion.Announce(NoticeMessage);
        }
    }

    private void PositionNotice(object sender, RoutedEventArgs e)
    {
        const double margin = 16;
        Rect workArea = SystemParameters.WorkArea;
        Left = Math.Max(workArea.Left, workArea.Right - ActualWidth - margin);
        Top = workArea.Top + margin;
        dismissTimer.Start();
        LiveRegion.Announce(NoticeMessage);
    }

    protected override void OnClosed(EventArgs e)
    {
        dismissTimer.Stop();
        base.OnClosed(e);
    }
}
