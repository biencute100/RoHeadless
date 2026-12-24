// live_runtime.cpp — see live_runtime.h.
#include "engine/live_runtime.h"

#include "raknet/protocol.h"

#include "api/api.h"
#include "engine.h"
#include "instance/class_registry.h"
#include "instance/contact_host.h"
#include "instance/control_state.h"
#include "instance/instance.h"
#include "instance/remote.h"
#include "instance/scheduler.h"
#include "instance/vector3.h"
#include "instance/signal.h"
#include "instance/teleport.h"
#include "solve/blob.h"
#include "solve/joindata.h"
#include "solve/repl_pv.h"
#include "solve/replicate.h"
#include "solve/standardize.h"
#include "common/util.h"
#include "exec/exec.h"
#include "exec/sdk_runtime.h"
#include "exec/wservice.h"
#include <cmath>

#include "send/bridge.h"
#include "send/entity_batch.h"

#include "lua.h"
#include "luacode.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>
#include <set>
#include <unordered_map>
#include <utility>
#include <variant>
#include <vector>
#include <unordered_set>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace rbxmsg {
std::vector<uint8_t> buildA1Camera(uint32_t clock, uint32_t ref);
}

namespace rbxclient {

namespace {

constexpr size_t kMaxReplFrame = 16u << 20;

void trimWorkingSet() {
#ifdef _WIN32
    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1),
                             static_cast<SIZE_T>(-1));
#endif
}

bool isHeadlessVisualLeaf(const std::string& cls) {
    static const std::unordered_set<std::string> kVisualLeaves = {
        "Decal", "Texture", "SurfaceAppearance",
        "ParticleEmitter", "Trail", "Beam", "Fire", "Smoke", "Sparkles", "Explosion",
        "PointLight", "SpotLight", "SurfaceLight",
        "Sound", "SoundGroup",
        "Atmosphere", "Clouds", "Sky",
        "BloomEffect", "BlurEffect", "ColorCorrectionEffect",
        "DepthOfFieldEffect", "SunRaysEffect",
        "SpecialMesh", "CharacterMesh", "Shirt", "Pants", "ShirtGraphic",
        "Highlight", "SelectionBox",
    };
    return kVisualLeaves.find(cls) != kVisualLeaves.end();
}

// Collapse an A1 body error to a stable key: drop the byte offset so the same
// grammar gap counts as one entry across a whole session.
std::string a1ReasonKey(const std::string& err) {
    const size_t at = err.find(" at offset ");
    std::string k = at == std::string::npos ? err : err.substr(0, at);
    if (k.size() > 96)
        k.resize(96);
    return k;
}

struct PendingScript {
    uint32_t script_id = 0;
    int64_t anchor = -1;
    std::vector<uint8_t> payload;
    // Key bytes carried by the 0x78 bulk: the owning script's Source hash
    // (16 bytes; older servers sent its trailing 8-byte half). Used to
    // attribute a bulk to its script when the spawn item is not the
    // immediately preceding chain item.
    uint8_t key[16] = {0};
    uint8_t key_len = 0;
    bool have_key = false;
    // Detached-owner retries before falling back to the old detached-run path.
    // Adopt Me's Load gets all its module children over several chains while
    // its own parent record is absent from this replication stream.
    uint16_t defer_count = 0;
};

} // namespace

// Defined below; the Impl needs the same Player/Character lookups the
// accessors use.
static const rbx::Instance* localPlayerInstance(const rbx::Instance* rt);
static const rbx::Instance* localCharacterInstance(const rbx::Instance* rt);
// A Character wrapper can be client-created while the body it contains was
// replicated (its own network id is 0; the BaseParts carry live refs).
static bool has_replicated_identity(const rbx::Instance* inst);

static const rbx::Instance* find_local_player_in(const rbx::Instance* node,
                                                 long long uid,
                                                 const std::string& name,
                                                 bool by_name,
                                                 bool require_replicated = false);

struct LiveRuntime::Impl {
    std::string job;
    long long place_id = 0;
    long long universe_id = 0;
    LogFn log;
    // --exec: user script run once through the executor surface after attach.
    std::string exec_source;
    // Movement intent from boblox.move (see WorldView::move).
    float move_dir[3] = {0, 0, 0};
    // Movement from the local Jolt avatar. It takes precedence over the
    // executor value while a local character is simulated.
    double local_move[3] = {0, 0, 0};
    bool local_move_active = false;
    // The local PlayerControlState the 141-byte A6 frame reads.
    bool control_state_stream = false;
    std::vector<std::pair<std::string, std::string>> exec_scripts;
    const rbx::sdk::Bundle* sdk_bundle = nullptr;
    std::string private_server_code;
    bool sdk_started = false;
    double sdk_wait_age = 0.0;
    rbx::exec::WorldView wv;
    uint32_t srv_clock_ms = 0;
    std::chrono::steady_clock::time_point srv_clock_at{};
    uint16_t player_class = 0;
    // class-name + '\0' + member-name -> live schema property id.  Built on
    // first use so owner CFrame uploads do not rescan 10k schema members.
    mutable std::unordered_map<std::string, uint16_t> property_cache;
    uint16_t player_member_count = 0;
    uint16_t character_prop = 0;
    // Client -> server 0xA1 (InstanceStateSender) pieces, resolved once from
    // the live schema: Player.CameraViewportSize and
    // Humanoid.NetworkHumanoidState are the two members the native carries in
    // its steady state reports (see entity_batch.h).
    uint16_t viewport_member = 0;
    uint8_t viewport_tag = 0;
    // Native 48-byte A1 shape: Player writer slot 11, tag 22 Vector3,
    // payload FLT_MAX. The property is hidden from the public API dump, so
    // it is resolved by the captured slot and tag, not by a name guess.
    uint16_t vec3_class = 0;
    uint16_t vec3_member = 0;
    uint16_t vec3_member_count = 0;
    uint8_t vec3_tag = 0;
    uint16_t humanoid_class = 0;
    uint16_t humanoid_member_count = 0;
    uint16_t humanoid_state_member = 0;
    uint8_t humanoid_state_tag = 0;
    uint32_t a1_next_ms = 0;
    // Newest server-authored 0xA1 timestamp. The client's own A1 header
    // carries its one's complement in the ack slot. Native captures show
    // ack=0xfffe6d3c while the server tick is 0x000192c3; keeping the raw
    // tick there names a state frame the RCC has not acknowledged.
    uint32_t a1_server_tick = 0;
    uint32_t last_a1_tx_tick = 0;
    int a1_pv_logged = 0;
    double last_pv_log_x = 1e9, last_pv_log_y = 1e9, last_pv_log_z = 1e9;
    LiveRuntime* owner = nullptr;
    uint32_t last_remote_player_ref = 0;
    uint64_t last_remote_player_lo = 0;
    bool a1_viewport_sent = false;

    uint32_t nextA1Tick() {
        uint32_t t = rbxclient::batch::net_clock_ms() + 140u;
        if (t <= last_a1_tx_tick)
            t = last_a1_tx_tick + 1u;
        last_a1_tx_tick = t;
        return t;
    }

    uint32_t a1AckField() const {
        return a1_server_tick ? ~a1_server_tick : 0x7fffffffu;
    }

    int findSchemaEventIndex(const char* cls_name, const char* ev_name) const {
        if (!have_schema || !cls_name || !ev_name)
            return -1;
        size_t base = 0;
        for (size_t ci = 0; ci < schema.classes.size(); ++ci) {
            const auto& c = schema.classes[ci];
            if (c.name == cls_name) {
                for (size_t ei = 0; ei < c.events.size(); ++ei) {
                    if (c.events[ei].name == ev_name)
                        return int(base + ei);
                }
            }
            base += c.events.size();
        }
        return -1;
    }

    uint16_t resolveRemoteSchemaEvent(const char* cls_name,
                                      std::initializer_list<const char*> names,
                                      uint16_t fallback) const {
        for (const char* n : names) {
            const int idx = findSchemaEventIndex(cls_name, n);
            if (idx >= 0 && idx <= 0xFFFF)
                return uint16_t(idx);
        }
        return fallback;
    }

    void installWorldView() {
        wv.ctx = this;
        wv.move = [](void* c, float x, float y, float z) {
            Impl* s2 = static_cast<Impl*>(c);
            s2->move_dir[0] = x;
            s2->move_dir[1] = y;
            s2->move_dir[2] = z;
        };
        wv.ref_of = [](void* c, rbx::Instance* inst) -> uint32_t {
            Impl* s2 = static_cast<Impl*>(c);
            if (!s2 || !s2->owner || !inst) return 0;
            uint32_t ref = 0;
            return s2->owner->instance_ref(inst, &ref) ? ref : 0;
        };
        wv.event_index = [](void* c, const char* cls, const char* ev) -> int {
            Impl* s2 = static_cast<Impl*>(c);
            return s2 ? s2->findSchemaEventIndex(cls, ev) : -1;
        };
        wv.member_index = [](void* c, const char* cls, const char* member) -> int {
            Impl* s2 = static_cast<Impl*>(c);
            if (!s2 || !s2->have_schema || !cls || !member) return -1;
            for (const auto& kv : s2->props.member_name) {
                if (kv.second != member) continue;
                auto oc = s2->props.owner_class.find(kv.first);
                if (oc != s2->props.owner_class.end() &&
                    size_t(oc->second) < s2->schema.classes.size() &&
                    s2->schema.classes[size_t(oc->second)].name == cls)
                    return int(kv.first);
            }
            return -1;
        };
        wv.local_humanoid = [](void* c) -> rbx::Instance* {
            Impl* s2 = static_cast<Impl*>(c);
            if (!s2 || !s2->owner) return nullptr;
            rbx::Instance* ch = s2->owner->local_character_instance();
            return ch ? ch->find_first_child_of_class("Humanoid") : nullptr;
        };
        wv.send_pv = [](void* c, rbx::Instance* part, double x, double y, double z) -> bool {
            Impl* s2 = static_cast<Impl*>(c);
            if (!s2 || !s2->owner || !part) return false;
            return s2->owner->send_part_replication_pv(part, x, y, z, true, 0.0, 0.0, 0.0);
        };
        wv.local_owner_id = [](void* c) -> uint64_t {
            Impl* s2 = static_cast<Impl*>(c);
            return (s2 && s2->owner) ? s2->owner->local_network_owner_id() : 0;
        };
        wv.nil_instances = [](void* c, std::vector<rbx::Instance*>* out) {
            Impl* s2 = static_cast<Impl*>(c);
            if (!s2 || !s2->rep || !out) return;
            for (const auto& inst : s2->rep->instances) {
                if (inst && !inst->destroyed() && inst->parent() == nullptr &&
                    inst.get() != s2->rep->root.get())
                    out->push_back(inst.get());
            }
        };
        rbx::exec::set_world_view(&wv);
    }

    static std::string fullPathOf(const rbx::Instance* inst) {
        if (!inst) return "";
        std::vector<std::string> parts;
        for (const rbx::Instance* p = inst; p; p = p->parent())
            parts.push_back(p->name());
        std::string out;
        for (size_t i = parts.size(); i-- > 0;) {
            if (!out.empty()) out.push_back('.');
            out += parts[i];
        }
        return out;
    }

    // Prune unwanted instances from the applied DataModel tree according to
    // Ultra Boost (B.world.drop / B.world.only) or SDK manifest `retain` rules.
    void pruneTreeIfFiltered() {
        if (!rep || !rep->root) return;
        const bool boost_on = rbx::wservice::boost_active();
        const bool sdk_prune = (sdk_bundle && !sdk_bundle->retain_all);
        const bool headless_visual_prune = !gui;
        if (!boost_on && !sdk_prune && !headless_visual_prune) {
            rbx::wservice::note_world_nodes(rep->instances.size());
            return;
        }
        std::vector<rbx::Instance*> to_drop;
        std::vector<rbx::Instance*> stack{rep->root.get()};
        for (size_t i = 0; i < stack.size(); ++i) {
            rbx::Instance* cur = stack[i];
            if (!cur || cur->destroyed()) continue;
            if (cur != rep->root.get()) {
                bool drop = false;
                if (headless_visual_prune && isHeadlessVisualLeaf(cur->class_name()))
                    drop = true;
                if (!drop && (boost_on || sdk_prune)) {
                    const std::string fp = fullPathOf(cur);
                    if (boost_on && rbx::wservice::should_drop_instance(
                                        cur->class_name(), cur->name(), fp))
                        drop = true;
                    if (!drop && sdk_prune &&
                        !rbx::sdk::should_retain(*sdk_bundle, cur->class_name(),
                                                 cur->name(), fp, local_user_name))
                        drop = true;
                }
                if (drop) {
                    to_drop.push_back(cur);
                    continue; // don't walk dropped subtree
                }
            }
            for (const auto& ch : cur->children())
                if (ch) stack.push_back(ch.get());
        }
        uint64_t dropped = 0;
        for (rbx::Instance* inst : to_drop) {
            if (inst && !inst->destroyed() && inst->parent()) {
                inst->reparent(nullptr, nullptr);
                ++dropped;
            }
        }
        if (dropped > 0) {
            rbx::wservice::note_node_dropped(dropped);
            log("world filter: pruned " + std::to_string(dropped) + " node(s)");
            if (env) {
                if (lua_State* L = rbxch::engine::state(*env))
                    lua_gc(L, LUA_GCCOLLECT, 0);
            }
            trimWorkingSet();
        }
        size_t alive = 0;
        for (const auto& inst : rep->instances)
            if (inst && !inst->destroyed() && inst->parent() != nullptr) ++alive;
        rbx::wservice::note_world_nodes(alive);
    }
    bool a1_vec3_sent = false;
    bool a1_humanoid_sent = false;
    bool a1_slots_note = false;
    // Client-only Character used when the RCC never links one. It gives
    // LocalPlayer.Character, Humanoid and a pose to scripts, the viewer and
    // the live 0x83/05 sender; it is never announced upstream. A real
    // replicated Character replaces it through linkCharacter().
    rbx::Instance* fallback_character = nullptr;
    double fallback_age = 0.0;
    bool fallback_timer_started = false;
    std::chrono::steady_clock::time_point fallback_timer_at{};
    std::chrono::steady_clock::time_point last_link_scan{};
    int reqchar_sent = 0;
    double reqchar_accum = 0.0;
    double mem_gc_accum = 0.0;
    bool reqchar_timer_started = false;
    std::chrono::steady_clock::time_point reqchar_timer_at{};
    int source_triples = 0;
    int deletions = 0;
    int ack_items = 0;
    int region_removals = 0;
    int client_batches = 0;

    std::vector<uint8_t> pending;
    std::vector<std::vector<uint8_t>> pre_schema_batches;
    // 0x83 chains that arrive before the snapshot world exists. The RCC sends
    // the local-player spawn chain (subtype 0x02) *before* the record batches
    // (RX ord 6 on 189707), so dropping it leaves the world without a Player.
    // Replay them once finalizeSnapshot has built the tree.
    std::vector<std::vector<uint8_t>> pre_apply_chains;

    JoinSchema schema;
    PropTagTable props;
    // Per-entity attribute schema announced by 0xA1. Values can arrive in a
    // later record than their schema, so this store outlives one frame.
    A1AttributeSchemas a1_attr_schemas;
    bool have_schema = false;

    std::vector<JoinRecord> snapshot_records;
    std::unique_ptr<ApplyReport> rep;
    bool snapshot_applied = false;
    // Some RCCs send the 0x84 marker *before* the snapshot batches, so the
    // marker itself cannot be the build trigger (place 142823291, 2026-10-29:
    // marker at ord 5, then 14 batches, no world). A quiet period after the
    // last batch is the signal that survives both orderings.
    std::chrono::steady_clock::time_point last_batch{};
    bool snapshot_batch_seen = false;

    std::FILE* chan1_dump = nullptr; // RBX_DUMP_CHAN1 (offline captures)
    rbxch::engine::Environment* env = nullptr;
    StreamStats sst;
    std::vector<PendingScript> scripts;
    // Scripts whose owner is not in the DataModel tree yet (parent record not
    // applied). LocalScripts must never run detached: a detached Adopt Me
    // Load has no AwaitPersistentModels child and aborts at line 16.
    std::vector<PendingScript> deferred_scripts;
    // Authenticated account, from the join script. Players.LocalPlayer and
    // its PlayerGui exist from join in the native client; replication may
    // never send a Player record for us (live MM2: none in 40 s), so the
    // client creates the placeholder itself once this is known.
    long long local_user = 0;
    std::string local_user_name;
    std::string local_user_display;
    bool local_player_created = false;
    // --no-scripts: keep parsing + the instance world, skip Luau execution.
    bool run_scripts = true;
    // --gui: install PlayerGui/CurrentCamera for replicated scripts.
    bool gui = true;

    int messages = 0;
    int snapshot_batches = 0;
    int shared_batches = 0;
    int shared_strings_seen = 0;
    int netasset_batches = 0;
    int netasset_entries = 0;
    int unknown_batch_flags = 0;
    int unhandled_ids = 0;
    // Full inbound census: every app id and every 0x83 subtype the server sent,
    // so "did we parse everything" is a number instead of an impression.
    std::map<int, int> app_ids;
    std::map<int, int> sub_ids;
    std::map<int, int> unknown_ids;
    std::map<int, int> unknown_flags;
    std::map<int, int> stop_types; // chain item type where a walk pinned
    std::map<int, int> transport_ids; // RakNet-level ids also seen by the sink
    // Latest shared-string values by 16-byte content key (tag 47 Source hashes
    // resolve ModuleScript bytecode blobs through this table).
    std::map<std::string, std::vector<uint8_t>> dynamic_shared;
    std::set<const rbx::Instance*> registered_modules;
    std::set<const rbx::Instance*> started_scripts;
    int live_msgs = 0;
    int chain_probe = 0;
    int live_failures = 0;
    int live_stops = 0;
    int regions = 0;
    int a1_messages = 0;
    int a1_records = 0;
    int a1_applied_records = 0;
    int a1_props = 0;
    int a1_body_fail = 0;
    // Records applied from a decodable prefix: the members are exact, but the
    // record also carried bytes this grammar does not model (attribute list,
    // replication-only member slots).
    int a1_partial_records = 0;
    // Refs whose server state was applied and not yet acked (0x83/0a).
    std::vector<uint32_t> applied_refs;
    size_t applied_head = 0;
    int a1_body_logged = 0;
    int a1_tail_logged = 0;
    std::set<int> a1_tail_seen;
    std::set<std::string> a1_body_seen;
    // Every A1 body-parse failure by normalized reason, so a long run gives a
    // complete census of the grammar gaps instead of the first 12 lines.
    std::map<std::string, int> a1_fail_reasons;
    int instance_pair_messages = 0;
    int instance_pair_records = 0;
    int chat_messages = 0;
    std::map<int, int> a1_first_class;
    int scripts_run = 0;
    int scripts_failed = 0;
    int scripts_skipped = 0;
    int modules_loaded = 0; // replicated ModuleScript chunks registered
    // RBX_EXEC_FILE: one diagnostic chunk after the world is live (used by
    // remote/movement parity runs; no effect when unset).
    bool debug_exec_done = false;
    std::set<const rbx::Instance*> known_players;
    std::map<const rbx::Instance*, const rbx::Instance*> known_characters;
    // Roster as replication last showed it (UserId -> Name). The RCC removes a
    // Player from everyone else's view without telling that client, so a diff
    // here is the only way the session can report a leave it actually saw.
    std::map<int64_t, std::string> roster;

    // Join watchdog. The RCC answers a placed join with 0x97 (schema + join
    // data) and then streams the snapshot batches. A session where 0x97 lands
    // but the record batches never follow is a failed join (measured on Adopt
    // Me: roughly one join in three), and it never heals on its own. The
    // caller uses these marks to drop the session and redo the handshake
    // instead of waiting for a world that will never arrive.
    bool join_data_seen = false;
    std::chrono::steady_clock::time_point join_data_at{};
    std::chrono::steady_clock::time_point last_progress{};
    bool world_progress_ = false;

