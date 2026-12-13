// sdk_runtime.cpp — W Service-compatible SDK runtime (`sdk.json`, `retain`, `api.*`).
#include "exec/sdk_runtime.h"

#include "exec/exec.h"
#include "exec/wservice.h"
#include "instance/instance.h"
#include "instance/refs.h"
#include "instance/scheduler.h"
#include "instance/signal.h"
#include "instance/teleport.h"
#include "send/bridge.h"

#include "lua.h"
#include "lualib.h"
#include "luacode.h"

#include <zstd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <sstream>

namespace rbx {
namespace sdk {

namespace fs = std::filesystem;

namespace {

std::mutex g_sdk_mu;
std::string g_phase;
std::string g_private_server;
nlohmann::json g_settings = nlohmann::json::object();
std::map<std::string, std::string> g_bundle_files;
std::string g_session_id;
std::chrono::steady_clock::time_point g_t0 = std::chrono::steady_clock::now();

bool g_ps_tp_pending = false;
long long g_ps_tp_place = 0;
std::string g_ps_tp_code;

struct PacketHook {
    lua_State* main_state = nullptr;
    int fn_ref = 0;
};
std::vector<PacketHook> g_recv_hooks;
std::vector<PacketHook> g_send_hooks;

std::string norm_rel(std::string s) {
    for (char& c : s)
        if (c == '\\') c = '/';
    while (s.rfind("./", 0) == 0) s.erase(0, 2);
    while (!s.empty() && s.front() == '/') s.erase(0, 1);
    return s;
}

void push_json(lua_State* L, const nlohmann::json& j) {
    if (j.is_null()) {
        lua_pushnil(L);
    } else if (j.is_boolean()) {
        lua_pushboolean(L, j.get<bool>() ? 1 : 0);
    } else if (j.is_number()) {
        lua_pushnumber(L, j.get<double>());
    } else if (j.is_string()) {
        const auto s = j.get<std::string>();
        lua_pushlstring(L, s.data(), s.size());
    } else if (j.is_array()) {
        lua_createtable(L, int(j.size()), 0);
        for (size_t i = 0; i < j.size(); ++i) {
            push_json(L, j[i]);
            lua_rawseti(L, -2, int(i + 1));
        }
    } else if (j.is_object()) {
        lua_createtable(L, 0, int(j.size()));
        for (auto it = j.begin(); it != j.end(); ++it) {
            push_json(L, it.value());
            lua_setfield(L, -2, it.key().c_str());
        }
    } else {
        lua_pushnil(L);
    }
}

nlohmann::json lua_to_json(lua_State* L, int idx, int depth = 0) {
    if (depth > 16) return nullptr;
    const int aidx = idx < 0 ? lua_gettop(L) + idx + 1 : idx;
    switch (lua_type(L, aidx)) {
    case LUA_TNIL:
    case LUA_TNONE:
        return nullptr;
    case LUA_TBOOLEAN:
        return lua_toboolean(L, aidx) != 0;
    case LUA_TNUMBER:
        return lua_tonumber(L, aidx);
    case LUA_TSTRING: {
        size_t n = 0;
        const char* s = lua_tolstring(L, aidx, &n);
        return std::string(s ? s : "", n);
    }
    case LUA_TTABLE: {
        const int arr_n = int(lua_objlen(L, aidx));
        bool is_arr = true;
        int total = 0;
        lua_pushnil(L);
        while (lua_next(L, aidx) != 0) {
            ++total;
            if (lua_type(L, -2) != LUA_TNUMBER) is_arr = false;
            lua_pop(L, 1);
        }
        if (total == 0) return nlohmann::json::object();
        if (is_arr && total == arr_n) {
            nlohmann::json arr = nlohmann::json::array();
            for (int i = 1; i <= arr_n; ++i) {
                lua_rawgeti(L, aidx, i);
                arr.push_back(lua_to_json(L, -1, depth + 1));
                lua_pop(L, 1);
            }
            return arr;
        }
        nlohmann::json obj = nlohmann::json::object();
        lua_pushnil(L);
        while (lua_next(L, aidx) != 0) {
            std::string key;
            if (lua_type(L, -2) == LUA_TSTRING) {
                size_t kn = 0;
                const char* ks = lua_tolstring(L, -2, &kn);
                key.assign(ks ? ks : "", kn);
            } else if (lua_type(L, -2) == LUA_TNUMBER) {
                key = std::to_string(lua_tonumber(L, -2));
            }
            if (!key.empty())
                obj[key] = lua_to_json(L, -1, depth + 1);
            lua_pop(L, 1);
        }
        return obj;
    }
    default:
        return nullptr;
    }
}

// ---- C++ native helpers for api.* -----------------------------------------

int api_now(lua_State* L) {
    const double sec = std::chrono::duration<double>(
                           std::chrono::steady_clock::now() - g_t0)
                           .count();
    lua_pushnumber(L, sec);
    return 1;
}

int api_time(lua_State* L) {
    const double sec = std::chrono::duration<double>(
                           std::chrono::system_clock::now().time_since_epoch())
                           .count();
    lua_pushnumber(L, sec);
    return 1;
}

int api_session(lua_State* L) {
    std::lock_guard<std::mutex> lk(g_sdk_mu);
    lua_pushlstring(L, g_session_id.data(), g_session_id.size());
    return 1;
}

int api_setting(lua_State* L) {
    const char* key = luaL_checkstring(L, 1);
    std::lock_guard<std::mutex> lk(g_sdk_mu);
    if (g_settings.is_object() && g_settings.contains(key))
        push_json(L, g_settings[key]);
    else
        lua_pushnil(L);
    return 1;
}

int api_settings(lua_State* L) {
    std::lock_guard<std::mutex> lk(g_sdk_mu);
    push_json(L, g_settings);
    return 1;
}

int api_set_phase(lua_State* L) {
    const char* p = luaL_optstring(L, 1, "");
    set_phase(p ? p : "");
    return 0;
}

int api_private_server(lua_State* L) {
    std::lock_guard<std::mutex> lk(g_sdk_mu);
    if (g_private_server.empty())
        lua_pushnil(L);
    else
        lua_pushlstring(L, g_private_server.data(), g_private_server.size());
    return 1;
}

int api_join_private_server(lua_State* L) {
    const long long place_id = static_cast<long long>(luaL_checknumber(L, 1));
    const char* code = luaL_checkstring(L, 2);
    if (place_id <= 0 || !code || !*code)
        luaL_error(L, "api.join_private_server: invalid place_id or linkCode");
    {
        std::lock_guard<std::mutex> lk(g_sdk_mu);
        g_ps_tp_place = place_id;
        g_ps_tp_code = code;
        g_ps_tp_pending = true;
    }
    rbx::teleport::Request req;
    req.place_id = place_id;
    req.source_place_id = rbx::teleport::current_place();
    req.universe_id = rbx::teleport::current_universe();
    std::string err;
    rbx::teleport::begin(req, &err);
    lua_pushboolean(L, 1);
    return 1;
}

int api_set_status(lua_State* L) {
    const char* s = luaL_optstring(L, 1, "");
    rbx::wservice::set_status_text(s ? s : "");
    return 0;
}

int api_set_info(lua_State* L) {
    const char* s = luaL_optstring(L, 1, "");
    rbx::wservice::set_info_text(s ? s : "");
    return 0;
}

int api_set_stat(lua_State* L) {
    const char* key = luaL_checkstring(L, 1);
    if (lua_isnil(L, 2)) {
        rbx::wservice::remove_stat(key);
        return 0;
    }
    rbx::wservice::set_stat(key, lua_to_json(L, 2));
    return 0;
}

int api_report_item(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    rbx::wservice::TrackedItem item;
    lua_getfield(L, 1, "name");
    if (const char* s = lua_tostring(L, -1)) item.name = s;
    lua_pop(L, 1);
    if (item.name.empty()) return 0;
    lua_getfield(L, 1, "id");
    if (const char* s = lua_tostring(L, -1)) item.id = s;
    lua_pop(L, 1);
    if (item.id.empty()) item.id = item.name;
    lua_getfield(L, 1, "kind");
    if (const char* s = lua_tostring(L, -1)) item.kind = s;
    lua_pop(L, 1);
    lua_getfield(L, 1, "rarity");
    if (const char* s = lua_tostring(L, -1)) item.rarity = s;
    lua_pop(L, 1);
    lua_getfield(L, 1, "count");
    if (lua_isnumber(L, -1)) item.count = std::max<int64_t>(1, int64_t(lua_tonumber(L, -1)));
    lua_pop(L, 1);
    lua_getfield(L, 1, "value");
    if (lua_isnumber(L, -1)) item.value = lua_tonumber(L, -1);
    lua_pop(L, 1);
    rbx::wservice::report_item(item);
    return 0;
}

int api_remember(lua_State* L) {
    const char* key = luaL_checkstring(L, 1);
    size_t vn = 0;
    const char* vs = luaL_checklstring(L, 2, &vn);
    lua_pushboolean(L, rbx::wservice::remember_kv(key, std::string(vs, vn)) ? 1 : 0);
    return 1;
}

int api_recall(lua_State* L) {
    const char* key = luaL_checkstring(L, 1);
    std::string out;
    if (rbx::wservice::recall_kv(key, &out)) {
        lua_pushlstring(L, out.data(), out.size());
        return 1;
    }
    lua_pushnil(L);
    return 1;
}

int api_json_encode(lua_State* L) {
    const std::string s = lua_to_json(L, 1).dump();
    lua_pushlstring(L, s.data(), s.size());
    return 1;
}

int api_json_decode(lua_State* L) {
    size_t n = 0;
    const char* s = luaL_checklstring(L, 1, &n);
    nlohmann::json j = nlohmann::json::parse(s, s + n, nullptr, false);
    if (j.is_discarded())
        luaL_error(L, "api.json_decode: invalid JSON");
    push_json(L, j);
    return 1;
}

int api_hex(lua_State* L) {
    size_t n = 0;
    const char* s = luaL_checklstring(L, 1, &n);
    static const char* hx = "0123456789abcdef";
    std::string out;
    out.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        const uint8_t b = static_cast<uint8_t>(s[i]);
        out.push_back(hx[b >> 4]);
        out.push_back(hx[b & 0xF]);
    }
    lua_pushlstring(L, out.data(), out.size());
    return 1;
}

int api_compress(lua_State* L) {
    size_t n = 0;
    const char* s = luaL_checklstring(L, 1, &n);
    if (n > (4u << 20))
        luaL_error(L, "api.compress: payload exceeds 4 MiB");
    const size_t bound = ZSTD_compressBound(n);
    std::string out(bound, '\0');
    const size_t rc = ZSTD_compress(out.data(), bound, s, n, 3);
    if (ZSTD_isError(rc))
        luaL_error(L, "api.compress: %s", ZSTD_getErrorName(rc));
    out.resize(rc);
    lua_pushlstring(L, out.data(), out.size());
    return 1;
}

int api_decompress(lua_State* L) {
    size_t n = 0;
    const char* s = luaL_checklstring(L, 1, &n);
    const unsigned long long fsz = ZSTD_getFrameContentSize(s, n);
    if (fsz == ZSTD_CONTENTSIZE_ERROR || fsz == ZSTD_CONTENTSIZE_UNKNOWN ||
        fsz > (4u << 20))
        luaL_error(L, "api.decompress: invalid or oversized zstd frame");
    std::string out(size_t(fsz), '\0');
    const size_t rc = ZSTD_decompress(out.data(), out.size(), s, n);
    if (ZSTD_isError(rc))
        luaL_error(L, "api.decompress: %s", ZSTD_getErrorName(rc));
    out.resize(rc);
    lua_pushlstring(L, out.data(), out.size());
    return 1;
}

// ---- api.wire.* -----------------------------------------------------------

int wire_event(lua_State* L) {
    const char* cls = luaL_checkstring(L, 1);
    const char* ev = luaL_checkstring(L, 2);
    const rbx::exec::WorldView* w = rbx::exec::world_view();
    if (!w || !w->event_index) {
        lua_pushnil(L);
        return 1;
    }
    const int idx = w->event_index(w->ctx, cls, ev);
    if (idx < 0) lua_pushnil(L);
    else lua_pushinteger(L, idx);
    return 1;
}

int wire_property(lua_State* L) {
    const char* cls = luaL_checkstring(L, 1);
    const char* prop = luaL_checkstring(L, 2);
    const rbx::exec::WorldView* w = rbx::exec::world_view();
    if (!w || !w->member_index) {
        lua_pushnil(L);
        return 1;
    }
    const int idx = w->member_index(w->ctx, cls, prop);
    if (idx < 0) lua_pushnil(L);
    else lua_pushinteger(L, idx);
    return 1;
}

int wire_id(lua_State* L) {
    rbx::Instance* inst = rbx::Instance::check(L, 1);
    const rbx::exec::WorldView* w = rbx::exec::world_view();
    uint32_t ref = inst->network_id();
    if (!ref && w && w->ref_of) ref = w->ref_of(w->ctx, inst);
    if (!ref) lua_pushnil(L);
    else lua_pushinteger(L, lua_Integer(ref));
    return 1;
}

int wire_varint(lua_State* L) {
    uint64_t v = static_cast<uint64_t>(luaL_checknumber(L, 1));
    std::string out;
    do {
        uint8_t b = uint8_t(v & 0x7F);
        v >>= 7;
        out.push_back(char(b | (v ? 0x80 : 0)));
    } while (v);
    lua_pushlstring(L, out.data(), out.size());
    return 1;
}

int wire_read_varint(lua_State* L) {
    size_t n = 0;
    const char* s = luaL_checklstring(L, 1, &n);
    size_t pos = size_t(std::max<int>(1, int(luaL_optinteger(L, 2, 1))) - 1);
    uint64_t v = 0;
    int shift = 0;
    while (pos < n && shift < 64) {
        const uint8_t b = static_cast<uint8_t>(s[pos++]);
        v |= uint64_t(b & 0x7F) << shift;
        if (!(b & 0x80)) break;
        shift += 7;
    }
    lua_pushnumber(L, double(v));
    lua_pushinteger(L, int(pos + 1));
    return 2;
}

// ---- api.raknet.* ---------------------------------------------------------

int raknet_add_hook(lua_State* L, std::vector<PacketHook>& list) {
    luaL_checktype(L, 1, LUA_TFUNCTION);
    if (list.size() >= 64)
        luaL_error(L, "api.raknet: hook limit (64) reached");
    lua_pushvalue(L, 1);
    const int fn_ref = rbx::ref_new(L);
    list.push_back(PacketHook{lua_mainthread(L), fn_ref});
    lua_pushinteger(L, fn_ref);
    return 1;
}

int raknet_remove_hook(lua_State* L, std::vector<PacketHook>& list) {
    lua_State* main = lua_mainthread(L);
    if (lua_isnumber(L, 1)) {
        const int target_ref = int(lua_tointeger(L, 1));
        for (auto it = list.begin(); it != list.end(); ++it) {
            if (it->main_state == main && it->fn_ref == target_ref) {
                int r = it->fn_ref;
                rbx::ref_free(L, r);
                list.erase(it);
                lua_pushboolean(L, 1);
                return 1;
            }
        }
    } else if (lua_isfunction(L, 1)) {
        for (auto it = list.begin(); it != list.end(); ++it) {
            if (it->main_state != main) continue;
            rbx::ref_push(L, it->fn_ref);
            const bool eq = lua_rawequal(L, 1, -1) != 0;
            lua_pop(L, 1);
            if (eq) {
                int r = it->fn_ref;
                rbx::ref_free(L, r);
                list.erase(it);
                lua_pushboolean(L, 1);
                return 1;
            }
        }
    }
    lua_pushboolean(L, 0);
    return 1;
}

int raknet_add_recv_hook(lua_State* L) { return raknet_add_hook(L, g_recv_hooks); }
int raknet_rem_recv_hook(lua_State* L) { return raknet_remove_hook(L, g_recv_hooks); }
int raknet_add_send_hook(lua_State* L) { return raknet_add_hook(L, g_send_hooks); }
int raknet_rem_send_hook(lua_State* L) { return raknet_remove_hook(L, g_send_hooks); }

int raknet_send(lua_State* L) {
    size_t n = 0;
    const char* data = luaL_checklstring(L, 1, &n);
    const bool reliable = lua_gettop(L) < 3 ? true : (lua_tointeger(L, 3) != 0);
    const rbx::send::Api* api = rbx::send::installed();
    if (!api || !api->raw) {
        lua_pushboolean(L, 0);
        return 1;
    }
    lua_pushboolean(L, api->raw(api->ctx, data, n, reliable) ? 1 : 0);
    return 1;
}

// SDK bundle require("foo") / require("./data/levels")
int sdk_require(lua_State* L) {
    // If given a ModuleScript Instance, delegate to original Roblox require.
    if (rbx::Instance::get(L, 1) != nullptr) {
        lua_getfield(L, LUA_REGISTRYINDEX, "boblox.sdk_orig_require");
        if (lua_isfunction(L, -1)) {
            lua_pushvalue(L, 1);
            lua_call(L, 1, 1);
            return 1;
        }
        lua_pop(L, 1);
    }
    const char* raw = luaL_checkstring(L, 1);
    std::string key = norm_rel(raw);
    std::string src;
    std::string matched;
    {
        std::lock_guard<std::mutex> lk(g_sdk_mu);
        for (const std::string& cand : {key, key + ".lua", key + ".luau"}) {
            auto it = g_bundle_files.find(cand);
            if (it != g_bundle_files.end()) {
                matched = cand;
                src = it->second;
                break;
            }
        }
    }
    if (matched.empty())
        luaL_error(L, "sdk require: module '%s' not found in bundle", raw);

    // Module cache per lua_State
    lua_getfield(L, LUA_REGISTRYINDEX, "boblox.sdk_mod_cache");
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, LUA_REGISTRYINDEX, "boblox.sdk_mod_cache");
    }
    lua_getfield(L, -1, matched.c_str());
    if (!lua_isnil(L, -1)) {
        lua_remove(L, -2);
        return 1;
    }
    lua_pop(L, 1); // nil

