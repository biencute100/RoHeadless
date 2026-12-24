using System.IO;
using System.Net;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace RoFarm.App;

/// <summary>
/// Local REST API + SSE live stream on http://127.0.0.1:&lt;port&gt;/api/v1/
/// matching W Service's automation surface for external scripts &amp; monitors.
/// </summary>
public sealed class LocalApiServer : IDisposable
{
    static readonly JsonSerializerOptions JsonOpts = new(JsonSerializerDefaults.Web)
    {
        WriteIndented = false,
    };

    readonly VaultStore _store;
    readonly HeadlessRunner _runner;
    HttpListener? _listener;
    CancellationTokenSource? _cts;
    int _boundPort;

    public bool IsRunning => _listener is { IsListening: true };
    public int Port => _boundPort;

    public LocalApiServer(VaultStore store, HeadlessRunner runner)
    {
        _store = store;
        _runner = runner;
    }

    public void Restart()
    {
        Stop();
        var s = _store.State.Settings;
        if (!s.LocalApiEnabled) return;
        int port = Math.Clamp(s.LocalApiPort, 1024, 65535);
        try
        {
            var l = new HttpListener();
            l.Prefixes.Add($"http://127.0.0.1:{port}/");
            l.Start();
            _listener = l;
            _boundPort = port;
            _cts = new CancellationTokenSource();
            _ = AcceptLoopAsync(l, _cts.Token);
        }
        catch
        {
            _listener = null;
            _boundPort = 0;
        }
    }

    public void Stop()
    {
        try { _cts?.Cancel(); } catch { }
        try { _listener?.Stop(); } catch { }
        try { _listener?.Close(); } catch { }
        _listener = null;
        _boundPort = 0;
    }

    async Task AcceptLoopAsync(HttpListener listener, CancellationToken ct)
    {
        while (!ct.IsCancellationRequested && listener.IsListening)
        {
            HttpListenerContext ctx;
            try { ctx = await listener.GetContextAsync(); }
            catch { break; }
            _ = HandleAsync(ctx, ct);
        }
    }

    bool Authorized(HttpListenerRequest req)
    {
        var key = _store.State.Settings.LocalApiKey;
        if (string.IsNullOrWhiteSpace(key)) return true;
        var auth = req.Headers["Authorization"] ?? "";
        if (auth.Equals($"Bearer {key}", StringComparison.Ordinal)) return true;
        var qk = req.QueryString["key"];
        return !string.IsNullOrEmpty(qk) && qk == key;
    }