    static long long ms_since(std::chrono::steady_clock::time_point t) {
        if (t.time_since_epoch().count() == 0) return -1;
        return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now() - t)
            .count();
    }

    void noteProgress() {
        last_progress = std::chrono::steady_clock::now();
        world_progress_ = true;
    }

    bool failed = false;
    std::string error;
    std::map<int, int> types;

    Impl(std::string job_id, LogFn fn) : job(std::move(job_id)), log(std::move(fn)) {}

    ~Impl() {
        // The Engine environment owns every instance pushed into it. Drop our
        // own Refs first so engine::destroy's force-delete cannot be followed
        // by a second release from ApplyReport/root.
        scripts.clear();
        snapshot_records.clear();
        rep.reset();
        if (chan1_dump) {
            std::fclose(chan1_dump);
            chan1_dump = nullptr;
        }
        if (env) {
            if (lua_State* L = rbxch::engine::state(*env)) {
                rbx::clear_remote_invokes(L);
                rbx::sdk::clear_session_hooks(L);
            }
            rbxch::engine::destroy(env);
            env = nullptr;
        }
        rbx::set_remote_event_ids(0x11bb, 0x11bb, 0x1200);
        rbx::set_remote_local_player(0);
    }

    void fail(const std::string& why) {
        failed = true;
        error = why;
        log("ERROR " + why);
    }

    void feed(const uint8_t* data, size_t len) {
        if (failed || !len)
            return;
        pending.insert(pending.end(), data, data + len);
        size_t off = 0;
        while (off < pending.size()) {
            uint64_t ln = 0;
            const size_t k = rbx::compactVarintDecode(pending.data() + off,
                                                      pending.size() - off, &ln);
            if (k == 0)
                break; // incomplete compact varint: wait for more bytes
            if (ln == 0 || ln > kMaxReplFrame) {
                fail("frame length " + std::to_string(ln) +
                     " out of range at offset " + std::to_string(off));
                break;
            }
            if (off + k + ln > pending.size())
                break; // incomplete body: wait
            handle(pending.data() + off + k, size_t(ln));
            off += k + size_t(ln);
        }
        if (off)
            pending.erase(pending.begin(), pending.begin() + std::ptrdiff_t(off));
    }

    void feedMessage(const uint8_t* msg, size_t len) {
        if (failed || !len)
            return;
        std::vector<uint8_t> framed;
        framed.reserve(len + 8);
        rbx::compactVarint(framed, len);
        framed.insert(framed.end(), msg, msg + len);
        // RBX_DUMP_CHAN1=<file>: the whole inbound app stream, exactly the
        // length-framed form tools/repl_coverage.cpp and repl_toolkit read.
        // Offline parity work needs the chain bytes that produced a stop.
        if (const char* path = std::getenv("RBX_DUMP_CHAN1")) {
            if (!chan1_dump) {
                chan1_dump = std::fopen(path, "wb");
            }
            if (chan1_dump) {
                std::fwrite(framed.data(), 1, framed.size(), chan1_dump);
                std::fflush(chan1_dump);
            }
        }
        feed(framed.data(), framed.size());
    }

    void handle(const uint8_t* body, size_t len) {
        if (!len)
            return;
        std::vector<uint8_t> hooked_buf;
        if (sdk_bundle && env) {
            if (lua_State* L = rbxch::engine::state(*env)) {
                if (!rbx::sdk::dispatch_receive_hooks(L, body, len, &hooked_buf))
                    return; // suppressed by api.raknet receive hook
                if (!hooked_buf.empty()) {
                    body = hooked_buf.data();
                    len = hooked_buf.size();
                }
            }
        }
        ++messages;
        const uint8_t id = body[0];
        ++types[int(id)];
        ++app_ids[int(id)];
        // RBX_DUMP_APP=<dir>: first sighting of every app id, raw body. The
        // replication/state streams already have dedicated dumps; this is the
        // capture surface for ids that otherwise exist only in the census.
        if (const char* dir = std::getenv("RBX_DUMP_APP")) {
            static std::map<int, bool> dumped;
            if (id != 0x83 && id != 0x97 && id != 0xA1 && !dumped[int(id)]) {
                dumped[int(id)] = true;
                char path[1024];
                std::snprintf(path, sizeof path, "%s/app_%02x_%zu.bin", dir,
                              unsigned(id), len);
                if (FILE* f = std::fopen(path, "wb")) {
                    std::fwrite(body, 1, len, f);
                    std::fclose(f);
                }
            }
        }
        switch (id) {
        case 0x97:
            onJoinData(body, len);
            break;
        case 0x84:
            finalizeSnapshot();
            break;
        case 0x83:
            onChain(body, len);
            break;
        case 0x86:
            onInstancePairs(body, len);
            break;
        case 0x87:
        case 0x88:
        case 0x8B:
        case 0x8C:
            onChat(body, len);
            break;
        case 0x81:
            onPeer(body, len);
            break;
        case 0x8D:
            onRegion(body, len);
            break;
        case 0x93:
            onNetworkSettings(body, len);
            break;
        case 0xA1:
            onState(body, len);
            break;
        default:
            // The sink forwards every app payload, including the RakNet-level
            // ones this parser has no business decoding: 0x00/0x03 keepalive
            // pings and their echoes, 0x10 handshake accept, 0x51..0x56 clock
            // sync, 0x93 network settings, 0x9B challenge. Those are decoded
            // and answered by the transport (raknet.cpp), so count them apart
            // from a genuinely unknown id.
            if (id == 0x00 || id == 0x03 || id == 0x10 ||
                (id >= 0x51 && id <= 0x56) || id == 0x93 || id == 0x9B) {
                ++transport_ids[int(id)];
                break;
            }
            // Anything else is counted and named on first sight instead of
            // vanishing: a silent default is exactly how "we parse
            // everything" turns out to be false.
            ++unhandled_ids;
            if (++unknown_ids[int(id)] == 1 && log && unhandled_ids <= 8) {
                char b[96];
                snprintf(b, sizeof b, "unhandled app id 0x%02x (len=%zu, %zuB)",
                         unsigned(id), len, size_t(len));
                log(b);
            }
            break;
        }
    }

    // 0x86 server->client instance-pair stream. The wire structure is pinned
    // (version 0x01, N*11B records); the pair's semantics are still unassigned.
    // RBX_PAIR_CLASSES=1 is a one-run diagnostic that prints the DataModel
    // classes behind both refs so a later capture can name the relationship.
    void onInstancePairs(const uint8_t* body, size_t len) {
        std::vector<raknet::AppInstancePair> pairs;
        std::string err;
        if (!raknet::parseAppInstancePairs(body, len, &pairs, &err)) {
            ++live_failures;
            if (log) log("0x86 parse failed: " + err);
            return;
        }
        ++instance_pair_messages;
        instance_pair_records += int(pairs.size());
        if (!std::getenv("RBX_PAIR_CLASSES") || !log || !rep)
            return;
        static int shown = 0;
        for (const auto& p : pairs) {
            if (shown >= 16) break;
            auto describe = [&](uint32_t id) {
                auto it = rep->by_id.find(id);
                if (it == rep->by_id.end() || it->second < 0 ||
                    size_t(it->second) >= rep->instances.size())
                    return std::to_string(id) + ":?";
                const auto& inst = rep->instances[size_t(it->second)];
                if (!inst) return std::to_string(id) + ":null";
                return std::to_string(id) + ":" + inst->class_name() + ":" +
                       inst->name();
            };
            if (log)
                log("0x86 pair " + describe(p.ref_a) + " -> " +
                    describe(p.ref_b) + " state=" + std::to_string(p.state) +
                    " flag=" + std::to_string(p.flag));
            ++shown;
        }
    }

    void onChat(const uint8_t* body, size_t len) {
        raknet::AppChat chat;
        std::string err;
        if (!raknet::parseAppChat(body, len, &chat, &err)) {
            ++live_failures;
            if (log) log("0x87/88/8b/8c chat parse failed: " + err);
            return;
        }
        ++chat_messages;
        if (!log)
            return;
        char kind[8];
        std::snprintf(kind, sizeof kind, "0x%02x", unsigned(chat.id));
        std::string s = "chat " + std::string(kind);
        if (chat.has_sender) {
            s += " sender=" + std::to_string(chat.sender_low) + ":" +
                 std::to_string(chat.sender_high);
        }
        if (chat.has_target) {
            s += " target=" + std::to_string(chat.target_low) + ":" +
                 std::to_string(chat.target_high);
        }
        if (chat.has_flag0)
            s += " flag0=" + std::to_string(chat.flag0 ? 1 : 0);
        if (chat.has_flag1)
            s += " flag1=" + std::to_string(chat.flag1 ? 1 : 0);
        s += " text=" + chat.message;
        log(s);
    }

    // 0xA1 server->client client-state stream: see parseAppStateHeader.
    // The envelope and the first record's ref/class are decoded here; the
    // class-specific payload (Tool attributes, Humanoid/Animator state) is
    // still being mapped, so it is carried opaque rather than guessed.
    void onState(const uint8_t* body, size_t len) {
        // RBX_DUMP_A1=<dir>: keep every state frame raw (id byte first), so a
        // record grammar can be solved offline against a real stream instead
        // of the handful of bodies a live log shows.
        if (const char* dir = std::getenv("RBX_DUMP_A1")) {
            static int dumped = 0;
            if (dumped < 2000) {
                char path[1024];
                std::snprintf(path, sizeof path, "%s/a1_%05d.bin", dir, dumped++);
                if (std::FILE* fp = std::fopen(path, "wb")) {
                    std::fwrite(body, 1, len, fp);
                    std::fclose(fp);
                }
            }
        }
        AppStateFrame f;
        std::string err;
        if (!parseAppStateFrame(body, len, schema, &f, &err,
                                &a1_attr_schemas)) {
            ++live_failures;
            if (const char* dir = std::getenv("RBX_DUMP_A1FAIL")) {
                static int dumped = 0;
                char path[1024];
                std::snprintf(path, sizeof path, "%s/a1fail_%05d.bin", dir,
                              dumped++);
                if (std::FILE* fp = std::fopen(path, "wb")) {
                    std::fwrite(body, 1, len, fp);
                    std::fclose(fp);
                }
            }
            if (log) log("0xA1 state: " + err);
            return;
        }
        ++a1_messages;
        a1_records += int(f.records.size());
        if (!have_schema || f.records.empty())
            return;
        for (const AppStateRecord& r : f.records) {
            if (r.id && r.cls < schema.classes.size())
                ++a1_first_class[int(r.cls)];
            // RBX_NO_A1_APPLY=1 keeps the state stream parsed but unapplied; it
            // is the A/B switch for "does the state really move the world?".
            static const bool apply_a1 = !std::getenv("RBX_NO_A1_APPLY");
            if (!apply_a1 || !r.id || r.id == 0xFFFFFFFFu || !rep)
                continue;
            // Apply the record's member values exactly like a 0x03 property
            // update: the mask + schema member list is the wire's own state
            // grammar, so the world advances without a per-class decoder.
            const size_t body_len =
                r.data.size() >= 2
                    ? size_t(r.data[0]) | (size_t(r.data[1]) << 8)
                    : 0;
            if (r.data.size() < 2 || 2 + body_len > r.data.size()) {
                ++a1_body_fail;
                continue;
            }
            std::vector<JoinProp> props;
            std::vector<A1AttributeUpdate> attrs;
            std::string berr;
            std::vector<uint8_t> tail;
            bool partial = false;
            const bool tail_wanted = std::getenv("RBX_A1_TAIL") != nullptr;
            if (!parseAppStateBody(r.data.data() + 2, body_len, schema, r,
                                   &props, &berr,
                                   tail_wanted ? &tail : nullptr, &partial,
                                   &attrs, &a1_attr_schemas,
                                   r.data.size() - 2, nullptr,
                                   r.guard.data(), r.guard.size())) {
                ++a1_body_fail;
                ++a1_fail_reasons[a1ReasonKey(berr)];
                // RBX_DUMP_A1FAIL also keeps the first frame whose *record*
                // failed to decode: the framing parsed, so the frame is the
                // ground truth for a body grammar gap.
                if (const char* dir = std::getenv("RBX_DUMP_A1FAIL")) {
                    static int dumped = 0;
                    if (dumped++ == 0) {
                        char path[1024];
                        std::snprintf(path, sizeof path, "%s/a1body_%05zu.bin",
                                      dir, body_len);
                        if (std::FILE* fp = std::fopen(path, "wb")) {
                            std::fwrite(r.data.data(), 1, r.data.size(), fp);
                            std::fclose(fp);
                        }
                    }
                }
                if (tail_wanted && !tail.empty() && a1_tail_logged < 40) {
                    ++a1_tail_logged;
                    static const char* hx = "0123456789abcdef";
                    std::string h;
                    for (uint8_t b : tail) {
                        h.push_back(hx[b >> 4]);
                        h.push_back(hx[b & 15]);
                    }
                    const SchemaClass& tc = schema.classes[r.cls];
                    std::string sel;
                    for (size_t bi = 0; bi < r.member_count &&
                                       bi < tc.members.size(); ++bi) {
                        if (bi / 64 < r.mask_words.size() &&
                            (r.mask_words[bi / 64] >> (bi % 64)) & 1)
                            sel += (sel.empty() ? "" : " ") + tc.members[bi].name;
                    }
                    log("0xA1 tail " + tc.name + " " +
                        std::to_string(tail.size()) + "B body=" +
                        std::to_string(body_len) + " " + h + " sel=" + sel);
                }
                // One line per distinct shape: the census is what tells a
                // grammar gap from a class with a known tail (Tool).
                if (log && a1_body_logged < 12 &&
                    a1_body_seen.insert(berr).second) {
                    ++a1_body_logged;
                    log("0xA1 body: " + berr);
                }
                continue;
            }
            if (partial)
                ++a1_partial_records;
            ++a1_applied_records;
            for (const JoinProp& p : props) {
                if (applyStreamProp(*rep, schema, r.id, r.cls, p, sst))
                    ++a1_props;
            }
            for (const A1AttributeUpdate& a : attrs)
                applyStreamAttribute(*rep, r.id, a, sst);
            if (!rep->attr_signals.empty()) {
                lua_State* L = env ? rbxch::engine::state(*env) : nullptr;
                if (L) {
                    for (const AttrSignal& s : rep->attr_signals) {
                        if (s.instance)
                            s.instance->attr_changed_signal(s.name)->fire(L);
                    }
                }
                rep->attr_signals.clear();
            }
            // Queue the instance for a 0x83/0a ack: the ack's meaning is
            // "applied your update for this ref", so it names what the server
            // just sent. Bounded and deduped against the tail so a burst
            // cannot grow it without limit.
            if (applied_refs.size() < 512 &&
                (applied_refs.empty() || applied_refs.back() != r.id))
                applied_refs.push_back(r.id);
        }
        a1_server_tick = f.header.tick;
        if (a1_messages <= 3 && log) {
            const AppStateRecord& r = f.records.front();
            char b[192];
            std::snprintf(b, sizeof b,
                          "0xA1 state tick=%u records=%u ack=%u flags=%u "
                          "first=%s mask=%016llx",
                          unsigned(f.header.tick),
                          unsigned(f.header.records), unsigned(f.header.ack),
                          unsigned(f.header.flags),
                          r.cls < schema.classes.size()
                              ? schema.classes[r.cls].name.c_str()
                              : "?",
                          static_cast<unsigned long long>(r.mask));
            log(b);
        }
    }

    void onNetworkSettings(const uint8_t* body, size_t len) {
        raknet::NetworkSettings s;
        std::string err;
        if (!raknet::parseNetworkSettings(body, len, &s, &err)) {
            ++live_failures;
            if (log) log("0x93 parse failed: " + err);
            return;
        }
        if (log)
            log("0x93 network settings: flags=" + std::to_string(s.flags) +
                " entries=" + std::to_string(s.settings.size()));
    }

    void onJoinData(const uint8_t* body, size_t len) {
        // The schema is the only join-data section this client builds from; a
        // 0x97 that fails to parse still means the RCC answered the join, so
        // the watchdog must see it.
        join_data_seen = true;
        join_data_at = std::chrono::steady_clock::now();
        std::vector<uint8_t> inner;
        std::string err;
        if (!parseJoinOuter(body, len, inner, &err)) {
            ++live_failures;
            log("0x97 outer failed: " + err);
            return;
        }
        JoinSchema fresh;
        if (!parseJoinSchema(inner.data(), inner.size(), fresh, &err)) {
            ++live_failures;
            log("0x97 schema failed: " + err);
            return;
        }
        schema = std::move(fresh);
        a1_attr_schemas.clear();
        props = propTagsForSchema(schema);
        // RBX_DUMP_SCHEMA=<file>: write the live class/member table and the
        // prop-id -> (class, member, tag) map. Offline decoders need this to
        // resolve ids seen in streams that carry only the numeric ids (0xA1),
        // and it is the only copy of a session's schema otherwise.
        if (const char* path = std::getenv("RBX_DUMP_SCHEMA")) {
            if (FILE* f = std::fopen(path, "w")) {
                std::fprintf(f, "classes %zu props %zu\n",
                             schema.classes.size(), props.tag.size());
                for (size_t ci = 0; ci < schema.classes.size(); ++ci) {
                    const auto& c = schema.classes[ci];
                    std::fprintf(f, "class %zu %s members %zu\n", ci,
                                 c.name.c_str(), c.members.size());
                    for (size_t mi = 0; mi < c.members.size(); ++mi)
                        std::fprintf(f, "  m %zu %s tag %u\n", mi,
                                     c.members[mi].name.c_str(),
                                     unsigned(c.members[mi].tag));
                    // The 0xA1 mask selects into the writer's per-class slot
                    // list, not into `members`: slot i is a *global member id*
                    // (see replicate.h). Without this table an offline decoder
                    // names the wrong member and reads the wrong width, which
                    // is indistinguishable from a real grammar gap.
                    if (ci < schema.slots.size()) {
                        const std::vector<uint32_t>& sl = schema.slots[ci];
                        for (size_t si = 0; si < sl.size(); ++si)
                            std::fprintf(f, "  s %zu %u\n", si,
                                         unsigned(sl[si]));
                    }
                }
                for (const auto& kv : props.tag) {
                    const auto oc = props.owner_class.find(kv.first);
                    const auto mn = props.member_name.find(kv.first);
                    std::fprintf(f, "prop %u tag %u class %s member %s\n",
                                 unsigned(kv.first), unsigned(kv.second),
                                 oc != props.owner_class.end() &&
                                         oc->second < schema.classes.size()
                                     ? schema.classes[oc->second].name.c_str()
                                     : "?",
                                 mn != props.member_name.end()
                                     ? mn->second.c_str()
                                     : "?");
                }
                std::fclose(f);
                log("schema dumped to " + std::string(path));
            }
        }
        have_schema = true;
        size_t slot_classes = 0;
        for (const auto& sl : schema.slots)
            if (!sl.empty()) ++slot_classes;
        log("join schema classes=" + std::to_string(schema.classes.size()) +
            " members=" + std::to_string(props.tag.size()) +
            " shared=" + std::to_string(schema.shared.size()) +
            " slot_classes=" + std::to_string(slot_classes));
        if (!pre_schema_batches.empty()) {
            std::vector<std::vector<uint8_t>> queued;
            queued.swap(pre_schema_batches);
            for (const auto& b : queued)
                onChain(b.data(), b.size());
        }
    }

    void onPeer(const uint8_t* body, size_t len) {
        PeerInit p;
        std::string err;
        if (!parsePeerInit(body, len, p, &err)) {
            log("0x81 parse failed: " + err);
            return;
        }
        log("peer assigned=" + std::to_string(p.peer));
    }

    void onRegion(const uint8_t* body, size_t len) {
        RegionChunk r;
        std::string err;
        if (!parseRegionChunk(body, len, r, &err)) {
            log("0x8D parse failed: " + err);
            return;
        }
        ++regions;
        if (regions <= 5 || regions % 100 == 0)
            log("terrain chunk #" + std::to_string(regions) + " " +
                std::to_string(r.inner.size()) + "B");
    }

    void onChain(const uint8_t* body, size_t len) {
        // The RCC's 0x83/05 heartbeat carries its millisecond clock; 0x83/0a
        // ownership claims must use that domain, not ours.
        if (len >= 7 && body[1] == 0x05 && body[2] == 0x10) {
            srv_clock_ms = uint32_t(body[3]) | (uint32_t(body[4]) << 8) |
                           (uint32_t(body[5]) << 16) | (uint32_t(body[6]) << 24);
            srv_clock_at = std::chrono::steady_clock::now();
        }
        if (len < 2)
            return;
        ++sub_ids[int(body[1])];
        if (!have_schema) {
            if (pre_schema_batches.size() < 4096)
                pre_schema_batches.emplace_back(body, body + len);
            return;
        }
        if (body[1] == 0x16) {
            onBatch(body, len);
        } else {
            // Subtype census: a snapshot that is not 0x16 batches (place
            // 189707 sends large plain chains) currently has no path into the
            // world builder, so name what arrived instead of dropping it.
            if (chain_probe < 5 && log) {
                ++chain_probe;
                char b[64];
                snprintf(b, sizeof b, "0x83 chain sub=0x%02x len=%zu",
                         body[1], len);
                log(b);
            }
            onLiveChain(body, len);
        }
    }

    void onBatch(const uint8_t* body, size_t len) {
        std::vector<uint8_t> inner;
        std::string err;
        if (!parseDeltaBatch(body, len, inner, &err)) {
            ++live_failures;
            log("0x16 batch failed: " + err);
            return;
        }
        const uint8_t flags = len > 2 ? body[2] : 0;
        if (flags == 1) {
            std::vector<SharedString> ss;
            if (!parseSharedStrings(inner.data(), inner.size(), ss, &err)) {
                ++live_failures;
                log("shared-string batch failed: " + err);
                return;
            }
            ++shared_batches;
            shared_strings_seen += int(ss.size());
            // Shared strings are the snapshot's first section; a stream that
            // stops here never reaches the record batches, so this counts as
            // join progress for the stall watchdog.
            noteProgress();
            if (!snapshot_applied && snapshot_batch_seen)
                last_batch = std::chrono::steady_clock::now();
            // (tag 49 reads schema.shared[idx]); entries here carry a 16-byte
            // content key, not an index, so they can be recorded but not
            // substituted into that table without the key order. Keep the
            // newest values keyed by their hash for diagnostics only.
            for (const SharedString& s : ss) {
                if (dynamic_shared.size() < 32768)
                    dynamic_shared.emplace(std::string(s.key, s.key + 16),
                                           s.value);
            }
            if (snapshot_applied)
                registerModulesFromSharedStrings();
            return;
        }
        if (flags == 5) {
            // NetAsset batch (sub_348C62C): id + payload per entry, no count
            // and no terminator. The factory creates by schema, so the payload
            // is opaque here; parse it anyway so the batch is accounted for
            // and a malformed one fails loudly instead of being assumed empty.
            std::vector<NetAssetEntry> na;
            if (!parseNetAssetBatch(inner.data(), inner.size(), na, &err)) {
                ++live_failures;
                log("netasset batch failed: " + err);
                return;
            }
            ++netasset_batches;
            netasset_entries += int(na.size());
            noteProgress();
            if (!snapshot_applied && snapshot_batch_seen)
                last_batch = std::chrono::steady_clock::now();
            if (netasset_batches <= 3) {
                size_t bytes = 0;
                for (const NetAssetEntry& e : na) bytes += e.payload.size();
                log("netasset batch #" + std::to_string(netasset_batches) +
                    " entries=" + std::to_string(na.size()) + " payload=" +
                    std::to_string(bytes) + "B");
            }
            return;
        }
        // The kind byte is not a closed set: live sessions have been seen with
        // 0x02/0x03/0x04 as well, and those inners parse cleanly as ordinary
        // records (a records batch was never gated on it before). Try the
        // record grammar first for anything that is not shared-strings/NetAsset
        // and only report a genuinely unparseable kind.
        if (flags != 0 && flags != 2 && flags != 3 && flags != 4) {
            ++unknown_batch_flags;
            if (++unknown_flags[int(flags)] == 1 && log) {
                char b[96];
                snprintf(b, sizeof b,
                         "unknown 0x83/16 batch kind 0x%02x (%zuB inner)",
                         unsigned(flags), inner.size());
                log(b);
            }
        }
        if (inner.empty())
            return;
        std::vector<JoinRecord> recs;
        if (!parseJoinRecords(inner.data(), inner.size(), schema, recs, &err)) {
            ++live_failures;
            log("0x16 records failed: " + err);
            // Decompressed batch kept for offline replay: a record grammar gap
            // is only fixable from the exact bytes (RBX_DUMP_FAIL dir).
            if (const char* dir = std::getenv("RBX_DUMP_FAIL")) {
                char path[1024];
                std::snprintf(path, sizeof path, "%s/batch_%d_%zu.bin", dir,
                              live_failures, inner.size());
                if (FILE* f = std::fopen(path, "wb")) {
                    std::fwrite(inner.data(), 1, inner.size(), f);
                    std::fclose(f);
                }
            }
            return;
        }
        if (!snapshot_applied) {
            ++snapshot_batches;
            snapshot_batch_seen = true;
            last_batch = std::chrono::steady_clock::now();
            noteProgress();
            snapshot_records.insert(snapshot_records.end(),
                                    std::make_move_iterator(recs.begin()),
                                    std::make_move_iterator(recs.end()));
            if (snapshot_batches <= 3)
                log("snapshot batch #" + std::to_string(snapshot_batches) +
                    " records=" + std::to_string(recs.size()) +
                    " total=" + std::to_string(snapshot_records.size()));
            return;
        }
        for (const JoinRecord& r : recs) {
            applyStreamRecord(*rep, schema, r.id, r.cls, r.props, r.parent, sst);
            ++sst.entries_applied;
        }
        registerModulesFromSharedStrings();
    }

    void onLiveChain(const uint8_t* body, size_t len) {
        if (!snapshot_applied) {
            // A live item before the 0x84 marker is the practical end of the
            // snapshot (some servers omit the marker on rejoin). Build now and
            // process this chain against the resulting world. If there is no
            // snapshot yet, keep the chain: the Player/Character spawn chain
            // arrives before the record batches.
            finalizeSnapshot();
            if (!snapshot_applied) {
                if (pre_apply_chains.size() < 256)
                    pre_apply_chains.emplace_back(body, body + len);
                return;
            }
        }
        Walk83 w;
        std::string err;
        if (!walk83ItemsEx(body, len, schema, &props, w, &err)) {
            ++live_failures;
            if (live_failures <= 8)
                log("0x83 walk failed: " + err);
            // RBX_DUMP_FAIL=<dir>: keep the exact body that broke the walk so
            // the grammar gap can be replayed offline (same contract as
            // RBX_DUMP_STOP).
            if (const char* dir = std::getenv("RBX_DUMP_FAIL")) {
                char path[1024];
                std::snprintf(path, sizeof path, "%s/fail_%d_%zu.bin", dir,
                              live_failures, len);
                if (FILE* f = std::fopen(path, "wb")) {
                    std::fwrite(body, 1, len, f);
                    std::fclose(f);
                }
            }
            return;
        }
        if (!w.complete) {
            ++live_stops;
            ++stop_types[int(w.stop_type)];
            if (live_stops <= 4 && log) {
                char b[96];
                snprintf(b, sizeof b,
                         "0x83 walk stopped at type 0x%02x (off %zu of %zu)",
                         unsigned(w.stop_type), w.stop_off, len);
                // Bytes from the pin onward: the item type plus enough body to
                // reverse the missing grammar without a new live capture.
                std::string tail;
                static const char* kHex = "0123456789abcdef";
                const size_t from = w.stop_off < len ? w.stop_off : len;
                for (size_t k = from; k < len && k < from + 32; ++k) {
                    tail.push_back(kHex[body[k] >> 4]);
                    tail.push_back(kHex[body[k] & 15]);
                }
                std::string spans;
                const size_t first = w.spans.size() > 8 ? w.spans.size() - 8 : 0;
                for (size_t k = first; k < w.spans.size(); ++k) {
                    char sb[48];
                    snprintf(sb, sizeof sb, "%s%zu:0x%02x-%zu",
                             spans.empty() ? "" : ",", w.spans[k].off,
                             unsigned(w.spans[k].type), w.spans[k].end);
                    spans += sb;
                }
                log(std::string(b) + " bytes=" + tail + " items=" + spans);
            }
            if (const char* dir = std::getenv("RBX_DUMP_STOP")) {
                char path[1024];
                snprintf(path, sizeof path, "%s/stop_%d_%zu.bin", dir,
                         live_stops, len);
                if (FILE* f = std::fopen(path, "wb")) {
                    std::fwrite(body, 1, len, f);
                    std::fclose(f);
                }
            }
        }
        ++live_msgs;
        noteProgress();
        uint32_t last_spawn = 0;
        bool have_last_spawn = false;
        // Scripts wait for the whole chain to be applied. The native starts a
        // script after the replication step that delivered it, so siblings
        // spawned later in the same message exist by the first line (live MM2:
        // a streamed Model runs `script.Parent.EyeLeft` on spawn, which failed
        // when the script ran mid-chain before EyeLeft was applied).
        std::vector<PendingScript> chain_scripts;
        applyItems(w.items, chain_scripts, last_spawn, have_last_spawn);
        registerModulesFromSharedStrings();
        for (const PendingScript& ps : chain_scripts)
            runScript(ps, true);
        if (snapshot_applied) {
            retry_deferred_scripts();
            syncPlayers();
        }
    }

    // Delete-instance: the RCC destroys maps, characters and props this way.
    // The local Player is client-owned; replication may move it, but it must
    // never destroy the instance that owns this session's A6 wire ref and
    // ControlState.
    void removeEntity(uint32_t entity) {
        if (!rep || entity == 0xffffffffu)
            return;
        auto dit = rep->by_id.find(entity);
        if (dit == rep->by_id.end() || dit->second < 0)
            return;
        rbx::Instance* dead = rep->instances[size_t(dit->second)].get();
        if (dead) {
            bool is_local = false;
            if (dead->is_a("Player")) {
                rbx::Variant uid;
                if (dead->get_prop("UserId", uid)) {
                    const auto* id = std::get_if<int64_t>(&uid);
                    is_local = id && *id == local_user;
                }
                if (!is_local && !local_user_name.empty() &&
                    dead->name() == local_user_name)
                    is_local = true;
            }
            if (is_local)
                return;
            clear_links_to_deleted(dead);
            dead->reparent(nullptr, nullptr);
        }
        rep->instances[size_t(dit->second)] = nullptr;
        rep->by_id[entity] = -1;
        ++deletions;
    }

    // Apply one chain's items in order. 0x1c is the native client's
    // event/physics/ack stream (its 40 complete captures contain no create,
    // parent or destroy item), so a decoded inner chain is applied with the
    // same rules as top-level items; an undecodable client-event body stays
    // raw. 0x0e removes the instances named by every region record (the region
    // itself has no local streaming state in this runtime).
    void applyItems(const std::vector<ChainItem>& items,
                    std::vector<PendingScript>& chain_scripts,
                    uint32_t& last_spawn, bool& have_last_spawn) {
        for (const ChainItem& it : items) {
            switch (it.type) {
            case 0x01:
                removeEntity(it.ref01.entity);
                break;
            case 0x02:
                applyStreamRecord(*rep, schema, it.spawn.id, it.spawn.cls,
                                  mergeProps(it.spawn.props_a, it.spawn.props_b),
                                  it.spawn.parent, sst);
                last_spawn = it.spawn.id;
                have_last_spawn = it.spawn.lo != 0;
                break;
            case 0x03:
                applyTriple(it.prop03);
                break;
            case 0x07:
                logStreamEvent(schema, it.event, sst);
                if (env) {
                    bool muted = false;
                    if (rbx::wservice::boost_active()) {
                        auto eit = rep->by_id.find(it.event.entity);
                        if (eit != rep->by_id.end() && eit->second >= 0) {
                            rbx::Instance* rinst = rep->instances[size_t(eit->second)].get();
                            if (rinst && (rinst->is_a("RemoteEvent") ||
                                          rinst->is_a("UnreliableRemoteEvent")) &&
                                rbx::wservice::should_mute_remote(fullPathOf(rinst), rinst->name())) {
                                rbx::wservice::note_remote_muted();
                                muted = true;
                            }
                        }
                    }
                    if (!muted)
                        fireStreamEvent(*rep, schema, it.event,
                                        rbxch::engine::state(*env), sst);
                }
                break;
            case 0x0a:
                ++ack_items;
                sst.acks += int(it.ack0a.records.size());
                break;
            case 0x0B:
                applyBatch(it.head0b.entries);
                break;
            case 0x0D:
                for (const JoinRecord& rec : it.delta0d.entries.records) {
                    applyStreamRecord(*rep, schema, rec.id, rec.cls, rec.props,
                                      rec.parent, sst);
                    ++sst.entries_applied;
                    last_spawn = rec.id;
                    have_last_spawn = rec.lo != 0;
                }
                break;
            case 0x0e:
                ++region_removals;
                for (const RegionRemovalRecord& rr : it.region0e.regions) {
                    ++sst.regions_removed;
                    for (const RegionInstanceRef& ref : rr.instances) {
                        if (ref.scope != 0) {
                            removeEntity(ref.id);
                            ++sst.region_guids_removed;
                        }
                    }
                }
                break;
            case 0x13:
                // Streaming/live reparent item: [13][child_guid][parent_guid].
                // Attaches streamed 0x0d region subtrees (e.g. Workspace.Lobby)
                // into their live parent service/model.
                if (it.pair13.a.lo != 0 && it.pair13.a.id >= 0) {
                    const int64_t par =
                        (it.pair13.b.lo != 0 && it.pair13.b.id >= 0)
                            ? it.pair13.b.id
                            : -1;
                    applyParentUpdate(*rep, uint32_t(it.pair13.a.id), par, sst);
                }
                break;
            case 0x1c:
                ++client_batches;
                if (it.client1c.parsed) {
                    applyItems(it.client1c.items, chain_scripts, last_spawn,
                               have_last_spawn);
                } else {
                    ++sst.client_raw_batches;
                    if (it.client1c.unknown_event) {
                        ++sst.client_unknown_events;
                        if (log) {
                            char b[96];
                            std::snprintf(
                                b, sizeof b,
                                "0x1c unknown client event 0x%04x (raw %zuB)",
                                unsigned(it.client1c.unknown_event_id),
                                it.client1c.raw.size());
                            log(b);
                        }
                    }
                }
                break;
            case 0x25:
                applyBatch(it.v25.batch.entries);
                break;
            case 0x78:
                ++sst.bulks;
                if (!it.bulk.payload.empty()) {
                    PendingScript ps;
                    ps.script_id = last_spawn;
                    ps.anchor = it.bulk.anchor;
                    ps.payload = it.bulk.payload;
                    ps.key_len = it.bulk.key_len;
                    for (int k = 0; k < ps.key_len; ++k)
                        ps.key[k] = it.bulk.key[k];
                    ps.have_key = true;
                    if (snapshot_applied)
                        chain_scripts.push_back(std::move(ps));
                    else
                        scripts.push_back(std::move(ps));
                }
                break;
            default:
                break;
            }
        }
    }

    static std::vector<JoinProp> mergeProps(const std::vector<JoinProp>& a,
                                            const std::vector<JoinProp>& b) {
        std::vector<JoinProp> out = a;
        out.insert(out.end(), b.begin(), b.end());
        return out;
    }

    void applyTriple(const PropTriple& p) {
        if (p.prop == 4736 || p.prop == 5199 || p.prop == 6857) {
            static int nSrc = 0;
            if (nSrc++ < 3)
                log("source triple: prop=" + std::to_string(p.prop) +
                    " ref=" + std::to_string(p.id) +
                    " len=" + std::to_string(p.value.size()));
            ++source_triples;
        }
        ++sst.prop_updates;
        if (!rep || !rep->root || p.lo == 0)
            return;
        // Prop id == the schema's member-count bound is the native's
        // out-of-band Parent property, ref-typed (5 bytes). It is how a
        // streamed child is re-parented; treating it as a member dropped it
        // (and over-read one byte into the child's spawn item).
        if (p.prop == props.bound) {
            const std::vector<uint8_t>& v = p.value;
            uint64_t ref_lo = 0;
            int shift = 0;
            size_t i = 0;
            bool done = false;
            for (; i < v.size() && shift < 64; ++i, shift += 7) {
                ref_lo |= uint64_t(v[i] & 0x7f) << shift;
                if (!(v[i] & 0x80)) {
                    ++i;
                    done = true;
                    break;
                }
            }
            int64_t parent = -1;
            if (!done || (ref_lo != 0 && v.size() - i < 4)) {
                ++sst.prop_missing;
                return;
            }
            if (ref_lo != 0)
                parent = int64_t(uint32_t(v[i]) |
                                 (uint32_t(v[i + 1]) << 8) |
                                 (uint32_t(v[i + 2]) << 16) |
                                 (uint32_t(v[i + 3]) << 24));
            if (!applyParentUpdate(*rep, p.id, parent, sst))
                ++sst.prop_missing;
            return;
        }
        const auto name = props.member_name.find(p.prop);
        const auto cls = props.owner_class.find(p.prop);
        if (name == props.member_name.end() || cls == props.owner_class.end()) {
            ++sst.prop_missing;
            if (log && std::getenv("RBX_LOG_PROPMISS"))
                log("prop miss: id=" + std::to_string(p.id) + " prop=" +
                    std::to_string(p.prop) + " (no schema member)");
            return;
        }
        JoinProp jp;
        jp.name = name->second;
        jp.tag = p.tag;
        jp.value = p.value;
        if (log && name->second == "NetworkOwnerV3") {
            static int nOwner = 0;
            if (nOwner++ < 200) {
                static const char* hx = "0123456789abcdef";
                std::string h;
                for (uint8_t b : p.value) {
                    h.push_back(hx[b >> 4]);
                    h.push_back(hx[b & 15]);
                }
                log("NetworkOwnerV3 ref=" + std::to_string(p.id) +
                    " prop=" + std::to_string(p.prop) + " value=" + h);
            }
        }
        if (!applyStreamProp(*rep, schema, p.id, cls->second, jp, sst)) {
            ++sst.prop_missing;
            if (log && std::getenv("RBX_LOG_PROPMISS"))
                log("prop miss: id=" + std::to_string(p.id) + " prop=" +
                    std::to_string(p.prop) + " class=" +
                    std::to_string(cls->second) + " " + name->second +
                    " (apply rejected)");
        }
    }

    void applyBatch(const std::vector<JoinBatchEntry>& entries) {
        for (const JoinBatchEntry& e : entries) {
            if (e.ref1.id < 0)
                continue;
            const int64_t parent = e.ref2.lo == 0 ? -1 : e.ref2.id;
            applyStreamRecord(*rep, schema, uint32_t(e.ref1.id), e.cls, e.props,
                              parent, sst);
            ++sst.entries_applied;
        }
    }

    void finalizeSnapshot() {
        if (snapshot_applied || !have_schema || snapshot_records.empty())
            return;
        rbx::register_builtin_classes();
        std::string err;
        ApplyReport built = applyJoinSnapshot(schema, snapshot_records, &err);
        if (!built.root) {
            fail("snapshot apply failed: " + err);
            return;
        }
        snapshot_records.clear();
        rep = std::make_unique<ApplyReport>(std::move(built));
        // The snapshot can reference client-created services (Players,
        // Workspace, …) that are never records; until this ran, those records
        // stayed detached and the DataModel root had no children at all —
        // no Players service, no PlayerAdded, no avatar link (measured
        // 2026-10-30). Later 0x83 parents still re-parent their children.
        flushDeferredToRoot(*rep);

        rbxch::Options opt;
        opt.job = job;
        opt.profile = rbxch::Profile::Engine;
        opt.gui = gui;
        env = rbxch::engine::create(opt);
        if (!env) {
            fail("engine::create failed");
            return;
        }
        rbxch::engine::attach(*env, rep->root.get());
        // The join script owns these read-only DataModel fields; scripts read
        // them from their first line, long before any replicated record can
        // carry them.
        if (place_id > 0)
            rep->root->set_internal_prop("PlaceId",
                                         rbx::Variant(std::int64_t(place_id)));
        if (universe_id > 0)
            rep->root->set_internal_prop("GameId",
                                         rbx::Variant(std::int64_t(universe_id)));
        if (!job.empty())
            rep->root->set_internal_prop("JobId", rbx::Variant(job));
        // Log all RemoteEvent / UnreliableRemoteEvent / RemoteFunction schema
        // events (cumulative index = wire event id) so we resolve the exact
        // Roblox 2.743 event IDs without guessing.
        {
            size_t base = 0;
            for (size_t ci = 0; ci < schema.classes.size(); ++ci) {
                const auto& c = schema.classes[ci];
                if (c.name == "RemoteEvent" || c.name == "UnreliableRemoteEvent" ||
                    c.name == "RemoteFunction" || c.name == "BaseRemoteEvent") {
                    std::string evs_str;
                    for (size_t ei = 0; ei < c.events.size(); ++ei) {
                        char eb[96];
                        std::snprintf(eb, sizeof eb, " %s=0x%04x(%zu)",
                                      c.events[ei].name.c_str(),
                                      unsigned(base + ei),
                                      c.events[ei].params.size());
                        evs_str += eb;
                    }
                    log("schema events " + c.name + ":" +
                        (evs_str.empty() ? " (none)" : evs_str));
                }
                base += c.events.size();
            }
        }
        // Only override the proven native defaults when the live schema
        // explicitly exposes the internal wire descriptor name
        // ("OnRemoteServerEvent" / "RemoteOnInvokeServer"), or via env override.
        uint16_t re_ev = resolveRemoteSchemaEvent(
            "RemoteEvent", {"OnRemoteServerEvent"}, 0x11f3);
        uint16_t ure_ev = resolveRemoteSchemaEvent(
            "UnreliableRemoteEvent", {"OnRemoteServerEvent"}, re_ev);
        uint16_t rf_ev = resolveRemoteSchemaEvent(
            "RemoteFunction", {"RemoteOnInvokeServer"}, 0x1200);
        if (const char* env_re = std::getenv("RBX_RE_EV_ID"); env_re && *env_re)
            re_ev = uint16_t(std::strtoul(env_re, nullptr, 0));
        if (const char* env_ure = std::getenv("RBX_URE_EV_ID"); env_ure && *env_ure)
            ure_ev = uint16_t(std::strtoul(env_ure, nullptr, 0));
        if (const char* env_rf = std::getenv("RBX_RF_EV_ID"); env_rf && *env_rf)
            rf_ev = uint16_t(std::strtoul(env_rf, nullptr, 0));
        rbx::set_remote_event_ids(re_ev, ure_ev, rf_ev);
        {
            char rbuf[160];
            std::snprintf(rbuf, sizeof rbuf,
                          "remote schema events: RemoteEvent=0x%04x Unreliable=0x%04x RemoteFunction=0x%04x",
                          unsigned(re_ev), unsigned(ure_ev), unsigned(rf_ev));
            log(rbuf);
        }

        // RemoteEvent:FireServer & RemoteFunction:InvokeServer must reach the wire.
        // Client-originated event chains ride the 0x83/1c channel-6 envelope on
        // Roblox 2.739+; set RBX_REMOTE_RAW=1 to test raw 0x83/07 without 0x1c.
        rbx::set_remote_send(
            [](void*, const uint8_t* d, size_t n, bool unreliable) -> bool {
                const rbx::send::Api* api = rbx::send::installed();
                if (!api || !api->raw || !d || n == 0) return false;
                if (std::getenv("RBX_REMOTE_RAW"))
                    return api->raw(api->ctx, d, n, !unreliable);
                std::vector<uint8_t> raw(d, d + n);
                const std::vector<uint8_t> wrapped =
                    rbxclient::batch::wrap_client_batch(
                        raw, int32_t(rbxclient::batch::net_clock_ms()), 6);
                if (wrapped.empty())
                    return api->raw(api->ctx, d, n, !unreliable);
                return api->raw(api->ctx, wrapped.data(), wrapped.size(), !unreliable);
            },
            nullptr);
        // The local Player/PlayerGui must exist before an exec script runs:
        // --exec probes (and real LocalScript-style snippets) begin with
        // Players.LocalPlayer and WaitForChild("PlayerGui").
        snapshot_applied = true;
        rbx::wservice::reset_session();
        ensureLocalPlayer();
        registerModulesFromSharedStrings();
        if (owner) {
            const uint32_t lpref = owner->local_player_ref();
            const uint64_t lplo = owner->local_player_lo();
            if (lpref) {
                last_remote_player_ref = lpref;
                last_remote_player_lo = lplo;
                rbx::set_remote_local_player(lpref, lplo);
                log("remote local_player set: lo=" + std::to_string(lplo) +
                    " ref=" + std::to_string(lpref));
            }
        }
        if (lua_State* L = rbxch::engine::state(*env)) {
            rbx::exec::install(L);  // UNC + WService + boblox surface
            installWorldView();

            // Run @wservice.boot Ultra Boost blocks BEFORE pruning world or
            // starting game LocalScripts.
            if (!exec_source.empty()) {
                std::string berr;
                if (!rbx::wservice::run_boot_block(L, exec_source, &berr))
                    log("boost boot error: " + berr);
            }
            for (const auto& named : exec_scripts) {
                std::string berr;
                if (!rbx::wservice::run_boot_block(L, named.second, &berr))
                    log("boost boot (" + named.first + ") error: " + berr);
            }
            pruneTreeIfFiltered();

            if (sdk_bundle) {
                rbx::sdk::install(L, *sdk_bundle, private_server_code);
                if (sdk_bundle->start == "player" || sdk_bundle->start == "loaded") {
                    std::string serr;
                    if (rbx::sdk::run_entry(L, *sdk_bundle, &serr)) {
                        sdk_started = true;
                        ++scripts_run;
                        log("sdk: '" + sdk_bundle->name + "' started (" + sdk_bundle->start + ")");
                    } else {
                        sdk_started = true;
                        ++scripts_failed;
                        log("sdk: '" + sdk_bundle->name + "' failed: " + serr);
                    }
                }
            } else {
                if (!exec_source.empty()) {
                    std::string eerr;
                    if (rbx::exec::run_source(L, exec_source.data(),
                                              exec_source.size(), &eerr)) {
                        ++scripts_run;
                        log("exec: user script started");
                    } else {
                        ++scripts_failed;
                        log("exec: user script failed: " + eerr);
                    }
                    exec_source.clear();
                }
                for (const auto& named : exec_scripts) {
                    if (named.second.empty()) continue;
                    std::string eerr;
                    if (rbx::exec::run_source(L, named.second.data(),
                                              named.second.size(), &eerr)) {
                        ++scripts_run;
                        log("exec: script '" + named.first + "' started");
                    } else {
                        ++scripts_failed;
                        log("exec: script '" + named.first + "' failed: " + eerr);
                    }
                }
                exec_scripts.clear();
            }
            // Drain scripts registered with queue_on_teleport() before a server hop.
            auto tp_queued = rbx::exec::take_teleport_queue();
            for (const std::string& tsrc : tp_queued) {
                if (tsrc.empty()) continue;
                std::string terr;
                if (rbx::exec::run_source(L, tsrc.data(), tsrc.size(), &terr)) {
                    ++scripts_run;
                    log("exec: queue_on_teleport script started");
                } else {
                    ++scripts_failed;
                    log("exec: queue_on_teleport script failed: " + terr);
                }
            }
        }
        log("world spawned=" + std::to_string(rep->stats.spawned) +
            " grafted=" + std::to_string(rep->stats.grafted_to_root) +
            " deferred=" + std::to_string(rep->stats.deferred_to_parent) +
            " instances=" + std::to_string(rep->instances.size()) +
            " engine=on");
        if (!scripts.empty()) {
            std::vector<PendingScript> queued;
            queued.swap(scripts);
            for (const PendingScript& ps : queued)
                runScript(ps, true);
            retry_deferred_scripts();
        }
        syncPlayers();
        if (!pre_apply_chains.empty()) {
            std::vector<std::vector<uint8_t>> queued;
            queued.swap(pre_apply_chains);
            for (const auto& c : queued) onLiveChain(c.data(), c.size());
        }
        // The destination DataModel and its scripts exist now. This fires on
        // the same finalize path as the native arrival event and leaves the
        // data readable for the rest of the session.
        rbx::teleport::deliver_arrival(rbxch::engine::state(*env),
                                       rep->root.get());
    }

    // The native client owns Players.LocalPlayer: it exists from join, with
    // its PlayerGui, whether or not the server ever replicates a Player
    // record for us. Create that placeholder (once) so LocalScripts that do
    // game:GetService("Players").LocalPlayer:WaitForChild("PlayerGui") at
    // line 1 do not index nil. A replicated Player for the same UserId fills
    // this instance in (applyRecordPass1 reuses it) instead of spawning a
    // second Player.
    void ensureLocalPlayer() {
        if (!env || !rep || !rep->root || local_user <= 0)
            return;
        rbx::Instance* players = rep->root->find_first_child_of_class("Players");
        if (!players)
            return;
        // A replicated Player for us can be moved out of Players by a stream
        // parent update. It is still the instance that owns the wire ref and
        // the ControlState, so recover it instead of creating a wire-less twin.
        // Keep the common case (already under Players) O(players), not O(world).
        const rbx::Instance* existing = nullptr;
        for (const auto& child : players->children()) {
            if (!child->is_a("Player"))
                continue;
            rbx::Variant uid;
            if (!child->get_prop("UserId", uid))
                continue;
            const auto* id = std::get_if<int64_t>(&uid);
            if (id && *id == local_user) {
                existing = child.get();
                break;
            }
        }
        if (!existing)
            existing = find_local_player_in(rep->root.get(), local_user,
                                            local_user_name, false);
        if (!existing)
            existing = find_local_player_in(rep->root.get(), local_user,
                                            local_user_name, true);
        if (existing) {
            rbx::Instance* found = const_cast<rbx::Instance*>(existing);
            std::string err;
            rbx::Variant uid;
            const bool have_uid = found->get_prop("UserId", uid);
            const auto* id = have_uid ? std::get_if<int64_t>(&uid) : nullptr;
            if (!id || *id != local_user)
                found->set_prop("UserId", rbx::Variant(local_user), &err);
            if (found->parent() != players)
                found->reparent(players, &err);
            return;
        }
        const rbx::ClassInfo* cls = rbx::find_class("Player");
        if (!cls)
            return;
        rbx::Ref<rbx::Instance> player = rbx::instantiate(cls);
        const std::string name =
            local_user_name.empty() ? "Player" : local_user_name;
        player->set_name(name);
        std::string err;
        player->set_prop("UserId", rbx::Variant(local_user), &err);
        player->set_prop(
            "DisplayName",
            rbx::Variant(local_user_display.empty() ? name : local_user_display),
            &err);
        if (!player->reparent(players, &err)) {
            log("local player: " + err);
            return;
        }
        local_player_created = true;
        // attach_gui is idempotent: give the new Player its PlayerGui exactly
        // like the native client's GUI tree.
        if (gui)
            rbxch::api::attach_gui(rbxch::engine::state(*env), rep->root.get());
        log("local player created: " + name + ":" +
            std::to_string(local_user));
    }

    // The long 0xA6 frame reads a real PlayerControlState. Create it lazily
    // only when the long stream is enabled; the native PlayerModule drives a
    // UnitVector3 field, so the state always has one before the encoder runs.
    rbx::ControlStateData* ensureLocalControlState() {
        if (!control_state_stream || !env || !rep || !rep->root)
            return nullptr;
        rbx::Instance* player = const_cast<rbx::Instance*>(
            localPlayerInstance(rep->root.get()));
        if (!player)
            return nullptr;
        rbx::Instance* state_inst = nullptr;
        for (const auto& child : player->children()) {
            if (!child->is_a("PlayerControlState"))
                continue;
            state_inst = child.get();
            break;
        }
        if (!state_inst) {
            const rbx::ClassInfo* cls = rbx::find_class("PlayerControlState");
            if (!cls)
                return nullptr;
            rbx::Ref<rbx::Instance> made = rbx::instantiate(cls);
            made->set_name("PlayerControlState");
            std::string err;
            made->set_prop("Owner", rbx::Variant(player), &err);
            if (!made->reparent(player, &err)) {
                log("control state: " + err);
                return nullptr;
            }
            state_inst = made.get();
            log("control state created: PlayerControlState");
        }
        if (!state_inst->control_state())
            state_inst->set_control_state(rbx::make_control_state());
        rbx::ControlStateData* data = state_inst->control_state().get();
        bool has_unit = false;
        for (const rbx::ControlStateField& f : data->fields) {
            if (f.kind == rbx::ControlStateFieldKind::UnitVector3) {
                has_unit = true;
                break;
            }
        }
        if (!has_unit) {
            rbx::ControlStateField f;
            f.name = "MoveDirection";
            f.kind = rbx::ControlStateFieldKind::UnitVector3;
            f.default_value = rbx::Variant(rbx::Vector3{0.0, 0.0, 0.0});
            data->fields.push_back(f);
            data->current[f.name] = f.default_value;
            data->previous[f.name] = f.default_value;
        }
        return data;
    }

    void updateLocalControlState() {
        rbx::ControlStateData* data = ensureLocalControlState();
        if (!data)
            return;
        std::string name;
        for (const rbx::ControlStateField& f : data->fields) {
            if (f.kind == rbx::ControlStateFieldKind::UnitVector3) {
                name = f.name;
                break;
            }
        }
        if (name.empty())
            return;
        double x = local_move_active ? local_move[0] : move_dir[0];
        double y = local_move_active ? local_move[1] : move_dir[1];
        double z = local_move_active ? local_move[2] : move_dir[2];
        const double mag2 = x * x + y * y + z * z;
        if (mag2 > 1e-12) {
            const double inv = 1.0 / std::sqrt(mag2);
            x *= inv;
            y *= inv;
            z *= inv;
        } else {
            x = y = z = 0.0;
        }
        const auto it = data->current.find(name);
        if (it != data->current.end()) {
            if (const auto* old = std::get_if<rbx::Vector3>(&it->second)) {
                if (old->x == x && old->y == y && old->z == z)
                    return;
            }
        }
        data->previous = data->current;
        data->current[name] = rbx::Variant(rbx::Vector3{x, y, z});
        data->dirty = true;
    }

    // Fire Players.PlayerAdded / Player.CharacterAdded for Players that
    // replication created or updated since the last chain. The Engine's
    // LocalPlayer/NumPlayers properties are live views (see instance.cpp),
    // so no cached identity needs refreshing here.
    void syncPlayers() {
        if (!env || !rep || !rep->root)
            return;
        ensureLocalPlayer();
        rbx::Instance* players = rep->root->find_first_child_of_class("Players");
        if (!players)
            return;
        lua_State* L = rbxch::engine::state(*env);
        std::map<int64_t, std::string> now;
        for (const auto& child : players->children()) {
            rbx::Instance* player = child.get();
            if (!player->is_a("Player"))
                continue;
            int64_t uid = 0;
            rbx::Variant idv;
            if (player->get_prop("UserId", idv))
                if (const auto* n = std::get_if<int64_t>(&idv)) uid = *n;
            now[uid] = player->name();
            linkCharacter(player);
            if (known_players.insert(player).second &&
                rbx::find_event(players->class_info(), "PlayerAdded"))
                players->event_signal("PlayerAdded")
                    ->fire(L, {rbx::Variant(player)});
            rbx::Variant ch;
            if (!player->get_prop("Character", ch))
                continue;
            const auto* character = std::get_if<rbx::Instance*>(&ch);
            if (!character || !*character)
                continue;
            auto it = known_characters.find(player);
            if (it != known_characters.end() && it->second == *character)
                continue;
            known_characters[player] = *character;
            log("player character: " + player->name() +
                " (" + (*character)->name() + ")");
            if (rbx::find_event(player->class_info(), "CharacterAdded"))
                player->event_signal("CharacterAdded")
                    ->fire(L, {rbx::Variant(*character)});
        }
        for (const auto& p : now)
            if (roster.find(p.first) == roster.end())
                log("player joined: " + p.second +
                    (p.first ? ":" + std::to_string(p.first) : ""));
        for (const auto& p : roster)
            if (now.find(p.first) == now.end())
                log("player left: " + p.second +
                    (p.first ? ":" + std::to_string(p.first) : "") +
                    " (Player removed from the replicated world)");
        roster.swap(now);
    }

    // The join snapshot replicates the avatar Model ("<PlayerName>") and the
    // Player, but the Player.Character link is not a replicated property on
    // this path (the official client sets it in native Player code). Without
    // the link, Players.LocalPlayer.Character is nil and no CharacterAdded
    // ever fires even though the avatar is sitting in Workspace. Resolve it
    // the way the native client does: a direct Workspace child named after
    // the player that is a Model containing a Humanoid.
    void dropFallback() {
        if (fallback_character) {
            fallback_character->reparent(nullptr, nullptr);
            fallback_character = nullptr;
        }
        fallback_age = 0.0;
    }

    // The RCC's LoadCharacter decision is a per-session lottery. When it does
    // not produce a Character, scripts otherwise see LocalPlayer.Character as
    // nil forever. Build the same minimal tree the native client would have
    // (Model + HumanoidRootPart + Humanoid) locally, without sending a
    // client-authored spawn: the upstream 0x83/02 announcement is rejected by
    // the RCC, while this local tree needs no wire identity. The first real
    // replicated model replaces it.
    void ensureLocalCharacterFallback(rbx::Instance* player) {
        if (!player || fallback_character || getenv("RBX_NO_LOCAL_CHARACTER"))
            return;
        const rbx::ClassInfo* model_cls = rbx::find_class("Model");
        const rbx::ClassInfo* part_cls = rbx::find_class("Part");
        const rbx::ClassInfo* humanoid_cls = rbx::find_class("Humanoid");
        if (!model_cls || !part_cls || !humanoid_cls)
            return;

        rbx::CFrame cf;
        cf.x = 0.0;
        cf.y = 5.0;
        cf.z = 0.0;
        if (rep && rep->root) {
            if (rbx::Instance* ws =
                    rep->root->find_first_child_of_class("Workspace")) {
                std::vector<rbx::Instance*> stack{ws};
                while (!stack.empty()) {
                    rbx::Instance* cur = stack.back();
                    stack.pop_back();
                    if (cur->is_a("SpawnLocation")) {
                        rbx::Variant cv;
                        if (cur->get_prop("CFrame", cv))
                            if (const auto* p =
                                    std::get_if<rbx::CFrame>(&cv)) {
                                cf = *p;
                                cf.y += 3.0;
                                break;
                            }
                    }
                    for (const auto& c : cur->children())
                        stack.push_back(c.get());
                }
            }
        }

        rbx::Ref<rbx::Instance> model = rbx::instantiate(model_cls);
        model->set_name(player->name());
        rbx::Ref<rbx::Instance> root = rbx::instantiate(part_cls);
        root->set_name("HumanoidRootPart");
        std::string err;
        root->set_prop("CFrame", rbx::Variant(cf), &err);
        root->set_local_cframe(cf);
        if (!root->reparent(model.get(), &err)) {
            log("local character fallback root: " + err);
            return;
        }
        rbx::Ref<rbx::Instance> humanoid = rbx::instantiate(humanoid_cls);
        humanoid->set_name("Humanoid");
        if (!humanoid->reparent(model.get(), &err)) {
            log("local character fallback humanoid: " + err);
            return;
        }
        model->set_prop("PrimaryPart",
                        rbx::Variant(static_cast<rbx::Instance*>(root.get())),
                        &err);
        if (!model->reparent(player, &err)) {
            log("local character fallback parent: " + err);
            return;
        }
        if (!player->set_prop("Character",
                              rbx::Variant(static_cast<rbx::Instance*>(model.get())),
                              &err)) {
            log("local character fallback link: " + err);
            model->reparent(nullptr, nullptr);
            return;
        }
        fallback_character = model.get();
        char buf[160];
        std::snprintf(buf, sizeof buf,
                      "local character fallback created '%s' at %.3f %.3f %.3f",
                      player->name().c_str(), cf.x, cf.y, cf.z);
        log(buf);
    }

    void linkCharacter(rbx::Instance* player) {
        if (!player || !rep || !rep->root)
            return;
        rbx::Variant name;
        if (!player->get_prop("Name", name))
            return;
        const auto* pname = std::get_if<std::string>(&name);
        if (!pname || pname->empty())
            return;
        rbx::Instance* workspace =
            rep->root->find_first_child_of_class("Workspace");
        if (!workspace)
            return;

        // A live avatar arrives as TWO Workspace models with the same name:
        // the Character wrapper (Humanoid, Animate, Accessories, ForceField)
        // and the body model that carries the actual BaseParts. The native
        // Player code links Character to the part-bearing model; picking the
        // first name match links the wrapper and leaves the avatar invisible
        // (Humanoid.Health exists, but there is nothing to draw or move).
        auto count_parts = [](rbx::Instance* model) {
            int n = 0;
            std::vector<rbx::Instance*> stack{model};
            while (!stack.empty()) {
                rbx::Instance* cur = stack.back();
                stack.pop_back();
                if (cur != model) {
                    const rbx::PropInfo* cf =
                        rbx::find_property(cur->class_info(), "CFrame");
                    const rbx::PropInfo* sz =
                        rbx::find_property(cur->class_info(), "Size");
                    if (cf && sz && cf->type == rbx::PropType::CFrame &&
                        sz->type == rbx::PropType::Vector3)
                        ++n;
                }
                for (const auto& c : cur->children())
                    stack.push_back(c.get());
            }
            return n;
        };

        auto char_health = [](rbx::Instance* m) -> double {
            rbx::Instance* hum = m ? m->find_first_child_of_class("Humanoid") : nullptr;
            if (!hum) return 0.0;
            rbx::Variant hv;
            if (hum->get_prop("Health", hv)) {
                if (const auto* d = std::get_if<double>(&hv)) return *d;
                if (const auto* i = std::get_if<int64_t>(&hv)) return double(*i);
            }
            return 100.0;
        };

        rbx::Instance* best = nullptr;
        int best_parts = -1;
        bool best_alive = false;
        bool best_humanoid = false;
        uint32_t best_net_id = 0;
        auto consider = [&](rbx::Instance* m) {
            if (!m || m->destroyed() || !m->is_a("Model") || m->name() != *pname)
                return;
            const int parts = count_parts(m);
            const bool humanoid = m->find_first_child_of_class("Humanoid") != nullptr;
            const bool alive = humanoid && char_health(m) > 0.0;
            const uint32_t nid = m->network_id();
            const bool better =
                (alive && !best_alive && parts > 0) ||
                (alive == best_alive &&
                 (parts > best_parts ||
                  (parts == best_parts && humanoid && !best_humanoid) ||
                  (parts == best_parts && humanoid == best_humanoid && nid > best_net_id)));
            if (better) {
                best = m;
                best_parts = parts;
                best_alive = alive;
                best_humanoid = humanoid;
                best_net_id = nid;
            }
        };
        // Body models can be direct Workspace children or nested in the
        // Character wrapper; consider both, alive + part-bearing + newest wins.
        std::vector<rbx::Instance*> stack{workspace};
        while (!stack.empty()) {
            rbx::Instance* cur = stack.back();
            stack.pop_back();
            consider(cur);
            for (const auto& c : cur->children())
                stack.push_back(c.get());
        }
        if (!best || best_parts <= 0)
            return;

        rbx::Variant existing;
        rbx::Instance* current = nullptr;
        if (player->get_prop("Character", existing)) {
            const auto* p = std::get_if<rbx::Instance*>(&existing);
            if (p)
                current = *p;
        }
        // Keep an already-correct, still-in-Workspace, alive link; replace a
        // wrapper-only link (0 parts), a detached/destroyed/dead Character
        // (after respawn), or our client-only fallback.
        if (current == best)
            return;
        const bool current_valid =
            current && !current->destroyed() && is_under(current, workspace) &&
            count_parts(current) > 0 && current != fallback_character &&
            (!best_alive || char_health(current) > 0.0);
        if (current_valid)
            return;
        if (current == fallback_character)
            dropFallback();
        std::string err;
        if (player->set_prop("Character", rbx::Variant(best), &err))
            log("linked character '" + *pname + "' (" +
                std::to_string(best_parts) + " parts)");
        else
            log("character link failed for '" + *pname + "': " + err);
    }

    // A replicated chunk is only executable on the client when the native
    // client would run it: LocalScript (anywhere), or a Script explicitly set
    // to RunContext=Client. ModuleScript is require()d, never auto-run, and a
    // Legacy/Server Script belongs to the server. Running those locally is
    // both wrong and noisy: every server chunk would fail at its first
    // server-only API.
    static bool client_runs(rbx::Instance* inst) {
        if (!inst)
            return false;
        if (inst->is_a("ModuleScript"))
            return false;
        if (inst->is_a("LocalScript") || inst->is_a("CoreScript"))
            return true;
        if (inst->is_a("Script")) {
            rbx::Variant v;
            if (inst->get_prop("RunContext", v))
                if (const auto* e = std::get_if<rbx::EnumItem>(&v))
                    return e->value == 2; // Enum.RunContext.Client
        }
        return false;
    }

    // A chunk can run only on a script the native client actually has in the
    // DataModel: Roblox never executes a detached LocalScript, and a script
    // outside the tree has no `script` parent to resolve children from.
    // A snapshot without its parent record can leave a duplicate behind
    // (Adopt Me has two `Load` LocalScripts: a detached one and the parented
    // one that owns the AwaitPersistentModels modules). When exactly one
    // same-class, same-name instance is in the tree, that is the native's
    // owner, so attribute the chunk there instead of on the orphan.
    bool in_tree(rbx::Instance* inst) const {
        for (rbx::Instance* p = inst; p; p = p->parent())
            if (p == rep->root.get())
                return true;
        return false;
    }

    static bool is_under(const rbx::Instance* node,
                         const rbx::Instance* ancestor) {
        for (const rbx::Instance* p = node; p; p = p->parent())
            if (p == ancestor)
                return true;
        return false;
    }

    // Player.Character and the two roster caches keep non-owning pointers.
    // A 0x83/01 delete drops the ApplyReport's last Ref, so any link that
    // still names the deleted instance becomes a dangling Variant that the
    // next syncPlayers/linkCharacter dereferences. Clear them before the Ref
    // is released. This is deliberately done for every delete, not only for
    // instances whose class is Character: deleting a parent model destroys
    // the character subtree as well.
    void clear_links_to_deleted(rbx::Instance* dead) {
        if (!dead)
            return;
        if (dead == fallback_character) {
            fallback_character = nullptr;
            fallback_age = 0.0;
        }
        std::string err;
        if (rep && rep->root) {
            if (rbx::Instance* players =
                    rep->root->find_first_child_of_class("Players")) {
                for (const auto& child : players->children()) {
                    if (!child->is_a("Player"))
                        continue;
                    rbx::Variant v;
                    if (!child->get_prop("Character", v))
                        continue;
                    const auto* ch = std::get_if<rbx::Instance*>(&v);
                    if (!ch || !*ch)
                        continue;
                    if (*ch == dead || is_under(*ch, dead))
                        child->set_prop(
                            "Character",
                            rbx::Variant(static_cast<rbx::Instance*>(nullptr)),
                            &err);
                }
            }
        }
        known_players.erase(dead);
        registered_modules.erase(dead);
        started_scripts.erase(dead);
        for (auto it = known_characters.begin();
             it != known_characters.end();) {
            if (it->first == dead || it->second == dead ||
                is_under(it->second, dead))
                it = known_characters.erase(it);
            else
                ++it;
        }
        if (rep && rep->root &&
            localPlayerInstance(rep->root.get()) == dead)
            local_player_created = false;
    }

    rbx::Instance* resolve_script_owner(rbx::Instance* script) {
        if (!rep || !rep->root || !script || in_tree(script))
            return script;
        rbx::Instance* match = nullptr;
        for (const auto& inst : rep->instances) {
            if (!inst || inst.get() == script)
                continue;
            if (inst->class_name() != script->class_name() ||
                inst->name() != script->name())
                continue;
            if (!in_tree(inst.get()))
                continue;
            if (match)
                return script; // ambiguous: keep the wire owner
            match = inst.get();
        }
        return match ? match : script;
    }

    void registerModulesFromSharedStrings() {
        if (!env || !rep || dynamic_shared.empty() ||
            rep->id_to_source_hash.empty())
            return;
        int newly = 0;
        for (const auto& kv : rep->id_to_source_hash) {
            const auto iit = rep->by_id.find(kv.first);
            if (iit == rep->by_id.end() || iit->second < 0 ||
                size_t(iit->second) >= rep->instances.size())
                continue;
            rbx::Instance* inst = rep->instances[size_t(iit->second)].get();
            if (!inst || !inst->is_a("ModuleScript"))
                continue;
            if (registered_modules.count(inst))
                continue;
            const auto dit = dynamic_shared.find(kv.second);
            if (dit == dynamic_shared.end() || dit->second.empty())
                continue;
            std::vector<uint8_t> code = dit->second;
            std::vector<uint8_t> wire;
            std::string blob_err;
            if (rbxclient::decodeBlob(code.data(), code.size(), wire, &blob_err))
                code = std::move(wire);
            if (code.size() > 1 && code[0] >= 3 && code[0] <= 14) {
                rbxclient::Stats st;
                std::string serr;
                std::vector<uint8_t> standardized = code;
                if (rbxclient::standardize(standardized, &st, &serr))
                    code = std::move(standardized);
            }
            if (code.empty() || code[0] < 3 || code[0] > 14) {
                if (std::getenv("RBX_LOG_SCRIPTS")) {
                    std::string head;
                    static const char* kHex = "0123456789abcdef";
                    for (size_t k = 0; k < dit->second.size() && k < 12; ++k) {
                        head.push_back(kHex[dit->second[k] >> 4]);
                        head.push_back(kHex[dit->second[k] & 15]);
                    }
                    log("shared module '" + inst->name() +
                        "' non-chunk len=" + std::to_string(dit->second.size()) +
                        " head=" + head + " err=" + blob_err);
                }
                continue;
            }
            rbxch::engine::set_module_source(*env, inst, std::move(code));
            registered_modules.insert(inst);
            ++modules_loaded;
            ++newly;
        }
        if (newly > 0 && log) {
            log("shared modules registered: +" + std::to_string(newly) +
                " (total=" + std::to_string(modules_loaded) + ")");
        }
        // Also start client LocalScripts in StarterPlayerScripts /
        // ReplicatedFirst whose bytecode arrived in SharedStrings (skipping
        // default Roblox core camera/chat/sound scripts). Games like Egg Farm
        // Simulator initialize DataHandler / RemoteEvent listeners in
        // StarterPlayerScripts.L_Player at join.
        if (!run_scripts || (sdk_bundle && !sdk_bundle->run_game_scripts) ||
            rbx::wservice::should_skip_script_code() || !rep->root)
            return;
        rbx::Instance* sp = rep->root->find_first_child_of_class("StarterPlayer");
        rbx::Instance* sps = sp ? sp->find_first_child("StarterPlayerScripts") : nullptr;
        rbx::Instance* rf = rep->root->find_first_child_of_class("ReplicatedFirst");
        for (const auto& kv : rep->id_to_source_hash) {
            const auto iit = rep->by_id.find(kv.first);
            if (iit == rep->by_id.end() || iit->second < 0 ||
                size_t(iit->second) >= rep->instances.size())
                continue;
            rbx::Instance* inst = rep->instances[size_t(iit->second)].get();
            if (!inst || !inst->is_a("LocalScript"))
                continue;
            if (started_scripts.count(inst))
                continue;
            const bool in_sps = sps && is_under(inst, sps);
            const bool in_rf = rf && is_under(inst, rf);
            if (!in_sps && !in_rf)
                continue;
            const std::string& nm = inst->name();
            if (nm == "PlayerScriptsLoader" || nm == "RbxCharacterSounds" ||
                nm == "ChatScript" || nm == "BubbleChat" ||
                nm == "PlayerModule" || nm == "AtomicBinding")
                continue;
            if (rbx::wservice::should_block_script(fullPathOf(inst), nm)) {
                rbx::wservice::note_script_blocked();
                started_scripts.insert(inst);
                continue;
            }
            const auto dit = dynamic_shared.find(kv.second);
            if (dit == dynamic_shared.end() || dit->second.empty())
                continue;
            std::vector<uint8_t> code = dit->second;
            std::vector<uint8_t> wire;
            std::string blob_err;
            if (rbxclient::decodeBlob(code.data(), code.size(), wire, &blob_err))
                code = std::move(wire);
            if (code.size() > 1 && code[0] >= 3 && code[0] <= 14) {
                rbxclient::Stats st;
                std::string serr;
                std::vector<uint8_t> standardized = code;
                if (rbxclient::standardize(standardized, &st, &serr))
                    code = std::move(standardized);
            }
            if (code.empty() || code[0] < 3 || code[0] > 14)
                continue;
            started_scripts.insert(inst);
            rbxch::Result r =
                rbxch::engine::execute(*env, code.data(), code.size(), inst);
            if (r.status == rbxch::Status::Ok) {
                ++scripts_run;
                if (std::getenv("RBX_LOG_SCRIPTS"))
                    log("shared script '" + nm + "' ok (" +
                        std::to_string(code.size()) + "B)");
            } else {
                ++scripts_failed;
                if (scripts_failed <= 8)
                    log("shared script '" + nm + "' failed: " + r.error);
            }
        }
    }

    void retry_deferred_scripts() {
        if (deferred_scripts.empty())
            return;
        std::vector<PendingScript> queued;
        queued.swap(deferred_scripts);
        for (const PendingScript& ps : queued)
            runScript(ps, true);
    }

    void runScript(const PendingScript& ps, bool allow_defer = false) {
        if (getenv("RBX_DIAG")) {
            auto it = rep ? rep->by_id.find(ps.script_id) : decltype(rep->by_id.end()){};
            std::string nm = "?", cl = "?";
            if (rep && it != rep->by_id.end() && it->second >= 0) {
                rbx::Instance* si = rep->instances[size_t(it->second)].get();
                if (si) { nm = si->name(); cl = si->class_name(); }
            }
            log("runScript id=" + std::to_string(ps.script_id) + " class=" + cl +
                " name=" + nm + " payload=" + std::to_string(ps.payload.size()));
        }
        if (!run_scripts || (sdk_bundle && !sdk_bundle->run_game_scripts)) {
            ++scripts_skipped;
            return;
        }
        if (rbx::wservice::should_skip_script_code()) {
            rbx::wservice::note_code_skipped();
            ++scripts_skipped;
            return;
        }
        if (!env || !rep || !rep->root) {
            scripts.push_back(ps);
            return;
        }
        // Attribute the bulk through its content key first: the RCC sends
        // script bodies for scripts spawned much earlier in the stream (big
        // games), so "the last spawn item" is not the owner. Keep the
        // adjacency result when no key matches (small places still work).
        uint32_t owner = ps.script_id;
        std::vector<rbx::Instance*> matched_modules;
        if (ps.have_key && (!rep->source_hash.empty() || !rep->source_half.empty())) {
            bool saw_last = false;
            uint32_t first_client = 0;
            uint32_t first_module = 0;
            int matches = 0;
            auto consider = [&](uint32_t id) {
                ++matches;
                if (id == ps.script_id)
                    saw_last = true;
                const auto iid = rep->by_id.find(id);
                if (iid != rep->by_id.end() && iid->second >= 0) {
                    rbx::Instance* inst = rep->instances[size_t(iid->second)].get();
                    if (inst && inst->is_a("ModuleScript")) {
                        if (!first_module)
                            first_module = id;
                        if (std::find(matched_modules.begin(), matched_modules.end(), inst) ==
                            matched_modules.end())
                            matched_modules.push_back(inst);
                    } else if (!first_client && client_runs(inst)) {
                        first_client = id;
                    }
                }
            };
            // The current wire key is the full 16-byte Source hash, so the
            // exact map is the strongest attribution. Only when it does not
            // resolve (older 8-byte-half capture, or a spawn whose Source
            // hash was not recorded) fall back to the half index.
            if (ps.key_len == 16) {
                const auto full = rep->source_hash.find(
                    std::string(reinterpret_cast<const char*>(ps.key), 16));
                if (full != rep->source_hash.end())
                    consider(full->second);
            }
            if (matches == 0) {
                const std::string key(reinterpret_cast<const char*>(ps.key), 8);
                const auto range = rep->source_half.equal_range(key);
                for (auto k = range.first; k != range.second; ++k)
                    consider(k->second);
            }
            if (saw_last)
                owner = ps.script_id;
            else if (first_client)
                owner = first_client;
            else if (first_module)
                owner = first_module;
            if (std::getenv("RBX_LOG_BULKS")) {
                std::string hex;
                static const char* kHex = "0123456789abcdef";
                for (int k = 0; k < ps.key_len; ++k) {
                    hex.push_back(kHex[ps.key[k] >> 4]);
                    hex.push_back(kHex[ps.key[k] & 15]);
                }
                log("bulk key=" + hex + " keylen=" +
                    std::to_string(ps.key_len) + " matches=" +
                    std::to_string(matches) + " last=" +
                    std::to_string(ps.script_id) + " owner=" +
                    std::to_string(owner));
            }
        }
        const auto it = rep->by_id.find(owner);
        if (it == rep->by_id.end() || it->second < 0) {
            ++scripts_skipped;
            return;
        }
        rbx::Instance* script = rep->instances[size_t(it->second)].get();
        if (script && rbx::wservice::should_block_script(fullPathOf(script), script->name())) {
            rbx::wservice::note_script_blocked();
            ++scripts_skipped;
            return;
        }
        if (rbx::Instance* owner_inst = resolve_script_owner(script)) {
            if (owner_inst != script && std::getenv("RBX_LOG_SCRIPTS"))
                log("script id=" + std::to_string(owner) + " '" + script->name() +
                    "' detached; attributing the chunk to the in-tree copy");
            script = owner_inst;
        }
        if (!in_tree(script) && !script->is_a("ModuleScript")) {
            // The parent record has not arrived yet. Keep the chunk and retry
            // after later chains; running a detached LocalScript is never what
            // the native does and loses its replicated children. ModuleScripts
            // are safe to register detached: they do not execute here, and the
            // source is keyed by the exact instance the later require uses.
            if (allow_defer && ps.defer_count < 8) {
                PendingScript next = ps;
                ++next.defer_count;
                deferred_scripts.push_back(std::move(next));
                if (std::getenv("RBX_LOG_SCRIPTS"))
                    log("script id=" + std::to_string(owner) + " '" +
                        script->name() + "' deferred (detached, try " +
                        std::to_string(next.defer_count) + ")");
                return;
            }
            // The parent record never arrived (Adopt Me's Load lives under a
            // client-side StarterPlayerScripts/PlayerScripts container). Graft
            // the script to the DataModel root so it is a legal in-tree script
            // and its replicated children/modules are reachable. This is the
            // same fallback the snapshot path uses for missing parents.
            if (ps.defer_count >= 8 && rep && rep->root) {
                rbx::Instance* target = rep->root.get();
                if (rbx::Instance* sp =
                        rep->root->find_first_child_of_class("StarterPlayer"))
                    if (rbx::Instance* sps =
                            sp->find_first_child("StarterPlayerScripts"))
                        target = sps;
                std::string e;
                if (script->reparent(target, &e)) {
                    if (std::getenv("RBX_LOG_SCRIPTS"))
                        log("script id=" + std::to_string(owner) + " '" +
                            script->name() + "' grafted to root (missing parent)");
                } else {
                    ++scripts_skipped;
                    return;
                }
            } else {
                ++scripts_skipped;
                if (std::getenv("RBX_LOG_SCRIPTS"))
                    log("script id=" + std::to_string(owner) + " '" +
                        script->name() + "' skipped (still detached)");
                return;
            }
        }
        std::vector<uint8_t> code = ps.payload;
        // Production script bulks are RSB1 blobs, not raw chunks: they use
        // the same xor/xxhash/zstd container as the 0x9B challenge payload.
        // Decode first (raw standard/wire chunks fail the checksum and fall
        // through unchanged), then standardize the wire opcodes.
        std::vector<uint8_t> wire;
        std::string blob_err;
        if (rbxclient::decodeBlob(code.data(), code.size(), wire, &blob_err))
            code = std::move(wire);
        // Production wire programs use the wire opcode numbering. Rewrite
        // them before luau_load, exactly like the challenge path. Unknown
        // headers are passed through so the loader can report them honestly.
        if (code.size() > 1 && code[0] >= 3 && code[0] <= 14) {
            rbxclient::Stats st;
            std::string serr;
            std::vector<uint8_t> standardized = code;
            if (rbxclient::standardize(standardized, &st, &serr))
                code = std::move(standardized);
        }
        // After container decode + wire standardization a real chunk starts
        // with a Luau bytecode version. Anything else is not script data.
        // A 0x78 bulk can be a false-positive parse inside union physics data.
        if (code.empty() || code[0] < 3 || code[0] > 14) {
            ++scripts_skipped;
            if (std::getenv("RBX_LOG_SCRIPTS"))
                log("script id=" + std::to_string(owner) + " '" +
                    script->name() + "' skipped (payload is not a chunk)");
            return;
        }
        if (script->is_a("ModuleScript")) {
            // A ModuleScript is never auto-run: the native client keeps its
            // chunk and executes it the first time a script requires it. Hand
            // the ready chunk to the engine's require cache instead of
            // executing it here (running it eagerly would be observable:
            // module top-level code would run before its requirer and even
            // when nothing requires it).
            if (matched_modules.size() > 1) {
                for (rbx::Instance* m : matched_modules) {
                    rbxch::engine::set_module_source(*env, m, code);
                    registered_modules.insert(m);
                    ++modules_loaded;
                }
            } else {
                rbxch::engine::set_module_source(*env, script, std::move(code));
                registered_modules.insert(script);
                ++modules_loaded;
            }
            if (std::getenv("RBX_LOG_SCRIPTS"))
                log("module id=" + std::to_string(owner) + " '" +
                    script->name() + "' registered for require (parent " +
                    (script->parent() ? script->parent()->class_name() + " '" +
                                            script->parent()->name() + "'"
                                      : std::string("none")) + ")");
            return;
        }
        if (!client_runs(script)) {
            ++scripts_skipped;
            if (std::getenv("RBX_LOG_SCRIPTS"))
                log("script id=" + std::to_string(owner) + " '" +
                    script->name() + "' skipped (" + script->class_name() +
                    ", not client-run)");
            return;
        }
        if (ps.anchor >= 0) {
            const auto pit = rep->by_id.find(uint32_t(ps.anchor));
            if (pit != rep->by_id.end() && pit->second >= 0) {
                rbx::Instance* parent = rep->instances[size_t(pit->second)].get();
                if (script->parent() != parent) {
                    std::string rerr;
                    script->reparent(parent, &rerr);
                }
            }
        }
        if (std::getenv("RBX_LOG_SCRIPTS")) {
            std::string kids;
            for (const auto& child : script->children()) {
                if (!kids.empty()) kids += ",";
                kids += child->class_name() + " '" + child->name() + "'";
            }
            log("run id=" + std::to_string(owner) + " '" + script->name() +
                "' class=" + script->class_name() + " parent=" +
                (script->parent() ? script->parent()->name() : "none") +
                " children=[" + kids + "]");
        }
        if (started_scripts.count(script)) {
            ++scripts_skipped;
            return;
        }
        started_scripts.insert(script);
        // `script` is bound per chunk by the engine (per-thread environment),
        // not set as a global here: a script that yields must keep seeing its
        // own instance after another script has started.
        rbxch::Result r =
            rbxch::engine::execute(*env, code.data(), code.size(), script);
        if (r.status == rbxch::Status::Ok) {
            ++scripts_run;
            // Opt-in per-script trace: parity work needs to know which chunk
            // ran, not just that "some scripts" did.
            if (std::getenv("RBX_LOG_SCRIPTS"))
                log("script id=" + std::to_string(owner) + " '" +
                    script->name() + "' ok (" + std::to_string(code.size()) +
                    "B)");
        } else {
            ++scripts_failed;
            if (const char* dir = std::getenv("RBX_DUMP_SCRIPT_FAIL")) {
                char path[1024];
                snprintf(path, sizeof path, "%s/script_%u.bin", dir,
                         ps.script_id);
                if (FILE* f = std::fopen(path, "wb")) {
                    std::fwrite(code.data(), 1, code.size(), f);
                    std::fclose(f);
                }
            }
            if (scripts_failed <= 8) {
                std::string head;
                static const char* kHex = "0123456789abcdef";
                for (size_t k = 0; k < code.size() && k < 16; ++k) {
                    head.push_back(kHex[code[k] >> 4]);
                    head.push_back(kHex[code[k] & 15]);
                }
                log("script id=" + std::to_string(owner) +
                    " failed: " + r.error + " (" + std::to_string(code.size()) +
                    "B head=" + head + ")");
            }
        }
    }

    void pump(double dt) {
        // Build the world when the snapshot stream has gone quiet. This also
        // covers servers whose 0x84 landed before the batches (and servers
        // that never send the marker at all), without cutting a snapshot that
        // is still arriving.
        if (!snapshot_applied && snapshot_batch_seen &&
            std::chrono::steady_clock::now() - last_batch >=
                std::chrono::milliseconds(4000))
            finalizeSnapshot();
        if (!env)
            return;
        if (!debug_exec_done) {
            debug_exec_done = true;
            if (const char* path = std::getenv("RBX_EXEC_FILE")) {
                if (FILE* f = std::fopen(path, "rb")) {
                    std::string src;
                    char buf[4096];
                    size_t got = 0;
                    while ((got = std::fread(buf, 1, sizeof buf, f)) > 0)
                        src.append(buf, got);
                    std::fclose(f);
                    lua_CompileOptions o;
                    std::memset(&o, 0, sizeof o);
                    size_t bc_size = 0;
                    char* bc = luau_compile(src.data(), src.size(), &o,
                                            &bc_size);
                    if (!bc) {
                        log("debug exec: compile failed");
                    } else {
                        rbxch::Result r =
                            rbxch::engine::execute(*env, bc, bc_size);
                        std::free(bc);
                        log(std::string("debug exec ") + path + ": " +
                            (r.status == rbxch::Status::Ok ? "ok" : r.error));
                    }
                } else {
                    log(std::string("debug exec: cannot open ") + path);
                }
            }
        }
        if (!(dt > 0.0))
            dt = 0.0;
        dt = std::min(dt, 0.25);
        if (lua_State* L = rbxch::engine::state(*env)) {
            if (!rbx::exec::installed(L)) {
                rbx::exec::install(L);
                installWorldView();
            }
            if (owner) {
                const uint32_t lpref = owner->local_player_ref();
                const uint64_t lplo = owner->local_player_lo();
                if (lpref && (lpref != last_remote_player_ref ||
                              lplo != last_remote_player_lo)) {
                    last_remote_player_ref = lpref;
                    last_remote_player_lo = lplo;
                    rbx::set_remote_local_player(lpref, lplo);
                    log("remote local_player set: lo=" + std::to_string(lplo) +
                        " ref=" + std::to_string(lpref));
                }
            }
            if (sdk_bundle && !sdk_started) {
                sdk_wait_age += dt;
                const bool char_ready = owner && owner->local_character_replicated();
                if (char_ready || sdk_wait_age >= 12.0) {
                    sdk_started = true;
                    std::string serr;
                    if (rbx::sdk::run_entry(L, *sdk_bundle, &serr)) {
                        ++scripts_run;
                        log("sdk: '" + sdk_bundle->name + "' started (" +
                            std::string(char_ready ? "character replicated" : "timeout") + ")");
                    } else {
                        ++scripts_failed;
                        log("sdk: '" + sdk_bundle->name + "' failed: " + serr);
                    }
                }
            }
            const int pushed_ran = rbx::exec::pump_pending(L);
            if (pushed_ran > 0) scripts_run += pushed_ran;
            rbx::pump_remote_invokes(L, rbx::scheduler(L)->now);
            mem_gc_accum += dt;
            if (mem_gc_accum >= 20.0) {
                mem_gc_accum = 0.0;
                pruneTreeIfFiltered();
                lua_gc(L, LUA_GCCOLLECT, 0);
                trimWorkingSet();
            }
        }
        rbxch::engine::step(*env, dt);
    }
};