    lua_CompileOptions opts{};
    size_t bc_n = 0;
    char* bc = luau_compile(src.data(), src.size(), &opts, &bc_n);
    if (!bc) luaL_error(L, "sdk require: compile failed for %s", matched.c_str());
    const int rc = luau_load(L, ("@" + matched).c_str(), bc, bc_n, 0);
    std::free(bc);
    if (rc != 0) lua_error(L);
    if (lua_pcall(L, 0, 1, 0) != 0) lua_error(L);
    if (lua_isnil(L, -1)) {
        lua_pop(L, 1);
        lua_pushboolean(L, 1);
    }
    lua_pushvalue(L, -1);
    lua_setfield(L, -3, matched.c_str());
    lua_remove(L, -2); // remove cache table
    return 1;
}

// High-level Lua bridge that fills out the complete `api.*` surface on top of
// the C++ bindings + Roblox DataModel + WService/exec primitives.
constexpr const char* kSdkLuaBootstrap = R"LUA(
local api = _G.api
local game = game

-- Time & Tasks
api.wait = function(t) return task.wait(t or 0) end
api.spawn = function(fn, ...) return task.spawn(fn, ...) end
api.delay = function(t, fn, ...) return task.delay(t, fn, ...) end
api.cancel = function(th) if task.cancel then pcall(task.cancel, th) end end
api.every = function(interval, fn)
    local alive = true
    task.spawn(function()
        while alive do
            task.wait(interval)
            if not alive then break end
            local ok, err = pcall(fn)
            if not ok then warn("[sdk.every]", err) end
        end
    end)
    return { cancel = function() alive = false end }
