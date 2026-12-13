// wservice.cpp — WService Luau API, Ultra Boost (@wservice.boot), and telemetry.
#include "exec/wservice.h"

#include "instance/instance.h"
#include "instance/signal.h"

#include "lua.h"
#include "lualib.h"
#include "luacode.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <set>

namespace rbx {
namespace wservice {

namespace {

std::mutex g_mu;

// Per-session telemetry
std::map<std::string, nlohmann::json> g_stats;
std::vector<TrackedItem> g_inventory;
bool g_finished = false;
std::string g_finish_reason;
std::string g_status_text;
std::string g_info_text;

// FPS control
std::atomic<int> g_fps_cap{60};
std::atomic<int> g_move_fps{0};

// Cross-rejoin persistent memory
std::string g_memo;
std::map<std::string, std::string> g_remember;

// Ultra Boost policy (per-session)
struct BoostPolicy {
    bool active = false;
    bool block_all_scripts = false;
    bool skip_script_code = false;
    std::vector<std::string> script_allow_globs;
    std::vector<std::string> world_drop_classes;
    std::vector<std::string> world_drop_names;
    std::vector<std::string> world_drop_paths;
    std::vector<std::string> world_keep_paths;
    std::vector<std::string> world_only_paths;
    bool remotes_hold = false;
    bool remotes_mute_all = false;
    std::vector<std::string> remotes_mute_globs;
    bool engine_interp = true;
    uint64_t world_nodes = 0;
    BoostCounters counters{};
};
BoostPolicy g_boost;

std::string to_lower(std::string s) {
    for (char& c : s)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim_str(std::string s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.erase(s.begin());
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.pop_back();
    return s;
}

bool is_reserved_stat_key(const std::string& k) {
    static const char* kReserved[] = {
        "Place", "Lua MB", "Errors", "Points", "CPU pts", "RAM pts"
    };
    for (const char* r : kReserved)
        if (k == r) return true;
    return false;
}

void read_string_list(lua_State* L, int tbl_idx, std::vector<std::string>* out) {
    if (!lua_istable(L, tbl_idx)) return;
    const int n = int(lua_objlen(L, tbl_idx));
    for (int i = 1; i <= n; ++i) {
        lua_rawgeti(L, tbl_idx, i);
        if (lua_isstring(L, -1)) {
            size_t len = 0;
            const char* s = lua_tolstring(L, -1, &len);
            if (s && len > 0)
                out->emplace_back(s, len);
        } else if (lua_istable(L, -1)) {
            lua_getfield(L, -1, "path");
            if (lua_isstring(L, -1)) {
                size_t len = 0;
                const char* s = lua_tolstring(L, -1, &len);
                if (s && len > 0)
                    out->emplace_back(s, len);
            }
            lua_pop(L, 1);
        }
        lua_pop(L, 1);
    }
}

// ---- Lua bindings: WService.* ---------------------------------------------

int lua_ws_track(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    lua_pushnil(L);
    while (lua_next(L, 1) != 0) {
        if (lua_type(L, -2) == LUA_TSTRING) {
            size_t klen = 0;
            const char* ks = lua_tolstring(L, -2, &klen);
            std::string key = trim_str(std::string(ks ? ks : "", klen));
            if (!key.empty() && key.size() <= 32 && !is_reserved_stat_key(key)) {
                const int vt = lua_type(L, -1);
                if (vt == LUA_TNUMBER) {
                    set_stat(key, nlohmann::json(lua_tonumber(L, -1)));
                } else if (vt == LUA_TBOOLEAN) {
                    set_stat(key, nlohmann::json(lua_toboolean(L, -1) != 0));
                } else if (vt == LUA_TSTRING) {
                    size_t vlen = 0;
                    const char* vs = lua_tolstring(L, -1, &vlen);
                    std::string sv = trim_str(std::string(vs ? vs : "", vlen));
                    if (sv.empty()) {
                        remove_stat(key);
                    } else {
                        if (sv.size() > 64) sv.resize(64);
                        set_stat(key, nlohmann::json(sv));
                    }
                }
            }
        }
        lua_pop(L, 1);
    }
    std::lock_guard<std::mutex> lk(g_mu);
    lua_pushinteger(L, int(g_stats.size()));
    return 1;
}

int lua_ws_inventory(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    std::vector<TrackedItem> items;
    const int n = int(lua_objlen(L, 1));
    const int cap = std::min(n, 512);
    items.reserve(size_t(cap));
    for (int i = 1; i <= cap; ++i) {
        lua_rawgeti(L, 1, i);
        if (lua_istable(L, -1)) {
            TrackedItem item;
            lua_getfield(L, -1, "name");
            if (const char* s = lua_tostring(L, -1)) item.name = s;
            lua_pop(L, 1);
            if (!item.name.empty()) {
                if (item.name.size() > 64) item.name.resize(64);
                lua_getfield(L, -1, "id");
                if (const char* s = lua_tostring(L, -1)) item.id = s;
                lua_pop(L, 1);
                if (item.id.empty()) item.id = item.name;
                if (item.id.size() > 64) item.id.resize(64);

                lua_getfield(L, -1, "kind");
                if (const char* s = lua_tostring(L, -1)) item.kind = s;
                lua_pop(L, 1);
                if (item.kind.size() > 32) item.kind.resize(32);

                lua_getfield(L, -1, "rarity");
                if (const char* s = lua_tostring(L, -1)) item.rarity = s;
                lua_pop(L, 1);
                if (item.rarity.size() > 32) item.rarity.resize(32);

                lua_getfield(L, -1, "count");
                if (lua_isnumber(L, -1))
                    item.count = std::max<int64_t>(1, int64_t(lua_tonumber(L, -1)));
                lua_pop(L, 1);

                lua_getfield(L, -1, "rank");
                if (lua_isnumber(L, -1))
                    item.rank = std::clamp(int(lua_tointeger(L, -1)), 0, 255);
                lua_pop(L, 1);

                lua_getfield(L, -1, "value");
                if (lua_isnumber(L, -1))
                    item.value = lua_tonumber(L, -1);
                lua_pop(L, 1);

                items.push_back(std::move(item));
            }
        }
        lua_pop(L, 1);
    }
    const int count = int(items.size());
    set_inventory(std::move(items));
    lua_pushinteger(L, count);
    return 1;
}

int lua_ws_finish(lua_State* L) {
    std::string reason;
    if (lua_isstring(L, 1)) {
        size_t len = 0;
        const char* s = lua_tolstring(L, 1, &len);
        if (s) reason.assign(s, std::min<size_t>(len, 100));
    }
    const bool first = mark_finished(reason);
    lua_pushboolean(L, first ? 1 : 0);
    return 1;
}

int lua_ws_setmovefps(lua_State* L) {
    const int fps = int(luaL_optinteger(L, 1, 0));
    set_move_fps(fps);
    lua_pushinteger(L, move_fps());
    return 1;
}

int lua_ws_setfpscap(lua_State* L) {
    const int fps = int(luaL_optinteger(L, 1, 60));
    set_fps_cap(fps);
    return 0;
}

int lua_ws_getfpscap(lua_State* L) {
    lua_pushinteger(L, fps_cap());
    return 1;
}

// ---- Lua bindings: WService.boost.* ---------------------------------------

int lua_boost_scripts_gate(lua_State* L) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_boost.active = true;
    g_boost.script_allow_globs.clear();
    if (lua_isboolean(L, 1)) {
        g_boost.block_all_scripts = lua_toboolean(L, 1) != 0;
        return 0;
    }
    if (lua_istable(L, 1)) {
        g_boost.block_all_scripts = true;
        lua_getfield(L, 1, "allow");
        if (lua_istable(L, -1))
            read_string_list(L, lua_gettop(L), &g_boost.script_allow_globs);
        lua_pop(L, 1);
        read_string_list(L, 1, &g_boost.script_allow_globs);
        return 0;
    }
    g_boost.block_all_scripts = true;
    return 0;
}

int lua_boost_scripts_code(lua_State* L) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_boost.active = true;
    g_boost.skip_script_code = (lua_toboolean(L, 1) == 0);
    return 0;
}

int lua_boost_scripts_stop(lua_State* L) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_boost.active = true;
    g_boost.block_all_scripts = true;
    return 0;
}

int lua_boost_scripts_list(lua_State* L) {
    lua_newtable(L);
    return 1;
}

int lua_boost_world_only(lua_State* L) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_boost.active = true;
    g_boost.world_only_paths.clear();
    read_string_list(L, 1, &g_boost.world_only_paths);
    return 0;
}