LiveRuntime::LiveRuntime(std::string job_id, LogFn log, bool run_scripts,
                         bool gui)
    : impl_(std::make_unique<Impl>(std::move(job_id), std::move(log))) {
    impl_->owner = this;
    impl_->run_scripts = run_scripts;
    impl_->gui = gui;
}

LiveRuntime::~LiveRuntime() = default;

void LiveRuntime::feed(const uint8_t* data, size_t len) {
    impl_->feed(data, len);
}

void LiveRuntime::setPlace(long long place_id, long long universe_id) {
    impl_->place_id = place_id;
    impl_->universe_id = universe_id;
}

void LiveRuntime::setLocalUser(long long user_id, std::string user_name,
                               std::string display_name) {
    impl_->local_user = user_id;
    impl_->local_user_name = std::move(user_name);
    impl_->local_user_display = std::move(display_name);
    // The replication layer identifies our own Player by the same account
    // fields the native client does; install them before any record applies.
    rbx::set_local_user_id(user_id);
    rbx::set_local_user_name(impl_->local_user_name);
}

void LiveRuntime::feedMessage(const uint8_t* msg, size_t len) {
    impl_->feedMessage(msg, len);
}

namespace {

// Resolve a member name to the index space an 0xA1 / 0x83 writer uses: the
// 0x97 tail's per-class replicated-member list (schema.slots), whose entries
// are global member ids. That list is what a record's mask selects into and
// its length is the `member_count` a record must declare — measured on a live
// native session (Player: 9 slots against 61 schema members; Humanoid: 48
// against 55). Falls back to the schema's own member order when the tail did
// not parse, which is also what the reader does.
struct SlotRef {
    bool ok = false;
    uint16_t cls = 0;
    uint16_t slot = 0;
    uint16_t count = 0;
    uint8_t tag = 0;
};

SlotRef slot_of_member(const rbxclient::JoinSchema& s, const std::string& cls_name,
                       const std::string& member_name) {
    SlotRef out;
    for (size_t ci = 0; ci < s.classes.size(); ++ci) {
        if (s.classes[ci].name != cls_name) continue;
        const auto& c = s.classes[ci];
        const bool have_slots =
            ci < s.slots.size() && !s.slots[ci].empty();
        out.cls = uint16_t(ci);
        if (have_slots) {
            const auto& list = s.slots[ci];
            out.count = uint16_t(list.size());
            for (size_t i = 0; i < list.size(); ++i) {
                const uint32_t gid = list[i];
                if (gid >= s.member_by_gid.size()) continue;
                const auto own = s.member_by_gid[gid];
                if (own.first >= s.classes.size() ||
                    own.second >= s.classes[own.first].members.size())
                    continue;
                if (s.classes[own.first].members[own.second].name != member_name)
                    continue;
                out.ok = true;
                out.slot = uint16_t(i);
                out.tag = s.classes[own.first].members[own.second].tag;
                return out;
            }
        } else {
            out.count = uint16_t(c.members.size());
            for (size_t mi = 0; mi < c.members.size(); ++mi)
                if (c.members[mi].name == member_name) {
                    out.ok = true;
                    out.slot = uint16_t(mi);
                    out.tag = c.members[mi].tag;
                    return out;
                }
        }
        return out;
    }
    return out;
}

// Resolve one writer-slot index (not a schema member index) to its class and
// value tag. The native's 48-byte 0xA1 shape selects Player slot 11 with tag
// 22 (Vector3); that property is hidden from the public API dump, so the
// captured slot+tag pair is the identity. A live tail with a different slot
// table leaves the probe disabled rather than sending a guessed member.
SlotRef slot_at(const rbxclient::JoinSchema& s, const std::string& cls_name,
                uint16_t slot) {
    SlotRef out;
    for (size_t ci = 0; ci < s.classes.size(); ++ci) {
        if (s.classes[ci].name != cls_name) continue;
        out.cls = uint16_t(ci);
        if (ci >= s.slots.size() || s.slots[ci].empty()) return out;
        const auto& list = s.slots[ci];
        out.count = uint16_t(list.size());
        if (slot >= list.size()) return out;
        const uint32_t gid = list[slot];
        if (gid >= s.member_by_gid.size()) return out;
        const auto own = s.member_by_gid[gid];
        if (own.first >= s.classes.size() ||
            own.second >= s.classes[own.first].members.size())
            return out;
        out.ok = true;
        out.slot = slot;
        out.tag = s.classes[own.first].members[own.second].tag;
        return out;
    }
    return out;
}

} // namespace