end

-- Instances & Queries
api.service = function(cls) return game:GetService(cls) end
api.local_player = function()
    local ps = game:GetService("Players")
    return ps and ps.LocalPlayer or nil
end
api.character = function()
    local lp = api.local_player()
    return lp and lp.Character or nil
end
api.name = function(inst) return inst and inst.Name or nil end
api.class_name = function(inst) return inst and inst.ClassName or nil end
api.parent = function(inst) return inst and inst.Parent or nil end
api.children = function(inst) return inst and inst:GetChildren() or {} end
api.child = function(inst, name) return inst and inst:FindFirstChild(name) or nil end
api.find_first_child = function(inst, name, rec) return inst and inst:FindFirstChild(name, rec) or nil end
api.find_first_child_of_class = function(inst, cls) return inst and inst:FindFirstChildOfClass(cls) or nil end
api.find_first_child_which_is_a = function(inst, cls, rec) return inst and inst:FindFirstChildWhichIsA(cls, rec) or nil end
api.is_a = function(inst, cls) return inst ~= nil and inst:IsA(cls) end
api.is_descendant_of = function(inst, anc) return inst ~= nil and anc ~= nil and inst:IsDescendantOf(anc) end
api.wait_for_child = function(inst, name, timeout) return inst and inst:WaitForChild(name, timeout) or nil end
api.descendants = function(inst) return inst and inst:GetDescendants() or {} end
api.instances_of = function(root, cls)
    local out = {}
    for _, d in ipairs((root or game):GetDescendants()) do
        if d:IsA(cls) then table.insert(out, d) end
    end
    return out
