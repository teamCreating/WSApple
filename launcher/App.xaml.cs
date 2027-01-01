using Microsoft.UI.Xaml;
namespace Launcher;

public partial class App : Application
{
    MainWindow? view;
    public App() => InitializeComponent();
    protected override void OnLaunched(LaunchActivatedEventArgs args)
    {
        view = new MainWindow();
        view.StartShell();
    }
}