int lua_boost_world_drop(lua_State* L) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_boost.active = true;
    if (lua_istable(L, 1)) {
        lua_getfield(L, 1, "classes");
        read_string_list(L, lua_gettop(L), &g_boost.world_drop_classes);
        lua_pop(L, 1);

        lua_getfield(L, 1, "names");
        read_string_list(L, lua_gettop(L), &g_boost.world_drop_names);
        lua_pop(L, 1);

        lua_getfield(L, 1, "paths");
        read_string_list(L, lua_gettop(L), &g_boost.world_drop_paths);
        lua_pop(L, 1);

        lua_getfield(L, 1, "keep");
        read_string_list(L, lua_gettop(L), &g_boost.world_keep_paths);
        lua_pop(L, 1);

        lua_getfield(L, 1, "except");
        read_string_list(L, lua_gettop(L), &g_boost.world_keep_paths);
        lua_pop(L, 1);
    }
    return 0;
}

int lua_boost_world_lost(lua_State* L) {
    std::lock_guard<std::mutex> lk(g_mu);
    lua_pushinteger(L, int(g_boost.counters.dropped_nodes));
    return 1;
}

int lua_boost_world_count(lua_State* L) {
    std::lock_guard<std::mutex> lk(g_mu);
    lua_pushinteger(L, int(g_boost.world_nodes));
    return 1;
}

