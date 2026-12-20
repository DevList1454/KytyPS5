// KYTY_LIGHT_AHEAD (src/local/light-ahead.h): the level's baked lighting gets its buffers when the game finishes loading
// it, and keeps them until they are first used. The GPU thread's side, once a flip, from BufferCache::RunGarbageCollector.
// (A unit of its own: nothing the PGO profile covers is in it.)
#include "graphics/host_gpu/renderer/cache/bufferCache.h"

#include "common/assert.h"
#include "graphics/host_gpu/graphicContext.h"
#include "graphics/host_gpu/renderer/cache/textureCache.h"
#include "graphics/host_gpu/renderer/commandScheduler.h"
#include "graphics/host_gpu/vulkanCommon.h"
#include "kernel/memory.h"

#include "light-ahead.h"
#include "live-counters.h"
#include "slow-log.h" // (__rdtsc)
#include "speculation-state.h"
#include "texture-offload.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <vector>

extern "C" {
extern volatile std::atomic_uint32_t kyty_local_speculate_mode; // KYTY_SPECULATE (graphics/guest_gpu/speculation.cpp)
}

namespace LightAhead {

// The streams' 16 KiB pages, in order of address, those that touch joined.
void Asset::MakeRuns() {
	count = 0;
	for (const auto& stream: file.streams) {
		if (stream.size == 0) continue;
		Run run;
		run.begin = stream.address & ~(PageSize - 1);
		run.end   = (stream.address + stream.size + PageSize - 1) & ~(PageSize - 1);
		size_t at = count++;
		for (; at != 0 && runs[at - 1].begin > run.begin; --at) runs[at] = runs[at - 1];
		runs[at] = run;
	}
	size_t joined = 0;
	for (size_t i = 0; i < count; ++i) {
		if (joined != 0 && runs[i].begin <= runs[joined - 1].end)
			runs[joined - 1].end = std::max(runs[joined - 1].end, runs[i].end);
		else
			runs[joined++] = runs[i];
	}
	count = joined;
}

namespace {

// The object read through the backing view (no fault, whatever the pages' protection): as it was posted, or not (its
// destructor clears each stream's address and size), or not to be read (its memory unmapped, or its mapping cut and not
// yet whole again: memoryAddressSpace.inc maps the rest again after it let its lock go).
enum class Object : uint8_t { Same, Changed, Unreadable };
Object ReadObject(const File& file) {
	std::array<uint8_t, ObjectSize> object {};
	if (!Libs::LibKernel::Memory::TryReadBackingToHost(file.object, object.data(), object.size())) return Object::Unreadable;
	uint64_t vtable = 0;
	std::memcpy(&vtable, object.data(), sizeof(vtable));
	if (vtable != file.vtable) return Object::Changed;
	for (size_t i = 0; i < Streams; ++i) {
		if (file.streams[i].size == 0) continue;
		const uint8_t* const record  = object.data() + Records + i * RecordSize;
		uint64_t             address = 0;
		uint32_t             size    = 0;
		std::memcpy(&address, record + AddressAt, sizeof(address));
		std::memcpy(&size, record + SizeAt, sizeof(size));
		if (address != file.streams[i].address || size != file.streams[i].size) return Object::Changed;
	}
	return Object::Same;
}

// Whether a file's object reads as posted now. The file is dead once it reads otherwise, or can't be read at MaxUnread
// looks (`look`: one of those every TouchFlips flips) in a row.
bool Alive(Asset& asset, bool look) {
	switch (ReadObject(asset.file)) {
		case Object::Same: asset.unread = 0; return true;
		case Object::Changed: asset.dead = true; return false;
		case Object::Unreadable: asset.dead |= look && ++asset.unread >= Table::MaxUnread; return false;
	}
	return false;
}

double MB(uint64_t bytes) {
	return static_cast<double>(bytes) / 1e6;
}
unsigned long long u(uint64_t value) {
	return value;
}

} // namespace
} // namespace LightAhead