end
api.get = function(inst, prop) return inst[prop] end
api.get_attribute = function(inst, k) return inst:GetAttribute(k) end
api.attributes = function(inst) return inst:GetAttributes() end
api.path = function(inst) return inst and inst:GetFullName() or "" end
api.key = function(inst) return tostring(api.wire.id(inst) or inst) end
api.part_position = function(part)
    if not part then return nil end
    local ok, p = pcall(function() return part.Position end)
    return ok and p or nil
end
api.random = function(seed) return seed and Random.new(seed) or Random.new() end

-- Subscriptions helper
local function make_sub(signal)
    local q = {}
    local dropped = 0
    local closed = false
    local waiters = {}
    local conn = signal:Connect(function(...)
        if closed then return end
        local packed = table.pack(...)
        if #waiters > 0 then
            local w = table.remove(waiters, 1)
            w.val = packed
            w.done = true
        else
            if #q >= 256 then
                table.remove(q, 1)
                dropped += 1
            end
            table.insert(q, packed)
        end
    end)
    local sub = {}
    function sub:try_next()
        if #q == 0 then return false end
        local p = table.remove(q, 1)
        return true, table.unpack(p, 1, p.n)
    end
    function sub:next(timeout)
        if #q > 0 then
            local p = table.remove(q, 1)
            return true, table.unpack(p, 1, p.n)
        end
        local w = { done = false, val = nil }
        table.insert(waiters, w)
        local deadline = timeout and (api.now() + timeout) or nil
        while not w.done and not closed do
            if deadline and api.now() >= deadline then break end
            task.wait(0.02)
        end
        if w.done and w.val then
            return true, table.unpack(w.val, 1, w.val.n)
        end
        return false
    end
    function sub:connect(fn) return signal:Connect(fn) end
    function sub:close()
        closed = true
        if conn then conn:Disconnect() end
    end
    function sub:dropped() return dropped end
    return sub