int lua_boost_remotes_hold(lua_State* L) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_boost.active = true;
    g_boost.remotes_hold = lua_toboolean(L, 1) != 0;
    return 0;
}

int lua_boost_remotes_waiting(lua_State* L) {
    std::lock_guard<std::mutex> lk(g_mu);
    lua_pushinteger(L, int(g_boost.counters.held_invokes));
    return 1;
}

int lua_boost_remotes_mute(lua_State* L) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_boost.active = true;
    if (lua_isboolean(L, 1)) {
        g_boost.remotes_mute_all = lua_toboolean(L, 1) != 0;
    } else if (lua_istable(L, 1)) {
        read_string_list(L, 1, &g_boost.remotes_mute_globs);
        if (g_boost.remotes_mute_globs.empty())
            g_boost.remotes_mute_all = true;
    } else if (lua_isstring(L, 1)) {
        g_boost.remotes_mute_globs.emplace_back(lua_tostring(L, 1));
    } else {
        g_boost.remotes_mute_all = true;
    }
    return 0;
}

int lua_boost_conn_count(lua_State* L) {
    lua_pushinteger(L, 0);
    return 1;
}

int lua_boost_conn_noop(lua_State* L) {
    (void)L;
    return 0;
}

int lua_boost_engine_interp(lua_State* L) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_boost.active = true;
    g_boost.engine_interp = lua_toboolean(L, 1) != 0;
    return 0;
}

int lua_boost_memo(lua_State* L) {
    if (lua_gettop(L) >= 1 && !lua_isnil(L, 1)) {
        size_t len = 0;
        const char* s = luaL_checklstring(L, 1, &len);
        set_memo(std::string(s, std::min<size_t>(len, 512)));
    }
    const std::string m = get_memo();
    lua_pushlstring(L, m.data(), m.size());
    return 1;
}

int lua_boost_gc(lua_State* L) {
    lua_gc(L, LUA_GCCOLLECT, 0);
    lua_pushinteger(L, lua_gc(L, LUA_GCCOUNT, 0));
    return 1;
}

int lua_boost_stats(lua_State* L) {
    const int lua_kb = lua_gc(L, LUA_GCCOUNT, 0);
    BoostCounters c;
    uint64_t nodes = 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        c = g_boost.counters;
        nodes = g_boost.world_nodes;
    }
    lua_newtable(L);
    auto set_num = [&](const char* k, double v) {
        lua_pushnumber(L, v);
        lua_setfield(L, -2, k);
    };
    set_num("luaKB", double(lua_kb));
    set_num("nodes", double(nodes));
    set_num("dropped", double(c.dropped_nodes));
    set_num("blockedStarts", double(c.scripts_blocked));
    set_num("codeSkipped", double(c.code_skipped));
    set_num("muted", double(c.remotes_muted));
    set_num("heldInvokes", double(c.held_invokes));
    set_num("lostRemotes", double(c.lost_remotes));
    set_num("fpsCap", double(fps_cap()));
    return 1;
}