void LiveRuntime::pump(double dt) {
    // Ask the RCC for our own character. The reference client sends
    // RequestCharacter (item type 8) and the server answers by replicating the
    // Model; nothing else in the stream requests it. Re-sent a few times in
    // case the first lands before the server has our Player ready.
    // OFF by default: the request makes the RCC create a SECOND character while
    // the body it actually simulates (and shows to others) is the one spawned at
    // round start. Measured: with the request 2 Models, without it 1, and that
    // one sits exactly where observers saw our body.
    if (impl_->rep && impl_->rep->root) {
        const uint32_t me = local_player_ref();
        {
            // Does the join schema carry the hidden Player properties the RCC's
            // ownership rule reads? One line, once per process.
            static bool looked = false;
            if (!looked && impl_->have_schema) {
                looked = true;
                // Every client-authored record addresses the writer's slot
                // list, not the schema's member order — see slot_of_member.
                const SlotRef viewport =
                    slot_of_member(impl_->schema, "Player", "CameraViewportSize");
                const SlotRef vec3 = slot_at(impl_->schema, "Player", 11);
                if (viewport.ok) {
                    impl_->player_class = viewport.cls;
                    impl_->player_member_count = viewport.count;
                    impl_->viewport_member = viewport.slot;
                    impl_->viewport_tag = viewport.tag;
                }
                if (vec3.ok && vec3.tag == 22) {
                    impl_->vec3_class = vec3.cls;
                    impl_->vec3_member = vec3.slot;
                    impl_->vec3_member_count = vec3.count;
                    impl_->vec3_tag = vec3.tag;
                }
                const SlotRef hum = slot_of_member(impl_->schema, "Humanoid",
                                                   "NetworkHumanoidState");
                if (hum.ok) {
                    impl_->humanoid_class = hum.cls;
                    impl_->humanoid_member_count = hum.count;
                    impl_->humanoid_state_member = hum.slot;
                    impl_->humanoid_state_tag = hum.tag;
                }
                impl_->log("prop probe: PlayerClass=" +
                           std::to_string(impl_->player_class) +
                           " viewportMember=" +
                           std::to_string(impl_->viewport_member) +
                           " vec3Member=" +
                           std::to_string(impl_->vec3_member) + "@" +
                           std::to_string(impl_->vec3_tag));
                std::string hits;
                for (const auto& kv : impl_->props.member_name) {
                    const std::string& n = kv.second;
                    if (n == "Source") {
                        auto oc = impl_->props.owner_class.find(kv.first);
                        std::string cls = "?";
                        if (oc != impl_->props.owner_class.end() &&
                            size_t(oc->second) < impl_->schema.classes.size())
                            cls = impl_->schema.classes[size_t(oc->second)].name;
                        auto tg = impl_->props.tag.find(kv.first);
                        impl_->log("prop Source id=" + std::to_string(kv.first) +
                                   " class=" + cls + " tag=" +
                                   std::to_string(tg == impl_->props.tag.end()
                                                      ? -1 : int(tg->second)));
                    }
                    if (n == "Source" || n == "Bytecode" ||
                        n.find("NetworkIsSleeping") != std::string::npos ||
                        n.find("PhysicsRepRootPart") != std::string::npos)
                        hits += " " + n + "=" + std::to_string(kv.first);
                }
                impl_->log("prop probe:" + (hits.empty() ? " none" : hits));
            }
        }
        {
            static int once = 0;
            if (once < 3) {
                ++once;
                impl_->log("reqchar: me=" + std::to_string(me) +
                           " char='" + local_character() + "'");
            }
        }
        // The RCC parents the replicated character Model to Workspace, not to
        // the Player, and never sets Player.Character on the owner. Adopt it so
        // the physics path has a root (measured: Model arrives, Character nil).
        const rbx::Instance* ws_live =
            impl_->rep && impl_->rep->root
                ? impl_->rep->root->find_first_child_of_class("Workspace")
                : nullptr;
        const rbx::Instance* linked_char =
            impl_->rep && impl_->rep->root
                ? localCharacterInstance(impl_->rep->root.get())
                : nullptr;
        const bool have_replicated_char =
            linked_char && !linked_char->destroyed() &&
            (!ws_live || impl_->is_under(linked_char, ws_live)) &&
            has_replicated_identity(linked_char);
        if (!have_replicated_char) {
            rbx::Instance* rt = impl_->rep->root.get();
            rbx::Instance* ws = rt ? rt->find_first_child_of_class("Workspace")
                                   : nullptr;
            rbx::Instance* players =
                rt ? rt->find_first_child_of_class("Players") : nullptr;
            rbx::Instance* player = nullptr;
            if (players)
                for (const auto& c : players->children()) {
                    rbx::Variant uid;
                    if (!c->is_a("Player")) continue;
                    if (!c->get_prop("UserId", uid)) continue;
                    if (const auto* id = std::get_if<int64_t>(&uid);
                        id && *id == rbx::local_user_id())
                        player = c.get();
                }
            if (getenv("RBX_DIAG")) {
                static int scans = 0;
                if (scans < 3) {
                    ++scans;
                    std::string msg = "scan: player=" +
                        std::string(player ? player->name() : "(null)") +
                        " ws=" + std::string(ws ? "yes" : "no") + " models:";
                    rbx::Instance* rt2 = impl_->rep->root.get();
                    if (rt2)
                        for (const auto& c : (ws ? ws->children()
                                                 : rt2->children())) {
                            if (!c->is_a("Model")) continue;
                            msg += " [" + c->name() + " hum=" +
                                   std::to_string(c->find_first_child_of_class(
                                                      "Humanoid") != nullptr) +
                                   " parent=" + c->parent()->name() + "]";
                        }
                    impl_->log(msg);
                }
            }
            if (ws && player) {
                // Always prefer the real replicated body model (parts > 0) via
                // linkCharacter() instead of binding the empty Humanoid wrapper
                // or staying stuck on the client-only fallback character.
                // Throttle full Workspace scans to 4 Hz while waiting.
                const auto now_tp = std::chrono::steady_clock::now();
                if (impl_->last_link_scan.time_since_epoch().count() == 0 ||
                    now_tp - impl_->last_link_scan >= std::chrono::milliseconds(250)) {
                    impl_->last_link_scan = now_tp;
                    impl_->linkCharacter(player);
                }
            }
            if (player && !impl_->fallback_character && !localCharacterInstance(rt)) {
                const auto now_tp = std::chrono::steady_clock::now();
                if (!impl_->fallback_timer_started) {
                    impl_->fallback_timer_started = true;
                    impl_->fallback_timer_at = now_tp;
                }
                const double elapsed =
                    std::chrono::duration<double>(now_tp - impl_->fallback_timer_at)
                        .count();
                if (elapsed >= 6.0)
                    impl_->ensureLocalCharacterFallback(player);
            } else {
                impl_->fallback_timer_started = false;
                impl_->fallback_age = 0.0;
            }
        }
        // Send corrected 16-byte RequestCharacterItem (0x83/08) if the RCC has
        // not replicated our Character within 3s (wall-clock) of world ready,
        // plus one follow-up 15s later for streaming places.
        // RBX_REQCHAR=0 disables it; RBX_REQCHAR=1 sends faster (1.5s).
        const char* reqchar_env = getenv("RBX_REQCHAR");
        const bool reqchar_disabled = reqchar_env && std::strcmp(reqchar_env, "0") == 0;
        const bool reqchar_fast = reqchar_env && std::strcmp(reqchar_env, "1") == 0;
        const double reqchar_delay =
            (impl_->reqchar_sent == 0) ? (reqchar_fast ? 1.5 : 3.0) : 15.0;
        if (!reqchar_disabled && has_world() && me && impl_->reqchar_sent < 2 &&
            (!local_character_replicated() ||
             getenv("RBX_REQCHAR_FORCE"))) {
            const auto now_tp = std::chrono::steady_clock::now();
            if (!impl_->reqchar_timer_started) {
                impl_->reqchar_timer_started = true;
                impl_->reqchar_timer_at = now_tp;
            }
            const double elapsed =
                std::chrono::duration<double>(now_tp - impl_->reqchar_timer_at)
                    .count();
            if (elapsed >= reqchar_delay) {
                impl_->reqchar_timer_at = now_tp;
                impl_->reqchar_accum = 0.0;
                const std::vector<uint8_t> req =
                    rbxclient::batch::request_character(me);
                if (const rbx::send::Api* api = rbx::send::installed())
                    if (api->raw) api->raw(api->ctx, req.data(), req.size(), true);
                ++impl_->reqchar_sent;
                std::string hx;
                for (uint8_t b : req) {
                    char t[4];
                    std::snprintf(t, sizeof t, "%02x", b);
                    hx += t;
                }
                char refbuf[32];
                std::snprintf(refbuf, sizeof refbuf, "0x%x", me);
                impl_->log("request-character (0x83/08) #" +
                           std::to_string(impl_->reqchar_sent) + " sent for ref " +
                           refbuf + " (" + std::to_string(req.size()) + "B): " + hx);
            }
        }
    }
    // The steady 0x83/05 upload is the app layer's (raknet_main ->
    // ack83::ack05: 45 B unreliable at ~2.2/s plus the 50 B reliable copy
    // that bundles a 0x23 record). This runtime used to send a second one
    // with a different field order — the position's vertical component in a
    // horizontal slot — so one client put two shapes of the same message on
    // the wire. Removed; the app layer is the single sender.
    // Native-shaped 0x83/04 with the actual local spawn transform. The
    // join-time bootstrap carries a captured transform; sending a second,
    // correctly-positioned record is the ownership probe.
    if (getenv("RBX_8304_DYNAMIC") && impl_->rep && impl_->rep->root) {
        static double dyn_acc = 0.0;
        static int dyn_sent = 0;
        dyn_acc += dt;
        if (dyn_sent < 1 && dyn_acc >= 2.0) {
            dyn_acc = 0.0;
            rbx::Instance* players =
                impl_->rep->root->find_first_child_of_class("Players");
            rbx::Instance* me = nullptr;
            if (players) {
                rbx::Variant lp;
                if (players->get_prop("LocalPlayer", lp))
                    if (const auto* p = std::get_if<rbx::Instance*>(&lp)) me = *p;
            }
            rbx::Instance* ch = nullptr;
            if (me) {
                rbx::Variant cv;
                if (me->get_prop("Character", cv))
                    if (const auto* p = std::get_if<rbx::Instance*>(&cv)) ch = *p;
            }
            rbx::Instance* root =
                ch ? ch->find_first_child("HumanoidRootPart") : nullptr;
            if (root) {
                rbx::Variant cv;
                if (root->get_prop_base("CFrame", cv))
                    if (const auto* cf = std::get_if<rbx::CFrame>(&cv)) {
                        const uint32_t clk = rbxclient::batch::net_clock_ms();
                        const auto b = rbxclient::batch::ready_with_transform(
                            clk, rbxclient::batch::net_tick_240(), float(cf->x),
                            float(cf->y), float(cf->z), 0u, 0.0f);
                        if (const rbx::send::Api* api = rbx::send::installed())
                            if (api->raw) {
                                api->raw(api->ctx, b.data(), b.size(), true);
                                if (getenv("RBX_8305_BOOTSTRAP")) {
                                    const auto p5 =
                                        rbxclient::batch::physics_batch_clocked(
                                            clk, clk, clk + 3, float(cf->x),
                                            float(cf->y), float(cf->z), 0u,
                                            0.0f);
                                    api->raw(api->ctx, p5.data(), p5.size(), false);
                                    api->raw(api->ctx, p5.data(), p5.size(), true);
                                }
                                ++dyn_sent;
                                impl_->log("0x83/04 dynamic transform sent #" +
                                           std::to_string(dyn_sent));
                            }
                    }
            }
        }
    }
    // --- client -> server 0xA1 instance state --------------------------
    //
    // Parity gap this closes: the native's InstanceStateSender put 149 frames
    // into a 700 s session (0.21/s), 119 of them the 13-byte idle form, and
    // this client sent none. The shapes are pinned byte-for-byte in
    // unit_batch; what goes in them is state we actually have — the Player's
    // viewport (tag 21) once the world is live, and the Humanoid's own state
    // enum (tag 7) once the avatar replicates. Cadence is the native's 1/5 s.
    // RBX_A1_TX=0 turns it off, for an A/B round.
    if (impl_->rep && impl_->rep->root && !getenv("RBX_A1_TX_OFF")) {
        // Native A1 ticks are session-millisecond counters that start above
        // zero (first captured frame: 0x8c). A zero tick is the pre-send
        // sentinel, so never emit one: the RCC reads it as an uninitialised
        // writer and rejects the record with a receive error.
        const uint32_t a1_tick = rbxclient::batch::net_clock_ms() + 140u;
        if (static_cast<int32_t>(a1_tick - impl_->a1_next_ms) >= 0) {
            impl_->a1_next_ms = a1_tick + 5000;
            const uint32_t me = local_player_ref();
            // A1 Player records describe the local avatar. Sending them while
            // the RCC has not linked a character makes the 189707 job answer
            // with 0x15/0x0104 (the same receive-error family as the stale
            // camera frame). Keep the empty keepalive, but wait for a real
            // character before emitting viewport/vector state.
            const bool have_local_character = local_character_replicated();
            // A record's class/mask/member_count address the 0x97 writer slot
            // table, not the class member list. When that tail is absent (the
            // 189707 join has no slot lists), a member-index fallback encodes
            // a different property at that slot and the RCC rejects the frame
            // with 0x0104. The native still emits the empty keepalive; records
            // wait until the slot table is available.
            std::vector<rbxclient::batch::IsrRecord> recs;
            if (!impl_->a1_slots_note &&
                !rbxclient::classHasWriterSlots(impl_->schema,
                                                impl_->player_class)) {
                impl_->a1_slots_note = true;
                if (impl_->log)
                    impl_->log("0xA1 state records gated: no writer slot table "
                               "for class " + std::to_string(impl_->player_class) +
                               " (empty keepalive only)");
            }
            auto put_f32 = [](std::vector<uint8_t>* v, float f) {
                uint32_t bits = 0;
                std::memcpy(&bits, &f, 4);
                for (int i = 0; i < 4; ++i) v->push_back(uint8_t(bits >> (8 * i)));
            };
            // Player.CameraViewportSize: the tag tells the width, so an
            // unexpected tag is skipped rather than written at a guessed size.
            if (me && have_local_character && impl_->viewport_member &&
                rbxclient::classHasWriterSlots(impl_->schema,
                                               impl_->player_class) &&
                !impl_->a1_viewport_sent && impl_->viewport_tag == 21) {
                int vw = 1280, vh = 720;
                if (const char* env = getenv("RBX_VIEWPORT"))
                    std::sscanf(env, "%dx%d", &vw, &vh);
                rbxclient::batch::IsrRecord r;
                r.ref = me;
                r.cls = impl_->player_class;
                r.member_count =
                    std::max<uint16_t>(impl_->player_member_count,
                                       uint16_t(impl_->viewport_member + 1));
                r.member_index = impl_->viewport_member;
                put_f32(&r.value, float(vw));
                put_f32(&r.value, float(vh));
                recs.push_back(std::move(r));
                impl_->a1_viewport_sent = true;
            }
            // Native 48-byte Player Vector3 shape. The property is hidden
            // from the public API dump; the captured writer slot and tag are
            // the identity. This sends the native's FLT_MAX sentinel only
            // when the live 0x97 tail actually has that slot.
            if (me && have_local_character && impl_->vec3_member &&
                rbxclient::classHasWriterSlots(impl_->schema,
                                               impl_->vec3_class) &&
                !impl_->a1_vec3_sent && impl_->vec3_tag == 22 &&
                impl_->vec3_member < impl_->vec3_member_count) {
                rbxclient::batch::IsrRecord r;
                r.ref = me;
                r.cls = impl_->vec3_class;
                r.member_count = impl_->vec3_member_count;
                r.member_index = impl_->vec3_member;
                const float sentinel = 3.402823466e38f; // FLT_MAX
                put_f32(&r.value, sentinel);
                put_f32(&r.value, sentinel);
                put_f32(&r.value, sentinel);
                recs.push_back(std::move(r));
                impl_->a1_vec3_sent = true;
            }
            // Humanoid.NetworkHumanoidState = Physics (15): the state a
            // native client reports while its character stands still, which
            // is what this client does — the server steps the assembly.
            if (!impl_->a1_humanoid_sent && impl_->humanoid_class &&
                rbxclient::classHasWriterSlots(impl_->schema,
                                               impl_->humanoid_class) &&
                impl_->humanoid_state_tag == 7) {
                rbx::Instance* players =
                    impl_->rep->root->find_first_child_of_class("Players");
                rbx::Instance* my_player = nullptr;
                const long long uid = rbx::local_user_id();
                if (players && uid != 0)
                    for (const auto& child : players->children()) {
                        rbx::Variant id;
                        if (!child->get_prop("UserId", id)) continue;
                        const auto* v = std::get_if<int64_t>(&id);
                        if (v && *v == uid) { my_player = child.get(); break; }
                    }
                rbx::Instance* hum = nullptr;
                if (my_player) {
                    rbx::Variant cv;
                    if (my_player->get_prop("Character", cv))
                        if (const auto* p = std::get_if<rbx::Instance*>(&cv))
                            if (*p) hum = (*p)->find_first_child_of_class("Humanoid");
                }
                uint32_t href = 0;
                if (hum)
                    for (const auto& kv : impl_->rep->by_id)
                        if (kv.second >= 0 &&
                            impl_->rep->instances[size_t(kv.second)].get() ==
                                hum) { href = kv.first; break; }
                if (href) {
                    rbxclient::batch::IsrRecord r;
                    r.ref = href;
                    r.cls = impl_->humanoid_class;
                    r.member_count = std::max<uint16_t>(
                        impl_->humanoid_member_count,
                        uint16_t(impl_->humanoid_state_member + 1));
                    r.member_index = impl_->humanoid_state_member;
                    r.value = {15}; // HumanoidStateType.Physics
                    recs.push_back(std::move(r));
                    impl_->a1_humanoid_sent = true;
                }
            }
            // The native capture carries one record per A1 frame; a
            // multi-record frame was rejected by the live RCC with 0x0104.
            // Keep the batch shape only for the empty keepalive.
            if (const rbx::send::Api* api = rbx::send::installed())
                if (api->raw) {
                    const uint32_t tx_tick = impl_->nextA1Tick();
                    const uint32_t tx_ack = impl_->a1AckField();
                    if (recs.empty()) {
                        const auto a1 = rbxclient::batch::isr_empty(
                            tx_tick, tx_ack);
                        api->raw(api->ctx, a1.data(), a1.size(), false);
                    } else {
                        for (const auto& rec : recs) {
                            const auto a1 = rbxclient::batch::isr_batch(
                                impl_->nextA1Tick(), tx_ack, {rec});
                            if (a1.empty()) continue;
                            // Native record-bearing A1 frames are unreliable
                            // too: the captured datagram is `81 <dgram> 00 01
                            // 60 <a1...>`, where 0x0160 is the 352-bit payload
                            // length, not a RakNet reliability flag.
                            api->raw(api->ctx, a1.data(), a1.size(), false);
                            impl_->log("0xA1 state sent: 1 record(s), " +
                                       std::to_string(a1.size()) + " B");
                        }
                    }
                }
        }
    }
    impl_->updateLocalControlState();
    impl_->pump(dt);
    if (impl_->env)
        rbx::contact::dispatch(rbxch::engine::state(*impl_->env));
}