namespace Libs::Graphics {

using LightAhead::Asset;
using LightAhead::Refusal;
using LightAhead::Run;
using LightAhead::Table;

// Once a flip, whatever the switch: two loads while the game has finished no lighting file.
void BufferCache::LightAheadFrame(uint64_t tick) {
	if (m_light_ahead == nullptr && !LightAhead::g_posted.Any()) [[likely]] return;
	LightAheadFlip(tick);
}

void BufferCache::LightAheadFlip(uint64_t tick) {
	if (m_light_ahead == nullptr) m_light_ahead = std::make_shared<Table>();
	auto&         light = *m_light_ahead;
	const int64_t value = m_light_ahead_switch->load(std::memory_order_relaxed);
	const int64_t mode  = value != 0 && ::kyty_local_speculate_mode.load(std::memory_order_relaxed) == 0 ? 1 : 0;
	if (LightAhead::g_posted.Any()) LightAheadLearn(light);
	if (mode != light.mode) {
		// (Held runs are kept alive only while it is on: those whose buffer went meanwhile wait again.)
		if (light.mode == 0)
			for (auto& asset: light.assets)
				for (size_t i = 0; i < asset.count; ++i)
					if (auto& run = asset.runs[i]; run.state == Run::State::Held && FindLiveBuffer(run.begin, run.Size()).first == nullptr)
						run.state = Run::State::Waiting;
		light.mode = mode;
	}
	if (mode == 0) {
		if (tick % Table::TouchFlips == 0) LightAheadForget(light, true);
		return;
	}
	if (light.assets.empty() && light.last_work == 0 && light.last_small == 0) return;
	const auto start = std::chrono::steady_clock::now();
	uint32_t   held = 0, waiting = 0;
	LightAheadLook(light, tick, held, waiting);
	// The video memory in use: before anything is made, and every MemoryFlips flips while something is held. (No figure
	// from the driver: nothing is made.)
	if ((tick % Table::MemoryFlips == 0 ? held + waiting != 0 : waiting != 0 && !light.short_memory) &&
	    m_graphics.CanReportMemoryUsage()) {
		const uint64_t usage = m_graphics.GetDeviceMemoryUsage();
		if (usage >= m_critical_gc_memory || m_retire_pressure)
			LightAheadPress(light, tick, usage);
		else if (waiting != 0)
			LightAheadMake(light, tick, usage);
	}
	LightAheadForget(light, false);
	LightAheadReport(light, tick);
	light.ns += static_cast<uint64_t>(
	    std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start).count());
	if (light.ns >= 1000) {
		LiveCounters::Add(LiveCounters::LightAheadUs, light.ns / 1000);
		light.ns %= 1000;
	}
}

// The files the game finished since: each known by its object's address (a known one is another file now).
void BufferCache::LightAheadLearn(Table& light) {
	thread_local std::vector<LightAhead::File> files;
	if (const uint64_t dropped = LightAhead::g_posted.Take(files); dropped != 0)
		std::printf("Lighting ahead: %llu lighting files not noted (the list full)\n", LightAhead::u(dropped));
	for (const auto& file: files) {
		if (!light.asked) {
			light.asked = true;
			if (const auto object = LightAhead::ReadObject(file); object != LightAhead::Object::Same) {
				std::printf("Lighting ahead: the first lighting file's object at 0x%llx %s\n", LightAhead::u(file.object),
				            object == LightAhead::Object::Changed ? "no longer reads as the game finished it"
				                                                  : "can't be read through the backing view");
				std::fflush(stdout);
			}
		}
		for (auto& known: light.assets) known.dead |= known.file.object == file.object;
		LightAheadForget(light, false);
		auto& asset = light.assets.emplace_back();
		asset.file  = file;
		asset.MakeRuns();
		light.files++;
		LiveCounters::Add(LiveCounters::LightAheadFiles);
	}
	files.clear();
}