    async Task HandleAsync(HttpListenerContext ctx, CancellationToken ct)
    {
        var req = ctx.Request;
        var res = ctx.Response;
        res.Headers["Access-Control-Allow-Origin"] = "*";
        res.Headers["Access-Control-Allow-Headers"] = "Authorization, Content-Type";
        if (req.HttpMethod == "OPTIONS")
        {
            res.StatusCode = 204;
            res.Close();
            return;
        }
        if (!Authorized(req))
        {
            await WriteJsonAsync(res, 401, new { error = "unauthorized" });
            return;
        }

        var path = (req.Url?.AbsolutePath ?? "/").TrimEnd('/');
        try
        {
            if (req.HttpMethod == "GET" && path == "/api/v1/status")
            {
                var (running, ram) = _runner.GetResourceTotals();
                await WriteJsonAsync(res, 200, new
                {
                    ok = true,
                    running,
                    ramMb = Math.Round(ram, 1),
                    accounts = _store.State.Accounts.Count,
                    folders = _store.State.Groups.Count,
                    proxies = _store.State.Proxies.Count,
                    webhooks = _store.State.Webhooks.Count,
                });
                return;
            }

            if (req.HttpMethod == "GET" && path == "/api/v1/folders")
            {
                await WriteJsonAsync(res, 200, new { folders = _store.State.Groups });
                return;
            }

            if (req.HttpMethod == "GET" && path == "/api/v1/accounts")
            {
                var live = _runner.SnapshotStates();
                var rows = _store.State.Accounts.Select(a => new
                {
                    a.Id,
                    a.UserId,
                    a.Username,
                    a.DisplayName,
                    a.GroupId,
                    a.Flag,
                    a.FlagDetail,
                    a.PrivateServer,
                    a.PinnedProxyId,
                    live = live.TryGetValue(a.Id, out var lv) ? lv : null,
                });
                await WriteJsonAsync(res, 200, new { accounts = rows });
                return;
            }

            if (req.HttpMethod == "GET" && path == "/api/v1/inventory/stats")
            {
                var folder = req.QueryString["folder"] ?? "";
                await WriteJsonAsync(res, 200, _runner.BuildTrackStatsSummary(folder));
                return;
            }

            if (req.HttpMethod == "GET" && path == "/api/v1/stream")
            {
                await StreamSseAsync(res, ct);
                return;
            }

            if (req.HttpMethod == "POST" && path == "/api/v1/accounts/execute")
            {
                using var sr = new StreamReader(req.InputStream, Encoding.UTF8);
                var body = JsonNode.Parse(await sr.ReadToEndAsync(ct));
                var code = body?["script"]?.GetValue<string>() ?? "";
                var accId = body?["accountId"]?.GetValue<string>() ?? "";
                var grpId = body?["groupId"]?.GetValue<string>() ?? "";

                var ids = !string.IsNullOrEmpty(accId)
                    ? new List<string> { accId }
                    : !string.IsNullOrEmpty(grpId)
                        ? _store.State.Accounts.Where(a => a.GroupId == grpId && _runner.IsRunning(a.Id)).Select(a => a.Id).ToList()
                        : _store.State.Accounts.Where(a => _runner.IsRunning(a.Id)).Select(a => a.Id).ToList();

                int ok = 0;
                foreach (var id in ids)
                {
                    var r = await _runner.PushScriptAsync(id, code, "REST API");
                    if (r.Ok) ok++;
                }
                await WriteJsonAsync(res, 200, new { ok = true, pushed = ok, total = ids.Count });
                return;
            }

            if (req.HttpMethod == "POST" && path == "/api/v1/accounts/clear-flags")
            {
                int cleared = 0;
                foreach (var a in _store.State.Accounts)
                {
                    if (!string.IsNullOrEmpty(a.Flag) || !string.IsNullOrEmpty(a.FlagDetail))
                    {
                        a.Flag = "";
                        a.FlagDetail = "";
                        cleared++;
                    }
                }
                if (cleared > 0) _store.SaveState();
                await WriteJsonAsync(res, 200, new { ok = true, cleared });
                return;
            }

            if (req.HttpMethod == "POST" && path.StartsWith("/api/v1/accounts/", StringComparison.Ordinal))
            {
                var parts = path.Split('/', StringSplitOptions.RemoveEmptyEntries);
                if (parts.Length == 5)
                {
                    var id = parts[3];
                    var action = parts[4];
                    if (action == "start")
                    {
                        var r = await _runner.StartAccountAsync(id);
                        await WriteJsonAsync(res, r.Ok ? 200 : 400, new { r.Ok, r.Message });
                        return;
                    }
                    if (action == "stop")
                    {
                        await _runner.StopAccountAsync(id);
                        await WriteJsonAsync(res, 200, new { ok = true });
                        return;
                    }
                    if (action == "rejoin")
                    {
                        var r = await _runner.RejoinAccountAsync(id);
                        await WriteJsonAsync(res, r.Ok ? 200 : 400, new { r.Ok, r.Message });
                        return;
                    }
                    if (action == "clear-flag")
                    {
                        var acc = _store.State.Accounts.FirstOrDefault(a => a.Id == id);
                        if (acc is null)
                        {
                            await WriteJsonAsync(res, 404, new { ok = false, error = "account_not_found" });
                            return;
                        }
                        acc.Flag = "";
                        acc.FlagDetail = "";
                        _store.SaveState();
                        await WriteJsonAsync(res, 200, new { ok = true });
                        return;
                    }
                }
            }

            await WriteJsonAsync(res, 404, new { error = "not_found", path });
        }
        catch (Exception ex)
        {
            try { await WriteJsonAsync(res, 500, new { error = ex.Message }); } catch { }
        }
    }

    async Task StreamSseAsync(HttpListenerResponse res, CancellationToken ct)
    {
        res.StatusCode = 200;
        res.ContentType = "text/event-stream";
        res.Headers["Cache-Control"] = "no-cache";
        res.SendChunked = true;
        try
        {
            while (!ct.IsCancellationRequested)
            {
                var payload = JsonSerializer.Serialize(new
                {
                    ts = DateTime.UtcNow.ToString("O"),
                    live = _runner.SnapshotStates(),
                }, JsonOpts);
                var chunk = Encoding.UTF8.GetBytes($"event: tick\ndata: {payload}\n\n");
                await res.OutputStream.WriteAsync(chunk, ct);
                await res.OutputStream.FlushAsync(ct);
                await Task.Delay(2000, ct);
            }
        }
        catch { }
        finally
        {
            try { res.Close(); } catch { }
        }
    }

    static async Task WriteJsonAsync(HttpListenerResponse res, int status, object payload)
    {
        res.StatusCode = status;
        res.ContentType = "application/json; charset=utf-8";
        var bytes = Encoding.UTF8.GetBytes(JsonSerializer.Serialize(payload, JsonOpts));
        res.ContentLength64 = bytes.Length;
        await res.OutputStream.WriteAsync(bytes);
        res.Close();
    }

    public void Dispose() => Stop();
}