void LiveRuntime::set_exec_source(std::string source) {
    impl_->exec_source = std::move(source);
}

void LiveRuntime::add_exec_script(std::string name, std::string source) {
    impl_->exec_scripts.emplace_back(std::move(name), std::move(source));
}

void LiveRuntime::set_sdk_bundle(const rbx::sdk::Bundle* bundle,
                                 std::string private_server) {
    impl_->sdk_bundle = bundle;
    impl_->private_server_code = std::move(private_server);
    if (bundle && !bundle->run_game_scripts)
        impl_->run_scripts = false;
}

bool LiveRuntime::is_sdk_mode() const {
    return impl_->sdk_bundle != nullptr;
}

nlohmann::json LiveRuntime::telemetry_json() const {
    lua_State* L = impl_->env ? rbxch::engine::state(*impl_->env) : nullptr;
    return rbx::wservice::telemetry_json(L);
}

bool LiveRuntime::dispatch_sdk_send_hooks(
    const uint8_t* data, size_t len,
    std::vector<uint8_t>* modified_out) const {
    if (!impl_->sdk_bundle || !impl_->env)
        return true;
    lua_State* L = rbxch::engine::state(*impl_->env);
    return rbx::sdk::dispatch_send_hooks(L, data, len, modified_out);
}

void LiveRuntime::set_control_state_stream(bool on) {
    impl_->control_state_stream = on;
}