end

api.on_changed = function(inst, prop) return make_sub(inst:GetPropertyChangedSignal(prop)) end
api.on_attribute_changed = function(inst, attr) return make_sub(inst:GetAttributeChangedSignal(attr)) end
api.on_child_added = function(inst) return make_sub(inst.ChildAdded) end
api.on_descendant_added = function(inst) return make_sub(inst.DescendantAdded) end
api.on_child_removed = function(inst) return make_sub(inst.ChildRemoved) end
api.on_removed = function(inst) return make_sub(inst.AncestryChanged) end
api.on_client_event = function(remote) return make_sub(remote.OnClientEvent) end
api.on_event = function(inst, ev) return make_sub(inst[ev]) end
api.select = function(timeout, ...)
    local subs = { ... }
    local deadline = timeout and (api.now() + timeout) or nil
    while true do
        for i, s in ipairs(subs) do
            local r = table.pack(s:try_next())
            if r[1] then
                return i, table.unpack(r, 2, r.n)
            end
        end
        if deadline and api.now() >= deadline then return nil end
        task.wait(0.02)
    end
end

-- Remotes & Geometry
api.fire_server = function(remote, ...) return remote:FireServer(...) end
api.invoke_server = function(remote, ...) return remote:InvokeServer(...) end
api.invoke_server_timeout = function(remote, _timeout, ...) return remote:InvokeServer(...) end
api.cframe = function(pos, rot)
    if typeof(pos) == "CFrame" then return pos end
    local cf = typeof(pos) == "Vector3" and CFrame.new(pos.X, pos.Y, pos.Z) or CFrame.new(pos)
    if rot then return cf * rot end
    return cf
end
api.look_at = function(from, target) return CFrame.lookAt(from, target) end
api.set_parent = function(inst, parent) inst.Parent = parent end
api.equip_tool = function(tool)
    local ch = api.character()
    if ch and tool then tool.Parent = ch end
end

-- Movement & World Interaction
api.position = function()
    local ch = api.character()
    local hrp = ch and ch:FindFirstChild("HumanoidRootPart")
    return hrp and hrp.Position or nil
end
api.place = function(target)
    local ch = api.character()
    if not ch then return false end
    local cf = api.cframe(target)
    ch:PivotTo(cf)
    return true
end
api.move_to = function(target) return api.place(target) end
api.fly = function(pos, _vel) return api.place(pos) end
api.set_pose = function(tbl)
    if type(tbl) == "table" and tbl.position then
        return api.place(tbl.position)
    end
    return false
end
api.face = function(target)
    local pos = api.position()
    if pos then return api.place(CFrame.lookAt(pos, target)) end
    return false
end
api.jump = function()
    local ch = api.character()
    local hum = ch and ch:FindFirstChildOfClass("Humanoid")
    if hum then hum.Jump = true end
end
api.touch = function(part)
    local ch = api.character()
    local hrp = ch and ch:FindFirstChild("HumanoidRootPart")
    if hrp and part then firetouchinterest(hrp, part, 0) return true end
    return false
end
api.touch_end = function(part)
    local ch = api.character()
    local hrp = ch and ch:FindFirstChild("HumanoidRootPart")
    if hrp and part then firetouchinterest(hrp, part, 1) return true end
    return false
