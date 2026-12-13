// signal.cpp — see signal.h.
#include "instance/signal.h"

#include "instance/api_audit.h"
#include "instance/class_registry.h" // push_variant (handler dispatch)
#include "instance/refs.h"
#include "instance/scheduler.h"
#include "instance/teardown.h"

#include "lua.h"
#include "lualib.h"

#include <algorithm>
#include <cstring>

namespace rbx {

namespace {

constexpr const char* kMT = "RBXScriptSignal";

struct SignalUD {
    Ref<Signal> sig;
};

struct ConnUD {
    Ref<Signal> sig;
    uint64_t id = 0;
    // Connected state is queried from the Signal (authoritative — reflects
    // disconnects from any handle + consumed Once/Wait entries).
};

int conn_disconnect(lua_State* L) {
    auto* c = static_cast<ConnUD*>(lua_touserdata(L, 1));
    if (c->sig)
        c->sig->disconnect(L, c->id);
    return 0;
}

int conn_index(lua_State* L) {
    auto* c = static_cast<ConnUD*>(lua_touserdata(L, 1));
    const char* k = luaL_checkstring(L, 2);
    if (std::strcmp(k, "Connected") == 0) {
        // Authoritative: reflects disconnects from any handle + Once fires.
        lua_pushboolean(L, c->sig && c->sig->connected(c->id) ? 1 : 0);
        return 1;
    }
    if (std::strcmp(k, "Disconnect") == 0) {
        lua_pushcfunction(L, conn_disconnect, "Disconnect");
        return 1;
    }
    lua_pushnil(L);
    return 1;
}

// NOTE: no __gc on the connection metatable — Luau's VM never invokes
// userdata finalizers (see instance/teardown.h); the Signal itself is
// released by teardown_alive / instance teardown at env close.

void push_connection(lua_State* L, Signal* sig, uint64_t id) {
    auto* ud = static_cast<ConnUD*>(lua_newuserdata(L, sizeof(ConnUD)));
    new (&ud->sig) Ref<Signal>(sig);
    ud->id = id;
    if (luaL_newmetatable(L, "RBXScriptConnection")) {
        lua_pushcfunction(L, conn_index, "__index");
        lua_setfield(L, -2, "__index");
        lua_pushstring(L, "RBXScriptConnection"); // typeof() parity
        lua_setfield(L, -2, "__type");
    }
    lua_setmetatable(L, -2);
}

// Signal methods (Connect/Once/Wait) ------------------------------------------------

int sig_connect_impl(lua_State* L, bool once) {
    Signal* sig = Signal::check(L, 1);
    luaL_checktype(L, 2, LUA_TFUNCTION);
    const uint64_t id = sig->connect_ref(L, lua_gettop(L) >= 3 ? 3 : 2, once);
    push_connection(L, sig, id);
    return 1;
}

int sig_connect(lua_State* L) {
    return sig_connect_impl(L, false);
}

int sig_once(lua_State* L) {
    return sig_connect_impl(L, true);
}

int sig_wait(lua_State* L) {
    Signal* sig = Signal::check(L, 1);
    if (lua_pushthread(L) == 1) { // main thread cannot yield
        lua_pop(L, 1);
        luaL_error(L, "Wait must run inside a coroutine (task.spawn)"); return 0;
    }
    lua_pop(L, 1);
    lua_pushthread(L); // re-push for the anchor
    const int th_ref = ref_new(L); // anchor the waiter thread
    sig->add_waiter(th_ref);
    // Yield until Fire hands us to the scheduler.
    return lua_yield(L, 0);
}

} // namespace

uint64_t Signal::connect_ref(lua_State* L, int fn_idx, bool once) {
    audit::note_event_connect(name_.c_str());
    // Anchor the handler in the refs table so it survives GC.
    lua_pushvalue(L, fn_idx);
    const int fn_ref = ref_new(L);
    Entry e;
    e.id = next_id_++;
    e.fn_ref = fn_ref;
    e.once = once;
    entries_.push_back(e);
    return e.id;
}

void Signal::add_waiter(int thread_ref) {
    audit::note_event_connect(name_.c_str());
    Entry e;
    e.id = next_id_++;
    e.waiter_ref = thread_ref;
    entries_.push_back(e);
}

void Signal::disconnect(lua_State* L, uint64_t id) {
    for (Entry& e : entries_) {
        if (e.id == id && e.connected) {
            e.connected = false;
            ref_free(L, e.fn_ref);
            ref_free(L, e.waiter_ref);
        }
    }
}

bool Signal::connected(uint64_t id) const {
    for (const Entry& e : entries_) {
        if (e.id == id)
            return e.connected;
    }
    return false;
}

void Signal::set_enabled(uint64_t id, bool on) {
    for (Entry& e : entries_) {
        if (e.id == id) {
            e.enabled = on;
            return;
        }
    }
}

bool Signal::is_enabled(uint64_t id) const {
    for (const Entry& e : entries_) {
        if (e.id == id)
            return e.connected && e.enabled;
    }
    return false;
}

size_t Signal::connected_count() const {
    size_t n = 0;
    for (const Entry& e : entries_) {
        if (e.connected && e.fn_ref != 0)
            ++n;
    }
    return n;
}

void Signal::fire_one_lua(lua_State* L, uint64_t id, int nargs) {
    if (nargs < 0)
        nargs = 0;
    const int base = lua_gettop(L) - nargs + 1;
    for (const Entry& e : entries_) {
        if (e.id != id || !e.connected || e.fn_ref == 0)
            continue;
        ref_push(L, e.fn_ref);
        for (int i = 0; i < nargs; ++i)
            lua_pushvalue(L, base + i);
        if (lua_pcall(L, nargs, 0, 0) != 0)
            lua_pop(L, 1);
        if (e.once)
            disconnect(L, e.id);
        return;
    }
}

namespace {

struct GCConnUD {
    Ref<Signal> sig;
    uint64_t id = 0;
    int fn_ref = 0;
};

int gcconn_disconnect(lua_State* L) {
    auto* c = static_cast<GCConnUD*>(lua_touserdata(L, 1));
    if (c && c->sig)
        c->sig->disconnect(L, c->id);
    return 0;
}

int gcconn_disable(lua_State* L) {
    auto* c = static_cast<GCConnUD*>(lua_touserdata(L, 1));
    if (c && c->sig)
        c->sig->set_enabled(c->id, false);
    return 0;
}

int gcconn_enable(lua_State* L) {
    auto* c = static_cast<GCConnUD*>(lua_touserdata(L, 1));
    if (c && c->sig)
        c->sig->set_enabled(c->id, true);
    return 0;
}

int gcconn_fire(lua_State* L) {
    auto* c = static_cast<GCConnUD*>(lua_touserdata(L, 1));
    if (!c || !c->sig)
        return 0;
    const int nargs = lua_gettop(L) - 1;
    c->sig->fire_one_lua(L, c->id, nargs);
    return 0;
}

int gcconn_index(lua_State* L) {
    auto* c = static_cast<GCConnUD*>(lua_touserdata(L, 1));
    const char* k = luaL_checkstring(L, 2);
    if (std::strcmp(k, "Connected") == 0) {
        lua_pushboolean(L, c->sig && c->sig->connected(c->id) ? 1 : 0);
        return 1;
    }
    if (std::strcmp(k, "Enabled") == 0) {
        lua_pushboolean(L, c->sig && c->sig->is_enabled(c->id) ? 1 : 0);
        return 1;
    }
    if (std::strcmp(k, "ForeignState") == 0) {
        lua_pushboolean(L, 0);
        return 1;
    }
    if (std::strcmp(k, "LuaConnection") == 0) {
        lua_pushboolean(L, 1);
        return 1;
    }
    if (std::strcmp(k, "Function") == 0) {
        if (c->sig && c->sig->connected(c->id) && c->fn_ref != 0)
            ref_push(L, c->fn_ref);
        else
            lua_pushnil(L);
        return 1;
    }
    if (std::strcmp(k, "Disconnect") == 0) {
        lua_pushcfunction(L, gcconn_disconnect, "Disconnect");
        return 1;
    }
    if (std::strcmp(k, "Disable") == 0) {
        lua_pushcfunction(L, gcconn_disable, "Disable");
        return 1;
    }
    if (std::strcmp(k, "Enable") == 0) {
        lua_pushcfunction(L, gcconn_enable, "Enable");
        return 1;
    }
    if (std::strcmp(k, "Fire") == 0 || std::strcmp(k, "Defer") == 0) {
        lua_pushcfunction(L, gcconn_fire, "Fire");
        return 1;
    }
    lua_pushnil(L);
    return 1;
}

} // namespace

void Signal::push_connections(lua_State* L) {
    lua_newtable(L);
    int out_i = 1;
    for (const Entry& e : entries_) {
        if (!e.connected || e.fn_ref == 0)
            continue;
        auto* ud = static_cast<GCConnUD*>(lua_newuserdata(L, sizeof(GCConnUD)));
        new (&ud->sig) Ref<Signal>(this);
        ud->id = e.id;
        ud->fn_ref = e.fn_ref;
        if (luaL_newmetatable(L, "RBXExecConnection")) {
            lua_pushcfunction(L, gcconn_index, "__index");
            lua_setfield(L, -2, "__index");
            lua_pushstring(L, "RBXScriptConnection");
            lua_setfield(L, -2, "__type");
        }
        lua_setmetatable(L, -2);
        lua_rawseti(L, -2, out_i++);
    }
}

int Signal::take_waiter(uint64_t id) {
    for (Entry& e : entries_) {
        if (e.id == id && e.waiter_ref != 0) {
            const int ref = e.waiter_ref;
            e.waiter_ref = 0; // ownership moved to the scheduler
            e.connected = false;
            e.fn_ref = 0;
            return ref;
        }
    }
    return 0;
}

void Signal::fire(lua_State* L, const std::vector<Variant>& args) {
    audit::note_event_fire(name_.c_str());
    // Copy: handlers may Connect/Disconnect during dispatch.
    std::vector<Entry> snapshot = entries_;
    for (const Entry& e : snapshot) {
        if (!e.connected || !e.enabled)
            continue;
        if (e.waiter_ref != 0) {
            // Wait(): consume the entry and hand the thread ref to the
            // scheduler (resumed at the next pump).
            const int th_ref = take_waiter(e.id);
            if (th_ref != 0) {
                // Anchor the event arguments exactly like fire_lua does: a
                // waiter resumed with no args_ref gets nil, which is how
                // CharacterAdded:Wait() used to return nil while the signal
                // carried the Model.
                int args_ref = 0;
                if (!args.empty()) {
                    lua_createtable(L, int(args.size()), 0);
                    for (size_t i = 0; i < args.size(); ++i) {
                        push_variant(L, args[i]);
                        lua_rawseti(L, -2, int(i + 1));
                    }
                    args_ref = ref_new(L);
                }
                scheduler(L)->defer_start_thread(L, th_ref, 0.0, args_ref,
                                                 int(args.size()));
            }
            continue;
        }
        if (e.fn_ref == 0)
            continue;
        ref_push(L, e.fn_ref);
        for (const Variant& a : args)
            push_variant(L, a);
        if (lua_pcall(L, (int)args.size(), 0, 0) != 0)
            lua_pop(L, 1); // swallow handler errors (Roblox logs, doesn't crash)
        if (e.once)
            disconnect(L, e.id);
    }
}

void Signal::fire_lua(lua_State* L, int nargs) {
    audit::note_event_fire(name_.c_str());
    if (nargs < 0)
        nargs = 0;
    const int base = lua_gettop(L) - nargs + 1; // first argument slot
    // Copy: handlers may Connect/Disconnect during dispatch.
    std::vector<Entry> snapshot = entries_;
    for (const Entry& e : snapshot) {
        if (!e.connected || !e.enabled)
            continue;
        if (e.waiter_ref != 0) {
            const int th_ref = take_waiter(e.id);
            if (th_ref != 0) {
                // Wait() returns the event arguments. Anchor them in an array
                // so the scheduler can move them into the resumed thread.
                int args_ref = 0;
                if (nargs > 0) {
                    lua_createtable(L, nargs, 0);
                    for (int i = 0; i < nargs; ++i) {
                        lua_pushvalue(L, base + i);
                        lua_rawseti(L, -2, i + 1);
                    }
                    args_ref = ref_new(L);
                }
                scheduler(L)->defer_start_thread(L, th_ref, 0.0, args_ref,
                                                 nargs);
            }
            continue;
        }
        if (e.fn_ref == 0)
            continue;
        ref_push(L, e.fn_ref);
        for (int i = 0; i < nargs; ++i)
            lua_pushvalue(L, base + i);
        if (lua_pcall(L, nargs, 0, 0) != 0)
            lua_pop(L, 1); // swallow handler errors (Roblox logs, doesn't crash)
        if (e.once)
            disconnect(L, e.id);
    }
}

// ---- Lua glue -------------------------------------------------------------------

void Signal::push(lua_State* L, Signal* sig) {
    // One userdata per signal, cached in the registry: RBXScriptSignal is a
    // single object per event, so `inst.Changed == inst.Changed` must be true
    // (userdata equality is identity; signals carry no __eq). Live core
    // scripts rely on this when they compare a signal they were handed.
    static const char* kSigUDKey = "rbx.SignalUD";
    lua_getfield(L, LUA_REGISTRYINDEX, kSigUDKey);
    if (!lua_istable(L, -1)) {
        lua_pop(L, 1);
        lua_newtable(L);
        lua_pushvalue(L, -1);
        lua_setfield(L, LUA_REGISTRYINDEX, kSigUDKey);
    }
    lua_pushlightuserdata(L, sig);
    lua_rawget(L, -2);
    if (lua_isuserdata(L, -1)) {
        lua_remove(L, -2); // cached: drop the table, keep the userdata
        return;
    }
    lua_pop(L, 1); // nil
    auto* ud = static_cast<SignalUD*>(lua_newuserdata(L, sizeof(SignalUD)));
    new (&ud->sig) Ref<Signal>(sig);
    track_alive(L, sig, kAliveSignal); // deterministic teardown (teardown.h)
    create_metatable(L);
    lua_setmetatable(L, -2);
    lua_pushlightuserdata(L, sig);
    lua_pushvalue(L, -2);
    lua_rawset(L, -4);  // table[sig] = userdata
    lua_remove(L, -2);  // leave just the userdata
}

Signal* Signal::check(lua_State* L, int idx) {
    auto* ud = static_cast<SignalUD*>(luaL_checkudata(L, idx, kMT));
    return ud->sig.get();
}

Signal* Signal::get(lua_State* L, int idx) {
    if (!lua_isuserdata(L, idx) || !lua_getmetatable(L, idx))
        return nullptr;
    luaL_getmetatable(L, kMT);
    const bool ok = lua_rawequal(L, -1, -2) != 0;
    lua_pop(L, 2);
    return ok ? static_cast<SignalUD*>(lua_touserdata(L, idx))->sig.get() : nullptr;
}

void Signal::create_metatable(lua_State* L) {
    if (!luaL_newmetatable(L, kMT))
        return;
    // typeof() reads __type from the userdata's METATABLE (luaT_objtypenamestr):
    // set it here while the metatable is on top, before Methods is created.
    lua_pushstring(L, "RBXScriptSignal"); // typeof() parity
    lua_setfield(L, -2, "__type");
    lua_newtable(L); // Methods
    lua_pushcfunction(L, sig_connect, "Connect");
    lua_setfield(L, -2, "Connect");
    lua_pushcfunction(L, sig_once, "Once");
    lua_setfield(L, -2, "Once");
    lua_pushcfunction(L, sig_wait, "Wait");
    lua_setfield(L, -2, "Wait");
    // Roblox keeps the legacy lowercase spellings and its own core scripts use
    // them (live MM2 core scripts call `signal:connect(fn)`), so they must
    // resolve for parity even though new code should use `Connect`.
    lua_pushcfunction(L, sig_connect, "connect");
    lua_setfield(L, -2, "connect");
    lua_pushcfunction(L, sig_once, "once");
    lua_setfield(L, -2, "once");
    lua_pushcfunction(L, sig_wait, "wait");
    lua_setfield(L, -2, "wait");
    // ConnectParallel belongs to the same surface; this runtime is
    // single-threaded, so it connects on the main thread like Connect.
    lua_pushcfunction(L, sig_connect, "ConnectParallel");
    lua_setfield(L, -2, "ConnectParallel");
    lua_pushvalue(L, -1);
    lua_setfield(L, -3, "Methods");
    lua_setfield(L, -2, "__index");
}

} // namespace rbx