void LiveRuntime::set_local_move_direction(double x, double y, double z) {
    impl_->local_move[0] = x;
    impl_->local_move[1] = y;
    impl_->local_move[2] = z;
    impl_->local_move_active = true;
}

void LiveRuntime::clear_local_move_direction() {
    impl_->local_move[0] = 0.0;
    impl_->local_move[1] = 0.0;
    impl_->local_move[2] = 0.0;
    impl_->local_move_active = false;
}

// Find the Player for this account anywhere in the DataModel. A streamed
// parent update can move it out of Players; the wire identity lives on the
// instance, so the lookup must not be limited to the service's direct
// children. First match by UserId, then by the join account name when the
// replicated UserId is absent.
static const rbx::Instance* find_local_player_in(const rbx::Instance* node,
                                                 long long uid,
                                                 const std::string& name,
                                                 bool by_name,
                                                 bool require_replicated) {
    if (!node) return nullptr;
    for (const auto& child : node->children()) {
        const rbx::Instance* c = child.get();
        if (!c) continue;
        if (c->is_a("Player") && (!require_replicated || c->network_id() != 0)) {
            if (uid != 0) {
                rbx::Variant id;
                if (c->get_prop("UserId", id)) {
                    const auto* v = std::get_if<int64_t>(&id);
                    if (v && *v == uid) return c;
                }
            }
            if (by_name && !name.empty() && c->name() == name) return c;
        }
        if (const rbx::Instance* found =
                find_local_player_in(c, uid, name, by_name, require_replicated))
            return found;
    }
    return nullptr;
}