end
api.click = function(cd, dist, ev) return fireclickdetector(cd, dist or 0, ev or "MouseClick") end
api.prompt = function(pp, amount) return fireproximityprompt(pp, amount or 1, true) end
api.is_network_owner = function(part) return isnetworkowner(part) end
api.report_simulation_radius = function(r) return setsimulationradius(r, r) end
api.parts_in_radius = function(pos, radius)
    local ws = game:GetService("Workspace")
    local out = {}
    local r2 = radius * radius
    for _, d in ipairs(ws:GetDescendants()) do
        if d:IsA("BasePart") then
            local p = d.Position
            local dx, dy, dz = p.X - pos.X, p.Y - pos.Y, p.Z - pos.Z
            if dx*dx + dy*dy + dz*dz <= r2 then table.insert(out, d) end
        end
    end
    return out
end
api.raycast = function(origin, dir, params)
    return game:GetService("Workspace"):Raycast(origin, dir, params)
end

-- Servers & Teleports
api.place_id = function() return game.PlaceId end
api.job_id = function() return game.JobId end
api.ping = function() return 0.05 end
api.teleport = function(place, job)
    local ts = game:GetService("TeleportService")
    if job and job ~= "" then ts:TeleportToPlaceInstance(place, job)
    else ts:Teleport(place) end
end
api.teleport_public = function(place)
    game:GetService("TeleportService"):Teleport(place)
end
api.rejoin = function()
    if boblox and boblox.rejoin then boblox.rejoin() end
end

-- Inventory, Finish, Files, HTTP, Crypto
api.set_inventory = function(items) return WService.inventory(items) end
api.finish = function(reason) return WService.finish(reason) end
api.set_options = function(_k, _list) return true end
api.read_file = readfile
api.write_file = writefile
api.append_file = appendfile
api.list_files = listfiles
api.is_file = isfile
api.is_folder = isfolder
api.make_folder = makefolder
api.delete_file = delfile
api.delete_folder = delfolder
api.http = request
api.hash = crypt.hash
api.hmac = crypt.hmac
api.base64_encode = base64_encode
api.base64_decode = base64_decode
)LUA";

bool dispatch_hooks_impl(lua_State* L, std::vector<PacketHook>& list,
                         const uint8_t* data, size_t len,
                         std::vector<uint8_t>* modified_out) {
    if (!L || list.empty() || !data || len == 0)
        return true;
    lua_State* main = lua_mainthread(L);
    std::vector<uint8_t> cur(data, data + len);
    bool modified = false;
    bool blocked = false;

    const std::vector<PacketHook> snap = list;
    for (const PacketHook& h : snap) {
        if (h.main_state != main || h.fn_ref == 0)
            continue;
        const int base = lua_gettop(L);
        rbx::ref_push(L, h.fn_ref);
        // Build packet table with PacketId, Size, AsString, SetData, Block
        lua_createtable(L, 0, 5);
        lua_pushinteger(L, cur.empty() ? 0 : int(cur[0]));
        lua_setfield(L, -2, "PacketId");
        lua_pushinteger(L, int(cur.size()));
        lua_setfield(L, -2, "Size");
        lua_pushlstring(L, reinterpret_cast<const char*>(cur.data()), cur.size());
        lua_setfield(L, -2, "AsString");
        lua_pushboolean(L, 0);
        lua_setfield(L, -2, "_blocked");

        auto block_fn = [](lua_State* S) -> int {
            if (lua_istable(S, 1)) {
                lua_pushboolean(S, 1);
                lua_setfield(S, 1, "_blocked");
            }
            return 0;
        };
        auto setdata_fn = [](lua_State* S) -> int {
            if (lua_istable(S, 1) && lua_isstring(S, 2)) {
                lua_pushvalue(S, 2);
                lua_setfield(S, 1, "_new_data");
            }
            return 0;
        };
        lua_pushcfunction(L, block_fn, "Block");
        lua_setfield(L, -2, "Block");
        lua_pushcfunction(L, setdata_fn, "SetData");
        lua_setfield(L, -2, "SetData");

        lua_pushvalue(L, -1); // keep pkt table ref on stack
        lua_insert(L, -3);    // [pkt, fn, pkt]
        if (lua_pcall(L, 1, 0, 0) != 0) {
            lua_pop(L, 1);
        } else {
            lua_getfield(L, -1, "_blocked");
            if (lua_toboolean(L, -1)) blocked = true;
            lua_pop(L, 1);
            lua_getfield(L, -1, "_new_data");
            if (lua_isstring(L, -1)) {
                size_t nn = 0;
                const char* ns = lua_tolstring(L, -1, &nn);
                if (ns) {
                    cur.assign(reinterpret_cast<const uint8_t*>(ns),
                               reinterpret_cast<const uint8_t*>(ns) + nn);
                    modified = true;
                }
            }
            lua_pop(L, 1);
        }
        lua_settop(L, base);
        if (blocked)
            return false;
    }
    if (modified && modified_out)
        *modified_out = std::move(cur);
    return true;
}

void set_fn(lua_State* L, const char* name, lua_CFunction fn) {
    lua_pushcfunction(L, fn, name);
    lua_setfield(L, -2, name);
}

} // namespace

