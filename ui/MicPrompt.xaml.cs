using System;
using System.Windows;
using System.Windows.Input;

namespace AudioBalanceLock;

public partial class MicPrompt : Window
{
    private readonly Action accept;

    internal MicPrompt(Action accept)
    {
        this.accept = accept;
        InitializeComponent();
    }

    private void KeepMuted(object sender, RoutedEventArgs e) => Close();

    private void Unmute(object sender, RoutedEventArgs e)
    {
        Close();
        accept();
    }

    protected override void OnKeyDown(KeyEventArgs e)
    {
        if (e.Key == Key.Escape)
        {
            e.Handled = true;
            Close();
        }
        else base.OnKeyDown(e);
    }
}
