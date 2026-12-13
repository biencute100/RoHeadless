// sdk_runtime.h — W Service-compatible ultra-lightweight SDK Mode (--sdk <dir>).
//
// Loads a bundle directory (`sdk.json` + up to 64 `.lua`/`.luau` files, <=3 MiB),
// prunes non-retained instances from the DataModel tree, skips game LocalScripts
// by default, and injects the clean `api.*` global table (`api.service`,
// `api.fire_server`, `api.invoke_server`, `api.place`, `api.touch`, `api.wire`,
// `api.raknet`, `api.set_stat`, `api.set_inventory`, `api.finish`, etc.).
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

struct lua_State;

namespace rbx {
namespace sdk {

struct RetainRule {
    std::vector<std::string> keep; // path steps, e.g. ["Workspace", "Farms", "*"]
    std::string cls;               // optional class filter
    std::string phase;             // optional phase filter
    std::vector<std::string> props;
    bool attributes = false;
};

struct Bundle {
    int sdk_version = 1;
    std::string name;
    std::vector<long long> places;
    std::string start = "character"; // "player" | "character" | "loaded"
    bool retain_all = true;
    std::vector<RetainRule> retain;
    bool physics = false;
    bool run_game_scripts = false;
    nlohmann::json settings_defaults = nlohmann::json::object();
    nlohmann::json raw_manifest = nlohmann::json::object();
    std::map<std::string, std::string> files; // normalized relpath -> source
    std::string entry_source;                 // main.lua / main.luau
};

// Load `sdk.json` + `.lua`/`.luau` files from `dir` (<=64 files, <=3 MiB).
bool load_bundle(const std::string& dir, Bundle* out, std::string* err);

// Install `api` global + bundle `require(...)` into `L` for `bundle`.
void install(lua_State* L, const Bundle& bundle,
             const std::string& private_server_code = std::string());

// Start `bundle.entry_source` on a scheduler coroutine (task.spawn).
bool run_entry(lua_State* L, const Bundle& bundle, std::string* err);

// Active retain check used by LiveRuntime when pruning non-retained instances.
bool should_retain(const Bundle& bundle, const std::string& cls,
                   const std::string& name, const std::string& full_path,
                   const std::string& local_player_name);

// Current phase controlled by `api.set_phase(name)`.
void set_phase(const std::string& phase);
std::string current_phase();

// Clear per-session hooks (called on LiveRuntime teardown).
void clear_session_hooks(lua_State* L);

// RakNet packet hooks registered via `api.raknet.add_receive_hook` / `add_send_hook`.
// Returns false if a hook called `pkt:Block()` to suppress the packet.
bool dispatch_receive_hooks(lua_State* L, const uint8_t* data, size_t len,
                            std::vector<uint8_t>* modified_out);
bool dispatch_send_hooks(lua_State* L, const uint8_t* data, size_t len,
                         std::vector<uint8_t>* modified_out);

// Private-server teleport requested by `api.join_private_server(place, linkCode)`.
bool take_private_server_teleport(long long* place_id, std::string* link_code);

} // namespace sdk
} // namespace rbx