// The local Player instance, or null. Always prefer a server-replicated Player
// (network_id() != 0) over a client-created placeholder so RemoteFunction:InvokeServer
// never gets stuck sending a null player ref (0x00) when a twin Player arrives later.
static const rbx::Instance* localPlayerInstance(const rbx::Instance* rt) {
    if (!rt) return nullptr;
    const rbx::Instance* players = rt->find_first_child_of_class("Players");
    if (!players) return nullptr;
    const rbx::Instance* fallback = nullptr;
    rbx::Variant lp;
    if (players->get_prop("LocalPlayer", lp)) {
        if (const auto* p = std::get_if<rbx::Instance*>(&lp); p && *p) {
            if ((*p)->network_id() != 0)
                return *p;
            fallback = *p;
        }
    }
    const long long uid = rbx::local_user_id();
    const std::string uname = rbx::local_user_name();
    // Pass 1: replicated Player under Players (UserId or Name)
    for (const auto& child : players->children()) {
        const rbx::Instance* c = child.get();
        if (!c || !c->is_a("Player") || c->network_id() == 0) continue;
        if (uid != 0) {
            rbx::Variant id;
            if (c->get_prop("UserId", id)) {
                const auto* v = std::get_if<int64_t>(&id);
                if (v && *v == uid) return c;
            }
        }
        if (!uname.empty() && c->name() == uname) return c;
    }
    // Pass 2: replicated Player anywhere in DataModel
    if (uid != 0) {
        if (const rbx::Instance* c =
                find_local_player_in(rt, uid, std::string(), false, true))
            return c;
    }
    if (!uname.empty()) {
        if (const rbx::Instance* c =
                find_local_player_in(rt, uid, uname, true, true))
            return c;
    }
    if (fallback) return fallback;
    if (uid == 0) return nullptr;
    for (const auto& child : players->children()) {
        const rbx::Instance* c = child.get();
        if (!c || !c->is_a("Player")) continue;
        rbx::Variant id;
        if (!c->get_prop("UserId", id)) continue;
        const auto* v = std::get_if<int64_t>(&id);
        if (v && *v == uid) return c;
    }
    if (const rbx::Instance* c =
            find_local_player_in(rt, uid, std::string(), false, false))
        return c;
    return find_local_player_in(rt, uid, uname, true, false);
}

uint32_t LiveRuntime::local_player_ref() const {
    if (!impl_->rep) return 0;
    const rbx::Instance* me = localPlayerInstance(root());
    if (me && me->network_id() != 0)
        return me->network_id();
    if (me) {
        for (const auto& kv : impl_->rep->by_id) {
            if (kv.second < 0) continue;
            if (impl_->rep->instances[size_t(kv.second)].get() == me)
                return kv.first;
        }
    }
    // Last-resort scan of replicated instances by UserId / Name
    const long long uid = rbx::local_user_id();
    const std::string uname = rbx::local_user_name();
    for (const auto& kv : impl_->rep->by_id) {
        if (kv.second < 0 || size_t(kv.second) >= impl_->rep->instances.size())
            continue;
        const rbx::Instance* c = impl_->rep->instances[size_t(kv.second)].get();
        if (!c || !c->is_a("Player")) continue;
        if (uid != 0) {
            rbx::Variant id;
            if (c->get_prop("UserId", id)) {
                const auto* v = std::get_if<int64_t>(&id);
                if (v && *v == uid) return kv.first;
            }
        }
        if (!uname.empty() && c->name() == uname) return kv.first;
    }
    return 0;
}

uint64_t LiveRuntime::local_player_lo() const {
    if (!impl_->rep) return 1;
    const rbx::Instance* me = localPlayerInstance(root());
    if (me && me->network_id() != 0 && me->network_lo() != 0)
        return me->network_lo();
    const uint32_t ref = local_player_ref();
    if (ref) {
        const auto it = impl_->rep->by_id.find(ref);
        if (it != impl_->rep->by_id.end() && it->second >= 0 &&
            size_t(it->second) < impl_->rep->instances.size()) {
            const rbx::Instance* c = impl_->rep->instances[size_t(it->second)].get();
            if (c && c->network_lo() != 0)
                return c->network_lo();
        }
    }
    return 1;
}