// The files let go, forgotten; `look`: their objects read first.
void BufferCache::LightAheadForget(Table& light, bool look) {
	size_t kept = 0;
	for (size_t i = 0; i < light.assets.size(); ++i) {
		auto& asset = light.assets[i];
		if (look) (void)LightAhead::Alive(asset, true);
		if (asset.dead) {
			light.gone++;
			LiveCounters::Add(LiveCounters::LightAheadGone);
			continue;
		}
		if (kept != i) light.assets[kept] = asset;
		kept++;
	}
	light.assets.resize(kept);
}

// A buffer over any of [begin, end).
bool BufferCache::LightAheadTaken(uint64_t begin, uint64_t end) {
	const auto after = m_buffers.lower_bound(begin);
	if (after != m_buffers.end() && after->first < end) return true;
	if (after == m_buffers.begin()) return false;
	const auto& before = m_slot_buffers[std::prev(after)->second];
	return before.CpuAddress() + before.Size() > begin;
}

// A run a buffer is over already: its first use's, or a neighbour's that the run's own would have to join.
void BufferCache::LightAheadLate(Table& light, Run& run, uint64_t tick) {
	run.state       = Run::State::Late;
	light.last_work = tick;
	light.late++;
	light.late_bytes += run.Size();
	LiveCounters::Add(LiveCounters::LightAheadLate);
	LiveCounters::Add(LiveCounters::LightAheadLateBytes, run.Size());
}

// Every flip: each held run's buffer, found by its address (the compactor moves buffers, a neighbour's lookup joins
// them). Used since the last flip: the hold ends. Before the moves and the retirement, later in RunGarbageCollector: a
// moved buffer's used_tick starts again at 0. Every TouchFlips flips the files' objects too, the holds renewed, the used
// runs' buffers looked for, and the waiting runs a buffer came over found late (a file used meanwhile isn't read again).
void BufferCache::LightAheadLook(Table& light, uint64_t tick, uint32_t& held, uint32_t& waiting) {
	const bool renew = tick % Table::TouchFlips == 0;
	uint32_t   runs  = 0;
	uint64_t   bytes = 0;
	const auto now   = std::chrono::steady_clock::now();
	auto       ready = std::chrono::steady_clock::duration::max();
	for (auto& asset: light.assets) {
		if (renew) (void)LightAhead::Alive(asset, true);
		bool used = false, more = false; // (a run first used now; one still to be)
		for (size_t i = 0; i < asset.count && !asset.dead; ++i) {
			auto& run = asset.runs[i];
			if (run.state == Run::State::Waiting) {
				if (renew && LightAheadTaken(run.begin, run.end))
					LightAheadLate(light, run, tick);
				else
					waiting += tick >= run.not_before ? 1 : 0;
				continue;
			}
			if (run.state == Run::State::Late || run.state == Run::State::Loose || (run.state == Run::State::Used && !renew)) continue;
			const auto* const buffer = FindLiveBuffer(run.begin, run.Size()).first;
			if (run.state == Run::State::Used) {
				if (buffer == nullptr) {
					run.went = true;
				} else if (run.went && !run.again) {
					run.again = true;
					LiveCounters::Add(LiveCounters::LightAheadAgain);
					if (light.again_lines++ < Table::MaxLines) {
						std::printf("Lighting ahead: 0x%llx, %.1f MB, used again after its buffer went\n", LightAhead::u(run.begin),
						            LightAhead::MB(run.Size()));
						std::fflush(stdout);
					}
				}
				continue;
			}
			if (buffer == nullptr) {
				// (Freed with its file, whose object tells, or dropped from under it.)
				const bool alive = LightAhead::Alive(asset, false);
				run.state        = Run::State::Waiting;
				run.not_before   = tick + Table::AgainFlips;
				if (!alive) continue;
				LiveCounters::Add(LiveCounters::LightAheadLost);
				if (light.lost_lines++ < Table::MaxLines) {
					std::printf("Lighting ahead: the buffer made for 0x%llx, %.1f MB, went before its first use\n",
					            LightAhead::u(run.begin), LightAhead::MB(run.Size()));
					std::fflush(stdout);
				}
				continue;
			}
			if (buffer->used_tick != 0) {
				run.state = Run::State::Used;
				used      = true;
				runs++;
				bytes += run.Size();
				ready = std::min(ready, now - run.made);
				continue;
			}
			held++;
			more = true;
			if (renew) m_lru_cache.Touch(buffer->lru_id, m_gc_tick);
		}
		// (The file's runs with no buffer made ahead, told with the last of those that had one: a neighbour's use of a
		// shared page can come long before the file's own.)
		if (!used || more || asset.told) continue;
		asset.told = true;
		for (size_t i = 0; i < asset.count; ++i)
			if (asset.runs[i].state == Run::State::Late || asset.runs[i].state == Run::State::Waiting) {
				light.unready++;
				light.unready_bytes += asset.runs[i].Size();
				light.last_small = tick;
			}
	}
	if (runs == 0) return;
	LiveCounters::Add(LiveCounters::LightAheadUsed, runs);
	LiveCounters::Add(LiveCounters::LightAheadUsedBytes, bytes);
	if (bytes < Table::ToldBytes) {
		light.small_runs += runs;
		light.small_bytes += bytes;
		light.last_small = tick;
		return;
	}
	std::printf("[tsc %llu] Lighting ahead: %u runs (%.1f MB) first used at flip %llu, ready %.1f s before; %u late (%.1f MB); "
	            "%u runs (%.2f MB) used in smaller lots since the last such line\n",
	            static_cast<unsigned long long>(__rdtsc()), runs, LightAhead::MB(bytes), LightAhead::u(tick),
	            std::chrono::duration<double>(ready).count(), light.unready, LightAhead::MB(light.unready_bytes), light.small_runs,
	            LightAhead::MB(light.small_bytes));
	std::fflush(stdout);
	light.small_runs = light.unready = 0;
	light.small_bytes = light.unready_bytes = light.last_small = 0;
}

