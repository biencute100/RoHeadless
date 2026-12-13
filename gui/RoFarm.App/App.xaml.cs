using System.Windows;

namespace RoFarm.App;

public partial class App : Application
{
    public static VaultStore Store { get; private set; } = null!;
    public static RobloxApi Api { get; private set; } = null!;
    public static WebhookService Webhooks { get; private set; } = null!;
    public static HeadlessRunner Runner { get; private set; } = null!;
    public static LocalApiServer LocalApi { get; private set; } = null!;

    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);
        DispatcherUnhandledException += (_, ex) =>
        {
            MessageBox.Show(ex.Exception.Message, "RoFarm Error", MessageBoxButton.OK, MessageBoxImage.Error);
            ex.Handled = true;
        };

        Store = new VaultStore();
        Api = new RobloxApi();
        Webhooks = new WebhookService(Store);
        Runner = new HeadlessRunner(Store, Api, Webhooks);
        LocalApi = new LocalApiServer(Store, Runner);
        LocalApi.Restart();

        var win = new MainWindow();
        MainWindow = win;
        win.Show();
    }

    protected override void OnExit(ExitEventArgs e)
    {
        try { LocalApi?.Dispose(); } catch { }
        try { Runner?.Dispose(); } catch { }
        try { Webhooks?.Dispose(); } catch { }
        base.OnExit(e);
    }
}
