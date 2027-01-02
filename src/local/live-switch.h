#ifndef EMULATOR_SRC_LOCAL_LIVE_SWITCH_H_
#define EMULATOR_SRC_LOCAL_LIVE_SWITCH_H_
// Named integer switches a running emulator changes without a restart: the KYTY_LIVE_FILE command `set <name> <value>`
// (live-control.h), for same-process A/B tests and screenshots of each variant. A switch is made by its first Find,
// with the value of the environment variable KYTY_<NAME> (upper case) when set, else `fallback`; the code that reads
// it keeps the reference and loads it where it decides.
#include <array>
#include <cstdio>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "weave.h"

namespace LiveSwitch {

struct Entry {
	char                 name[48] {};
	std::atomic<int64_t> value {0};
};

// (256: 64 overflowed at 81-87 names, every later name sharing one atomic.)
inline std::array<Entry, 256>& Entries() {
	static std::array<Entry, 256> entries;
	return entries;
}
inline std::mutex& Mutex() {
	static std::mutex mutex;
	return mutex;
}

// Switch `name`'s environment variable: KYTY_<NAME>.
inline std::string Variable(const char* name) {
	std::string variable = "KYTY_";
	for (const char* c = name; *c != '\0'; ++c) variable += static_cast<char>(std::toupper(static_cast<unsigned char>(*c)));
	return variable;
}

// The switch `name` (made with the environment's or `fallback`'s value the first time).
inline std::atomic<int64_t>& Find(const char* name, int64_t fallback) {
	std::lock_guard lock(Mutex());
	for (auto& entry: Entries()) {
		if (entry.name[0] == '\0') {
			std::strncpy(entry.name, name, sizeof(entry.name) - 1);
			const char* env = std::getenv(Variable(name).c_str());
			entry.value.store(env != nullptr && *env != '\0' ? std::strtoll(env, nullptr, 10) : fallback,
			                  std::memory_order_relaxed);
			return entry.value;
		}
		if (std::strcmp(entry.name, name) == 0) return entry.value;
	}
	// (Full: said once a name, loudly; the name gets an atomic of its own that no `set` reaches, found again by name.)
	static std::vector<std::pair<std::string, std::unique_ptr<std::atomic<int64_t>>>> overflow;
	for (auto& [overflow_name, value]: overflow)
		if (overflow_name == name) return *value;
	std::fprintf(stderr, "LiveSwitch OVERFLOW: %s (table full)\n", name);
	std::printf("LiveSwitch OVERFLOW: %s (table full)\n", name);
	return *overflow.emplace_back(name, std::make_unique<std::atomic<int64_t>>(fallback)).second;
}

// `set`: false when no switch has that name (yet).
inline bool Set(const char* name, int64_t value) {
	std::lock_guard lock(Mutex());
	for (auto& entry: Entries()) {
		if (entry.name[0] == '\0') return false;
		if (std::strcmp(entry.name, name) == 0) {
			entry.value.store(value, std::memory_order_relaxed);
			return true;
		}
	}
	return false;
}

// --- The weave's base (KytyPS5 v3 D297, D301) ---
// Its switches and their values while the weave runs (Weave::Enabled). Unset in the environment, each is that value
// with the weave and 0 without it, whoever makes it first (FindBase: its owner, a second reader, the weave's start
// lines); FollowWeave sets those made already once the start gates have decided, and again after a start that failed.
// Set in the environment, the value set holds either way. weave_secondaries is 0 here: off with the weave too, turned
// on by its variable (KYTY_WEAVE_SECONDARIES=1). table_upload's, light_ahead's, hidden_ahead's, pipeline_ahead's,
// buffer_pieces', shared_page_reads' and levels_current's verify value, 2, is their variable's or a `set`'s. plan_ahead's and pipeline_ahead's lists are made as the pipeline cache is
// (BaseAsked), hidden_ahead's helper and the game's hook at the start: set on later in a run that began without them, they find
// nothing. What flat_volumes has the shader prefetch list is decided at the start too (VolumeForms), and all of shader_reserve and
// prefetch_flat_later; so are wait_log and small_blocks. spare_block's thread is made at the start: set on later in a run that began without it, it does nothing.
// prefetch_forms and prefetch_pieces are here for the record: the pipeline cache reads their variables once, at the start,
// and no `set` or FollowWeave reaches them after.
struct BaseValue {
	const char* name;
	int64_t     value;
};
inline constexpr BaseValue BaseValues[] = {
    {"weave_log_blocks", 1},  {"weave_turn_notes", 1},    {"weave_page_chains", 1}, {"weave_keep_dirty", 3},
    {"weave_touch_once", 1},  {"weave_region_epochs", 1}, {"weave_turn_cuts", 15},  {"weave_turn_lists", 2},
    {"weave_draw_indirect", 1}, {"weave_contract", 1},    {"weave_secondaries", 0}, {"weave_lean_make", 5},
    {"hot_constants", 1},     {"result_snapshots", 2},    {"args_upload", 1},       {"self_serve", 1},
    {"hot_ban_frames", 1024},
    {"table_upload", 1},      {"plan_preload_use", 1},    {"pipeline_key_ids", 1},
    {"prefetch_forms", 1},    {"prefetch_pieces", 1},
    {"table_needed_only", 1}, {"light_ahead", 1},         {"file_follow_loads", 1},
    {"fault_note_log", 1},    {"bda_span_cap", 4096},     {"args_backing", 1},
    {"hidden_ahead", 1},      {"plan_ahead", 1},          {"pipeline_ahead", 1},
    {"levels_current", 1},    {"flat_volumes", 1},        {"shader_reserve", 120},
    {"prefetch_flat_later", 1}, {"wait_log", 1},          {"empty_handed", 1},
    {"page_patience", 200},   {"spare_block", 3},         {"buffer_pieces", 1},
    {"shared_page_reads", 1}, {"small_blocks", 1},      {"holes_first", 1},
    {"old_world_first", 2},   {"keep_pairs", 1},          {"layers_at_once", 1},
    {"world_plans", 1},       {"hidden_near", 2048},   {"hidden_again", 1},
    {"holes_past", 1},        {"empty_blocks", 1},        {"move_textures", 1},
    {"large_holes", 1},       {"idle_first", 10},        {"table_store_formats", 1},
    {"table_images_in_use", 1},
};

// A base switch's value while the weave runs (0 for any other name).
inline constexpr int64_t BaseValueOf(const char* name) noexcept {
	for (const auto& base: BaseValues)
		if (std::string_view(base.name) == name) return base.value;
	return 0;
}

// A base switch's value as the weave stands now.
inline int64_t BaseDefault(const char* name) noexcept {
	return Weave::Enabled() ? BaseValueOf(name) : 0;
}

// Its value for what is decided once, before the weave starts: its variable's, else the base's where the weave will run.
inline int64_t AtStart(const char* name) {
	const char* const set = std::getenv(Variable(name).c_str());
	return set != nullptr && *set != '\0' ? std::strtoll(set, nullptr, 10) : Weave::Predicted() ? BaseValueOf(name) : 0;
}

inline std::atomic<int64_t>& FindBase(const char* name) {
	return Find(name, BaseDefault(name));
}

// Each base switch made already and unset in the environment set to BaseDefault (InitializePerformanceSwitches after
// the start gates; Weave::StartFailed). One made before them took the weave's switch as it was then.
inline void FollowWeave() {
	for (const auto& base: BaseValues) {
		const char* env = std::getenv(Variable(base.name).c_str());
		if (env == nullptr || *env == '\0') (void)Set(base.name, BaseDefault(base.name));
	}
}

} // namespace LiveSwitch

#endif // EMULATOR_SRC_LOCAL_LIVE_SWITCH_H_
