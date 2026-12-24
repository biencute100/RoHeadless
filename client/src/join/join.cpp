#include "join/join.h"

#include "common/util.h"

#include <curl/curl.h>

#include <chrono>
#include <cctype>
#include <cstring>
#include <fstream>
#include <sstream>
#include <thread>
#include <vector>

namespace rbx {

namespace {

size_t writeCb(char* ptr, size_t size, size_t nmemb, void* ud) {
  static_cast<std::string*>(ud)->append(ptr, size * nmemb);
  return size * nmemb;
}

// Captures Roblox's generic-challenge response headers so a failed join can say
// WHY it failed (captcha / face id / 2SV / re-auth) instead of only a status
// code. Roblox puts the block kind in rblx-challenge-type and an id in
// rblx-challenge-id on the same response that carries the join status.
struct JoinHeaders {
  std::string challenge_type;
  std::string challenge_id;
};

size_t headerCb(char* buf, size_t size, size_t nmemb, void* ud) {
  const size_t total = size * nmemb;
  auto* jh = static_cast<JoinHeaders*>(ud);
  if (!jh) return total;
  std::string line(buf, total);
  const size_t colon = line.find(':');
  if (colon != std::string::npos) {
    std::string key = line.substr(0, colon);
    std::string val = line.substr(colon + 1);
    for (char& ch : key)
      ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    const size_t a = val.find_first_not_of(" \t\r\n");
    const size_t z = val.find_last_not_of(" \t\r\n");
    val = (a == std::string::npos) ? std::string() : val.substr(a, z - a + 1);
    if (key == "rblx-challenge-type")
      jh->challenge_type = val;
    else if (key == "rblx-challenge-id")
      jh->challenge_id = val;
  }
  return total;
}

// Maps a failed join to one short, correct tag for the log line. Previously
// every join failure looked identical ("HTTP ... status=... message=..."), so
// the GUI could not tell a captcha from a dead cookie from a no-access account.
// The tag is stable text the manager/console can grep on.
std::string classifyJoinFail(long http, int jst, const std::string& ctype) {
  std::string c = ctype;
  for (char& ch : c)
    ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
  if (!c.empty()) {
    if (c.find("captcha") != std::string::npos ||
        c.find("funcaptcha") != std::string::npos ||
        c.find("arkose") != std::string::npos)
      return "CAPTCHA";
    if (c.find("face") != std::string::npos ||
        c.find("idverif") != std::string::npos ||
        c.find("identity") != std::string::npos ||
        c.find("ageestimation") != std::string::npos ||
        c.find("liveness") != std::string::npos)
      return "FACELOCK";
    if (c.find("twostep") != std::string::npos ||
        c.find("two-step") != std::string::npos ||
        c.find("authenticator") != std::string::npos)
      return "2SV";
    if (c.find("reauth") != std::string::npos ||
        c.find("password") != std::string::npos)
      return "REAUTH";
    return "XACMINH(" + ctype + ")";
  }
  if (jst == 12) return "NO_ACCESS";
  if (http == 401 || http == 403) return "COOKIE_CHET";
  return std::string();
}

// The join request's declared client identity. The join service mints
// `SessionId.PlatformTypeId`/`DeviceType` from this header alone, and the RakNet
// edge only serves sessions for platforms it recognises. Measured on place 1818
// with `RBX_JOIN_UA` (2026-11-07):
//
//   Roblox/WinInet             -> PlatformTypeId=5  DeviceType=1  joins
//   Roblox/Android/<version>   -> PlatformTypeId=30 DeviceType=3  joins
//   Roblox/<version>           -> PlatformTypeId=8  DeviceType=1  no Reply2 ever
//   a browser UA               -> join status 12, no session at all
//
// The 0x8a body says "Android" (join_msg.cpp), so the session has to be minted
// for Android too: a desktop-minted session whose body claims Android is an
// identity no real client presents. The version tracks the APK this client's
// assets and protocol come from. RBX_JOIN_UA overrides it for A/B runs.
const char* joinUserAgent() {
  const char* ua = getenv("RBX_JOIN_UA");
  return (ua && *ua) ? ua : "Roblox/Android/2.743.1136";
}

} // namespace

const char* userAgent() { return joinUserAgent(); }

// One identity, two places that state it. "Windows" is what the native desktop
// client and the web engine (Weblox) both declare to the RCC; "Android" is what
// the APK this client models declares. Anything unrecognised keeps "Android",
// which is the body shape the captured 0x8a template was taken from.
const char* joinPlatform() {
  if (const char* p = getenv("RBX_JOIN_PLATFORM"); p && *p) return p;
  const std::string ua = joinUserAgent();
  if (ua.find("WinInet") != std::string::npos ||
      ua.find("WinPCGDK") != std::string::npos)
    return "Windows";
  if (ua.find("XboxOne") != std::string::npos) return "XboxOne";
  if (ua.find("Android") != std::string::npos) return "Android";
  return "Android";
}

namespace {

std::string g_http_proxy;

void applyCurlTls(CURL* c) {
#if defined(_WIN32)
  if (const char* ca = getenv("CURL_CA_BUNDLE"); ca && *ca) {
    curl_easy_setopt(c, CURLOPT_CAINFO, ca);
  } else if (const char* ca2 = getenv("SSL_CERT_FILE"); ca2 && *ca2) {
    curl_easy_setopt(c, CURLOPT_CAINFO, ca2);
  }
#ifdef CURLSSLOPT_NATIVE_CA
  curl_easy_setopt(c, CURLOPT_SSL_OPTIONS, CURLSSLOPT_NATIVE_CA);
#endif
#endif
  const std::string& px = rbx::httpProxy();
  if (!px.empty()) {
    curl_easy_setopt(c, CURLOPT_PROXY, px.c_str());
  }
}

bool httpPost(const std::string& url, const std::string& body,
              const std::string& cookie, const std::string& accept,
              long& status, std::string& resp, std::string* err,
              JoinHeaders* jh = nullptr) {
  CURL* c = curl_easy_init();
  if (!c) {
    if (err) *err = "curl_easy_init failed";
    return false;
  }
  struct curl_slist* hdrs = nullptr;
  hdrs = curl_slist_append(hdrs, (std::string("User-Agent: ") + joinUserAgent()).c_str());
  if (!cookie.empty()) hdrs = curl_slist_append(hdrs, ("Cookie: " + cookie).c_str());
  hdrs = curl_slist_append(hdrs, "Content-Type: application/json; charset=utf-8");
  if (!accept.empty()) hdrs = curl_slist_append(hdrs, ("Accept: " + accept).c_str());
  resp.clear();
  curl_easy_setopt(c, CURLOPT_URL, url.c_str());
  curl_easy_setopt(c, CURLOPT_POST, 1L);
  curl_easy_setopt(c, CURLOPT_POSTFIELDS, body.data());
  curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, long(body.size()));
  curl_easy_setopt(c, CURLOPT_HTTPHEADER, hdrs);
  curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeCb);
  curl_easy_setopt(c, CURLOPT_WRITEDATA, &resp);
  if (jh) {
    curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, headerCb);
    curl_easy_setopt(c, CURLOPT_HEADERDATA, jh);
  }
  curl_easy_setopt(c, CURLOPT_TIMEOUT, 20L);
  curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
  applyCurlTls(c);
  CURLcode rc = curl_easy_perform(c);
  curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
  curl_slist_free_all(hdrs);
  curl_easy_cleanup(c);
  if (rc != CURLE_OK) {
    if (err) *err = std::string("curl: ") + curl_easy_strerror(rc);
    return false;
  }
  return true;
}