void set_fn(lua_State* L, const char* name, lua_CFunction fn) {
    lua_pushcfunction(L, fn, name);
    lua_setfield(L, -2, name);
}

} // namespace

bool glob_match(const std::string& pattern, const std::string& text) {
    const std::string p = to_lower(pattern);
    const std::string t = to_lower(text);
    size_t pi = 0, ti = 0, star = std::string::npos, match = 0;
    while (ti < t.size()) {
        if (pi < p.size() && (p[pi] == '?' || p[pi] == t[ti])) {
            ++pi;
            ++ti;
        } else if (pi < p.size() && p[pi] == '*') {
            star = pi++;
            match = ti;
        } else if (star != std::string::npos) {
            pi = star + 1;
            ti = ++match;
        } else {
            return false;
        }
    }
    while (pi < p.size() && p[pi] == '*') ++pi;
    return pi == p.size();
}

void reset_session() {
    std::lock_guard<std::mutex> lk(g_mu);
    g_stats.clear();
    g_inventory.clear();
    g_finished = false;
    g_finish_reason.clear();
    g_status_text.clear();
    g_info_text.clear();
    g_boost = BoostPolicy{};
}

void install(lua_State* L) {
    if (!L) return;
    lua_newtable(L); // [WService]
    set_fn(L, "track", lua_ws_track);
    set_fn(L, "inventory", lua_ws_inventory);
    set_fn(L, "finish", lua_ws_finish);
    set_fn(L, "setmovefps", lua_ws_setmovefps);
    set_fn(L, "setfpscap", lua_ws_setfpscap);
    set_fn(L, "getfpscap", lua_ws_getfpscap);

    // WService.boost
    lua_newtable(L); // [WService, boost]
    lua_newtable(L); // scripts
    set_fn(L, "gate", lua_boost_scripts_gate);
    set_fn(L, "code", lua_boost_scripts_code);
    set_fn(L, "stop", lua_boost_scripts_stop);
    set_fn(L, "list", lua_boost_scripts_list);
    lua_setfield(L, -2, "scripts");

    lua_newtable(L); // world
    set_fn(L, "only", lua_boost_world_only);
    set_fn(L, "drop", lua_boost_world_drop);
    set_fn(L, "lost", lua_boost_world_lost);
    set_fn(L, "count", lua_boost_world_count);
    lua_setfield(L, -2, "world");

    lua_newtable(L); // remotes
    set_fn(L, "hold", lua_boost_remotes_hold);
    set_fn(L, "waiting", lua_boost_remotes_waiting);
    set_fn(L, "mute", lua_boost_remotes_mute);
    lua_setfield(L, -2, "remotes");

    lua_newtable(L); // connections
    set_fn(L, "count", lua_boost_conn_count);
    set_fn(L, "stop", lua_boost_conn_noop);
    set_fn(L, "gate", lua_boost_conn_noop);
    lua_setfield(L, -2, "connections");

    lua_newtable(L); // engine
    set_fn(L, "interp", lua_boost_engine_interp);
    lua_setfield(L, -2, "engine");

    set_fn(L, "memo", lua_boost_memo);
    set_fn(L, "stats", lua_boost_stats);
    set_fn(L, "gc", lua_boost_gc);
    set_fn(L, "setfpscap", lua_ws_setfpscap);
    lua_setfield(L, -2, "boost");

    lua_pushvalue(L, -1);
    lua_setglobal(L, "WService");
    lua_setglobal(L, "wservice");
}

std::string extract_boot_block(const std::string& source) {
    std::string combined;
    size_t pos = 0;
    while (pos < source.size()) {
        const size_t open = source.find("--[", pos);
        if (open == std::string::npos) break;
        size_t i = open + 3;
        size_t eqs = 0;
        while (i < source.size() && source[i] == '=') {
            ++eqs;
            ++i;
        }
        if (i >= source.size() || source[i] != '[') {
            pos = open + 3;
            continue;
        }
        ++i; // after opening '['
        std::string close_tok = "]";
        close_tok.append(eqs, '=');
        close_tok.push_back(']');
        const size_t close = source.find(close_tok, i);
        if (close == std::string::npos) break;

        // Check for @wservice.boot header inside comment block
        size_t body = i;
        while (body < close && (source[body] == ' ' || source[body] == '\t' ||
                                source[body] == '\r' || source[body] == '\n'))
            ++body;
        static constexpr const char* kTag = "@wservice.boot";
        const size_t kTagLen = std::strlen(kTag);
        if (close - body >= kTagLen && source.compare(body, kTagLen, kTag) == 0) {
            body += kTagLen;
            if (!combined.empty()) combined.push_back('\n');
            combined.append(source.data() + body, close - body);
        }
        pos = close + close_tok.size();
    }
    return combined;
}