std::uint64_t LiveRuntime::local_network_owner_id() const {
    const rbx::Instance* character = localCharacterInstance(root());
    if (!character)
        return 0;
    // The HumanoidRootPart is the character's network-ownership unit.  Do not
    // scan every child: accessories and cosmetics can carry a different
    // owner (often the server's slot 2) and would poison the grant id.
    const rbx::Instance* root_part = nullptr;
    for (const auto& child : character->children()) {
        if (!child->is_a("BasePart"))
            continue;
        if (child->name() == "HumanoidRootPart") {
            root_part = child.get();
            break;
        }
        if (!root_part)
            root_part = child.get();
    }
    if (!root_part)
        return 0;
    rbx::Variant v;
    if (!root_part->get_prop("NetworkOwnerV3", v))
        return 0;
    if (const auto* id = std::get_if<int64_t>(&v); id && *id > 1)
        return std::uint64_t(*id);
    if (const auto* d = std::get_if<double>(&v); d && *d > 1.0)
        return std::uint64_t(*d);
    return 0;
}

bool LiveRuntime::instance_ref(const rbx::Instance* instance,
                               uint32_t* ref) const {
    if (ref)
        *ref = 0;
    if (!instance || !impl_->rep || !ref)
        return false;
    for (const auto& kv : impl_->rep->by_id) {
        if (kv.second < 0 || size_t(kv.second) >= impl_->rep->instances.size())
            continue;
        if (impl_->rep->instances[size_t(kv.second)].get() == instance) {
            *ref = kv.first;
            return true;
        }
    }
    return false;
}

bool LiveRuntime::send_part_replication_pv(const rbx::Instance* part,
                                           double x, double y, double z,
                                           bool has_linvel,
                                           double vx, double vy, double vz) {
    if (!part || !impl_->rep || !impl_->have_schema)
        return false;
    uint32_t ref = 0;
    if (!instance_ref(part, &ref) || ref == 0)
        return false;

    const SlotRef sr = slot_of_member(impl_->schema, part->class_name(), "ReplicationPV");
    if (!sr.ok || sr.tag != 57 || !rbxclient::classHasWriterSlots(impl_->schema, sr.cls))
        return false;

    const rbx::send::Api* api = rbx::send::installed();
    if (!api || !api->raw)
        return false;

    rbxclient::batch::IsrRecord rec;
    rec.ref = ref;
    rec.cls = sr.cls;
    rec.member_count = sr.count;
    rec.member_index = sr.slot;
    rec.value = rbxclient::encodeReplicationPV(x, y, z, has_linvel, vx, vy, vz);

    const uint32_t a1_tick = impl_->nextA1Tick();
    const uint32_t a1_ack = impl_->a1AckField();
    if (impl_->a1_viewport_sent && impl_->a1_humanoid_sent)
        impl_->a1_next_ms = a1_tick + 5000u; // defer empty keepalive only after initial state frames sent
    uint32_t flags = 1u;
    if (const char* fenv = getenv("RBX_A1_PV_FLAGS"); fenv && *fenv)
        flags = uint32_t(strtoul(fenv, nullptr, 0));
    const auto a1 = rbxclient::batch::isr_batch(a1_tick, a1_ack, {rec}, flags);
    if (a1.empty())
        return false;

    const bool reliable = getenv("RBX_A1_PV_RELIABLE") != nullptr;
    const bool ok = api->raw(api->ctx, a1.data(), a1.size(), reliable);
    if (ok && impl_->log) {
        const double dx = x - impl_->last_pv_log_x;
        const double dy = y - impl_->last_pv_log_y;
        const double dz = z - impl_->last_pv_log_z;
        const bool moved = (dx * dx + dy * dy + dz * dz) > 0.25;
        if (moved && impl_->a1_pv_logged < 50) {
            ++impl_->a1_pv_logged;
            impl_->last_pv_log_x = x;
            impl_->last_pv_log_y = y;
            impl_->last_pv_log_z = z;
            char buf[192];
            std::snprintf(buf, sizeof buf,
                          "0xA1 ReplicationPV sent: ref=0x%x cls=%u slot=%u/%u tick=%u pos=(%.2f,%.2f,%.2f) %zuB flags=0x%x",
                          ref, sr.cls, sr.slot, sr.count, a1_tick, x, y, z, a1.size(), flags);
            impl_->log(buf);
        }
    }
    return ok;
}

uint16_t LiveRuntime::property_id(const rbx::Instance* instance,
                                  const char* name) const {
    if (!instance || !name || !impl_->rep)
        return 0;
    std::string key = instance->class_name();
    key.push_back('\0');
    key += name;
    auto cached = impl_->property_cache.find(key);
    if (cached != impl_->property_cache.end())
        return cached->second;
    uint16_t best = 0;
    uint16_t exact = 0;
    for (const auto& kv : impl_->props.member_name) {
        if (kv.second != name)
            continue;
        const auto owner = impl_->props.owner_class.find(kv.first);
        if (owner == impl_->props.owner_class.end())
            continue;
        if (size_t(owner->second) >= impl_->schema.classes.size())
            continue;
        const std::string& cls = impl_->schema.classes[size_t(owner->second)].name;
        if (!instance->is_a(cls))
            continue;
        if (cls == instance->class_name())
            exact = kv.first;
        else if (!best)
            best = kv.first;
    }
    const uint16_t result = exact ? exact : best;
    impl_->property_cache[key] = result;
    return result;
}

bool LiveRuntime::local_control_state_unit_vector(double* x, double* y,
                                                  double* z,
                                                  std::string* field) const {
    if (!x || !y || !z) return false;
    const rbx::Instance* player = localPlayerInstance(root());
    if (!player) return false;
    const rbx::Instance* state_inst = nullptr;
    for (const auto& child : player->children()) {
        if (!child->is_a("PlayerControlState")) continue;
        state_inst = child.get();
        break;
    }
    if (!state_inst || !state_inst->control_state()) return false;
    const rbx::ControlStateData& state = *state_inst->control_state();
    for (const rbx::ControlStateField& f : state.fields) {
        if (f.kind != rbx::ControlStateFieldKind::UnitVector3) continue;
        const auto it = state.current.find(f.name);
        if (it == state.current.end()) continue;
        const auto* v = std::get_if<rbx::Vector3>(&it->second);
        if (!v) continue;
        *x = v->x;
        *y = v->y;
        *z = v->z;
        if (field) *field = f.name;
        return true;
    }
    return false;
}

bool LiveRuntime::has_world() const {
    return impl_->rep && impl_->rep->root;
}

bool LiveRuntime::join_data_seen() const {
    return impl_->join_data_seen;
}

long long LiveRuntime::ms_since_join_data() const {
    return Impl::ms_since(impl_->join_data_at);
}

long long LiveRuntime::ms_since_progress() const {
    // Before the first progress mark, the join data (0x97) is the reference:
    // a session that answered the join and then streamed nothing is stalled
    // from that moment, not from process start.
    if (!impl_->world_progress_)
        return Impl::ms_since(impl_->join_data_at);
    return Impl::ms_since(impl_->last_progress);
}

const rbx::Instance* LiveRuntime::root() const {
    return impl_->rep ? impl_->rep->root.get() : nullptr;
}

bool LiveRuntime::hasInstance(uint32_t id) const {
    return impl_->rep && impl_->rep->by_id.count(id) != 0;
}

// Drain one queued "state applied" ref. Compacted in place so a long session
// does not accumulate a vector of already-acked ids.
bool LiveRuntime::takeAppliedRef(uint32_t* out) {
    auto& v = impl_->applied_refs;
    if (impl_->applied_head >= v.size()) {
        v.clear();
        impl_->applied_head = 0;
        return false;
    }
    *out = v[impl_->applied_head++];
    if (impl_->applied_head == v.size()) {
        v.clear();
        impl_->applied_head = 0;
    } else if (impl_->applied_head > 256) {
        v.erase(v.begin(), v.begin() + long(impl_->applied_head));
        impl_->applied_head = 0;
    }
    return true;
}

// The local player's Character instance, or null. One lookup shared by the
// name and the part-pose accessors so both agree on "our avatar".
static const rbx::Instance* localCharacterInstance(const rbx::Instance* rt) {
    if (!rt)
        return nullptr;
    const rbx::Instance* players = rt->find_first_child_of_class("Players");
    if (!players)
        return nullptr;
    const long long self = rbx::local_user_id();
    if (self == 0)
        return nullptr;
    for (const auto& child : players->children()) {
        const rbx::Instance* player = child.get();
        if (!player->is_a("Player"))
            continue;
        rbx::Variant uid;
        if (!player->get_prop("UserId", uid))
            continue;
        const auto* id = std::get_if<int64_t>(&uid);
        if (!id || *id != self)
            continue;
        rbx::Variant ch;
        if (!player->get_prop("Character", ch))
            return nullptr;
        const auto* character = std::get_if<rbx::Instance*>(&ch);
        return (character && *character) ? *character : nullptr;
    }
    return nullptr;
}

std::string LiveRuntime::local_character() const {
    const rbx::Instance* character = localCharacterInstance(root());
    return character ? character->name() : std::string();
}

rbx::Instance* LiveRuntime::local_character_instance() const {
    // The world tree is owned by the Engine environment for the lifetime of
    // this runtime; the local controller only mutates CFrame, never the tree.
    return const_cast<rbx::Instance*>(localCharacterInstance(root()));
}

// Walk the Character including the Character itself. A replicated body can be
// nested under a wrapper whose own ref is 0; any live ref in the subtree is
// enough to prove the RCC handed us this avatar. Client-only fallback trees
// have no refs anywhere, so they still fail the gate.
static bool has_replicated_identity(const rbx::Instance* inst) {
    if (!inst)
        return false;
    std::vector<const rbx::Instance*> queue{inst};
    for (size_t i = 0; i < queue.size(); ++i) {
        const rbx::Instance* cur = queue[i];
        if (cur->network_id() != 0)
            return true;
        for (const auto& child : cur->children())
            queue.push_back(child.get());
    }
    return false;
}

bool LiveRuntime::local_character_replicated() const {
    return has_replicated_identity(localCharacterInstance(root()));
}

std::vector<LiveRuntime::LocalPart> LiveRuntime::local_character_parts() const {
    std::vector<LocalPart> out;
    const rbx::Instance* character = localCharacterInstance(root());
    if (!character)
        return out;
    // Breadth-first over the character so a part is listed before its
    // attachments/welds; the record order the native uses follows the tree.
    std::vector<const rbx::Instance*> queue{character};
    for (size_t i = 0; i < queue.size() && out.size() < 64; ++i) {
        const rbx::Instance* in = queue[i];
        for (const auto& child : in->children()) {
            const rbx::Instance* c = child.get();
            if (!c)
                continue;
            queue.push_back(c);
            LocalPart p;
            p.ref = c->network_id();
            p.name = c->name();
            p.cls = c->class_name();
            rbx::Variant cf;
            if (c->get_prop("CFrame", cf)) {
                if (const auto* v = std::get_if<rbx::CFrame>(&cf)) {
                    p.has_cframe = true;
                    p.x = v->x;
                    p.y = v->y;
                    p.z = v->z;
                }
            }
            out.push_back(std::move(p));
        }
    }
    return out;
}

bool LiveRuntime::failed() const {
    return impl_->failed;
}

const std::string& LiveRuntime::error() const {
    return impl_->error;
}

int LiveRuntime::snapshot_records() const {
    return impl_->snapshot_records.empty() && impl_->rep
               ? impl_->rep->stats.spawned
               : int(impl_->snapshot_records.size());
}

int LiveRuntime::live_messages() const {
    return impl_->live_msgs;
}

int LiveRuntime::scripts_run() const {
    return impl_->scripts_run;
}

int LiveRuntime::scripts_failed() const {
    return impl_->scripts_failed;
}

std::vector<LiveRuntime::PlayerBrief> LiveRuntime::players_roster() const {
    std::vector<PlayerBrief> out;
    const rbx::Instance* rt = root();
    if (!rt) return out;
    const rbx::Instance* players = rt->find_first_child_of_class("Players");
    if (!players) return out;
    for (const auto& child : players->children()) {
        const rbx::Instance* p = child.get();
        if (!p || !p->is_a("Player")) continue;
        PlayerBrief b;
        b.name = p->name();
        rbx::Variant uid;
        if (p->get_prop("UserId", uid)) {
            if (const auto* n = std::get_if<int64_t>(&uid))
                b.user_id = *n;
        }
        out.push_back(std::move(b));
    }
    return out;
}

size_t LiveRuntime::instance_count() const {
    if (!impl_->rep) return 0;
    size_t n = 0;
    for (const auto& inst : impl_->rep->instances)
        if (inst) ++n;
    return n;
}

std::string LiveRuntime::class_stats() const {
    if (!impl_->rep)
        return "";
    std::map<std::string, int> counts;
    for (const auto& inst : impl_->rep->instances)
        if (inst)
            ++counts[inst->class_name()];
    std::vector<std::pair<std::string, int>> top(counts.begin(), counts.end());
    std::sort(top.begin(), top.end(),
              [](const auto& a, const auto& b) { return a.second > b.second; });
    std::string out;
    const size_t shown = getenv("RBX_CLASSES") ? top.size() : 20;
    for (size_t i = 0; i < top.size() && i < shown; ++i) {
        if (i)
            out += " ";
        out += top[i].first + ":" + std::to_string(top[i].second);
    }
    if (getenv("RBX_DUMP_PLAYERS") && impl_->rep && impl_->rep->root) {
        auto* root = impl_->rep->root.get();
        if (!root->find_first_child_of_class("Players")) {
            // A Player outside the Players service cannot fire PlayerAdded, so
            // name what the root actually holds instead of reporting nothing.
            out += " players-service=missing";
            size_t n = 0;
            for (const auto& c : root->children()) {
                if (n++ >= 12) break;
                out += " root{" + c->name() + ":" + c->class_name() + "}";
            }
        }
        if (auto* players = root->find_first_child_of_class("Players")) {
            for (const auto& child : players->children()) {
                rbx::Instance* p = child.get();
                if (!p->is_a("Player"))
                    continue;
                out += " player{" + p->name();
                rbx::Variant uid;
                if (p->get_prop("UserId", uid))
                    if (const auto* n = std::get_if<int64_t>(&uid))
                        out += ":" + std::to_string(*n);
                rbx::Variant ch;
                if (p->get_prop("Character", ch)) {
                    if (const auto* c = std::get_if<rbx::Instance*>(&ch); c && *c)
                        out += ":char=" + (*c)->name() + "(" + (*c)->class_name() + ");parent=" + ((*c)->parent() ? (*c)->parent()->name() : std::string("nil"));
                    else
                        out += ":char=nil";
                } else {
                    out += ":char=unset";
                }
                out += "}";
            }
        }
        if (auto* ws = root->find_first_child_of_class("Workspace")) {
            for (const auto& child : ws->children()) {
                if (!child->is_a("Model")) continue;
                bool humanoid = false;
                for (const auto& gc : child->children())
                    if (gc->is_a("Humanoid")) humanoid = true;
                if (humanoid)
                    out += " hummodel{" + child->name() + ":" +
                           std::to_string(child->children().size()) + "}";
            }
        }
    }
    return out;
}

namespace {
// "id:count,..." in ascending id order: the whole inbound census on one line.
std::string census(const std::map<int, int>& m) {
    std::string out;
    for (const auto& kv : m) {
        if (!out.empty())
            out.push_back(',');
        char b[24];
        snprintf(b, sizeof b, "%02x:%d", unsigned(kv.first), kv.second);
        out += b;
    }
    return out;
}

// Reason strings can contain commas, so quote them and escape the quote.
// Only the `limit` most frequent entries are emitted: a long run has hundreds
// of distinct (class, tail-length, member) shapes and printing them all turns
// the one-line stats into tens of kilobytes.
std::string census_str(const std::map<std::string, int>& m, size_t limit = 12) {
    std::vector<std::pair<int, std::string>> top;
    top.reserve(m.size());
    for (const auto& kv : m)
        top.push_back({kv.second, kv.first});
    std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) {
        if (a.first != b.first)
            return a.first > b.first;
        return a.second < b.second;
    });
    std::string out;
    const size_t shown = std::min(limit, top.size());
    for (size_t i = 0; i < shown; ++i) {
        if (!out.empty())
            out.push_back(';');
        out.push_back('"');
        for (char ch : top[i].second) {
            if (ch == '"' || ch == '\\')
                out.push_back('\\');
            out.push_back(ch);
        }
        out += "\":" + std::to_string(top[i].first);
    }
    if (top.size() > shown)
        out += ";+" + std::to_string(top.size() - shown) + " more";
    return out;
}
} // namespace

std::string LiveRuntime::stats() const {
    const Impl& s = *impl_;
    std::string out = "live_frames=" + std::to_string(s.live_msgs) +
                      " schema=" + (s.have_schema ? "yes" : "no") +
                      " pending=" + std::to_string(s.pending.size()) +
                      " snap_batches=" + std::to_string(s.snapshot_batches) +
                      " shared=" + std::to_string(s.shared_batches) +
                      " stops=" + std::to_string(s.live_stops) +
                      " walk_fail=" + std::to_string(s.live_failures) +
                      " spawn=" + std::to_string(s.sst.spawned) +
                      " update=" + std::to_string(s.sst.updated) +
                      " entries=" + std::to_string(s.sst.entries_applied) +
                      " prop3=" + std::to_string(s.sst.prop_updates) +
                      " prop_miss=" + std::to_string(s.sst.prop_missing) +
                      " prop_def=" + std::to_string(s.sst.prop_deferred) +
                      " prop_drop=" + std::to_string(s.sst.prop_dropped) +
                      " events=" + std::to_string(s.sst.events_logged) +
                      " fired=" + std::to_string(s.sst.events_fired) +
                      " bulks=" + std::to_string(s.sst.bulks) +
                      " acks=" + std::to_string(s.ack_items) +
                      " regdel=" + std::to_string(s.region_removals) +
                      " client1c=" + std::to_string(s.client_batches) +
                      " clientraw=" +
                      std::to_string(s.sst.client_raw_batches) +
                      " clientev_unknown=" +
                      std::to_string(s.sst.client_unknown_events) +
                      " regions=" + std::to_string(s.regions) +
                      " a1=" + std::to_string(s.a1_messages) + "/" +
                      std::to_string(s.a1_records) + " applied=" +
                      std::to_string(s.a1_applied_records) + "/" +
                      std::to_string(s.a1_props) + " a1fail=" +
                      std::to_string(s.a1_body_fail) + " a1part=" +
                      std::to_string(s.a1_partial_records) +
                      " a1why=" + census_str(s.a1_fail_reasons) +
                      " a1_first=" + census(s.a1_first_class) +
                      " pairs=" + std::to_string(s.instance_pair_messages) +
                      "/" + std::to_string(s.instance_pair_records) +
                      " scripts=" + std::to_string(s.scripts_run) + "/" +
                      std::to_string(s.scripts_failed) + "/" +
                      std::to_string(s.scripts_skipped) +
                      " modules=" + std::to_string(s.modules_loaded) +
                      " shared_str=" + std::to_string(s.shared_strings_seen) +
                      " netasset=" + std::to_string(s.netasset_batches) +
                      "/" + std::to_string(s.netasset_entries) +
                      " unk_flag=" + std::to_string(s.unknown_batch_flags) +
                      " unk_id=" + std::to_string(s.unhandled_ids) +
                      " stop=" + census(s.stop_types) +
                      " proto=" + census(s.transport_ids) +
                      " ids=" + census(s.app_ids) + " sub=" + census(s.sub_ids);
    return out;
}

} // namespace rbxclient