bool httpGet(const std::string& url, const std::string& cookie, long& status,
             std::string& resp, std::string* err,
             const std::string& accept = std::string()) {
  CURL* c = curl_easy_init();
  if (!c) {
    if (err) *err = "curl_easy_init failed";
    return false;
  }
  struct curl_slist* hdrs = nullptr;
  hdrs = curl_slist_append(hdrs, (std::string("User-Agent: ") + joinUserAgent()).c_str());
  if (!cookie.empty()) hdrs = curl_slist_append(hdrs, ("Cookie: " + cookie).c_str());
  if (!accept.empty()) hdrs = curl_slist_append(hdrs, ("Accept: " + accept).c_str());
  resp.clear();
  curl_easy_setopt(c, CURLOPT_URL, url.c_str());
  curl_easy_setopt(c, CURLOPT_HTTPHEADER, hdrs);
  curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, writeCb);
  curl_easy_setopt(c, CURLOPT_WRITEDATA, &resp);
  curl_easy_setopt(c, CURLOPT_TIMEOUT, 20L);
  curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
  applyCurlTls(c);
  CURLcode rc = curl_easy_perform(c);
  curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
  curl_slist_free_all(hdrs);
  curl_easy_cleanup(c);
  if (rc != CURLE_OK) {
    if (err) *err = std::string("curl: ") + curl_easy_strerror(rc);
    return false;
  }
  return true;
}