bool load_bundle(const std::string& dir, Bundle* out, std::string* err) {
    if (!out) return false;
    *out = Bundle{};
    const fs::path root(dir);
    if (!fs::is_directory(root)) {
        if (err) *err = "sdk: bundle directory not found: " + dir;
        return false;
    }
    const fs::path manifest_path = root / "sdk.json";
    if (!fs::is_regular_file(manifest_path)) {
        if (err) *err = "sdk: missing sdk.json in " + dir;
        return false;
    }
    std::ifstream min(manifest_path, std::ios::binary);
    std::string mtext((std::istreambuf_iterator<char>(min)),
                      std::istreambuf_iterator<char>());
    nlohmann::json mj = nlohmann::json::parse(mtext, nullptr, false);
    if (mj.is_discarded() || !mj.is_object()) {
        if (err) *err = "sdk: invalid sdk.json";
        return false;
    }
    out->raw_manifest = mj;
    out->sdk_version = mj.value("sdk", 1);
    out->name = mj.value("name", fs::path(dir).filename().string());
    out->start = mj.value("start", std::string("character"));
    out->physics = mj.value("physics", false);
    out->run_game_scripts = mj.value("scripts", false);

    if (mj.contains("places") && mj["places"].is_array()) {
        for (const auto& p : mj["places"])
            if (p.is_number_integer()) out->places.push_back(p.get<long long>());
    }
    if (mj.contains("settings") && mj["settings"].is_array()) {
        for (const auto& s : mj["settings"]) {
            if (s.is_object() && s.contains("key") && s["key"].is_string() &&
                s.contains("default")) {
                out->settings_defaults[s["key"].get<std::string>()] = s["default"];
            }
        }
    }
    if (mj.contains("retain")) {
        const auto& r = mj["retain"];
        if (r.is_string() && r.get<std::string>() == "all") {
            out->retain_all = true;
        } else if (r.is_array()) {
            out->retain_all = false;
            for (const auto& entry : r) {
                if (!entry.is_object()) continue;
                RetainRule rule;
                if (entry.contains("keep") && entry["keep"].is_array()) {
                    for (const auto& step : entry["keep"]) {
                        if (step.is_string())
                            rule.keep.push_back(step.get<std::string>());
                        else if (step.is_object() && step.contains("named") &&
                                 step["named"].is_string())
                            rule.keep.push_back("*" + step["named"].get<std::string>() + "*");
                    }
                }
                if (entry.contains("class") && entry["class"].is_string())
                    rule.cls = entry["class"].get<std::string>();
                if (entry.contains("phase") && entry["phase"].is_string())
                    rule.phase = entry["phase"].get<std::string>();
                rule.attributes = entry.value("attributes", false);
                if (!rule.keep.empty() || !rule.cls.empty())
                    out->retain.push_back(std::move(rule));
            }
        }
    }

    size_t total_bytes = 0;
    std::error_code ec;
    for (const auto& ent : fs::recursive_directory_iterator(root, ec)) {
        if (!ent.is_regular_file()) continue;
        const std::string ext = ent.path().extension().string();
        if (ext != ".lua" && ext != ".luau") continue;
        if (out->files.size() >= 64) {
            if (err) *err = "sdk: bundle exceeds 64 script files";
            return false;
        }
        std::ifstream in(ent.path(), std::ios::binary);
        std::string src((std::istreambuf_iterator<char>(in)),
                        std::istreambuf_iterator<char>());
        total_bytes += src.size();
        if (total_bytes > (3u << 20)) {
            if (err) *err = "sdk: bundle exceeds 3 MiB source limit";
            return false;
        }
        const std::string rel = norm_rel(fs::relative(ent.path(), root, ec).string());
        out->files[rel] = std::move(src);
    }
    if (out->files.count("main.lua"))
        out->entry_source = out->files["main.lua"];
    else if (out->files.count("main.luau"))
        out->entry_source = out->files["main.luau"];
    else {
        if (err) *err = "sdk: missing main.lua (or main.luau) in " + dir;
        return false;
    }
    return true;
}

