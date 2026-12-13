// wservice.h — WService Luau API, Ultra Boost (@wservice.boot), FPS control,
// and live session telemetry (stats / inventory / finish / memo / remember).
#pragma once

#include <cstdint>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

struct lua_State;

namespace rbx {
class Instance;
namespace wservice {

struct TrackedItem {
    std::string name;
    std::string id;
    std::string kind;
    std::string rarity;
    int64_t count = 1;
    int rank = 0;
    double value = 0.0;
};

struct BoostCounters {
    uint64_t dropped_nodes = 0;
    uint64_t scripts_blocked = 0;
    uint64_t code_skipped = 0;
    uint64_t remotes_muted = 0;
    uint64_t held_invokes = 0;
    uint64_t lost_remotes = 0;
};

// Reset per-session state (stats, inventory, finish, boost rules & counters).
// Process-wide `memo` and `remember` persist across teleports/rejoins.
void reset_session();

// Install global `WService` and `wservice` tables into the Lua state.
void install(lua_State* L);

// Extract all `--[=*[@wservice.boot ... ]=*]` comment blocks from `source`.
std::string extract_boot_block(const std::string& source);

// Execute any `@wservice.boot` block found in `source` on `L`.
bool run_boot_block(lua_State* L, const std::string& source, std::string* err);

// Ultra Boost policy queries used by LiveRuntime during snapshot/delta/script load.
bool boost_active();
bool should_block_script(const std::string& full_path, const std::string& name);
bool should_skip_script_code();
bool should_drop_instance(const std::string& cls, const std::string& name,
                          const std::string& full_path);
bool should_mute_remote(const std::string& full_path, const std::string& name);
bool remotes_hold_enabled();

void note_node_dropped(uint64_t n = 1);
void note_script_blocked(uint64_t n = 1);
void note_code_skipped(uint64_t n = 1);
void note_remote_muted(uint64_t n = 1);
void note_world_nodes(uint64_t total_nodes);
BoostCounters boost_counters();

// FPS cap (1..240, 0 resets to 60) and decoupled script RunService move FPS (0..60).
void set_fps_cap(int fps);
int fps_cap();
void set_move_fps(int fps);
int move_fps();

// Telemetry setters (shared by WService.* and SDK api.*).
bool set_stat(const std::string& key, const nlohmann::json& val);
void remove_stat(const std::string& key);
void set_inventory(std::vector<TrackedItem> items);
void report_item(const TrackedItem& item);
bool mark_finished(const std::string& reason);
void set_status_text(const std::string& text);
void set_info_text(const std::string& text);

// Persistent cross-rejoin memory (api.remember/recall & WService.boost.memo).
void set_memo(const std::string& text);
std::string get_memo();
bool remember_kv(const std::string& key, const std::string& val);
bool recall_kv(const std::string& key, std::string* out);

// Snapshot telemetry for @@STATUS JSON emission.
nlohmann::json telemetry_json(lua_State* L = nullptr);

// Glob helper (`*` wildcard, case-insensitive).
bool glob_match(const std::string& pattern, const std::string& text);

} // namespace wservice
} // namespace rbx