std::string cookieHeader(const std::string& cookie) {
  if (cookie.empty()) return "";
  // already a header if first "name=value" contains '='
  size_t semi = cookie.find(';');
  std::string first = semi == std::string::npos ? cookie : cookie.substr(0, semi);
  if (first.find('=') != std::string::npos) return cookie;
  return ".ROBLOSECURITY=" + cookie;
}

} // namespace

void setHttpProxy(const std::string& proxy_url) {
  g_http_proxy = proxy_url;
}

const std::string& httpProxy() {
  if (g_http_proxy.empty()) {
    if (const char* env = getenv("BOBLOX_PROXY"); env && *env)
      g_http_proxy = env;
  }
  return g_http_proxy;
}

std::string normalizePrivateServerCode(const std::string& raw) {
  std::string s = raw;
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n'))
    s.erase(s.begin());
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
    s.pop_back();
  if (s.empty()) return {};
  for (const char* key : {"privateServerLinkCode=", "code="}) {
    const size_t pos = s.find(key);
    if (pos != std::string::npos) {
      size_t start = pos + std::strlen(key);
      size_t end = s.find_first_of("&# \t\r\n", start);
      return end == std::string::npos ? s.substr(start) : s.substr(start, end - start);
    }
  }
  return s;
}

bool joinGame(long long place, const std::string& cookie_raw, const std::string& job_id,
              int follow_user, long long universe_id, JoinResult& out,
              std::string* err, bool is_teleport,
              const nlohmann::json* teleport_data,
              const std::string& spawn_name,
              const std::string& private_server) {
  static bool inited = (curl_global_init(CURL_GLOBAL_DEFAULT) == 0);
  if (!inited) {
    if (err) *err = "curl_global_init failed";
    return false;
  }
  std::string cookie = cookieHeader(cookie_raw);

  nlohmann::ordered_json body;
  body["placeId"] = place;
  body["isTeleport"] = is_teleport;
  if (teleport_data && !teleport_data->is_null())
    body["teleportData"] = *teleport_data;
  if (!spawn_name.empty())
    body["spawnName"] = spawn_name;
  body["gameJoinAttemptId"] = uuid4();
  body["browserTrackerId"] = 0;
  body["playSessionId"] = uuid4();
  body["eventId"] = uuid4();
  body["launchData"] = "";
  body["joinAttemptOrigin"] = "PlayButton";
  if (!job_id.empty()) {
    // v1/join-game places a pinned join by "gameId" (the job uuid), not by
    // "jobId": with only jobId the server matchmakes freely, which is why
    // --job-id was silently ignored (measured 2026-11-07: 5/5 retries landed
    // in other servers).
    body["jobId"] = job_id;
    body["gameId"] = job_id;
  }
  if (follow_user > 0) body["followUserId"] = follow_user;
  if (universe_id > 0 && job_id.empty()) body["gameId"] = universe_id;
  std::string payload = body.dump();

  // v2/join-game was retired server-side: it answers HTTP 404
  // ({"errors":[{"code":0,"message":""}]}) even with a valid
  // authenticated cookie (verified live 2026-10-26/27). v1 is the only path.
  long st = 0;
  std::string resp;
  // Private server join via v1/join-private-game when a share link or bare
  // linkCode / accessCode is supplied (--private-server or api.join_private_server).
  const std::string ps_code = normalizePrivateServerCode(private_server);
  if (!ps_code.empty()) {
    nlohmann::ordered_json priv;
    priv["placeId"] = place;
    priv["linkCode"] = ps_code;
    priv["gameJoinAttemptId"] = uuid4();
    priv["playSessionId"] = uuid4();
    priv["isTeleport"] = is_teleport;
    if (teleport_data && !teleport_data->is_null())
      priv["teleportData"] = *teleport_data;
    if (!spawn_name.empty())
      priv["spawnName"] = spawn_name;
    priv["browserTrackerId"] = 0;
    priv["joinAttemptOrigin"] = "PrivateServerLink";
    nlohmann::json r;
    JoinHeaders jh;
    for (int poll = 0; poll < 8; ++poll) {
      resp.clear();
      jh = JoinHeaders{};
      if (!httpPost("https://gamejoin.roblox.com/v1/join-private-game",
                    priv.dump(), cookie, "", st, resp, err, &jh))
        return false;
      r = nlohmann::json::parse(resp, nullptr, false);
      if (r.is_discarded()) {
        if (err) *err = "join-private-game: bad json";
        return false;
      }
      const int jst = r.value("status", -1);
      if (jst == 2 && r.contains("joinScript") && r["joinScript"].is_object()) {
        out.reply = r;
        out.join_script = r["joinScript"];
        return true;
      }
      if ((jst == 0 || jst == 1) && poll + 1 < 8) {
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));
        continue;
      }
      break;
    }
    if (err) {
      std::string st_s = r.contains("status") ? r["status"].dump() : "?";
      std::string msg = r.contains("message") ? r["message"].dump() : "?";
      const int jst = (r.contains("status") && r["status"].is_number_integer())
                          ? r["status"].get<int>()
                          : -1;
      std::string klass = classifyJoinFail(st, jst, jh.challenge_type);
      *err = (klass.empty() ? std::string() : ("[" + klass + "] ")) +
             "join-private-game HTTP " + std::to_string(st) + " (status=" +
             st_s + " message=" + msg + ")" +
             (jh.challenge_type.empty()
                  ? std::string()
                  : (" challenge-type=" + jh.challenge_type));
    }
    return false;
  }
  // A pinned server is a different endpoint: /v1/join-game matchmakes and
  // ignores jobId (measured), while /v1/join-game-instance takes the server
  // uuid as "gameId" and lands there or fails.
  if (!job_id.empty()) {
    nlohmann::ordered_json pinned;
    pinned["placeId"] = place;
    pinned["gameId"] = job_id;
    pinned["gameJoinAttemptId"] = uuid4();
    pinned["playSessionId"] = uuid4();
    pinned["isTeleport"] = is_teleport;
    if (teleport_data && !teleport_data->is_null())
      pinned["teleportData"] = *teleport_data;
    if (!spawn_name.empty())
      pinned["spawnName"] = spawn_name;
    pinned["browserTrackerId"] = 0;
    pinned["joinAttemptOrigin"] = "PlayButton";
    if (httpPost("https://gamejoin.roblox.com/v1/join-game-instance",
                 pinned.dump(), cookie, "", st, resp, err)) {
      nlohmann::json r = nlohmann::json::parse(resp, nullptr, false);
      if (!r.is_discarded() && r.value("status", -1) == 2 &&
          r.contains("joinScript") && r["joinScript"].is_object()) {
        out.reply = r;
        out.join_script = r["joinScript"];
        return true;
      }
    }
    resp.clear();
  }
  nlohmann::json reply;
  JoinHeaders jh2;
  for (int poll = 0; poll < 8; ++poll) {
    resp.clear();
    jh2 = JoinHeaders{};
    if (!httpPost("https://gamejoin.roblox.com/v1/join-game", payload, cookie, "",
                  st, resp, err, &jh2))
      return false;
    reply = nlohmann::json::parse(resp, nullptr, false);
    if (reply.is_discarded()) {
      if (err) *err = "v1: bad json";
      return false;
    }
    const int jst = reply.value("status", -1);
    if (jst == 2 && reply.contains("joinScript") &&
        reply["joinScript"].is_object()) {
      out.reply = reply;
      out.join_script = reply["joinScript"];
      return true;
    }
    if (jst == 2 && reply.contains("joinScriptUrl")) {
      long st2 = 0;
      std::string resp2;
      if (!httpGet(reply["joinScriptUrl"].get<std::string>(), cookie, st2, resp2, err))
        return false;
      nlohmann::json js = nlohmann::json::parse(resp2, nullptr, false);
      if (js.is_discarded()) {
        if (err) *err = "joinScriptUrl: bad json";
        return false;
      }
      out.reply = reply;
      if (js.contains("joinScript")) {
        out.join_script = js["joinScript"];
      } else {
        out.join_script = js;
      }
      if (!out.join_script.is_object()) {
        if (err)
          *err = "joinScriptUrl: script is not an object";
        return false;
      }
      return true;
    }
    if ((jst == 0 || jst == 1) && poll + 1 < 8) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1500));
      continue;
    }
    break;
  }
  if (err) {
    // A rejected cookie answers 401/403 with no "status" field, so a message
    // built only from the JSON body used to read "status=? message=?" and send
    // people looking at the protocol instead of at their cookie.
    std::string st_s = reply.contains("status") ? reply["status"].dump() : "?";
    std::string msg = reply.contains("message") ? reply["message"].dump() : "?";
    const int jst = (reply.contains("status") && reply["status"].is_number_integer())
                        ? reply["status"].get<int>()
                        : -1;
    std::string klass = classifyJoinFail(st, jst, jh2.challenge_type);
    *err = (klass.empty() ? std::string() : ("[" + klass + "] ")) +
           "join-game HTTP " + std::to_string(st) + " (status=" + st_s +
           " message=" + msg + ")" +
           (jh2.challenge_type.empty()
                ? std::string()
                : (" challenge-type=" + jh2.challenge_type));
    if (st == 401 || st == 403)
      *err += " — the cookie was rejected; sign in again and update the file";
    else if (!reply.contains("status"))
      *err += " body=" + resp.substr(0, 160);
  }
  return false;
}

