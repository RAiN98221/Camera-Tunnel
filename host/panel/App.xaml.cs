using Microsoft.UI.Xaml;

namespace CameraTunnel.Panel;

public partial class App : Application
{
    private MainWindow? window_;

    public App()
    {
        InitializeComponent();
    }

    protected override async void OnLaunched(LaunchActivatedEventArgs args)
    {
        window_ = new MainWindow();
        await window_.ShowAsync();
    }
}
