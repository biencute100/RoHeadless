using System.IO;
using System.Windows;
using System.Windows.Threading;
using Microsoft.Web.WebView2.Core;

namespace RoFarm.App;

public partial class LoginWindow : Window
{
    readonly RobloxApi _api;
    readonly DispatcherTimer _poll = new() { Interval = TimeSpan.FromSeconds(1) };
    string? _tempProfile;
    bool _done;

    public (RobloxApi.AuthUser User, string RawCookie, string AvatarUrl)? Result { get; private set; }

    public LoginWindow(RobloxApi api, Window owner)
    {
        InitializeComponent();
        _api = api;
        Owner = owner;
        Web.DefaultBackgroundColor = System.Drawing.Color.FromArgb(255, 16, 21, 43);
        Loaded += (_, _) => _ = InitAsync();
        Closed += (_, _) => Cleanup();
    }

    async Task InitAsync()
    {
        try
        {
            _tempProfile = Path.Combine(Path.GetTempPath(), "RoFarm_Login_" + Guid.NewGuid().ToString("N")[..8]);
            Directory.CreateDirectory(_tempProfile);
            var env = await CoreWebView2Environment.CreateAsync(null, _tempProfile);
            await Web.EnsureCoreWebView2Async(env);
            Web.CoreWebView2.Settings.IsPasswordAutosaveEnabled = false;
            Web.CoreWebView2.Settings.IsGeneralAutofillEnabled = false;
            LoadingPanel.Visibility = Visibility.Collapsed;
            Web.Visibility = Visibility.Visible;
            Web.CoreWebView2.Navigate("https://www.roblox.com/login");
            _poll.Tick += async (_, _) => await PollCookieAsync();
            _poll.Start();
        }
        catch (Exception ex)
        {
            LoadingText.Text = $"WebView2 error: {ex.Message}";
        }
    }

    async Task PollCookieAsync()
    {
        if (_done || Web.CoreWebView2 is null) return;
        try
        {
            var cookies = await Web.CoreWebView2.CookieManager.GetCookiesAsync("https://www.roblox.com");
            var token = cookies.FirstOrDefault(c => c.Name == ".ROBLOSECURITY")?.Value;
            if (string.IsNullOrEmpty(token)) return;

            _done = true;
            _poll.Stop();
            HintText.Text = "Signed in! Fetching account profile...";

            var user = await _api.ValidateCookieAsync(token);
            var avatar = await _api.GetAvatarHeadshotAsync(user.Id);
            Result = (user, token, avatar);
            DialogResult = true;
            Close();
        }
        catch (Exception ex)
        {
            HintText.Text = $"Auth check failed: {ex.Message}";
            _done = false;
            _poll.Start();
        }
    }

    void Cleanup()
    {
        _poll.Stop();
        try { Web.Dispose(); } catch { }
        if (!string.IsNullOrEmpty(_tempProfile))
        {
            var dir = _tempProfile;
            _ = Task.Run(async () =>
            {
                await Task.Delay(1500);
                try { if (Directory.Exists(dir)) Directory.Delete(dir, true); } catch { }
            });
        }
    }
}