// Video memory at the collector's critical level: the held buffers that are still nothing but unused lighting go, as the
// collector's do (its bounds the run's, no use noted, not marked read through pointers or by table draws, no GPU-written
// byte in its pages: UntrackMemory ends the emulator over one); the others lose their hold. Nothing is made until there is
// room again. (A pointer read of a neighbour in a shared 16 KiB page leaves no mark where a buffer is there already, here
// as under the stale-buffer retirement: it then reads zeros once, as for any buffer retired, Buffer::bda_read.)
void BufferCache::LightAheadPress(Table& light, uint64_t tick, uint64_t usage) {
	uint32_t dropped = 0;
	uint64_t bytes   = 0;
	for (auto& asset: light.assets) {
		for (size_t i = 0; i < asset.count; ++i) {
			auto& run = asset.runs[i];
			if (run.state != Run::State::Held) continue;
			const auto [buffer, id] = FindLiveBuffer(run.begin, run.Size());
			if (buffer != nullptr && buffer->CpuAddress() == run.begin && buffer->Size() == run.Size() && buffer->used_tick == 0 &&
			    !buffer->bda_read && !buffer->table_kept && !m_memory_tracker.IsRegionGpuModified(run.begin, run.Size()) &&
			    !m_gpu_modified_ranges.Intersects(run.begin, run.Size()) && !GuestReadbackOver(run.begin, run.Size())) {
				m_memory_tracker.UntrackMemory(run.begin, run.Size());
				TableVerifyRetire(run.begin, run.Size());
				DeleteBuffer(id);
				dropped++;
				bytes += run.Size();
				run.state      = Run::State::Waiting;
				run.not_before = tick + Table::AgainFlips;
			} else {
				run.state = Run::State::Loose;
			}
		}
	}
	LightAheadShort(light, usage);
	if (dropped != 0) {
		std::printf("Lighting ahead: video memory short: %u unused buffers (%.1f MB) let go\n", dropped, LightAhead::MB(bytes));
		std::fflush(stdout);
	}
}