bool resolveUniverse(long long place, long long* universe, std::string* err) {
  static bool inited = (curl_global_init(CURL_GLOBAL_DEFAULT) == 0);
  if (!inited) {
    if (err) *err = "curl_global_init failed";
    return false;
  }
  long status = 0;
  std::string resp;
  const std::string url =
      "https://apis.roblox.com/universes/v1/places/" + std::to_string(place) +
      "/universe";
  if (!httpGet(url, "", status, resp, err)) return false;
  nlohmann::json j = nlohmann::json::parse(resp, nullptr, false);
  // An unknown/private place answers `{"universeId":null}`, so `contains`
  // alone is not enough: get<long>() on the null throws and aborts the
  // process instead of reporting the lookup failure.
  if (j.is_discarded() || !j.is_object() || !j.contains("universeId") ||
      !j["universeId"].is_number()) {
    if (err) *err = "universe lookup: HTTP " + std::to_string(status) + " " + resp;
    return false;
  }
  *universe = j["universeId"].get<long long>();
  return true;
}

bool fetchPlayerHydration(long long user_id, const std::string& cookie,
                          nlohmann::json* fields, std::string* err) {
  static bool inited = (curl_global_init(CURL_GLOBAL_DEFAULT) == 0);
  if (!inited) {
    if (err) *err = "curl_global_init failed";
    return false;
  }
  const std::string url =
      "https://apis.roblox.com/player-hydration-service/v1/players/signed"
      "?userId=" + std::to_string(user_id);
  long status = 0;
  std::string resp;
  // This service answers 415 unless the client asks for JSON explicitly.
  if (!httpGet(url, cookieHeader(cookie), status, resp, err, "application/json"))
    return false;
  nlohmann::json j = nlohmann::json::parse(resp, nullptr, false);
  if (j.is_discarded() || !j.contains("playerInfo") || !j["playerInfo"].is_object()) {
    if (err)
      *err = "player hydration: HTTP " + std::to_string(status) + " " + resp.substr(0, 200);
    return false;
  }
  const nlohmann::json& p = j["playerInfo"];
  // The document's key names, populated only when the service actually sent
  // the field (a missing one keeps the template's value rather than blanking).
  nlohmann::json out = nlohmann::json::object();
  const struct {
    const char* from;
    const char* to;
  } kMap[] = {
      {"ageBracket", "AgeBracket"}, {"gender", "Gender"},
      {"platform", "Platform"},     {"os", "Os"},
      {"isOriginalUser", "IsOriginalUser"},
  };
  for (const auto& m : kMap)
    if (p.contains(m.from)) out[m.to] = p[m.from];
  // Sent as a string of milliseconds; the document carries a number.
  if (p.contains("originalAccountCreationTimestampMs")) {
    const nlohmann::json& v = p["originalAccountCreationTimestampMs"];
    if (v.is_string()) {
      try {
        out["OriginalAccountCreationTimestampMs"] = std::stoll(v.get<std::string>());
      } catch (...) {
      }
    } else if (v.is_number()) {
      out["OriginalAccountCreationTimestampMs"] = v;
    }
  }
  *fields = std::move(out);
  return true;
}