bool run_boot_block(lua_State* L, const std::string& source, std::string* err) {
    const std::string boot = extract_boot_block(source);
    if (boot.empty()) return true;
    lua_CompileOptions opts{};
    size_t bc_len = 0;
    char* bc = luau_compile(boot.data(), boot.size(), &opts, &bc_len);
    if (!bc) {
        if (err) *err = "@wservice.boot compile failed";
        return false;
    }
    const int rc = luau_load(L, "=@wservice.boot", bc, bc_len, 0);
    std::free(bc);
    if (rc != 0) {
        if (err) *err = lua_tostring(L, -1) ? lua_tostring(L, -1) : "boot load failed";
        lua_pop(L, 1);
        return false;
    }
    if (lua_pcall(L, 0, 0, 0) != 0) {
        if (err) *err = lua_tostring(L, -1) ? lua_tostring(L, -1) : "boot runtime error";
        lua_pop(L, 1);
        return false;
    }
    std::printf("[boost] @wservice.boot applied (%zu bytes)\n", boot.size());
    std::fflush(stdout);
    return true;
}

bool boost_active() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_boost.active;
}

bool should_block_script(const std::string& full_path, const std::string& name) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_boost.active || !g_boost.block_all_scripts)
        return false;
    for (const auto& pat : g_boost.script_allow_globs) {
        if (glob_match(pat, full_path) || glob_match(pat, name))
            return false;
    }
    return true;
}

bool should_skip_script_code() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_boost.active && g_boost.skip_script_code;
}

bool should_drop_instance(const std::string& cls, const std::string& name,
                          const std::string& full_path) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_boost.active)
        return false;
    // Never drop core DataModel services or Players / LocalPlayer / Character.
    static const char* kProtected[] = {
        "DataModel", "Workspace", "Players", "Player", "ReplicatedStorage",
        "ReplicatedFirst", "StarterGui", "PlayerGui", "Lighting", "RunService",
        "RemoteEvent", "UnreliableRemoteEvent", "RemoteFunction"
    };
    for (const char* p : kProtected)
        if (cls == p) return false;

    for (const auto& kp : g_boost.world_keep_paths) {
        if (glob_match(kp, full_path) || glob_match(kp, name) || glob_match(kp, cls))
            return false;
    }
    if (!g_boost.world_only_paths.empty()) {
        for (const auto& op : g_boost.world_only_paths) {
            if (glob_match(op, full_path) || glob_match(op, name) ||
                full_path.rfind(op, 0) == 0 || op.rfind(full_path, 0) == 0)
                return false;
        }
        return true;
    }
    for (const auto& dc : g_boost.world_drop_classes)
        if (glob_match(dc, cls)) return true;
    for (const auto& dn : g_boost.world_drop_names)
        if (glob_match(dn, name)) return true;
    for (const auto& dp : g_boost.world_drop_paths)
        if (glob_match(dp, full_path)) return true;
    return false;
}

bool should_mute_remote(const std::string& full_path, const std::string& name) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_boost.active)
        return false;
    if (g_boost.remotes_mute_all)
        return true;
    for (const auto& pat : g_boost.remotes_mute_globs) {
        if (glob_match(pat, full_path) || glob_match(pat, name))
            return true;
    }
    return false;
}

bool remotes_hold_enabled() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_boost.active && g_boost.remotes_hold;
}

void note_node_dropped(uint64_t n) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_boost.counters.dropped_nodes += n;
}
void note_script_blocked(uint64_t n) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_boost.counters.scripts_blocked += n;
}
void note_code_skipped(uint64_t n) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_boost.counters.code_skipped += n;
}
void note_remote_muted(uint64_t n) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_boost.counters.remotes_muted += n;
}
void note_world_nodes(uint64_t total_nodes) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_boost.world_nodes = total_nodes;
}
BoostCounters boost_counters() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_boost.counters;
}