// No room for a run (or pressure): nothing made until there is more.
void BufferCache::LightAheadShort(Table& light, uint64_t usage) {
	if (light.short_memory) return;
	light.short_memory = true;
	LiveCounters::Add(LiveCounters::LightAheadShort);
	if (light.short_lines++ < Table::MaxLines) {
		std::printf("Lighting ahead: no more buffers made ahead for now: %llu MiB of video memory in use, the collector's "
		            "critical level %llu MiB\n",
		            LightAhead::u(usage >> 20u), LightAhead::u(m_critical_gc_memory >> 20u));
		std::fflush(stdout);
	}
}

// The waiting runs in the order they came, under the flip's caps: a buffer made and filled for each as a first use would
// (CreateBuffer, SynchronizeBuffer; nothing joined: no buffer is over it).
void BufferCache::LightAheadMake(Table& light, uint64_t tick, uint64_t usage) {
	// (On the command buffer being recorded, outside a speculation: TableUploadFrame's terms.)
	if (tick < light.not_before || !m_scheduler.Active() || m_scheduler.Current().IsInvalid() || Spec::Current() != nullptr) return;
	uint64_t bytes = 0;
	uint32_t made = 0, looked = 0;
	for (auto& asset: light.assets) {
		bool asked = asset.dead;
		for (size_t i = 0; i < asset.count && !asset.dead; ++i) {
			auto& run = asset.runs[i];
			if (run.state != Run::State::Waiting || tick < run.not_before) continue;
			const uint64_t size = run.Size();
			if (made == Table::MaxMade || looked++ == Table::MaxLooked || (bytes != 0 && bytes + size > Table::MaxBytes)) {
				LightAheadMade(light, made, bytes);
				return;
			}
			if (!std::exchange(asked, true) && !LightAhead::Alive(asset, false)) break;
			if (usage + bytes + size + (light.short_memory ? Table::RoomAgain : Table::Room) > m_critical_gc_memory) {
				LightAheadShort(light, usage);
				LightAheadMade(light, made, bytes);
				return;
			}
			light.short_memory = false;
			if (LightAheadTaken(run.begin, run.end)) {
				LightAheadLate(light, run, tick);
				continue;
			}
			if (const auto refusal = LightAheadCheck(run.begin, size, tick); refusal != Refusal::Count) {
				run.not_before = tick + Table::AgainFlips;
				if (std::exchange(run.refused, true)) continue;
				light.last_work = tick;
				light.refused++;
				light.reasons[static_cast<size_t>(refusal)]++;
				LiveCounters::Add(LiveCounters::LightAheadRefused);
				continue;
			}
			light.last_work   = tick;
			const auto id     = CreateBuffer(run.begin, size);
			auto&      buffer = m_slot_buffers[id];
			if (buffer.IsInSystemMemory()) {
				// (Nothing uploaded into it, so nothing of it is tracked.)
				DeleteBuffer(id);
				light.not_before = tick + Table::SystemFlips;
				std::printf("Lighting ahead: a buffer of %.1f MB got system memory and was let go: nothing made for %llu flips\n",
				            LightAhead::MB(size), LightAhead::u(Table::SystemFlips));
				std::fflush(stdout);
				LightAheadMade(light, made, bytes);
				return;
			}
			// (Not touched: Buffer::used_tick stays 0 until something uses it, which is how its first use is seen. Pages left
			// CPU-dirty are its first use's, as any.)
			(void)SynchronizeBuffer(buffer, run.begin, size, false, false);
			run.state = Run::State::Held;
			run.made  = std::chrono::steady_clock::now();
			made++;
			bytes += size;
		}
	}
	LightAheadMade(light, made, bytes);
}

// What a flip made, counted.
void BufferCache::LightAheadMade(Table& light, uint32_t made, uint64_t bytes) {
	if (made == 0) return;
	light.made += made;
	light.made_bytes += bytes;
	light.flips++;
	light.flip_bytes = std::max(light.flip_bytes, bytes);
	LiveCounters::Add(LiveCounters::LightAheadMade, made);
	LiveCounters::Add(LiveCounters::LightAheadMadeBytes, bytes);
}

