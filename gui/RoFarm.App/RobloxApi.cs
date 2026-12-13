using System.Net.Http;
using System.Text.Json;
using System.Text.RegularExpressions;

namespace RoFarm.App;

public sealed class RobloxApi
{
    readonly HttpClient _http;

    public RobloxApi()
    {
        var handler = new HttpClientHandler
        {
            UseCookies = false,
            AutomaticDecompression = System.Net.DecompressionMethods.All,
        };
        _http = new HttpClient(handler)
        {
            Timeout = TimeSpan.FromSeconds(15),
        };
        _http.DefaultRequestHeaders.UserAgent.ParseAdd("RoFarm/2.0 (Windows NT 10.0; Win64; x64)");
    }

    public sealed record AuthUser(long Id, string Name, string DisplayName);
    public sealed record PlaceInfo(long PlaceId, long UniverseId, string Name, string IconUrl);

    public async Task<AuthUser> ValidateCookieAsync(string rawCookie, CancellationToken ct = default)
    {
        var cookie = VaultStore.NormalizeCookie(rawCookie);
        if (string.IsNullOrWhiteSpace(cookie))
            throw new InvalidOperationException("Cookie is empty.");

        using var req = new HttpRequestMessage(HttpMethod.Get, "https://users.roblox.com/v1/users/authenticated");
        req.Headers.Add("Cookie", $".ROBLOSECURITY={cookie}");

        using var resp = await _http.SendAsync(req, ct);
        if (resp.StatusCode == System.Net.HttpStatusCode.Unauthorized)
            throw new InvalidOperationException("Invalid or expired .ROBLOSECURITY cookie (HTTP 401).");
        if (!resp.IsSuccessStatusCode)
            throw new InvalidOperationException($"Roblox auth check failed (HTTP {(int)resp.StatusCode}).");

        using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync(ct));
        var root = doc.RootElement;
        long id = root.GetProperty("id").GetInt64();
        string name = root.GetProperty("name").GetString() ?? "";
        string display = root.TryGetProperty("displayName", out var d) ? (d.GetString() ?? name) : name;
        return new AuthUser(id, name, display);
    }

    public async Task<string> GetAvatarHeadshotAsync(long userId, CancellationToken ct = default)
    {
        try
        {
            var url = $"https://thumbnails.roblox.com/v1/users/avatar-headshot?userIds={userId}&size=150x150&format=Png&isCircular=true";
            using var resp = await _http.GetAsync(url, ct);
            if (!resp.IsSuccessStatusCode) return "";
            using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync(ct));
            if (doc.RootElement.TryGetProperty("data", out var data) && data.GetArrayLength() > 0)
            {
                if (data[0].TryGetProperty("imageUrl", out var img))
                    return img.GetString() ?? "";
            }
        }
        catch { }
        return "";
    }

    public static long ParsePlaceId(string input)
    {
        var s = (input ?? "").Trim();
        if (long.TryParse(s, out var direct) && direct > 0) return direct;
        var m = Regex.Match(s, @"/games/(\d+)", RegexOptions.IgnoreCase);
        if (m.Success && long.TryParse(m.Groups[1].Value, out var fromUrl)) return fromUrl;
        var m2 = Regex.Match(s, @"placeId=(\d+)", RegexOptions.IgnoreCase);
        if (m2.Success && long.TryParse(m2.Groups[1].Value, out var fromParam)) return fromParam;
        return 0;
    }

    public async Task<PlaceInfo> ResolvePlaceAsync(string input, CancellationToken ct = default)
    {
        long placeId = ParsePlaceId(input);
        if (placeId <= 0)
            throw new InvalidOperationException("Enter a valid Roblox Place ID or game URL.");

        long universeId = 0;
        string name = $"Place {placeId}";
        string iconUrl = "";

        try
        {
            using var uResp = await _http.GetAsync($"https://apis.roblox.com/universes/v1/places/{placeId}/universe", ct);
            if (uResp.IsSuccessStatusCode)
            {
                using var uDoc = JsonDocument.Parse(await uResp.Content.ReadAsStringAsync(ct));
                if (uDoc.RootElement.TryGetProperty("universeId", out var uid) && uid.ValueKind == JsonValueKind.Number)
                    universeId = uid.GetInt64();
            }

            if (universeId > 0)
            {
                using var gResp = await _http.GetAsync($"https://games.roblox.com/v1/games?universeIds={universeId}", ct);
                if (gResp.IsSuccessStatusCode)
                {
                    using var gDoc = JsonDocument.Parse(await gResp.Content.ReadAsStringAsync(ct));
                    if (gDoc.RootElement.TryGetProperty("data", out var arr) && arr.GetArrayLength() > 0)
                    {
                        if (arr[0].TryGetProperty("name", out var n))
                            name = n.GetString() ?? name;
                    }
                }

                using var iResp = await _http.GetAsync($"https://thumbnails.roblox.com/v1/games/icons?universeIds={universeId}&returnPolicy=PlaceHolder&size=150x150&format=Png&isCircular=false", ct);
                if (iResp.IsSuccessStatusCode)
                {
                    using var iDoc = JsonDocument.Parse(await iResp.Content.ReadAsStringAsync(ct));
                    if (iDoc.RootElement.TryGetProperty("data", out var arr) && arr.GetArrayLength() > 0)
                    {
                        if (arr[0].TryGetProperty("imageUrl", out var img))
                            iconUrl = img.GetString() ?? "";
                    }
                }
            }
        }
        catch { }

        return new PlaceInfo(placeId, universeId, name, iconUrl);
    }

    public async Task<string?> FindEmptiestServerAsync(long placeId, string? rawCookie = null, CancellationToken ct = default)
    {
        try
        {
            var url = $"https://games.roblox.com/v1/games/{placeId}/servers/Public?sortOrder=Asc&limit=25";
            using var req = new HttpRequestMessage(HttpMethod.Get, url);
            if (!string.IsNullOrWhiteSpace(rawCookie))
                req.Headers.Add("Cookie", $".ROBLOSECURITY={rawCookie}");

            using var resp = await _http.SendAsync(req, ct);
            if (!resp.IsSuccessStatusCode) return null;
            using var doc = JsonDocument.Parse(await resp.Content.ReadAsStringAsync(ct));
            if (!doc.RootElement.TryGetProperty("data", out var arr)) return null;

            string? bestJob = null;
            int bestPlayers = int.MaxValue;
            foreach (var srv in arr.EnumerateArray())
            {
                int playing = srv.TryGetProperty("playing", out var p) ? p.GetInt32() : 999;
                int maxPlayers = srv.TryGetProperty("maxPlayers", out var m) ? m.GetInt32() : 0;
                string id = srv.TryGetProperty("id", out var j) ? (j.GetString() ?? "") : "";
                if (!string.IsNullOrEmpty(id) && maxPlayers > 0 && playing < maxPlayers && playing < bestPlayers)
                {
                    bestPlayers = playing;
                    bestJob = id;
                }
            }
            return bestJob;
        }
        catch
        {
            return null;
        }
    }
}