void set_fps_cap(int fps) {
    if (fps <= 0) fps = 60;
    if (fps > 240) fps = 240;
    g_fps_cap.store(fps);
}
int fps_cap() { return g_fps_cap.load(); }

void set_move_fps(int fps) {
    if (fps < 0) fps = 0;
    if (fps > 60) fps = 60;
    g_move_fps.store(fps);
}
int move_fps() { return g_move_fps.load(); }

bool set_stat(const std::string& key, const nlohmann::json& val) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_stats.find(key) == g_stats.end() && g_stats.size() >= 24)
        return false;
    g_stats[key] = val;
    return true;
}

void remove_stat(const std::string& key) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_stats.erase(key);
}

void set_inventory(std::vector<TrackedItem> items) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (items.size() > 512) items.resize(512);
    g_inventory = std::move(items);
}

void report_item(const TrackedItem& item) {
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto& existing : g_inventory) {
        if (existing.id == item.id && existing.name == item.name) {
            existing.count += item.count;
            if (!item.rarity.empty()) existing.rarity = item.rarity;
            if (!item.kind.empty()) existing.kind = item.kind;
            if (item.value != 0.0) existing.value = item.value;
            return;
        }
    }
    if (g_inventory.size() < 512)
        g_inventory.push_back(item);
}

bool mark_finished(const std::string& reason) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_finished) return false;
    g_finished = true;
    g_finish_reason = reason.empty() ? "finished" : reason;
    std::printf("[WService] account marked finished: %s\n", g_finish_reason.c_str());
    std::fflush(stdout);
    return true;
}

void set_status_text(const std::string& text) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_status_text = text.size() > 160 ? text.substr(0, 160) : text;
}

void set_info_text(const std::string& text) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_info_text = text.size() > 256 ? text.substr(0, 256) : text;
}

void set_memo(const std::string& text) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_memo = text;
}

std::string get_memo() {
    std::lock_guard<std::mutex> lk(g_mu);
    return g_memo;
}

bool remember_kv(const std::string& key, const std::string& val) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_remember.find(key) == g_remember.end() && g_remember.size() >= 64)
        return false;
    g_remember[key] = val.size() > 4096 ? val.substr(0, 4096) : val;
    return true;
}

bool recall_kv(const std::string& key, std::string* out) {
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_remember.find(key);
    if (it == g_remember.end()) return false;
    if (out) *out = it->second;
    return true;
}

nlohmann::json telemetry_json(lua_State* L) {
    nlohmann::json out = nlohmann::json::object();
    std::lock_guard<std::mutex> lk(g_mu);
    nlohmann::json st = nlohmann::json::object();
    for (const auto& kv : g_stats) st[kv.first] = kv.second;
    out["stats"] = std::move(st);

    nlohmann::json inv = nlohmann::json::array();
    for (const auto& it : g_inventory) {
        nlohmann::json row = {
            {"name", it.name},
            {"id", it.id},
            {"count", it.count},
        };
        if (!it.kind.empty()) row["kind"] = it.kind;
        if (!it.rarity.empty()) row["rarity"] = it.rarity;
        if (it.rank != 0) row["rank"] = it.rank;
        if (it.value != 0.0) row["value"] = it.value;
        inv.push_back(std::move(row));
    }
    out["inventory"] = std::move(inv);
    out["finished"] = g_finished;
    out["finishReason"] = g_finish_reason;
    out["statusText"] = g_status_text;
    out["infoText"] = g_info_text;
    out["fpsCap"] = g_fps_cap.load();
    out["moveFps"] = g_move_fps.load();
    if (L) out["luaKb"] = lua_gc(L, LUA_GCCOUNT, 0);
    out["boost"] = {
        {"active", g_boost.active},
        {"dropped", g_boost.counters.dropped_nodes},
        {"scriptsBlocked", g_boost.counters.scripts_blocked},
        {"codeSkipped", g_boost.counters.code_skipped},
        {"remotesMuted", g_boost.counters.remotes_muted},
    };
    return out;
}

} // namespace wservice
} // namespace rbx