// Whether a run can have its buffer at this flip (TableUploadCheck's tests for a range several mappings may hold), and
// why not. Refusal::Count: it can.
LightAhead::Refusal BufferCache::LightAheadCheck(uint64_t address, uint64_t size, uint64_t tick) {
	if (!GuestRange {address, size}.Valid() || !IsGpuMapped(address, size) || !LibKernel::Memory::IsFullyMapped(address, size))
		return Refusal::Unmapped;
	// (GPU-written bytes over it: the guest's bytes aren't the range's.)
	if (m_memory_tracker.IsRegionGpuModified(address, size) || m_gpu_modified_ranges.Intersects(address, size))
		return Refusal::GpuWritten;
	if (GuestReadbackOver(address, size)) return Refusal::Readback;
	if (TextureOffload::MustWaitBeforeRead(address, size) || TextureOffload::Overlaps(address, size)) return Refusal::Offload;
	if (m_texture_cache.HasGpuWrittenImageOverlap(address, size)) return Refusal::Image;
	if (m_hot.Claims(address, size, static_cast<uint32_t>(tick))) return Refusal::Hot;
	// (A write through another mapping of the same memory meets no protection here.)
	if (!LibKernel::Memory::IsUniqueGuestBackingRangeAcrossMappings(address, size)) return Refusal::Aliased;
	return Refusal::Count;
}

// Nothing made for QuietFlips flips after something was: one line, and the counts start again. So with the first uses in
// smaller lots that no line told.
void BufferCache::LightAheadReport(Table& light, uint64_t tick) {
	if (light.last_small != 0 && tick >= light.last_small + Table::QuietFlips) {
		std::printf("[tsc %llu] Lighting ahead: %u runs (%.2f MB) used in smaller lots up to flip %llu; %u late (%.1f MB)\n",
		            static_cast<unsigned long long>(__rdtsc()), light.small_runs, LightAhead::MB(light.small_bytes),
		            LightAhead::u(light.last_small), light.unready, LightAhead::MB(light.unready_bytes));
		std::fflush(stdout);
		light.small_runs = light.unready = 0;
		light.small_bytes = light.unready_bytes = light.last_small = 0;
	}
	if (light.last_work == 0 || tick < light.last_work + Table::QuietFlips) return;
	const auto& why     = light.reasons;
	uint32_t    waiting = 0;
	uint64_t    bytes   = 0;
	for (const auto& asset: light.assets)
		for (size_t i = 0; i < asset.count; ++i)
			if (asset.runs[i].state == Run::State::Waiting) {
				waiting++;
				bytes += asset.runs[i].Size();
			}
	std::printf("[tsc %llu] Lighting ahead (light_ahead=%lld): %llu runs (%.1f MB) of %llu files made in %llu flips, at most %.1f MB in one; %llu late "
	            "(%.1f MB), %llu refused (%llu unmapped, %llu GPU-written, %llu under a readback, %llu in the texture offload, %llu "
	            "under a GPU-written image, %llu of the hot constants, %llu mapped twice), %u waiting (%.1f MB); %llu files let go\n",
	            static_cast<unsigned long long>(__rdtsc()), static_cast<long long>(light.mode), LightAhead::u(light.made), LightAhead::MB(light.made_bytes),
	            LightAhead::u(light.files), LightAhead::u(light.flips), LightAhead::MB(light.flip_bytes), LightAhead::u(light.late),
	            LightAhead::MB(light.late_bytes), LightAhead::u(light.refused), LightAhead::u(why[0]), LightAhead::u(why[1]),
	            LightAhead::u(why[2]), LightAhead::u(why[3]), LightAhead::u(why[4]), LightAhead::u(why[5]), LightAhead::u(why[6]),
	            waiting, LightAhead::MB(bytes), LightAhead::u(light.gone));
	std::fflush(stdout);
	light.files = light.made = light.made_bytes = light.flips = light.flip_bytes = light.late = light.late_bytes = 0;
	light.refused = light.gone = light.last_work = 0;
	light.reasons                                = {};
}

} // namespace Libs::Graphics