bool fetchPlayerHydrationRaw(long long user_id, const std::string& cookie,
                             std::string* info_json, std::string* signature,
                             std::string* err) {
  static bool inited = (curl_global_init(CURL_GLOBAL_DEFAULT) == 0);
  if (!inited) {
    if (err) *err = "curl_global_init failed";
    return false;
  }
  const std::string url =
      "https://apis.roblox.com/player-hydration-service/v1/players/signed"
      "?userId=" + std::to_string(user_id);
  long status = 0;
  std::string resp;
  if (!httpGet(url, cookieHeader(cookie), status, resp, err, "application/json"))
    return false;
  // ordered_json keeps the service's key order: the signature covers this
  // document, and the native's wire JSON is exactly this compact form
  // (verified by unsealing the 0x90 sibling push from a live session).
  nlohmann::ordered_json j = nlohmann::ordered_json::parse(resp, nullptr, false);
  if (j.is_discarded() || !j.contains("playerInfo") ||
      !j.contains("signature")) {
    if (err)
      *err = "player hydration: HTTP " + std::to_string(status) + " " +
             resp.substr(0, 200);
    return false;
  }
  *info_json = j["playerInfo"].dump();
  *signature = j["signature"].get<std::string>();
  return true;
}

bool saveJoin(const std::string& path, const JoinResult& j, std::string* err) {
  nlohmann::ordered_json o;
  o["joinScript"] = j.join_script;
  o["reply"] = j.reply;
  std::ofstream f(path);
  if (!f) {
    if (err) *err = "cannot write " + path;
    return false;
  }
  f << o.dump(1);
  return true;
}

bool loadJoin(const std::string& path, JoinResult& out, std::string* err) {
  std::ifstream f(path);
  if (!f) {
    if (err) *err = "cannot open " + path;
    return false;
  }
  nlohmann::json j = nlohmann::json::parse(f, nullptr, false);
  if (j.is_discarded()) {
    if (err) *err = "bad json: " + path;
    return false;
  }
  if (j.contains("joinScript")) {
    out.join_script = j["joinScript"];
    out.reply = j.value("reply", nlohmann::json());
  } else {
    out.join_script = j;
    out.reply = nlohmann::json();
  }
  return true;
}

} // namespace rbx
