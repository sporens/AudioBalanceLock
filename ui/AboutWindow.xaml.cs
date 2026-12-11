using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
using System.Windows;
using System.Windows.Navigation;

namespace AudioBalanceLock;

public partial class AboutWindow : Window
{
    private readonly Func<Window, Action<string>, Task>? checkForUpdates;

    internal AboutWindow(Func<Window, Action<string>, Task>? checkForUpdates)
    {
        this.checkForUpdates = checkForUpdates;
        InitializeComponent();

        string version = $"Version {AppInfo.Version}";
        if (!AppInfo.IsReleaseBuild) version += " (development build)";
        string edition = AppInfo.Edition switch
        {
            "Compact" => "Compact",
            "SelfContained" => "Self-contained",
            _ => ""
        };
        VersionText.Text = edition.Length == 0 ? version : $"{version} · {edition}";
        RuntimeText.Text = $"{RuntimeInformation.ProcessArchitecture} · {RuntimeInformation.FrameworkDescription}";
        RepositoryLink.NavigateUri = AppInfo.RepositoryUrl;
        RepositoryAddress.Text = $"github.com/{AppInfo.GitHubRepository}";
        if (checkForUpdates == null) UpdateButton.Content = "View releases";
    }

    private void OpenRepository(object sender, RequestNavigateEventArgs e)
    {
        OpenLink(AppInfo.RepositoryUrl);
        e.Handled = true;
    }

    private async void CheckForUpdates(object sender, RoutedEventArgs e)
    {
        if (checkForUpdates == null)
        {
            OpenLink(AppInfo.ReleasesUrl);
            return;
        }

        UpdateButton.IsEnabled = false;
        try
        {
            await checkForUpdates(this, ShowStatus);
        }
        finally
        {
            UpdateButton.IsEnabled = true;
        }
    }

    private void ShowStatus(string message)
    {
        if (!IsVisible) return;
        UpdateStatus.Text = message;
        UpdateStatus.Visibility = Visibility.Visible;
        LiveRegion.Announce(UpdateStatus);
    }

    private void OpenLink(Uri address)
    {
        try
        {
            using var browser = Process.Start(new ProcessStartInfo(address.AbsoluteUri) { UseShellExecute = true });
        }
        catch (Exception error)
        {
            Trace.TraceWarning("Could not open {0}: {1}", address, error);
            ShowStatus($"Could not open {address}.");
        }
    }

    private void CloseAbout(object sender, RoutedEventArgs e) => Close();
}
