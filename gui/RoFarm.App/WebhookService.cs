using System.Net.Http;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;

namespace RoFarm.App;

public sealed class WebhookService : IDisposable
{
    static readonly JsonSerializerOptions JsonOpts = new(JsonSerializerDefaults.Web);
    readonly VaultStore _store;
    readonly HttpClient _http = new() { Timeout = TimeSpan.FromSeconds(10) };

    public WebhookService(VaultStore store)
    {
        _store = store;
    }

    public void Emit(string eventType, object data, string? title = null, string? summary = null)
    {
        var targets = _store.State.Webhooks
            .Where(w => w.Enabled && !string.IsNullOrWhiteSpace(w.Url) &&
                        (w.Events.Count == 0 || w.Events.Contains(eventType, StringComparer.OrdinalIgnoreCase)))
            .ToList();
        if (targets.Count == 0) return;

        foreach (var wh in targets)
            _ = SendOneAsync(wh, eventType, data, title, summary);
    }

    public async Task<(bool Ok, string Message)> TestWebhookAsync(string webhookId)
    {
        var wh = _store.State.Webhooks.FirstOrDefault(w => w.Id == webhookId);
        if (wh is null) return (false, "Webhook not found.");
        if (string.IsNullOrWhiteSpace(wh.Url)) return (false, "Webhook URL is empty.");
        return await SendOneAsync(
            wh,
            "webhook.test",
            new { message = "Hello from RoFarm Phase 2 Orchestrator", host = Environment.MachineName },
            "RoFarm Webhook Test",
            $"Test event delivered cleanly from **{Environment.MachineName}**.");
    }

    async Task<(bool Ok, string Message)> SendOneAsync(
        WebhookRecord wh, string eventType, object data, string? title, string? summary)
    {
        try
        {
            var isDiscord = wh.Url.Contains("discord.com/api/webhooks", StringComparison.OrdinalIgnoreCase) ||
                            wh.Url.Contains("discordapp.com/api/webhooks", StringComparison.OrdinalIgnoreCase);

            string bodyJson;
            if (isDiscord)
            {
                int color = eventType switch
                {
                    "account.banned" or "account.dead" or "pool.empty" => 0xEF4444,
                    "account.replaced" => 0xF59E0B,
                    "account.output" or "item.found" => 0x10B981,
                    _ => 0x6366F1,
                };
                var discordPayload = new
                {
                    username = "RoFarm",
                    embeds = new[]
                    {
                        new
                        {
                            title = title ?? $"[{eventType}]",
                            description = summary ?? JsonSerializer.Serialize(data, JsonOpts),
                            color,
                            timestamp = DateTime.UtcNow.ToString("O"),
                            footer = new { text = $"RoFarm · {eventType}" },
                        },
                    },
                };
                bodyJson = JsonSerializer.Serialize(discordPayload, JsonOpts);
            }
            else
            {
                var evtPayload = new
                {
                    id = "evt_" + Guid.NewGuid().ToString("N")[..12],
                    type = eventType,
                    created_at = DateTime.UtcNow.ToString("O"),
                    data,
                };
                bodyJson = JsonSerializer.Serialize(evtPayload, JsonOpts);
            }

            using var req = new HttpRequestMessage(HttpMethod.Post, wh.Url)
            {
                Content = new StringContent(bodyJson, Encoding.UTF8, "application/json"),
            };

            if (!string.IsNullOrWhiteSpace(wh.Secret))
            {
                long ts = DateTimeOffset.UtcNow.ToUnixTimeSeconds();
                var sigInput = $"{ts}.{bodyJson}";
                using var hmac = new HMACSHA256(Encoding.UTF8.GetBytes(wh.Secret));
                var hash = hmac.ComputeHash(Encoding.UTF8.GetBytes(sigInput));
                var hex = Convert.ToHexString(hash).ToLowerInvariant();
                req.Headers.TryAddWithoutValidation("WService-Signature", $"t={ts},v1={hex}");
            }

            using var res = await _http.SendAsync(req);
            wh.LastSentUtc = DateTime.UtcNow;
            wh.LastStatus = $"HTTP {(int)res.StatusCode}";
            _store.SaveState();
            return res.IsSuccessStatusCode
                ? (true, $"Delivered ({wh.LastStatus})")
                : (false, $"Failed ({wh.LastStatus})");
        }
        catch (Exception ex)
        {
            wh.LastSentUtc = DateTime.UtcNow;
            wh.LastStatus = $"ERR: {ex.Message}";
            _store.SaveState();
            return (false, ex.Message);
        }
    }

    public void Dispose() => _http.Dispose();
}