void install(lua_State* L, const Bundle& bundle,
             const std::string& private_server_code) {
    if (!L) return;
    {
        std::lock_guard<std::mutex> lk(g_sdk_mu);
        g_t0 = std::chrono::steady_clock::now();
        g_phase.clear();
        g_private_server = private_server_code;
        g_settings = bundle.settings_defaults;
        g_bundle_files = bundle.files;
        char sbuf[32];
        std::snprintf(sbuf, sizeof sbuf, "sdk_%llu",
                      static_cast<unsigned long long>(
                          g_t0.time_since_epoch().count() & 0xffffffffULL));
        g_session_id = sbuf;
    }

    // Wrap global `require` so string paths resolve inside the SDK bundle.
    lua_getglobal(L, "require");
    lua_setfield(L, LUA_REGISTRYINDEX, "boblox.sdk_orig_require");
    lua_pushcfunction(L, sdk_require, "require");
    lua_setglobal(L, "require");

    lua_newtable(L); // [api]
    set_fn(L, "now", api_now);
    set_fn(L, "time", api_time);
    set_fn(L, "session", api_session);
    set_fn(L, "setting", api_setting);
    set_fn(L, "settings", api_settings);
    set_fn(L, "set_phase", api_set_phase);
    set_fn(L, "private_server", api_private_server);
    set_fn(L, "join_private_server", api_join_private_server);
    set_fn(L, "set_status", api_set_status);
    set_fn(L, "set_info", api_set_info);
    set_fn(L, "set_stat", api_set_stat);
    set_fn(L, "report_item", api_report_item);
    set_fn(L, "remember", api_remember);
    set_fn(L, "recall", api_recall);
    set_fn(L, "json_encode", api_json_encode);
    set_fn(L, "json_decode", api_json_decode);
    set_fn(L, "hex", api_hex);
    set_fn(L, "compress", api_compress);
    set_fn(L, "decompress", api_decompress);

    // api.wire
    lua_newtable(L);
    set_fn(L, "event", wire_event);
    set_fn(L, "property", wire_property);
    set_fn(L, "id", wire_id);
    set_fn(L, "varint", wire_varint);
    set_fn(L, "read_varint", wire_read_varint);
    lua_setfield(L, -2, "wire");

    // api.raknet
    lua_newtable(L);
    set_fn(L, "add_receive_hook", raknet_add_recv_hook);
    set_fn(L, "remove_receive_hook", raknet_rem_recv_hook);
    set_fn(L, "add_send_hook", raknet_add_send_hook);
    set_fn(L, "remove_send_hook", raknet_rem_send_hook);
    set_fn(L, "send", raknet_send);
    lua_setfield(L, -2, "raknet");

    lua_setglobal(L, "api");

    // Execute high-level Lua glue to attach the remaining api.* methods.
    lua_CompileOptions opts{};
    size_t bc_n = 0;
    char* bc = luau_compile(kSdkLuaBootstrap, std::strlen(kSdkLuaBootstrap), &opts, &bc_n);
    if (bc) {
        if (luau_load(L, "=@sdk_bootstrap", bc, bc_n, 0) == 0) {
            if (lua_pcall(L, 0, 0, 0) != 0) {
                std::fprintf(stderr, "[sdk] bootstrap error: %s\n",
                             lua_tostring(L, -1) ? lua_tostring(L, -1) : "?");
                lua_pop(L, 1);
            }
        } else {
            lua_pop(L, 1);
        }
        std::free(bc);
    }
}

bool run_entry(lua_State* L, const Bundle& bundle, std::string* err) {
    if (!L || bundle.entry_source.empty())
        return false;
    return rbx::exec::run_source(L, bundle.entry_source.data(),
                                 bundle.entry_source.size(), err);
}

bool should_retain(const Bundle& bundle, const std::string& cls,
                   const std::string& name, const std::string& full_path,
                   const std::string& local_player_name) {
    if (bundle.retain_all)
        return true;
    // Always preserve root & core services + local player/character.
    static const char* kCore[] = {
        "DataModel", "Workspace", "Players", "Player", "ReplicatedStorage",
        "ReplicatedFirst", "Lighting", "RunService", "TeleportService",
        "Humanoid", "HumanoidRootPart"
    };
    for (const char* k : kCore)
        if (cls == k || name == k) return true;
    if (!local_player_name.empty() &&
        (name == local_player_name ||
         full_path.find("." + local_player_name) != std::string::npos))
        return true;

    const std::string phase = current_phase();
    for (const RetainRule& r : bundle.retain) {
        if (!r.phase.empty() && r.phase != phase)
            continue;
        if (!r.cls.empty() && r.cls != cls)
            continue;
        if (r.keep.empty())
            return true;
        // Join keep steps into a glob pattern ("DataModel.Workspace.Farms.*")
        std::string pat = "DataModel";
        for (std::string step : r.keep) {
            if (step == "LocalPlayer") step = "Players." + local_player_name;
            else if (step == "Character") step = "Workspace." + local_player_name;
            const size_t ph = step.find("{player}");
            if (ph != std::string::npos)
                step.replace(ph, 8, local_player_name.empty() ? "*" : local_player_name);
            pat += "." + step;
        }
        if (rbx::wservice::glob_match(pat, full_path) ||
            rbx::wservice::glob_match(pat + ".*", full_path) ||
            full_path.rfind(pat, 0) == 0 ||
            pat.rfind(full_path + ".", 0) == 0)
            return true;
    }
    return false;
}

void set_phase(const std::string& phase) {
    std::lock_guard<std::mutex> lk(g_sdk_mu);
    g_phase = phase;
}

std::string current_phase() {
    std::lock_guard<std::mutex> lk(g_sdk_mu);
    return g_phase;
}

void clear_session_hooks(lua_State* L) {
    if (!L) return;
    lua_State* main = lua_mainthread(L);
    auto drop_for = [&](std::vector<PacketHook>& list) {
        for (auto it = list.begin(); it != list.end();) {
            if (it->main_state == main) {
                int r = it->fn_ref;
                rbx::ref_free(L, r);
                it = list.erase(it);
            } else {
                ++it;
            }
        }
    };
    drop_for(g_recv_hooks);
    drop_for(g_send_hooks);
}

bool dispatch_receive_hooks(lua_State* L, const uint8_t* data, size_t len,
                            std::vector<uint8_t>* modified_out) {
    return dispatch_hooks_impl(L, g_recv_hooks, data, len, modified_out);
}

bool dispatch_send_hooks(lua_State* L, const uint8_t* data, size_t len,
                         std::vector<uint8_t>* modified_out) {
    return dispatch_hooks_impl(L, g_send_hooks, data, len, modified_out);
}

bool take_private_server_teleport(long long* place_id, std::string* link_code) {
    std::lock_guard<std::mutex> lk(g_sdk_mu);
    if (!g_ps_tp_pending) return false;
    g_ps_tp_pending = false;
    if (place_id) *place_id = g_ps_tp_place;
    if (link_code) *link_code = g_ps_tp_code;
    return true;
}

} // namespace sdk
} // namespace rbx
