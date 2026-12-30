// KYTY_HIDDEN_AHEAD (hiddenAhead.h): the helper that makes hidden scenery's buffers and images, and the caches' side of taking them
// over.
// (A unit of its own: nothing the PGO profile covers is in it.)
#include "graphics/host_gpu/renderer/cache/hiddenAhead.h"

#include "common/assert.h"
#include "common/emulatorConfig.h"
#include "common/guardedCopy.h"
#include "graphics/host_gpu/graphicContext.h"
#include "graphics/host_gpu/pageManager.h"
#include "graphics/host_gpu/renderer/cache/bufferCache.h"
#include "graphics/host_gpu/renderer/cache/gpuResourceManager.h"
#include "graphics/host_gpu/renderer/cache/textureCache.h"
#include "graphics/host_gpu/renderer/commandScheduler.h"
#include "graphics/host_gpu/renderer/image/image.h"
#include "graphics/host_gpu/renderer/pipeline/pipelineCache.h"
#include "graphics/shader/shader.h"
#include "kernel/memory.h"

#include "ahead-copy.h"
#include "device-fault.h"
#include "gpu-thread-work.h"
#include "light-ahead.h"
#include "live-control.h" // (the flips' times)
#include "live-counters.h"
#include "live-switch.h"
#include "local-platform.h"
#include "slow-log.h" // (__rdtsc)
#include "texture-offload.h"
#ifdef KYTY_LOCAL_VULKAN_RECORDING
#include "vulkan-recording.h"
#endif
#include "weave.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <utility>
#include <xxhash.h>

extern "C" {
extern volatile std::atomic<uint32_t> kyty_local_unmap_protect_skip_mode; // (gpuResourceManager.cpp)
}

namespace Libs::Graphics {

namespace {

using namespace std::chrono_literals;
using Ahead::GranuleSize;
using Ahead::PageSize;
using Ahead::Why;
using SectionLists::State;

constexpr uint64_t BatchBytes   = 256 * 1024;       // (one submission's, 10-20 us of the copy engine)
constexpr uint64_t PieceBytes   = 64 * 1024;        // read between two questions whether the workers have work
constexpr uint64_t StagingBytes = 512 * 1024;       // (a batch and its slices' padding)
constexpr size_t   BatchSlices  = 64;
constexpr uint64_t BlockBytes   = 64 * 1024; // (a texture's: the tiling's)
constexpr auto     LookEvery = 100ms, ChooseEvery = 1000ms, UsageEvery = 100ms, LevelsEvery = 250ms;
constexpr auto     AskEvery = 10s; // (at most: the shaders of all that is hidden, where the cache has news; new names at once)
constexpr size_t   AskNames = 2;      // ... at a time: the pipeline cache's lock is held for some 5 us (the first ones longer: cold)
constexpr auto     TurnTime  = 7us;   // (at rest: what a thread whose processor it took waits, but for the last reads' own time)
constexpr auto     SureAfter = 500ms; // the second reading of a package's lists
constexpr auto     UnreadFor = 500ms; // (a world's lists that can't be read: so long what was made for it stays)
constexpr uint32_t PartlessLooks = 5; // (the same for a package's, and for a texture's object)
constexpr uint32_t UnreadChoices = 8; // (and so many choices ask for shaders that can't be read)
constexpr auto     LostEvery = 5000ms; // (what was taken over unused, and let go by its cache)
constexpr auto     HoldShown = 20s;                    // what was made for a package, once it is shown
constexpr uint32_t PacePerFlip = 3;    // (protections)
constexpr uint32_t PaceAtLimit = 24;   // (held at the frame limit; fewer where that is over 120 a second: LimitShare)
constexpr auto     NoFlips     = 50ms; // (without one the game loads, or waits)
constexpr auto     BusyFor     = 5ms;  // (waited for the workers before something is given back)
constexpr auto     GiveSlice   = 1ms;  // (... and so long of that at a time)
constexpr auto     HeldSlice   = 5us;  // the GPU thread's, in a wait
constexpr auto     TouchEvery  = 5000ms; // (an image nobody uses goes stale after 20 s, a buffer after 30 or 1,800 flips)
constexpr size_t   TouchAtOnce = 64;
constexpr uint64_t RoomLeft = uint64_t {256} << 20u, RoomAgain = uint64_t {512} << 20u;
constexpr uint64_t ImagesLeft = uint64_t {1024} << 20u, ImagesGiven = uint64_t {768} << 20u; // (under the line, for images: made; given back)
constexpr uint64_t UndrawnImages = uint64_t {2048} << 20u; // (at most, of images nobody has drawn)
constexpr uint64_t PoolBlock = uint64_t {64} << 20u;       // (the helper's memory, a block at a time: 2.5 ms of its own)
constexpr auto     AskLater = 500ms;                       // (what couldn't be made is asked for again)
constexpr auto     GiveEvery = 1000ms;                     // (given back near the line: what went before is freed by then)
constexpr auto     PastFor   = 10s;                        // (past the line, on a card without small blocks: nothing is made for so long after)
constexpr auto     HoleEvery = 1000ms;                     // (after no room was found between the things in the card's blocks)
constexpr uint64_t RoomStep = uint64_t {64} << 20u;        // (more than the room kept there must be in the small blocks to take of it: KeepRoom)
constexpr auto     ReturnEvery = 1000ms;                    // (its own pools without a thing in them, near the line: a look)
constexpr uint32_t ReturnAfter = 10;                       // (... so many looks in a row)
constexpr auto     LeaveEvery = 21s;                       // (what the texture cache has already goes there by its age, 20 s: until then the room isn't asked for again)

// The driver's own functions: the recording layer's stand in the default dispatcher.
const vk::detail::DispatchLoaderDynamic& Vk() {
#ifdef KYTY_LOCAL_VULKAN_RECORDING
	return LocalVulkanRecording::DirectDispatch();
#else
	return VULKAN_HPP_DEFAULT_DISPATCHER;
#endif
}

unsigned long long u(uint64_t value) {
	return value;
}
double MB(uint64_t bytes) {
	return static_cast<double>(bytes) / 1e6;
}
uint64_t Us(HiddenAhead::Clock::duration time) {
	return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(time).count());
}

// The weave's base switch as it will be, before its start gates decide (as the loader's hook asks).
bool Asked() {
	const char* const set = std::getenv("KYTY_HIDDEN_AHEAD");
	return set != nullptr && *set != '\0' ? std::strtoll(set, nullptr, 10) != 0
	                                      : Weave::Predicted() && LiveSwitch::BaseValueOf("hidden_ahead") != 0;
}

Why WhyNot(Ahead::Table::Watched watched) {
	switch (watched) {
		case Ahead::Table::Watched::NotThere: return Why::NotThere;
		case Ahead::Table::Watched::Shared: return Why::Shared;
		default: return Why::Unread; // (Gone has a reason already)
	}
}

// (Value 2) What was copied of whole pages, `bytes` read at `address`.
void Prove(Ahead::Piece& piece, uint64_t address, const uint8_t* bytes, uint64_t size) {
	piece.proof.resize(piece.Size() / PageSize);
	for (uint64_t at = 0; at < size; at += PageSize)
		piece.proof[(address + at - piece.begin) / PageSize] = XXH3_64bits(bytes + at, PageSize);
}

} // namespace

HiddenAhead::HiddenAhead(GraphicContext& graphics, CommandScheduler& scheduler, PageManager& pages, GpuResourceManager& resources)
    : m_graphics(graphics), m_scheduler(scheduler), m_pages(pages), m_resources(resources), m_buffers(*this),
      m_images(*this), m_backing(*this), m_switch(&LiveSwitch::FindBase("hidden_ahead")) {}

void HiddenAhead::Start() {
	// (No copy engine of its own, or one that isn't used: every first use as without this.)
	if (!Asked() || m_thread.joinable()) return;
	if (m_graphics.readback_family == static_cast<uint32_t>(-1)) {
		std::printf("Hidden scenery ahead: off, no copy queue\n");
		return;
	}
	// (Its copies are of whole 64 x 64 blocks of elements, or to a level's edge. A queue that takes whole levels alone: buffers
	// only. So where the emulator takes textures' bytes out of memory: a reader on this thread can't have them brought back.)
	uint32_t                             count = 0;
	std::vector<VkQueueFamilyProperties> families;
	Vk().vkGetPhysicalDeviceQueueFamilyProperties(m_graphics.physical_device, &count, nullptr);
	families.resize(count);
	Vk().vkGetPhysicalDeviceQueueFamilyProperties(m_graphics.physical_device, &count, families.data());
	const auto grain = m_graphics.readback_family < count ? families[m_graphics.readback_family].minImageTransferGranularity : VkExtent3D {};
	m_textures_on    = grain.width != 0 && grain.height != 0 && 64 % grain.width == 0 && 64 % grain.height == 0 && !TextureOffload::Enabled();
	LibKernel::Memory::KeepBackingOffsets(); // (ReadLists; the game isn't running yet)
	m_thread = std::thread(&HiddenAhead::Main, this);
}

// (Waited for a second at the most: a card that hangs keeps the helper at its copy, and the emulator is to end all the same.)
void HiddenAhead::End() {
	m_over.store(true, std::memory_order_release);
	m_stop.store(true, std::memory_order_release);
	for (int look = 0; look < 1000 && m_thread.joinable() && !m_ended.load(std::memory_order_acquire); ++look) std::this_thread::sleep_for(1ms);
}

void HiddenAhead::Stop() {
	m_stop.store(true, std::memory_order_release);
	if (m_thread.joinable()) m_thread.join();
	if (m_over.load(std::memory_order_acquire)) ForgetAll(), LetGo(true);
	s_active.store(nullptr, std::memory_order_release);
	const auto& d = Vk();
	m_offers.clear();
	m_kept.clear();
	if (m_semaphore != VK_NULL_HANDLE) d.vkDestroySemaphore(m_graphics.device, m_semaphore, nullptr);
	if (m_pool != VK_NULL_HANDLE) d.vkDestroyCommandPool(m_graphics.device, m_pool, nullptr);
	m_semaphore = VK_NULL_HANDLE, m_pool = VK_NULL_HANDLE;
	m_staging.reset(), m_back.reset();
	for (auto& lane: m_jobs) lane.clear();
}

// --- Any thread ---

bool HiddenAhead::WriteFault(uint64_t address) {
	const bool buffer = m_buffers.WriteFault(address), image = m_images.WriteFault(address);
	if (!buffer && !image) return false;
	LiveCounters::Add(LiveCounters::HiddenAheadFaults);
	return true;
}

void HiddenAhead::Unmapped(uint64_t address, uint64_t size) {
	m_buffers.Unmapped(address, size);
	m_images.Unmapped(address, size);
}

bool HiddenAhead::Mapped(uint64_t address, uint64_t size) {
	return m_resources.IsMapped(address, size);
}
bool HiddenAhead::Alone(uint64_t address, uint64_t size) {
	return LibKernel::Memory::IsUniqueGuestBackingRangeAcrossMappings(address, size);
}
void HiddenAhead::Settle(uint64_t address, uint64_t size) { LibKernel::Memory::AwaitMappingChanges(address, size); }
void HiddenAhead::Watch(uint64_t address, uint64_t size) {
	LiveCounters::Add(LiveCounters::HiddenAheadProtects);
	m_pages.WatchWritesNow(address, size);
}
void HiddenAhead::Unwatch(uint64_t address, uint64_t size) {
	m_pages.UpdatePageWatchers<false>(address, size);
}

// --- The helper ---

// (Windows) Through the game's own view first. Its pages are in the working set, where the game wrote them; read through the second
// view, each comes into it once more: 400 MiB of a hall's walk. A page the GPU wrote can't be read there (asked
// first, or the copy would stop at each), nor can one whose mapping goes meanwhile: the copy stops, and the backing answers, or says
// no. Bytes that change under the copy are the watch's to tell, as they were.
// (Linux) By the table of mappings first, as the lists: nothing held. A reader's slot, which the other way takes for each piece, is waited
// for by whoever maps memory or takes it away, and through him by every protection change: put aside in the middle of a piece, this thread
// held them all up. A write through the second view is told once its bytes are there, so a copy that met it half done has its page marked.
static bool ReadGame(uint64_t address, uint8_t* to, uint64_t size) {
#if defined(_WIN32)
	if (address >> 40u == 0 && !LibKernel::Memory::ReadFaults(address, size) &&
	    Common::GuardedCopy(to, reinterpret_cast<const void*>(address), size) == 0) return true;
#else
	if (LibKernel::Memory::TryReadBackingUnheld(address, to, size)) return true;
#endif
	return LibKernel::Memory::TryReadBackingToHost(address, to, size);
}

// The lists' words: read again and again as long as the scenery stays hidden, so in a way that nobody waits for, wherever this thread is
// put aside: no lock, no reader's slot (a writer of the second view's bytes and every mapping change wait for those). Each is checked by what
// it must be (section-lists.h), and one that can't be had now is asked for again with the next look.
static bool ReadLists(uint64_t address, uint8_t* to, uint64_t size) {
#if defined(_WIN32)
	if (LibKernel::Memory::IsBackedUnheld(address, size) && !LibKernel::Memory::ReadFaults(address, size) &&
	    Common::GuardedCopy(to, reinterpret_cast<const void*>(address), size) == 0) return true;
#endif
	return LibKernel::Memory::TryReadBackingUnheld(address, to, size);
}

bool HiddenAhead::Backing::Read(uint64_t address, void* data, uint64_t size) {
	if (++reads % 4 == 0) owner.Turn();
	if (reads >= 256) { // (some 40 us of small ones)
		reads = 0;
		(void)owner.Quiet(); // (beside workers that never rest: these 40 us in five milliseconds)
		if (owner.m_stop.load(std::memory_order_acquire)) return false;
	}
	return ReadLists(address, static_cast<uint8_t*>(data), size);
}

void HiddenAhead::Turn() {
	if (!m_turns || Clock::now() - m_turn < TurnTime) return;
	std::this_thread::yield();
	m_turn = Clock::now();
}

// The bytes of a thing to be copied, its pages watched.
static bool ReadBytes(uint64_t address, uint8_t* to, uint64_t size) {
	for (uint64_t done = 0; done < size;) {
		const uint64_t bytes = std::min(size - done, PieceBytes);
		if (!ReadGame(address + done, to + done, bytes)) return false;
		done += bytes;
	}
	return true;
}

// (Never without an end: with few workers they may hardly ever all be done at once, and only this thread gives back what the card needs, its own
// things, those the texture cache handed it and its empty blocks.)
bool HiddenAhead::Quiet() {
	for (const auto until = Clock::now() + BusyFor; !m_stop.load(std::memory_order_acquire) && Clock::now() < until;) {
		if (!Weave::WorkLeft()) return true;
		std::this_thread::sleep_for(100us);
	}
	return false;
}

void HiddenAhead::NoteMissed(uint64_t address, uint64_t size) {
	const std::lock_guard lock(m_missed_mutex);
	if (m_missed_now.size() < 1024) m_missed_now.push_back({address, size, LiveControl::g_flips.load(std::memory_order_relaxed)});
}

// (Instrument) A frame that made eight sampled images or more itself, once it is over: one line, how many for which reason, as the helper's own
// lists stand a moment later. 2,000 lines at the most (some 400 in 23 minutes).
void HiddenAhead::TellMissed() {
	constexpr size_t Several = 8;
	std::vector<Missed> missed;
	const auto          flips = LiveControl::g_flips.load(std::memory_order_relaxed);
	{
		const std::lock_guard lock(m_missed_mutex);
		if (m_missed_now.empty() || m_missed_now.back().flip == flips) return;
		missed.swap(m_missed_now);
	}
	enum : size_t { Waits, Comes, Lately, Refused, Unlisted, Went };
	static constexpr std::array<const char*, Went> Names {"waiting for a place", "on their way", "in the texture cache at the last choice", "refused before",
	                                                      "in no list"};
	static constexpr std::array<const char*, static_cast<size_t>(Why::Count)> Whys {
	    "wanted no more", "joined to others", "memory not there yet", "memory shown elsewhere too", "memory changed", "used before it was ready",
	    "another thing wanted there", "another in the way", "no video memory", "system memory given", "room for nearer ones", "not readable", "its block emptied"};
	for (size_t first = 0; first < missed.size();) {
		size_t end = first;
		while (end < missed.size() && missed[end].flip == missed[first].flip) ++end;
		if (end - first >= Several && m_missed_told < 2000) {
			if (m_missed_told == 1999) std::printf("Hidden scenery missed: no more lines like the next\n");
			std::array<std::pair<size_t, uint64_t>, Went + static_cast<size_t>(Why::Count)> counts {};
			std::string places;
			uint64_t    bytes = 0;
			for (size_t i = first; i < end; ++i) {
				const auto& miss = missed[i];
				size_t      why  = Unlisted;
				if (const auto known = m_textures.find(miss.address); known != m_textures.end()) why = known->second->begun ? Comes : Waits;
				else if (std::ranges::any_of(m_there, [&](const auto& item) { return item.second.begin == miss.address; })) why = Lately;
				else if (const auto went = m_went.find(miss.address); went != m_went.end()) why = Went + static_cast<size_t>(went->second);
				else if (std::ranges::any_of(m_later, [&](const auto& item) { return item.second.begin == miss.address; })) why = Refused;
				counts[why].first++, counts[why].second += miss.size, bytes += miss.size;
				if (i - first < 48) places += (i == first ? " 0x" : ",0x") + [&] { char text[24]; std::snprintf(text, sizeof(text), "%llx/%zu", u(miss.address), why); return std::string(text); }();
			}
			std::string reasons;
			for (size_t why = 0; why < counts.size(); ++why) {
				if (counts[why].first == 0) continue;
				reasons += (reasons.empty() ? "" : ", ") + std::to_string(counts[why].first) + (why < Went ? " " : " let go: ") + (why < Went ? Names[why] : Whys[why - Went]);
			}
			++m_missed_told;
			std::printf("Hidden scenery missed: flip %llu made %zu textures itself (%.1f MB): %s; %.0f MB undrawn of %.0f at most, room %.0f of %.0f kept, %zu wait; at%s\n",
			            u(missed[first].flip), end - first, MB(bytes), reasons.c_str(), MB(Undrawn()), MB(UndrawnMost()), MB(m_small_room), MB(RoomKept()),
			            m_waiting_textures.size(), places.c_str());
			std::fflush(stdout);
		}
		first = end;
	}
}

void HiddenAhead::Main() {
	LocalPlatform::SetThreadName("Kyty.Ahead");
	const LocalPlatform::NormalPriority normal;
	LocalPlatform::AvoidCpuList(std::getenv("KYTY_RENDER_CPUS"));
	while (!m_stop.load(std::memory_order_acquire)) {
		const auto manager = SectionLists::g_manager.load(std::memory_order_acquire);
		if (manager != m_manager) { // (another world)
			ForgetAll();
			m_manager   = manager;
			m_next_look = {};
			m_reader.emplace(m_backing, SectionLists::ClassesAt(SectionLists::g_eboot));
			m_world.packages.reserve(1024);
		}
		if (m_manager == 0 || m_lane_failed || m_switch->load(std::memory_order_relaxed) == 0) {
			ForgetAll();
			ForgetShaders();
			LetGo(true);
			ReturnPools(Clock::now());
			std::this_thread::sleep_for(LookEvery);
			continue;
		}
		const bool quiet = Quiet(); // (else nothing is read or made, and what the card needs is given back all the same)
		if (m_stop.load(std::memory_order_acquire)) break;
		TellMissed();
		const auto now = Clock::now();
		const bool any = m_past || !m_runs.empty() || !m_textures.empty() || !m_waiting.empty() || !m_waiting_textures.empty();
		if (any) Usage();
		const uint64_t line     = any ? Line() : UINT64_MAX;
		const bool     critical = any && m_usage >= line; // (without a figure of the card's it reads as past every line)
		if (critical && m_graphics.HolesAlways()) {
			// (What lies in a hole gives the card nothing back: it goes only for the room that is kept. More is made in holes, as long as that room
			// stays: KYTY_HOLES_PAST; nothing without it, until the figure is under the line again.)
			if (now >= m_next_give) m_next_give = now + GiveEvery, GiveBackOwn();
		} else if (critical) {
			// (Without the small blocks all of it goes at once, and nothing is made for a while.)
			if (!std::exchange(m_past, true)) ForgetThings();
			m_past_until = now + PastFor;
		} else if (m_usage > line - std::min(line, ImagesGiven) && now >= m_next_give) {
			m_next_give = now + GiveEvery;
			GiveBack(m_usage + OwnLeft() - line, -std::numeric_limits<float>::infinity(), true);
		}
		if (m_past && (m_graphics.HolesAlways() || (!critical && now >= m_past_until))) m_past = false, m_lost = true, m_next_choice = {}; // (all chosen anew)
		if (any) KeepRoom(now), LeaveMemory();
		ReturnPools(now);
		const bool look = quiet && now >= m_next_look;
		if (look) {
			Look(now);
			m_next_look = now + LookEvery;
			LiveCounters::Add(LiveCounters::HiddenAheadReadUs, Us(Clock::now() - now));
		}
		// (Past the line things may stay: what is let go goes fast, not what is still filled.)
		m_urgent = (critical && !m_graphics.HolesAlways()) || ((critical || m_urgent) && (m_buffers.AnyGone() || m_images.AnyGone()));
		LetGo(false);
		if (!quiet || (look && Weave::WorkLeft())) continue; // (a look is read to its end beside them, but nothing made)
		if (!Make(Clock::now()) && !Shaders(Clock::now())) {
			if (Mode() == 3) Again();
			Report(now);
			// (Some may wait for room: that is asked after with the next look.)
			const bool waits = !m_waiting.empty() || (!m_waiting_textures.empty() && !m_full);
			const bool more  = (waits && (m_paced || !m_short)) || m_buffers.AnyGone() || m_images.AnyGone();
			const auto next = more ? now + (m_paced ? 4ms : 20ms) : std::min(m_next_look, m_next_asking);
			std::this_thread::sleep_for(std::clamp<Clock::duration>(next - Clock::now(), 1ms, LookEvery));
		}
	}
	if (!m_over.load(std::memory_order_acquire)) ForgetAll(), LetGo(true);
	m_ended.store(true, std::memory_order_release);
}

// The packages' states, and the lists of those hidden; each second what of them would be seen from here.
void HiddenAhead::Look(Clock::time_point now) {
	auto& reader = *m_reader;
	m_turns = true, m_turn = now;
	if (!reader.ReadWorld(m_manager, m_world)) {
		// (In the middle of a change, or its memory just being mapped anew beside other: read again at the next look. The world gone, by its
		// manager's own word, or not to be read for so long: all is let go.)
		uint64_t vtable = 0;
		if (m_unread == Clock::time_point {}) m_unread = now;
		if ((m_backing.Read(m_manager, &vtable, sizeof(vtable)) && vtable != SectionLists::ClassesAt(SectionLists::g_eboot).manager) || now >= m_unread + UnreadFor)
			ForgetAll();
		return;
	}
	m_unread = {};
	bool sure = false;
	++m_looks;
	for (const auto& package: m_world.packages) {
		Turn();
		const bool hidden = package.state == State::Hidden && package.target == State::Hidden;
		const bool shown = package.state == State::Shown || package.state == State::FadingIn;
		const auto known = m_entries.find(package.object);
		if (!(hidden || shown)) continue;
		if (package.part == 0) { // (it has none; one that had is let be for some looks: what it lies in is being mapped anew perhaps)
			if (known != m_entries.end() && known->second.partless++ < PartlessLooks) known->second.met = m_looks;
			continue;
		}
		if (shown && known == m_entries.end()) continue; // (shown before it was met: its first uses are over)
		auto& entry = known != m_entries.end() ? known->second : m_entries[package.object];
		if (known == m_entries.end()) entry.serial = ++m_serials;
		entry.met      = m_looks;
		entry.partless = 0;
		entry.package  = package;
		if (shown) {
			if (entry.shown == Clock::time_point {}) entry.shown = now, m_names_moved = true;
			continue;
		}
		if (entry.shown != Clock::time_point {}) entry.shown = {}, m_names_moved = true;
		if (entry.sure || now < entry.read + SureAfter) continue;
		m_turns = false;
		SectionLists::Contents contents;
		(void)Quiet();
		if (m_stop.load(std::memory_order_acquire) || !reader.ReadContents(package.part, contents)) continue;
		entry.sure = entry.read != Clock::time_point {} && contents == entry.contents;
		entry.read = now;
		if (!entry.sure) entry.contents = std::move(contents);
		sure |= entry.sure;
	}
	for (auto at = m_entries.begin(); at != m_entries.end();) {
		const auto entry = at++;
		const bool over  = entry->second.shown != Clock::time_point {} && now >= entry->second.shown + HoldShown;
		if (over || entry->second.met != m_looks) Forget(entry);
	}
	if (sure || now >= m_next_choice) Choose(now, sure);
	m_turns = m_waiting.empty() && (m_waiting_textures.empty() || m_full);
	if (now >= m_next_lost) {
		m_next_lost = now + LostEvery;
		FindLost();
	}
	if (now >= m_next_levels) {
		m_next_levels = now + LevelsEvery;
		FollowLevels();
		AskAgain(now);
	}
}

void HiddenAhead::Choose(Clock::time_point now, bool sure) {
	m_next_choice = now + ChooseEvery;
	if (std::ranges::none_of(m_entries, [](const auto& entry) { return entry.second.sure; })) return;
	if (!sure && !m_lost && m_reader->Still(m_world, m_marks)) return; // (nothing else would choose anew)
	m_turns = false;
	SectionLists::View view;
	m_marks.marks.clear();
	if (!m_reader->Fit(m_world, view)) return;
	m_reader->Mark(view, m_marks);
	float moved = 0.0f;
	for (size_t k = 0; k < 3; ++k) moved += (view.eye[k] - m_view.eye[k]) * (view.eye[k] - m_view.eye[k]);
	if (!std::exchange(m_lost, false) && !sure && moved < 0.25f) return; // (half a metre)
	m_view = view;
	// (The nearest package first: the one whose nearest thing is.)
	std::vector<std::pair<float, Entry*>> order;
	for (auto& [object, entry]: m_entries) {
		if (!entry.sure || entry.shown != Clock::time_point {}) continue;
		entry.distance = SectionLists::Nearest(entry.contents, view);
		order.emplace_back(entry.distance, &entry);
	}
	std::ranges::sort(order, {}, &std::pair<float, Entry*>::first);
	m_covered.clear();
	SectionLists::Choice choice;
	for (const auto& [distance, entry]: order) {
		SectionLists::Choose(entry->contents, view, choice);
		if (!m_past) AddRuns(*entry, choice.buffers), AddTextures(*entry, choice.textures);
		AddNames(*entry, choice.sets);
	}
	Rank();
}

void HiddenAhead::Rank() {
	std::unordered_map<uint32_t, float> distances;
	for (const auto& [object, entry]: m_entries) distances.emplace(entry.serial, entry.distance);
	for (const auto& [begin, texture]: m_textures) {
		texture->distance = std::numeric_limits<float>::max();
		for (const auto owner: texture->owners)
			if (const auto at = distances.find(owner); at != distances.end()) texture->distance = std::min(texture->distance, at->second);
	}
	std::ranges::stable_sort(m_waiting_textures, {}, [](const auto& texture) { return texture->distance; });
	// (The nearest that waits for the room others hold gets it from those farther by a quarter and five metres: walking to and fro
	// on the spot moves nothing.)
	const auto next = std::ranges::find_if(m_waiting_textures, [](const auto& texture) { return !texture->begun; });
	if (next != m_waiting_textures.end() && Undrawn() + (*next)->Size() > UndrawnMost())
		GiveBack((*next)->Size(), (*next)->distance + std::abs((*next)->distance) * 0.25f + 5.0f, false);
}

uint64_t HiddenAhead::Undrawn() {
	uint64_t bytes = 0, looked = 0; // (one taken over in a wait too, until TouchKept finds it drawn or gone)
	for (const auto& [begin, texture]: m_textures) {
		if (++looked % 16 == 0) Turn();
		if (texture->begun && (!texture->taken.load(std::memory_order_relaxed) || texture->early.load(std::memory_order_relaxed)))
			bytes += texture->Size();
	}
	return bytes;
}

// (One taken over in a wait is the texture cache's: it is no longer kept from going stale there. That makes room among the images nobody has
// drawn at once; it frees nothing on the card yet, so for the card's sake, `caches`, it doesn't count. Nor do those then that lie in holes.)
void HiddenAhead::GiveBack(uint64_t bytes, float beyond, bool caches) {
	std::vector<Texture*> farthest;
	for (const auto& [begin, texture]: m_textures)
		if (texture->begun && texture->distance > beyond && !(caches && texture->in_hole) &&
		    (!texture->taken.load(std::memory_order_relaxed) || texture->early.load(std::memory_order_relaxed)))
			farthest.push_back(texture.get());
	std::ranges::sort(farthest, std::ranges::greater {}, &Texture::distance);
	// (A place, and the card has no memory to spare for what takes it: those first whose memory comes back with it.)
	if (!caches && m_usage + bytes + OwnLeft() > Line())
		std::ranges::stable_partition(farthest, [](const Texture* texture) { return !texture->taken.load(std::memory_order_relaxed); });
	uint64_t given = 0;
	for (auto* const texture: farthest) {
		if (given >= bytes) break;
		if (texture->taken.load(std::memory_order_acquire)) {
			texture->early.store(false, std::memory_order_relaxed);
			texture->keep.store(false, std::memory_order_relaxed);
			if (!caches) given += texture->Size();
			continue;
		}
		m_images.GiveUp(*texture, Why::Displaced); // (LetGo frees it, at the frames' pace)
		given += texture->Size();
	}
}

// (KYTY_HOLES_FIRST) The room between the things in the small blocks that is left for what is drawn: a texture shown next, that found none,
// would fetch a block for good. As much as the card's figure is past the mark 1.5 GiB under the line: nothing while there is plenty, the
// more the closer it comes.
uint64_t HiddenAhead::RoomKept() const {
	return m_graphics.HolesAlways() ? GraphicContext::RoomKept(m_usage, Line()) : 0;
}

uint64_t HiddenAhead::SmallRoom(Clock::time_point now) {
	if (now >= m_next_room) m_next_room = now + UsageEvery, m_leaving = m_graphics.leaving.load(std::memory_order_relaxed), m_small_room = m_graphics.SmallRoom();
	return m_small_room;
}

// KYTY_HOLES_PAST (holes_past, 1 with the weave, 0 without; `set` live; beside KYTY_HOLES_FIRST=1): what is hidden is made in holes past the line
// too, by the same rule as under it: the room for what is drawn stays free, 1.5 GiB from the line on.
//
// What lies in a hole takes nothing of the card past the line either, and a card can stand there for long: the blocks of a load come back slowly,
// and other programs take video memory. Without this up to 2,400 things wait beside 0.5 to 4.9 GiB of holes then.
bool HiddenAhead::HolesPast() const {
	static const auto& on = LiveSwitch::FindBase("holes_past");
	return on.load(std::memory_order_relaxed) != 0 && m_graphics.HolesAlways();
}

bool HiddenAhead::RoomInHoles(uint64_t size, Clock::time_point now) {
	if (!m_graphics.HolesAlways()) return true;
	const uint64_t kept = RoomKept();
	// (What was let go for a block to be emptied has its room already: as much of the step isn't asked for.)
	return (m_usage < Line() || HolesPast()) && (kept == 0 || SmallRoom(now) >= kept + RoomStep - std::min(RoomStep, m_moved_room) + size);
}

// KYTY_HIDDEN_NEAR (hidden_near, MiB; 2048 with the weave; `set` live): so many of the images nobody has drawn are held at the most while room
// is kept; 1024: half of what is held elsewhere.
//
// The images round the player want what they want whatever the card holds: round one hall 1.6 GB. With 1 GiB the farthest of them wait, and
// 36 of them are not there when the hall comes into view, 6 where all are held. What is to be left for what is drawn is said by another rule, by
// the card's own figure (RoomKept).
static uint64_t UndrawnNear() {
	static const auto& most = LiveSwitch::FindBase("hidden_near");
	const auto         mib  = most.load(std::memory_order_relaxed);
	return std::min(UndrawnImages, (mib > 0 ? static_cast<uint64_t>(mib) : uint64_t {1024}) << 20u);
}

// (The nearer the mark the fewer, down to UndrawnNear there: at one step the memory given back at the mark would be taken again under it.)
uint64_t HiddenAhead::UndrawnMost() const {
	if (!m_graphics.HolesAlways()) return UndrawnImages;
	const uint64_t line = Line(), mark = line - std::min(line, GraphicContext::NearLine);
	return std::min(UndrawnImages, UndrawnNear() + (mark - std::min(mark, m_usage)));
}

// (An image in memory of its own, where that is left under the line: none while room is kept, or the blocks it fetches are what that is to save.)
uint64_t HiddenAhead::OwnLeft() const { return m_graphics.HolesAlways() ? GraphicContext::NearLine : ImagesLeft; }

// Who makes room: first the dead textures the image pool keeps for reuse (as long as others wait for a place too), then the farthest nobody
// has drawn.
void HiddenAhead::KeepRoom(Clock::time_point now) {
	if (now < m_next_keep || m_images.AnyGone()) return; // (what went before is freed first)
	m_next_keep = now + UsageEvery;
	const uint64_t kept = RoomKept();
	if (kept == 0) return;
	if (const uint64_t undrawn = Undrawn(), most = UndrawnNear(); undrawn > most + RoomStep) {
		GiveFarthest(undrawn - most, true, now);
		return;
	}
	const uint64_t room = SmallRoom(now), wanted = kept + (m_waiting_textures.empty() && m_waiting.empty() ? 0 : 2 * RoomStep);
	if (room < wanted && m_graphics.DropDeadTextures(wanted - room) != 0) m_next_room = now; // (asked again the next time)
	else if (room + m_leaving < kept) GiveFarthest(kept - room - m_leaving, false, now); // (what idle textures leave: TextureCache::RetireIdle)
}

// So many bytes of the images nobody has drawn, the farthest first: those in holes, or (`any`) those with memory of their own and then
// these. One taken over in a wait (TakeHeld) is the texture cache's: no longer kept from going stale there, it goes by its age.
void HiddenAhead::GiveFarthest(uint64_t bytes, bool any, Clock::time_point now) {
	std::vector<std::pair<float, Texture*>> own, holes;
	for (const auto& [begin, texture]: m_textures)
		if (texture->begun && (!texture->taken.load(std::memory_order_relaxed) || texture->early.load(std::memory_order_relaxed)))
			(texture->in_hole ? holes : own).emplace_back(texture->distance, texture.get());
	uint64_t given = 0;
	bool     left  = false;
	for (auto* const some: {&own, &holes}) {
		if (some == &own && !any) continue;
		std::ranges::sort(*some, std::ranges::greater {});
		for (const auto& [distance, texture]: *some) {
			if (given >= bytes) break;
			if (texture->taken.load(std::memory_order_acquire)) {
				if (now < m_next_leave) continue;
				texture->early.store(false, std::memory_order_relaxed);
				texture->keep.store(false, std::memory_order_relaxed);
				left = true;
			} else m_images.GiveUp(*texture, Why::Displaced); // (LetGo frees it, at the frames' pace)
			given += texture->Size();
		}
	}
	if (left) m_next_leave = now + LeaveEvery;
}

// (What went is freed by LetGo, at the frames' pace, and asked for again half a second later: Refuse.)
void HiddenAhead::LeaveMemory() {
	const auto memory = m_leave.load(std::memory_order_acquire);
	if (memory == VK_NULL_HANDLE) return;
	for (const auto& [begin, texture]: m_textures)
		if (texture->begun && texture->lies_in == memory && !texture->taken.load(std::memory_order_acquire)) {
			m_images.GiveUp(*texture, Why::Moved);
			m_moved_room += std::exchange(texture->lies_in, VK_NULL_HANDLE) != VK_NULL_HANDLE ? texture->Size() : 0;
		}
	for (const auto& [begin, run]: m_runs)
		if (run->copied != 0 && run->lies_in == memory && !run->taken.load(std::memory_order_acquire)) m_buffers.GiveUp(*run, Why::Moved);
}

void HiddenAhead::GiveBackOwn() {
	GiveBack(std::numeric_limits<uint64_t>::max(), -std::numeric_limits<float>::infinity(), true);
	for (const auto& [begin, run]: m_runs) {
		if (run->in_hole) continue;
		if (run->taken.load(std::memory_order_acquire)) run->keep.store(false, std::memory_order_relaxed); // (it goes by its age there)
		else if (run->copied != 0) m_buffers.GiveUp(*run, Why::Displaced); // (one still waiting has no buffer)
	}
}

uint64_t HiddenAhead::Line() const {
	return m_resources.GetTextureCache().ClearsFrom();
}

// The ranges not asked for before, those that share a 16 KiB page as one run; a run made already that reaches into a new one's
// pages is made again as part of it.
void HiddenAhead::AddRuns(Entry& entry, const std::vector<SectionLists::Range>& ranges) {
	std::vector<std::pair<uint64_t, uint64_t>> wanted;
	for (const auto& range: ranges)
		if (entry.asked.insert(range).second) wanted.emplace_back(range.address, range.size);
	auto spans = Ahead::Join(wanted);
	for (auto span: spans) {
		if (!LibKernel::Memory::IsBackedUnheld(span.begin, span.end - span.begin)) {
			Tell(false, Why::NotThere);
			Miss(span, 0);
			continue;
		}
		std::vector<uint32_t> owners {entry.serial};
		bool                  held = false;
		for (auto at = m_runs.lower_bound(span.begin);;) {
			if (at != m_runs.begin() && std::prev(at)->second->end > span.begin) --at;
			if (at == m_runs.end() || at->first >= span.end) break;
			auto& run = *at->second;
			for (const auto owner: run.owners)
				if (std::ranges::find(owners, owner) == owners.end()) owners.push_back(owner);
			if (run.begin <= span.begin && span.end <= run.end) {
				run.owners = std::move(owners);
				held       = true;
				break;
			}
			span.begin = std::min(span.begin, run.begin), span.end = std::max(span.end, run.end);
			run.keep.store(false, std::memory_order_relaxed); // (taken over in a wait, it goes by its age there: else the larger one would never be made)
			m_buffers.GiveUp(run, Why::Joined);
			at = m_runs.erase(at);
		}
		if (held) continue;
		if (span.end - span.begin > PoolBlock) { // (larger than a block of its memory: its first use's, as a texture's; it stays asked for)
			Tell(false, Why::NoMemory);
			continue;
		}
		// (A buffer is over some of it: the caches', for what is shown already. Its first use finds that, or joins it.)
		if (m_resources.GetBufferCache().AheadCovered(span.begin, span.end)) {
			for (const auto& range: ranges) // (asked for again with the next choice: the caches let go what isn't used)
				if (range.address >= span.begin && range.address < span.end) entry.asked.erase(range);
			m_covered.push_back(span);
			m_told.skipped++;
			continue;
		}
		auto run    = std::make_shared<Run>();
		run->begin  = span.begin;
		run->end    = span.end;
		run->owners = std::move(owners);
		m_runs.emplace(run->begin, run);
		m_waiting.push_back(std::move(run));
	}
}

// The textures not asked for before, or no longer (Unask).
void HiddenAhead::AddTextures(Entry& entry, const std::vector<uint64_t>& objects) {
	if (!m_textures_on || objects.empty()) return;
	auto& reader = *m_reader;
	for (const auto object: objects) {
		if (!entry.asked_textures.insert(object).second) continue;
		SectionLists::Texture read;
		uint32_t              first = 0;
		// (Not made up by the game yet: unreadable, without an address, or its first level above its last.)
		if (!reader.ReadTexture(object, read) || (read.descriptor[0] | (read.descriptor[1] & 0xffu)) == 0 ||
		    (read.descriptor[3] >> 12u & 15u) > (read.descriptor[3] >> 16u & 15u)) {
			Tell(true, Why::Unread);
			Refuse(object);
			continue;
		}
		// (The texture cache had an image there, and has it still: known by its slot, so nothing is asked of the cache.)
		if (const auto there = m_there.find(object); there != m_there.end()) {
			const uint64_t address = (uint64_t {read.descriptor[0]} | uint64_t {read.descriptor[1] & 0xffu} << 32u) << 8u;
			if (there->second.begin == address && Stands(there->second.slot)) {
				entry.asked_textures.erase(object);
				m_told.skipped++;
				continue;
			}
			m_there.erase(there);
		}
		auto texture = std::make_shared<Texture>();
		if (!AheadTextureInfo(m_graphics, read.descriptor, texture->info, texture->surface, first)) {
			// (Of a kind that isn't made here, or read as the game wrote it: the same words half a second later are final.)
			auto& later = m_later[object];
			if (std::exchange(later.words, read.descriptor) != read.descriptor || Clock::now() < later.at) Refuse(object);
			continue;
		}
		if (texture->info.data.size > PoolBlock) { // (nor one larger than a block of its memory)
			Tell(true, Why::NoMemory);
			continue;
		}
		const uint64_t begin = texture->info.data.address;
		if (const auto known = m_textures.find(begin); known != m_textures.end()) {
			auto& owners = known->second->owners;
			if (std::ranges::find(owners, entry.serial) == owners.end()) owners.push_back(entry.serial);
			continue;
		}
		// (Its memory isn't there yet, by the table of offsets: no lock is taken to find that again and again.)
		if (!LibKernel::Memory::IsBackedUnheld(begin, texture->LevelEnd(first))) {
			Tell(true, Why::NotThere);
			Refuse(object);
			auto& later = m_later[object];
			later.named = read.descriptor, later.begin = begin, later.bytes = texture->LevelEnd(first);
			continue;
		}
		if (const auto id = Held(begin)) {
			m_there.insert_or_assign(object, There {begin, SlotOf(id)});
			entry.asked_textures.erase(object);
			m_told.skipped++;
			continue;
		}
		texture->begin      = begin;
		texture->end        = texture->info.data.End();
		texture->object     = object;
		texture->descriptor = read.descriptor;
		texture->wanted     = texture->LevelEnd(first);
		texture->queued     = true;
		texture->distance   = entry.distance;
		texture->owners.push_back(entry.serial);
		m_textures.emplace(begin, texture);
		m_went.erase(begin);
		m_waiting_textures.push_back(std::move(texture));
	}
}

// The shaders of the technique sets, and of passes of them, not met before.
void HiddenAhead::AddNames(Entry& entry, const std::vector<SectionLists::Choice::Use>& sets) {
	constexpr uint64_t                     Unread = ~uint64_t {0};
	auto&                                  reader = *m_reader;
	std::vector<SectionLists::Programs>    programs;
	std::unordered_map<uint64_t, uint64_t> hashes; // (many sets share a program)
	const auto                             hash = [&](uint64_t code) {
        const auto [known, first] = hashes.try_emplace(code, 0);
        if (first && !ShaderHashAtNoFault(code, known->second)) known->second = Unread;
        return known->second;
	};
	bool added = false, unread = false;
	for (const auto& [set, passes]: sets) {
		auto&         asked = entry.asked_sets[set];
		const uint8_t more  = passes & ~asked;
		if (more == 0) continue;
		programs.clear();
		bool all = reader.ReadPrograms(set, more, programs);
		for (const auto& [vertex, pixel]: programs) {
			const ShaderAhead::Name name {hash(vertex), pixel != 0 ? hash(pixel) : 0};
			if (name.vertex == Unread || name.pixel == Unread) {
				all = false;
				continue;
			}
			if (name.vertex == 0 || (pixel != 0 && name.pixel == 0) || std::ranges::find(entry.names, name) != entry.names.end()) continue;
			entry.names.push_back(name);
			added = true;
		}
		// (One whose shader couldn't be read just now is asked for again, by the next choices.)
		if (all || entry.unread >= UnreadChoices) asked |= more;
		else unread = true;
	}
	if (unread) entry.unread++, m_refused = true; // (one comes in five seconds at the latest)
	if (added) m_next_asking = {}, m_names_moved = true;
}

// What the shaders of all that is hidden need: asked of the pipeline cache a few names at a time, the nearest package's first; then
// the jobs that gave, one a call; then the next asking.
bool HiddenAhead::Shaders(Clock::time_point now) {
	auto* const pipelines = m_pipelines.load(std::memory_order_acquire);
	if (pipelines == nullptr) return false;
	if (!m_asks) {
		for (auto& lane: m_jobs) {
			if (lane.empty()) continue;
			const auto job = std::move(lane.front());
			lane.pop_front();
			if (job->Now() == ShaderAhead::Job::Queued) m_told.shaders++;
			job->Do();
			if (job->Now() == ShaderAhead::Job::Failed) pipelines->NoteAheadFailed();
			LiveCounters::Add(LiveCounters::ShadersAheadUs, Us(Clock::now() - now));
			m_last_work = now;
			return true;
		}
		if (now < m_next_asking) return false;
		m_next_asking   = now + AskEvery;
		const auto news = pipelines->AheadNews();
		if (!m_names_moved && news == m_news && !pipelines->AheadRoomMoved()) return false; // (they would give what they gave)
		m_names_moved = false;
		m_news        = news;
		std::vector<const Entry*> order;
		for (const auto& [object, entry]: m_entries)
			if (!entry.names.empty()) order.push_back(&entry);
		if (order.empty() && !m_asked) return false;
		std::ranges::sort(order, {}, &Entry::distance);
		std::map<ShaderAhead::Name, size_t> met;
		m_names.clear();
		for (const auto* entry: order)
			for (const auto& name: entry->names) {
				const auto [known, first] = met.try_emplace(name, m_names.size());
				if (first) m_names.push_back(name);
				m_names[known->second].shown |= entry->shown != Clock::time_point {};
			}
		m_name = 0;
		m_walk = {};
		m_asks = true;
		m_asked |= !m_names.empty(); // (before the first name: broken off in the middle, its jobs are let go all the same)
		++m_asking;
	}
	bool done = false;
	if (m_name < m_names.size()) {
		const auto                      part = std::span<const ShaderAhead::Name>(m_names).subspan(m_name).first(std::min(AskNames, m_names.size() - m_name));
		std::vector<ShaderAhead::Asked> jobs;
		done = pipelines->AskAhead(part, m_asking, jobs);
		if (done) m_name += part.size();
		for (auto& [job, lane]: jobs) m_jobs[std::min<size_t>(lane, m_jobs.size() - 1)].push_back(std::move(job));
	} else {
		std::vector<std::shared_ptr<ShaderAhead::Job>> gone; // (freed here)
		done = pipelines->LetGoAhead(m_asking, m_walk, gone);
		if (m_walk.Over()) m_asks = false, m_asked = !m_names.empty();
	}
	if (!done) std::this_thread::sleep_for(200us); // (the lock isn't free: a pipeline is being made)
	return true;
}

// The switch is off, or the world gone: an asking without names.
void HiddenAhead::ForgetShaders() {
	auto* const pipelines = m_pipelines.load(std::memory_order_acquire);
	m_names.clear();
	m_asks        = false;
	m_names_moved = true;
	if (m_asked && pipelines != nullptr) {
		std::vector<std::shared_ptr<ShaderAhead::Job>> gone;
		ShaderAhead::Walk                              walk;
		for (++m_asking; !walk.Over();)
			if (!pipelines->LetGoAhead(m_asking, walk, gone)) return; // (the next call goes through it again. The jobs stay until then: named again before that they are done)
	}
	for (auto& lane: m_jobs) lane.clear();
	m_asked = false;
}

// (The texture cache holds an image there: the scenery shares it, or was shown before. Its lock is the GPU thread's at every lookup, so
// this is asked once a texture, before one is made; whether that image stands yet, by its slot.)
Common::SlotId HiddenAhead::Held(uint64_t address) {
	return m_resources.GetTextureCache().ImageStartingAt(address);
}
bool HiddenAhead::Stands(uint64_t slot) const {
	return m_resources.GetTextureCache().Stands(IdOf(slot));
}

// The game streams a texture in from its smallest levels and lowers its T#'s first level as each larger one is there. (The T#'s words as
// they were: no level came. That is all but a few, each time.)
void HiddenAhead::FollowLevels() {
	for (auto at = m_textures.begin(); at != m_textures.end();) {
		const auto& texture = at->second;
		if (texture->queued || texture->wanted == texture->Size() ||
		    (texture->shared != 0 && texture->shared == LibKernel::Memory::BackingOffsetChanges())) {
			++at;
			continue;
		}
		texture->shared = 0;
		SectionLists::Texture read;
		const bool            there = m_reader->ReadTexture(texture->object, read);
		// (Its object not to be read just now, as the lists that name it for a moment: looked at again.)
		if (!there && texture->unread++ < PartlessLooks) {
			++at;
			continue;
		}
		if (there) texture->unread = 0;
		if (there && read.descriptor == texture->descriptor) {
			++at;
			continue;
		}
		ImageInfo         info;
		TileSurfaceLayout surface;
		uint32_t          first = 0;
		if (!there || !AheadTextureInfo(m_graphics, read.descriptor, info, surface, first) ||
		    !SameTexture(info, texture->info)) { // (gone, or another by now)
			Refuse(texture->object);
			m_images.GiveUp(*texture, Why::Unwanted);
			at = m_textures.erase(at);
			continue;
		}
		texture->descriptor = read.descriptor;
		if (const uint64_t wanted = texture->LevelEnd(first); wanted > texture->wanted) {
			if (!LibKernel::Memory::IsBackedUnheld(texture->begin + texture->copied, wanted - texture->copied)) {
				texture->descriptor.fill(~0u); // (named before its memory is there: looked at again, whatever the words)
				++at;
				continue;
			}
			texture->wanted = wanted;
			texture->queued = true;
			m_waiting_textures.push_back(texture);
		}
		++at;
	}
}

// What couldn't be made. (Nothing is made of a texture, nor any protection, before its memory is there: StageTextures.)
void HiddenAhead::AskAgain(Clock::time_point now) {
	std::vector<uint64_t> objects;
	const size_t          waiting = m_waiting_textures.size();
	for (auto& [package, entry]: m_entries) {
		if (entry.again.empty() || entry.shown != Clock::time_point {}) continue;
		objects.clear();
		for (const auto object: entry.again)
			if (Due(object, now)) objects.push_back(object);
		for (const auto object: objects) entry.again.erase(object), entry.asked_textures.erase(object);
		AddTextures(entry, objects);
	}
	if (m_waiting_textures.size() != waiting) Rank();
}

bool HiddenAhead::Due(uint64_t object, Clock::time_point now) {
	const auto known = m_later.find(object);
	if (known == m_later.end()) return true;
	auto& later = known->second;
	if (later.at > now) return false;
	if (later.changes != 0) return later.changes != LibKernel::Memory::BackingOffsetChanges();
	if (later.bytes == 0) return true;
	SectionLists::Texture read;
	if (!m_reader->ReadTexture(object, read) || read.descriptor != later.named || LibKernel::Memory::IsBackedUnheld(later.begin, later.bytes)) return true;
	later.at = now + AskLater;
	return false;
}

void HiddenAhead::Tell(bool image, Why why) {
	m_told.why[image ? 1 : 0][static_cast<size_t>(why)]++;
}

void HiddenAhead::Refuse(uint64_t object) {
	auto& later   = m_later[object];
	later.at      = Clock::now() + AskLater;
	later.changes = later.bytes = 0;
	for (auto& [package, entry]: m_entries)
		if (entry.asked_textures.contains(object)) entry.again.insert(object);
}

void HiddenAhead::Unask(uint64_t object) {
	for (auto& [package, entry]: m_entries) entry.asked_textures.erase(object);
}

// A run's ranges asked for again with their packages' next choice.
void HiddenAhead::Unask(const Ahead::Span& span) {
	for (auto& [object, entry]: m_entries)
		std::erase_if(entry.asked, [&](const auto& range) { return range.address >= span.begin && range.address < span.end; });
}

// A range over which no run can be made for as long as its memory stays as it is. (It stays asked for: else each look for what was lost would
// bring a choice of everything, to refuse it again.)
// (`changes`: its memory is shown elsewhere too, and how often mappings had changed before that was found; 0: it isn't there.)
void HiddenAhead::Miss(const Ahead::Span& span, uint64_t changes) {
	const auto known = std::ranges::find(m_missing, span, &Missing::span);
	auto&      entry = known != m_missing.end() ? *known : m_missing.emplace_back();
	entry            = {span, changes};
}

// KYTY_HIDDEN_AGAIN (hidden_again, 1 with the weave, 0 without; `set` live): what the last choice passed over, for its caches had it already, is
// looked at every five seconds: once some of it has left them, a choice is made without a step taken.
//
// What is drawn no longer goes from its cache by its age, 20 s for a texture. A choice comes with a step or a new list: without this, what
// goes while the player stands still would be missing at the next step, in one wait before a hall 45 textures and 245 buffers of the hidden
// scenery. One who waits at a door and then goes through takes that step into the scenery itself.
bool HiddenAhead::PassedOverLeft() {
	static const auto& on = LiveSwitch::FindBase("hidden_again");
	if (on.load(std::memory_order_relaxed) == 0) return false;
	size_t     looked = 0;
	const auto turn   = [&] {
        if (++looked % 8 == 0) Turn();
	};
	// (Out of the list too: one no list names any more isn't asked after again.)
	const auto left = std::erase_if(m_there, [&](const auto& item) {
		turn();
		return !Stands(item.second.slot);
	});
	return left != 0 || std::ranges::any_of(m_covered, [&](const auto& span) {
		turn();
		return !m_resources.GetBufferCache().AheadCovered(span.begin, span.end);
	});
}

// What was taken over and isn't in its cache any more, with its scenery still hidden: to be made again, that thing alone. (Its cache let it go
// for want of memory, or another thing took its place: TouchKept keeps it from going stale.)
void HiddenAhead::FindLost() {
	m_lost |= std::exchange(m_refused, false);
	m_lost |= PassedOverLeft();
	for (auto at = m_missing.begin(); at != m_missing.end();) {
		const auto [span, changes] = *at;
		if (!LibKernel::Memory::IsBackedUnheld(span.begin, span.end - span.begin) || changes == LibKernel::Memory::BackingOffsetChanges()) {
			++at;
			continue;
		}
		Unask(span);
		at     = m_missing.erase(at);
		m_lost = true;
	}
	size_t looked = 0;
	for (auto at = m_runs.begin(); at != m_runs.end();) {
		auto& run = at++->second;
		if (++looked % 8 == 0) Turn();
		if (!run->taken.load(std::memory_order_acquire) || m_resources.GetBufferCache().AheadCovered(run->begin, run->end)) continue;
		if (!Hidden(run->owners)) { // (shown by now: it was drawn, and its first use is over)
			Unask({run->begin, run->end});
			m_runs.erase(std::prev(at));
			continue;
		}
		auto again    = std::make_shared<Run>();
		again->begin  = run->begin;
		again->end    = run->end;
		again->owners = std::move(run->owners);
		run           = again;
		m_waiting.push_back(std::move(again));
	}
	for (auto at = m_textures.begin(); at != m_textures.end();) {
		const auto& texture = *at->second;
		if (++looked % 8 == 0) Turn();
		if (!texture.taken.load(std::memory_order_acquire) || Stands(texture.slot.load(std::memory_order_relaxed))) {
			++at;
			continue;
		}
		Refuse(texture.object); // (asked for again: AskAgain)
		at = m_textures.erase(at);
	}
}

bool HiddenAhead::Hidden(const std::vector<uint32_t>& owners) const {
	return std::ranges::any_of(m_entries, [&](const auto& entry) {
		return entry.second.shown == Clock::time_point {} && std::ranges::find(owners, entry.second.serial) != owners.end();
	});
}

void HiddenAhead::Forget(std::map<uint64_t, Entry>::iterator entry) {
	const auto serial = entry->second.serial;
	const auto forget = [serial](auto& pieces, Ahead::Table& table) {
		for (auto at = pieces.begin(); at != pieces.end();) {
			auto& piece = *at->second;
			std::erase(piece.owners, serial);
			if (piece.owners.empty()) {
				piece.keep.store(false, std::memory_order_relaxed);
				table.GiveUp(piece, Why::Unwanted);
				at = pieces.erase(at);
			} else {
				++at;
			}
		}
	};
	forget(m_runs, m_buffers);
	forget(m_textures, m_images);
	m_names_moved |= !entry->second.names.empty();
	m_entries.erase(entry);
	std::erase_if(m_missing, [this](const Missing& missing) { // (what nobody names any more)
		return std::ranges::none_of(m_entries, [&](const auto& other) {
			const auto range = other.second.asked.lower_bound({missing.span.begin});
			return range != other.second.asked.end() && range->address < missing.span.end;
		});
	});
}

// (Value 3) All that is there let go, to be made again.
void HiddenAhead::Again() {
	if ((m_runs.empty() && m_textures.empty()) || !m_waiting.empty() || !m_waiting_textures.empty()) return;
	for (const auto& [begin, run]: m_runs) m_buffers.GiveUp(*run, Why::Unwanted);
	for (const auto& [begin, texture]: m_textures) m_images.GiveUp(*texture, Why::Unwanted);
	m_runs.clear();
	m_textures.clear();
	for (auto& [object, entry]: m_entries) {
		entry.asked.clear();
		entry.asked_textures.clear();
	}
	ForgetShaders();
	m_next_asking = {};
	Choose(Clock::now(), true);
}

void HiddenAhead::ForgetAll() {
	ForgetThings();
	m_names_moved |= !m_entries.empty();
	m_entries.clear();
}

// All buffers and textures let go. What is hidden stays known, and what its shaders need stays made: that takes next to nothing of the card.
// (Forgotten too, an asking without names let all of that go ten seconds later, and the lists, read anew, had it made again: without end on a
// card that stands past its line.)
void HiddenAhead::ForgetThings() {
	m_moved_room = 0;
	for (const auto& [begin, run]: m_runs) {
		run->keep.store(false, std::memory_order_relaxed);
		m_buffers.GiveUp(*run, Why::Unwanted);
	}
	for (const auto& [begin, texture]: m_textures) {
		texture->keep.store(false, std::memory_order_relaxed);
		m_images.GiveUp(*texture, Why::Unwanted);
	}
	m_runs.clear();
	m_textures.clear();
	m_waiting.clear();
	m_waiting_textures.clear();
	m_later.clear();
	m_missing.clear();
	m_there.clear();
	m_went.clear();
	m_covered.clear();
	for (auto& [object, entry]: m_entries) entry.asked.clear(), entry.asked_textures.clear(), entry.again.clear();
}

// (As many a second at a higher limit as at 120.)
uint64_t HiddenAhead::LimitShare() {
	return std::min<uint64_t>(PaceAtLimit, uint64_t {PaceAtLimit} * 120 / Limit());
}

bool HiddenAhead::Pace() {
	const auto flips = LiveControl::g_flips.load(std::memory_order_relaxed);
	if (flips != m_pace_flip) {
		const uint64_t share = m_urgent ? PaceAtLimit : AtLimit(flips) ? LimitShare() : PacePerFlip; // (past the line as fast as may be, however few the frames)
		m_pace_left          = static_cast<uint32_t>(std::min<uint64_t>(m_pace_left + (flips - m_pace_flip) * share, 2 * share));
		m_pace_flip = flips;
	}
	m_pace_spent = m_pace_left != 0;
	if (m_pace_spent) {
		m_pace_left--;
		return true;
	}
	if (!Flipping()) return true;
	m_paced = true;
	return false;
}

bool HiddenAhead::Flipping() {
	const auto flips = LiveControl::g_flips.load(std::memory_order_relaxed);
	if (flips == 0) return false;
	const auto last = LiveControl::g_flip_times[(flips - 1) % LiveControl::FlipTimes].load(std::memory_order_relaxed);
	return Clock::now().time_since_epoch() - std::chrono::nanoseconds(last) <= NoFlips;
}

void HiddenAhead::Unspent() {
	if (std::exchange(m_pace_spent, false)) m_pace_left++;
}

// What nobody will take: out of the table, its watch ended, what was made of it freed (the graphics queue never saw it).
void HiddenAhead::LetGo(bool all) {
	const auto begun = Clock::now();
	m_graphics.FreeAheadImages();
	while ((m_buffers.AnyGone() || m_images.AnyGone()) && (all || Pace())) {
		std::shared_ptr<Ahead::Piece> buffer, image;
		bool                          watched = false;
		image = m_images.TakeGone(watched); // (they hold the more memory)
		if (image == nullptr) buffer = m_buffers.TakeGone(watched);
		if (buffer == nullptr && image == nullptr) return;
		if (!all && !watched) Unspent(); // (its watch had ended, with its mapping mostly: no protection now)
		(buffer != nullptr ? buffer : image)->keep.store(false, std::memory_order_relaxed); // (its offer goes with the next look at them: Offers)
		if (buffer != nullptr) {
			auto& run = static_cast<Run&>(*buffer);
			// (Still wanted, where it is still listed: made again, of what is there then.)
			if (const auto known = m_runs.find(run.begin); known != m_runs.end() && known->second == buffer) {
				const Ahead::Span span {run.begin, run.end};
				if (run.why == Why::NotThere || run.why == Why::Shared) Miss(span, run.why == Why::Shared ? run.changes : 0);
				else Unask(span), m_refused = true;
				m_runs.erase(known);
			}
			if (run.buffer != VK_NULL_HANDLE) vmaDestroyBuffer(m_graphics.allocator, run.buffer, run.allocation);
			run.buffer = VK_NULL_HANDLE;
		} else {
			auto& texture = static_cast<Texture&>(*image);
			if (m_went.size() >= 8192) m_went.clear();
			m_went.insert_or_assign(texture.begin, image->why);
			if (const auto known = m_textures.find(texture.begin); known != m_textures.end() && known->second == image) {
				Refuse(texture.object);
				m_textures.erase(known);
			}
			if (texture.image.image) vmaDestroyImage(m_graphics.allocator, texture.image.image, texture.image.allocation);
			texture.image.image = nullptr;
		}
		LiveCounters::Add(LiveCounters::HiddenAheadLetGo);
		m_told.let_go++;
		Tell(image != nullptr, (buffer != nullptr ? buffer : image)->why);
		// (Beside workers at work a millisecond's of them, then it waits for them again: Main. Stopping, all goes: the page manager must find no
		// watch when it does.)
		if (!all && (m_stop.load(std::memory_order_acquire) || (Weave::WorkLeft() && Clock::now() - begun >= GiveSlice))) return;
	}
}

// (Asked for as long as anything is held, ten times a second: of nobody. The memory allocator's own figure is read under a lock of it that
// the GPU thread takes at every flip and every buffer.)
void HiddenAhead::Usage() {
	// (Without a flip since, what was made meanwhile isn't in that figure: the count goes on from the last one, or Room's.)
	if (const auto flips = LiveControl::g_flips.load(std::memory_order_relaxed); !m_graphics.CanReportMemoryUsage()) m_usage = UINT64_MAX;
	else if (std::exchange(m_usage_flip, flips) != flips) m_usage = m_resources.GetTextureCache().UsedAtFlip();
	const uint64_t line = Line();
	m_short = m_usage > line || m_usage + (m_short ? RoomAgain : RoomLeft) > line;
}

// Whether the textures that wait have no room yet (NextTexture's rules, by that figure and with some to spare: two figures a little apart must
// not have the other one asked for again and again).
bool HiddenAhead::StillFull() {
	size_t         looked  = 0;
	const Texture* nearest = nullptr; // (of those without an image: none goes before it)
	const bool     holes   = m_graphics.HolesFirst();
	const auto     now     = Clock::now();
	bool           hole    = false; // (one is to be looked for)
	for (const auto& texture: m_waiting_textures) {
		if (++looked % 16 == 0) Turn();
		const auto known = m_textures.find(texture->begin);
		if (texture->begun || known == m_textures.end() || known->second != texture || texture->copied >= texture->wanted)
			return false; // (a further level of one that has its image, or one to leave the queue: no room is needed)
		if (nearest == nullptr) nearest = texture.get();
		hole |= holes && WorthAHole(texture->Size(), now);
	}
	if (nearest == nullptr) return false;
	constexpr uint64_t Apart = uint64_t {16} << 20u;
	const uint64_t     line  = Line();
	if (hole && Undrawn() + nearest->Size() <= UndrawnMost() && (m_usage < line || HolesPast())) return false;
	return Undrawn() + nearest->Size() > UndrawnMost() || m_usage >= line ||
	       line - m_usage < nearest->Size() + OwnLeft() - RoomLeft + RoomAgain + Apart;
}

// (Before something is made: the figure of this moment. Where nothing is shown, as a level loads, no flip brings one.)
void HiddenAhead::AskUsage(Clock::time_point now) {
	if (now < m_next_usage) return;
	m_next_usage = now + UsageEvery;
	m_usage      = m_graphics.CanReportMemoryUsage() ? m_graphics.GetDeviceMemoryUsage() : UINT64_MAX;
}

bool HiddenAhead::RoomUnderLine(uint64_t bytes, Clock::time_point now) {
	AskUsage(now);
	const uint64_t line = Line();
	return m_usage <= line && bytes <= line - m_usage;
}

bool HiddenAhead::Room(uint64_t bytes, Clock::time_point now) {
	AskUsage(now);
	const uint64_t line = Line();
	m_short = m_usage > line || m_usage + bytes + (m_short ? RoomAgain : RoomLeft) > line;
	return !m_short;
}

bool HiddenAhead::OpenLane() {
	if (m_semaphore != VK_NULL_HANDLE) return true;
	const auto&             d = Vk();
	VkCommandPoolCreateInfo pool {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
	pool.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
	pool.queueFamilyIndex = m_graphics.readback_family;
	VkCommandBufferAllocateInfo allocate {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
	allocate.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
	allocate.commandBufferCount = 1;
	VkSemaphoreTypeCreateInfo type {VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
	type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
	VkSemaphoreCreateInfo semaphore {VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
	semaphore.pNext = &type;
	if ((m_graphics.ahead_buffer_pool == nullptr && !MakeRunPool()) || d.vkCreateCommandPool(m_graphics.device, &pool, nullptr, &m_pool) != VK_SUCCESS ||
	    (allocate.commandPool = m_pool, d.vkAllocateCommandBuffers(m_graphics.device, &allocate, &m_command)) != VK_SUCCESS ||
	    d.vkCreateSemaphore(m_graphics.device, &semaphore, nullptr, &m_semaphore) != VK_SUCCESS) {
		std::printf("Hidden scenery ahead: off, its copy queue's objects could not be made\n");
		m_lane_failed = true;
		return false;
	}
	s_active.store(this, std::memory_order_release); // (before the first page is watched: a write to it asks for this)
	m_staging = std::make_unique<Buffer>(m_graphics, m_scheduler, MemoryUsage::Upload, 0, vk::BufferUsageFlagBits::eTransferSrc,
	                                     StagingBytes);
	return true;
}

// The runs' own memory: VMA holds a pool's lock while the driver gives it a block (2.5 ms for 64 MiB), and the GPU thread's buffers come from
// the default pools.
bool HiddenAhead::MakeRunPool() {
	VkBufferCreateInfo buffer {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	buffer.size  = GranuleSize;
	buffer.usage = static_cast<VkBufferUsageFlags>(AllFlags | vk::BufferUsageFlagBits::eShaderDeviceAddress);
	VmaAllocationCreateInfo allocation {};
	allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	VmaPoolCreateInfo memory {};
	memory.blockSize = PoolBlock;
	VmaPool pool     = nullptr;
	if (vmaFindMemoryTypeIndexForBufferInfo(m_graphics.allocator, &buffer, &allocation, &memory.memoryTypeIndex) != VK_SUCCESS ||
	    vmaCreatePool(m_graphics.allocator, &memory, &pool) != VK_SUCCESS)
		return false;
	m_graphics.SetAheadBufferPool(pool);
	return true;
}

// (KYTY_EMPTY_BLOCKS) The allocator keeps an empty block of each of the helper's own pools as long as there is the pool: 128 MiB. Near the line, where
// images get none of that memory any more and buffers hardly any, a pool in which nothing has lain for ten seconds is given back whole, and made
// again when it is needed. (Sooner, the buffers' would go and come with every few of them.)
void HiddenAhead::ReturnPools(Clock::time_point now) {
	static const auto& on = LiveSwitch::FindBase("empty_blocks");
	if (now < m_next_return) return;
	m_next_return = now + ReturnEvery;
	if (on.load(std::memory_order_relaxed) == 0 || !m_graphics.HolesAlways() || m_resources.GetTextureCache().UsedAtFlip() + GraphicContext::NearLine <= Line()) {
		m_empty_looks.fill(0);
		return;
	}
	const auto empty = m_graphics.EmptyAheadPools();
	uint32_t   which = 0;
	for (uint32_t pool = 0; pool < m_empty_looks.size(); ++pool) {
		m_empty_looks[pool] = (empty >> pool & 1u) != 0 ? m_empty_looks[pool] + 1 : 0;
		if (m_empty_looks[pool] >= ReturnAfter) which |= 1u << pool; // (one that couldn't go is tried again at the next look)
	}
	if (which != 0) m_graphics.ReturnAheadPools(which);
}

// A run's buffer, as the buffer cache makes one (Buffer::Buffer), in the pool of its own; or (KYTY_HOLES_FIRST) in room the card's small
// blocks have: as BeginInHole, no block fetched, bound here.
bool HiddenAhead::MakeBuffer(Run& run, bool in_hole) {
	VkBufferCreateInfo info {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	info.size  = run.Size();
	info.usage = static_cast<VkBufferUsageFlags>(AllFlags | vk::BufferUsageFlagBits::eShaderDeviceAddress);
	const uint32_t families[] {m_graphics.queue_family, m_graphics.readback_family};
	info.sharingMode           = VK_SHARING_MODE_CONCURRENT;
	info.queueFamilyIndexCount = 2;
	info.pQueueFamilyIndices   = families;
	VmaAllocationCreateInfo allocation {};
	VmaAllocationInfo       place {};
	if (in_hole) {
		m_graphics.AskHole(allocation, run.Size());
		allocation.flags |= VMA_ALLOCATION_CREATE_DONT_BIND_BIT;
	} else {
		if (m_graphics.ahead_buffer_pool == nullptr && !MakeRunPool()) return false; // (given back near the line: ReturnPools)
		allocation.pool  = m_graphics.ahead_buffer_pool;
		allocation.flags = VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT;
	}
	allocation.pUserData = GraphicContext::BufferMark(run.begin);
	if (vmaCreateBuffer(m_graphics.allocator, &info, &allocation, &run.buffer, &run.allocation, &place) != VK_SUCCESS) {
		run.buffer     = VK_NULL_HANDLE;
		run.allocation = nullptr;
		return false;
	}
	if (in_hole && (place.deviceMemory == m_leave.load(std::memory_order_acquire) ||
	                Vk().vkBindBufferMemory(m_graphics.device, run.buffer, place.deviceMemory, place.offset) != VK_SUCCESS)) {
		Unmake(run);
		return false;
	}
	run.in_hole = in_hole;
	run.lies_in = in_hole ? place.deviceMemory : VK_NULL_HANDLE;
	return true;
}

void HiddenAhead::Unmake(Run& run) {
	if (run.buffer != VK_NULL_HANDLE) vmaDestroyBuffer(m_graphics.allocator, run.buffer, run.allocation);
	run.buffer     = VK_NULL_HANDLE;
	run.allocation = nullptr;
}

// (The nearest first. One larger than what lies in the small blocks waits for room of the helper's own.)
bool HiddenAhead::SmallRunFirst(Clock::time_point now) {
	if (!m_graphics.HolesAlways() || now < m_next_run_hole) return false;
	const auto fits = std::ranges::find_if(m_waiting, [&](const auto& run) { return run->Size() <= m_graphics.small_buffer; });
	if (fits == m_waiting.end() || !RoomInHoles((*fits)->Size(), now)) return false;
	if (fits != m_waiting.begin()) {
		auto run = std::move(*fits);
		m_waiting.erase(fits);
		m_waiting.push_front(std::move(run));
	}
	return true;
}

bool HiddenAhead::Begin(Run& run) {
	if (!Alone(run.begin, run.Size())) { // (a run is made whole, or not at all)
		m_buffers.GiveUp(run, Mapped(run.begin, run.Size()) ? Why::Shared : Why::NotThere);
		return false;
	}
	if (run.buffer == VK_NULL_HANDLE && !MakeBuffer(run, false)) {
		m_buffers.GiveUp(run, Why::NoMemory);
		return false;
	}
	VkMemoryPropertyFlags properties = 0;
	vmaGetAllocationMemoryProperties(m_graphics.allocator, run.allocation, &properties);
	VkBufferDeviceAddressInfo address {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
	address.buffer = run.buffer;
	run.address    = Vk().vkGetBufferDeviceAddress(m_graphics.device, &address);
	if (run.address == 0 || (properties & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) == 0) {
		m_buffers.GiveUp(run, Why::System);
		return false;
	}
	return true;
}

bool HiddenAhead::Within(const vk::ImageCreateInfo& create, uint64_t size) const {
	vk::ImageFormatProperties limits {};
	return m_graphics.GetImageFormatProperties(create.format, create.imageType, create.tiling, create.usage, create.flags, &limits) == vk::Result::eSuccess &&
	       create.mipLevels <= limits.maxMipLevels && create.extent.width <= limits.maxExtent.width &&
	       create.extent.height <= limits.maxExtent.height && size <= limits.maxResourceSize;
}

void HiddenAhead::Made(Texture& texture, const vk::ImageCreateInfo& create, VkImage image, VmaAllocation memory) {
	auto& made      = texture.image;
	made.image      = image;
	made.allocation = memory;
	made.format     = create.format;
	made.image_type = create.imageType;
	made.extent     = create.extent;
	made.layers     = create.arrayLayers;
	made.mip_levels = create.mipLevels;
	made.usage      = create.usage;
	made.flags      = create.flags;
	// (As an upload leaves it. Its first batch gives it the layout.)
	made.state = {.access_mask = vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eTransferRead, .layout = vk::ImageLayout::eGeneral};
}

bool HiddenAhead::WorthAHole(uint64_t size, Clock::time_point now) {
	return size <= GraphicContext::SmallThing && (now >= m_next_hole || size < m_no_hole) && RoomInHoles(size, now);
}

// (KYTY_HOLES_FIRST) Begin's image in room the card's small blocks have already, among the caches' own things: no block is fetched, so
// whoever else wants a place there waits for the look alone. (Bound here: the allocator keeps a block's own lock while the driver binds,
// for which others wait with its large one in their hand.) Freed as any of theirs, by whom it belongs to then.
bool HiddenAhead::BeginInHole(Texture& texture, Clock::time_point now) {
	if (!WorthAHole(texture.Size(), now)) return false;
	const auto        create = ImageOps::TextureCreateInfo(m_graphics, texture.info);
	VkImageCreateInfo info   = create;
	const uint32_t    families[] {m_graphics.queue_family, m_graphics.readback_family};
	Ahead::ForBothQueues(info, families);
	VmaAllocationCreateInfo allocation {};
	m_graphics.AskHole(allocation, texture.Size());
	allocation.flags |= VMA_ALLOCATION_CREATE_DONT_BIND_BIT;
	allocation.pUserData     = GraphicContext::ImageMark(texture.begin);
	VkImage           image  = VK_NULL_HANDLE;
	VmaAllocation     memory = nullptr;
	VmaAllocationInfo place {};
	bool              there = Within(create, texture.Size()) && vmaCreateImage(m_graphics.allocator, &info, &allocation, &image, &memory, &place) == VK_SUCCESS;
	if (there && (place.deviceMemory == m_leave.load(std::memory_order_acquire) ||
	              Vk().vkBindImageMemory(m_graphics.device, image, place.deviceMemory, place.offset) != VK_SUCCESS)) {
		vmaDestroyImage(m_graphics.allocator, image, memory);
		there = false;
	}
	if (!there) {
		m_no_hole = now < m_next_hole ? std::min(m_no_hole, texture.Size()) : texture.Size();
		if (now >= m_next_hole) m_next_hole = now + HoleEvery;
		return false;
	}
	Made(texture, create, image, memory);
	texture.in_hole = true;
	texture.lies_in = place.deviceMemory;
	m_moved_room -= std::min(m_moved_room, texture.Size());
	m_small_room -= std::min(m_small_room, texture.Size());
	LiveCounters::Add(LiveCounters::HiddenAheadInHoles);
	return true;
}

// A texture's image, as the texture cache makes one (Image::Image), but for both queues. (Its own memory is asked after by who
// copies it, as far as it is copied: StageTextures.)
bool HiddenAhead::Begin(Texture& texture) {
	const auto              create = ImageOps::TextureCreateInfo(m_graphics, texture.info);
	VkImageCreateInfo       info = create;
	const uint32_t          families[] {m_graphics.queue_family, m_graphics.readback_family};
	Ahead::ForBothQueues(info, families);
	VmaAllocationCreateInfo allocation {};
	// (Memory of the helper's own, as the runs'.)
	if (m_graphics.ahead_image_pool == nullptr) {
		VmaPoolCreateInfo memory {};
		memory.blockSize         = PoolBlock; // (one larger than a block is left to its first use)
		allocation.requiredFlags = VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT;
		if (vmaFindMemoryTypeIndexForImageInfo(m_graphics.allocator, &info, &allocation, &memory.memoryTypeIndex) != VK_SUCCESS ||
		    vmaCreatePool(m_graphics.allocator, &memory, &m_graphics.ahead_image_pool) != VK_SUCCESS)
			m_graphics.ahead_image_pool = nullptr;
	}
	allocation                = {};
	allocation.pool           = m_graphics.ahead_image_pool;
	allocation.flags          = VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT;
	VkImage       image       = VK_NULL_HANDLE;
	VmaAllocation memory      = nullptr;
	if (m_graphics.ahead_image_pool == nullptr || !Within(create, texture.Size()) ||
	    vmaCreateImage(m_graphics.allocator, &info, &allocation, &image, &memory, nullptr) != VK_SUCCESS) {
		m_images.GiveUp(texture, Why::NoMemory);
		return false;
	}
	Made(texture, create, image, memory);
	m_graphics.TagAheadImage(memory);
	VkMemoryPropertyFlags properties = 0;
	vmaGetAllocationMemoryProperties(m_graphics.allocator, memory, &properties);
	if ((properties & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) == 0) {
		m_images.GiveUp(texture, Why::System);
		return false;
	}
	return true;
}

uint64_t HiddenAhead::Texture::Whole() const {
	uint64_t whole = 0;
	for (uint32_t level = 0; level < info.resources.levels; ++level)
		if (LevelEnd(level) <= copied) whole = std::max(whole, LevelEnd(level));
	return whole;
}

// (By the last flip's figure.) Nothing that waits can have a place: no run by the line or in a hole, no texture either.
bool HiddenAhead::Stuck() {
	const auto textures = [this] { return m_waiting_textures.empty() || (m_full && StillFull()); };
	if (!m_short) return m_waiting.empty() && m_full && StillFull();
	return !m_graphics.HolesAlways() || ((m_waiting.empty() || !SmallRunFirst(Clock::now())) && textures());
}

// One batch: the next runs' bytes into the staging memory, each piece's pages watched first, then the next textures', then over the
// copy engine.
bool HiddenAhead::Make(Clock::time_point now) {
	if (m_waiting.empty() && m_waiting_textures.empty()) return false;
	// (Without room as of the last flip's figure: that is asked again of nobody, however long it stays so. Usage.)
	if (Flipping() && Stuck()) {
		m_paced = false;
		return false;
	}
	if ((!Room(BatchBytes, now) && !m_graphics.HolesAlways()) || !OpenLane()) return false;
	m_turns          = false; // (from here on it works)
	const auto start = Clock::now();
	m_paced = m_full = m_runs_wait = false;
	m_staged = m_batch = 0;
	m_slices.clear();
	m_image_slices.clear();
	m_new_images.clear();
	m_filled.clear();
	StageRuns(now);
	if (m_waiting.empty() || m_runs_wait) StageTextures(now);
	if (m_stop.load(std::memory_order_acquire)) return false;
	if (m_batch == 0) {
		// (A texture was to be filled further, and its memory had gone: Ready again with what it has.)
		for (const auto& texture: m_filled) (void)m_images.SetReady(*texture);
		m_filled.clear();
		return (!m_waiting.empty() || !m_waiting_textures.empty()) && !m_short && !m_paced && !m_full;
	}
	Submit();
	for (const auto& slice: m_slices) {
		if (slice.offset + slice.size != slice.run->Size()) continue;
		if (!m_buffers.SetReady(*slice.run)) continue;
		m_told.runs++;
		m_told.bytes += slice.run->Size();
		LiveCounters::Add(LiveCounters::HiddenAheadMade);
		LiveCounters::Add(LiveCounters::HiddenAheadMadeBytes, slice.run->Size());
		Offers(slice.run, false);
	}
	for (const auto& texture: m_filled) {
		if (!m_images.SetReady(*texture) || texture->copied < texture->wanted) continue;
		m_told.textures++;
		m_told.texture_bytes += texture->copied;
		LiveCounters::Add(LiveCounters::HiddenAheadImages);
		m_later.erase(texture->object);
		if (texture->copied == texture->Size()) Offers(texture, true); // (one still streamed in waits: a level more is copied to it here)
	}
	m_slices.clear();
	m_filled.clear();
	m_last_work = now;
	LiveCounters::Add(LiveCounters::HiddenAheadWorkUs, Us(Clock::now() - start));
	return true;
}

void HiddenAhead::StageRuns(Clock::time_point now) {
	// (Its owners let it go meanwhile: it never came into the table, and costs no share.)
	const auto dead = [this](const Run& run) {
		if (run.copied != 0 || run.buffer != VK_NULL_HANDLE) return false;
		const auto known = m_runs.find(run.begin);
		return run.owners.empty() || known == m_runs.end() || known->second.get() != &run;
	};
	while (m_batch < BatchBytes && m_slices.size() < BatchSlices) {
		while (!m_waiting.empty() && dead(*m_waiting.front())) m_waiting.pop_front();
		if (m_waiting.empty() || !Pace()) return;
		auto run = m_waiting.front();
		run->changes = LibKernel::Memory::BackingOffsetChanges();
		if (run->copied == 0 && run->buffer == VK_NULL_HANDLE) {
			const bool room = Room(run->Size(), now);
			if (!room) {
				m_runs_wait = m_graphics.HolesAlways();
				if (!SmallRunFirst(now)) {
					Unspent();
					break;
				}
				if (m_waiting.front() != run) { // (looked at as any that comes to the front)
					Unspent();
					continue;
				}
			}
			if (m_resources.GetBufferCache().AheadCovered(run->begin, run->end)) { // (its first use came first)
				Unask({run->begin, run->end});
				m_told.skipped++;
				m_runs.erase(run->begin);
				m_waiting.pop_front();
				Unspent();
				continue;
			}
			if (!room && !MakeBuffer(*run, true)) { // (it keeps its place in the queue)
				m_next_run_hole = now + HoleEvery;
				Unspent();
				break;
			}
			if (!m_buffers.Add(run)) { // (what lies there still is on its way out)
				Unmake(*run);
				Unask({run->begin, run->end});
				m_refused = true;
				Tell(false, Why::InTheWay);
				m_runs.erase(run->begin);
				m_waiting.pop_front();
				Unspent();
				continue;
			}
			if (!Begin(*run)) {
				m_waiting.pop_front();
				Unspent();
				continue;
			}
			if (run->in_hole) m_small_room -= std::min(m_small_room, run->Size());
			else m_usage += run->Size();
		}
		const uint64_t size = std::min({run->Size() - run->copied, BatchBytes - m_batch, Ahead::WatchBytes});
		const uint64_t from = run->begin + run->copied;
		const auto     watched = m_buffers.Watch(*run, from, from + size);
		auto* const    to      = m_staging->Mapped().data() + m_staged;
		if (watched != Ahead::Table::Watched::Yes || !ReadBytes(from, to, size)) {
			m_buffers.GiveUp(*run, WhyNot(watched));
			m_waiting.pop_front();
			continue;
		}
		if (Mode() == 2) Prove(*run, from, to, size);
		m_slices.push_back({run, run->copied, size, m_staged});
		run->copied += size;
		m_staged += (size + 255) & ~uint64_t {255};
		m_batch += size;
		if (run->copied == run->Size()) m_waiting.pop_front();
		if (!Quiet()) return;
	}
}

// The first of the queue that has its image, or room for one: what waits for room keeps none behind it from a level that came in.
// Those that are over leave the queue. (Taken between two batches: the rest is the texture cache's, and its image isn't looked at
// here any more.)
std::shared_ptr<HiddenAhead::Texture> HiddenAhead::NextTexture(Clock::time_point now, bool& room) {
	uint64_t   undrawn = UINT64_MAX, most = 0; // (asked once, where they are needed)
	const bool holes   = m_graphics.HolesFirst();
	bool       asked = false, capped = false;
	room = true;
	for (auto at = m_waiting_textures.begin(); at != m_waiting_textures.end();) {
		const auto& texture = *at;
		const auto  known   = m_textures.find(texture->begin);
		if (texture->copied >= texture->wanted || known == m_textures.end() || known->second != texture ||
		    texture->taken.load(std::memory_order_acquire)) {
			texture->queued = false;
			at              = m_waiting_textures.erase(at);
			continue;
		}
		if (texture->begun) return texture;
		if (undrawn == UINT64_MAX) {
			undrawn  = Undrawn();
			most     = UndrawnMost();
			m_capped = undrawn + texture->Size() > most;
		}
		if (holes) { // (room by the line is the nearest's alone; a hole it doesn't fit is taken from it by none)
			const bool fits = undrawn + texture->Size() <= most;
			const bool next = !std::exchange(asked, true);
			capped |= next && !fits;
			room = next && fits && RoomUnderLine(texture->Size() + OwnLeft(), now);
			if (room || (fits && !capped && WorthAHole(texture->Size(), now))) return texture;
			++at;
			continue;
		}
		room = room && undrawn + texture->Size() <= most && Room(texture->Size() + ImagesLeft - RoomLeft, now); // (none farther goes before it)
		if (room) return texture;
		++at;
	}
	m_full = !m_waiting_textures.empty();
	return nullptr;
}

// The next textures' next 64 KB blocks, their tiling undone. A texture whose batch is over is Ready with what it has; taken
// meanwhile, the rest of its levels is the texture cache's.
void HiddenAhead::StageTextures(Clock::time_point now) {
	std::vector<Ahead::LevelCopy> copies;
	while (m_batch < BatchBytes && Quiet()) {
		bool       room    = true;
		const auto texture = NextTexture(now, room);
		if (texture == nullptr || !Pace()) return;
		const auto done = [&] {
            texture->queued = false;
            std::erase(m_waiting_textures, texture);
		};
		// (What comes to no protection leaves its share to the next, or a few that can't be made would hold up all behind them.)
		const auto unmade = [&] {
			done();
			Unspent();
		};
		const auto     known   = m_textures.find(texture->begin);
		const uint64_t changes = LibKernel::Memory::BackingOffsetChanges(); // (before its memory is asked after)
		if (!texture->begun) {
			if (Held(texture->begin)) { // (its first use came first)
				Unask(texture->object);
				m_textures.erase(known);
				m_told.skipped++;
				unmade();
				continue;
			}
			// (Before an image is made for it: whether the game has given memory to the levels it says are there, and shows it at
			// no other address, where a write would meet no watch. Asked again with each part copied: Table::Watch.)
			const bool alone  = Alone(texture->begin, texture->wanted);
			const bool placed = alone && m_graphics.HolesFirst() && BeginInHole(*texture, now);
			if (alone && !placed && !room) { // (it keeps its place in the queue; a smaller one may find a hole)
				Unspent();
				continue;
			}
			if (!alone || !m_images.Add(texture)) {
				if (placed) vmaDestroyImage(m_graphics.allocator, std::exchange(texture->image.image, nullptr), std::exchange(texture->image.allocation, nullptr));
				const auto why = alone ? Why::InTheWay : Mapped(texture->begin, texture->wanted) ? Why::Shared : Why::NotThere;
				Tell(true, why);
				Refuse(texture->object);
				if (why == Why::Shared) m_later[texture->object].changes = changes;
				m_textures.erase(known);
				unmade();
				continue;
			}
			if (!placed && !Begin(*texture)) {
				unmade();
				continue;
			}
			if (!placed) m_usage += texture->Size();
			texture->begun = true;
			m_new_images.push_back(texture->image.image);
		}
		const uint64_t size = std::min(texture->wanted - texture->copied, (BatchBytes - m_batch + BlockBytes - 1) & ~(BlockBytes - 1)), from = texture->begin + texture->copied;
		// (The game is changing this part: what is copied stays, and the rest is asked for again as a level that came in. Asked before
		// the texture is made to wait for it too: a first use meanwhile would find none.)
		const auto later = [&](bool shared) {
			texture->wanted = texture->copied;
			texture->shared = shared ? changes : 0; // (there, but it can't be watched)
			texture->descriptor.fill(~0u); // (FollowLevels: the same words don't end it)
			unmade();
		};
		if (texture->copied != 0 && !Alone(from, size)) {
			later(Mapped(from, size));
			continue;
		}
		if (std::ranges::find(m_filled, texture) == m_filled.end()) {
			if (!m_images.Refill(*texture)) {
				unmade();
				continue;
			}
			m_filled.push_back(texture);
		}
		const auto watched = m_images.Watch(*texture, from, from + size);
		bool       read    = watched == Ahead::Table::Watched::Yes;
		if ((watched == Ahead::Table::Watched::NotThere || watched == Ahead::Table::Watched::Shared) && texture->copied != 0) {
			later(watched == Ahead::Table::Watched::Shared);
			continue;
		}
		for (uint64_t at = 0; read && at < size; at += BlockBytes) {
			m_block.resize(BlockBytes);
			read = ReadBytes(from + at, m_block.data(), BlockBytes);
			if (!read) break;
			if (Mode() == 2) Prove(*texture, from + at, m_block.data(), BlockBytes);
			copies.clear();
			const auto& info = texture->info;
			Ahead::UntileBlock(texture->surface, info.resources.levels, info.extent.width, info.extent.height, info.bytes_per_block,
			                   texture->copied, m_block.data(), m_staging->Mapped().data() + m_staged, copies);
			for (const auto& copy: copies)
				m_image_slices.push_back({texture->image.image, Ahead::Region(copy, m_staged)});
			texture->copied += BlockBytes;
			m_staged += BlockBytes;
			m_batch += BlockBytes;
			LiveCounters::Add(LiveCounters::HiddenAheadImageBytes, BlockBytes);
		}
		if (!read) {
			m_images.GiveUp(*texture, WhyNot(watched));
			done();
			continue;
		}
		if (texture->copied >= texture->wanted) done();
	}
}

// (A lost device is told first, as whoever meets it does: the report says what the card was at.)
static void Check(VkResult result, const char* what) {
	if (result == VK_ERROR_DEVICE_LOST) DeviceFault::Report();
	if (result != VK_SUCCESS) EXIT("hidden scenery ahead: %s failed: %d\n", what, static_cast<int>(result));
}

// The slices' copies recorded, submitted and waited for: the card has their bytes once it returns.
void HiddenAhead::Submit() {
	const auto& d     = Vk();
	m_staging->Flush(0, m_staging->Size());
	Check(d.vkResetCommandBuffer(m_command, 0), "reset its commands");
	VkCommandBufferBeginInfo begin {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	Check(d.vkBeginCommandBuffer(m_command, &begin), "begin its commands");
	for (const auto& slice: m_slices) {
		const VkBufferCopy copy {slice.staged, slice.offset, slice.size};
		d.vkCmdCopyBuffer(m_command, m_staging->Handle(), slice.run->buffer, 1, &copy);
	}
	for (const auto image: m_new_images) {
		const auto barrier = Ahead::FirstLayout(image);
		d.vkCmdPipelineBarrier(m_command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
		                       &barrier);
	}
	for (const auto& slice: m_image_slices)
		d.vkCmdCopyBufferToImage(m_command, m_staging->Handle(), slice.image, VK_IMAGE_LAYOUT_GENERAL, 1, &slice.copy);
	Finish();
	if (Mode() == 2) Verify();
}

void HiddenAhead::Finish() {
	const auto& d = Vk();
	Check(d.vkEndCommandBuffer(m_command), "end its commands");
	const uint64_t                value = ++m_value;
	VkTimelineSemaphoreSubmitInfo values {VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
	values.signalSemaphoreValueCount = 1;
	values.pSignalSemaphoreValues    = &value;
	VkSubmitInfo submit {VK_STRUCTURE_TYPE_SUBMIT_INFO};
	submit.pNext                = &values;
	submit.commandBufferCount   = 1;
	submit.pCommandBuffers      = &m_command;
	submit.signalSemaphoreCount = 1;
	submit.pSignalSemaphores    = &m_semaphore;
	{
		// (The queue is the readbacks' too: the thread that submits those may wait for this lock.)
		Common::LockGuard                 lock(m_graphics.readback_queue_mutex);
		Check(d.vkQueueSubmit(m_graphics.readback_queue, 1, &submit, VK_NULL_HANDLE), "submit its copies");
	}
	VkSemaphoreWaitInfo wait {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
	wait.semaphoreCount = 1;
	wait.pSemaphores    = &m_semaphore;
	wait.pValues        = &value;
	for (;;) {
		const auto result = d.vkWaitSemaphores(m_graphics.device, &wait, 5'000'000'000ull);
		if (result == VK_SUCCESS) break;
		if (result != VK_TIMEOUT) Check(result, "wait for its copies");
		std::printf("STALL hidden scenery ahead: a copy of %zu pieces not done after 5 s\n", m_slices.size() + m_image_slices.size());
		std::fflush(stdout);
	}
	m_reached.store(value, std::memory_order_release);
	LiveCounters::Add(LiveCounters::HiddenAheadBatches);
}

// (Value 2) What the card has of this batch, copied back over the same engine, against the staging memory; a page's proof stays for
// the take-over. A fault planted: a byte of every 50th copy is compared as another.
void HiddenAhead::Verify() {
	const auto& d = Vk();
	if (m_back == nullptr)
		m_back = std::make_unique<Buffer>(m_graphics, m_scheduler, MemoryUsage::Download, 0, vk::BufferUsageFlagBits::eTransferDst, StagingBytes);
	Check(d.vkResetCommandBuffer(m_command, 0), "reset its commands");
	VkCommandBufferBeginInfo begin {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	Check(d.vkBeginCommandBuffer(m_command, &begin), "begin its commands");
	for (const auto& slice: m_slices) {
		const VkBufferCopy copy {slice.offset, slice.staged, slice.size};
		d.vkCmdCopyBuffer(m_command, slice.run->buffer, m_back->Handle(), 1, &copy);
	}
	for (const auto& slice: m_image_slices)
		d.vkCmdCopyImageToBuffer(m_command, slice.image, VK_IMAGE_LAYOUT_GENERAL, m_back->Handle(), 1, &slice.copy);
	VkMemoryBarrier host {VK_STRUCTURE_TYPE_MEMORY_BARRIER};
	host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
	d.vkCmdPipelineBarrier(m_command, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0, nullptr);
	Finish();
	m_back->Invalidate(0, m_back->Size());
	const uint8_t *const back = m_back->Mapped().data(), *const staged = m_staging->Mapped().data();
	static uint64_t      copies = 0;
	const auto           alike  = [&](uint64_t at, uint64_t size) {
        return std::memcmp(back + at, staged + at, size) == 0 && !(Fault() == 1 && ++copies % 50 == 0);
	};
	for (const auto& slice: m_slices) {
		LiveCounters::Add(LiveCounters::HiddenAheadCompared);
		if (!alike(slice.staged, slice.size)) NoteMismatch("a buffer read back", slice.run->begin + slice.offset, slice.size);
	}
	for (const auto& slice: m_image_slices) {
		LiveCounters::Add(LiveCounters::HiddenAheadCompared);
		const auto owner = std::ranges::find_if(m_filled, [&](const auto& texture) { return static_cast<VkImage>(texture->image.image) == slice.image; });
		if (owner == m_filled.end()) continue;
		const uint64_t bytes = (*owner)->info.bytes_per_block, columns = (slice.copy.imageExtent.width + 3) / 4;
		bool           same = true;
		for (uint64_t row = 0; row < (slice.copy.imageExtent.height + 3) / 4; ++row)
			same &= alike(slice.copy.bufferOffset + row * slice.copy.bufferRowLength / 4 * bytes, columns * bytes);
		if (!same) NoteMismatch("a level of an image read back", (*owner)->begin, slice.copy.imageSubresource.mipLevel);
	}
}

int HiddenAhead::Fault() {
	static const int fault = [] {
		const char* const value = std::getenv("KYTY_HIDDEN_AHEAD_FAULT");
		return value != nullptr ? std::atoi(value) : 0;
	}();
	return fault;
}

void HiddenAhead::NoteMismatch(const char* what, uint64_t address, uint64_t size) {
	LiveCounters::Add(LiveCounters::HiddenAheadMismatch);
	static std::atomic<uint32_t> reports {0};
	if (reports.fetch_add(1, std::memory_order_relaxed) >= 16) return;
	std::printf("[tsc %llu] Hidden scenery ahead: MISMATCH: %s: 0x%llx, 0x%llx\n", static_cast<unsigned long long>(__rdtsc()), what, u(address), u(size));
	std::fflush(stdout);
}

bool HiddenAhead::Proven(const Ahead::Piece& piece, uint64_t address, uint64_t size) {
	std::array<uint8_t, PageSize> page;
	bool                          same = true;
	for (uint64_t at = address; at < address + size; at += PageSize) {
		const uint64_t index = (at - piece.begin) / PageSize;
		if (index >= piece.proof.size() || piece.proof[index] == 0) continue; // (copied before the value was set)
		if (!LibKernel::Memory::TryReadBackingToHost(at, page.data(), PageSize)) continue;
		same &= XXH3_64bits(page.data(), PageSize) == piece.proof[index];
	}
	return same;
}

const char* HiddenAhead::WhyWaits() const {
	if (m_short) return " (video memory short)";
	if (!m_full) return "";
	if (m_capped) return " (as many images as are held at most)";
	return m_graphics.HolesFirst() ? " (textures: too little left to the caches' line, no hole for the next, or no more than what is drawn may need)" : " (textures: under 1 GiB left to the caches' line)";
}

// Nothing made for 2 s after something was: one line. And one every 30 s at most where nothing could be made.
void HiddenAhead::Report(Clock::time_point now) {
	if (m_told.runs + m_told.textures + m_told.shaders == 0) {
		const auto none = [](const auto& kind) { return std::ranges::all_of(kind, [](uint64_t count) { return count == 0; }); };
		if (now < m_reported + 30s || std::ranges::all_of(m_told.why, none)) return;
	} else if (m_last_work == Clock::time_point {} || now < m_last_work + 2s) {
		return;
	}
	m_reported = now;
	size_t hidden = 0;
	for (const auto& [object, entry]: m_entries) hidden += entry.sure ? 1 : 0;
	// (Why each thing wasn't made, or was given up; one asked for again counts each time.)
	static constexpr std::array<const char*, static_cast<size_t>(Why::Count)> Names {
	    "wanted no more", "joined to others", "memory not there yet", "memory shown elsewhere too", "memory changed", "used before it was ready",
	    "another thing wanted there", "another in the way", "no video memory", "system memory given", "room for nearer ones", "not readable", "its block emptied"};
	std::string why;
	for (size_t kind = 0; kind < 2; ++kind) {
		bool first = true;
		for (size_t k = 0; k < Names.size(); ++k) {
			if (m_told.why[kind][k] == 0) continue;
			why += first ? (kind == 0 ? "; buffers not made or let go: " : "; textures not made or let go: ") : ", ";
			why += std::to_string(m_told.why[kind][k]) + " " + Names[k];
			first = false;
		}
	}
	// (Nothing made, and for the reasons of the last such line: no news. 2,000 lines at the most, some 270 an hour.)
	const bool made = m_told.runs + m_told.textures + m_told.shaders != 0;
	if ((!made && why == m_report_why) || m_reports >= 2000) {
		m_told      = {};
		m_last_work = {};
		return;
	}
	m_report_why = made ? std::string() : why;
	if (++m_reports == 2000) std::printf("Hidden scenery ahead: no more lines like the next\n");
	std::printf("[tsc %llu] Hidden scenery ahead: %llu runs (%.1f MB), %llu textures (%.1f MB), %llu shader jobs made of %zu packages' lists in "
	            "zone 0x%x; "
	            "%llu there already, %llu let go; %zu wait%s; %.0f MB of images not drawn yet%s\n",
	            static_cast<unsigned long long>(__rdtsc()), u(m_told.runs), MB(m_told.bytes), u(m_told.textures), MB(m_told.texture_bytes),
	            u(m_told.shaders), hidden, m_world.zone, u(m_told.skipped), u(m_told.let_go), m_waiting.size() + m_waiting_textures.size(),
	            WhyWaits(), MB(Undrawn()), why.c_str());
	std::fflush(stdout);
	m_told      = {};
	m_last_work = {};
}

void HiddenAhead::Offers(std::shared_ptr<Ahead::Piece> piece, bool image) {
	if (Mode() == 3) return; // (made to be let go)
	const std::lock_guard lock(m_offers_mutex);
	m_offers.push_back({std::move(piece), image});
	// (Never held at the limit, nobody takes an offer: those of things let go, or taken at their first use, go.)
	if (m_offers.size() >= m_offers_look) {
		std::erase_if(m_offers, [](const Offer& offer) {
			return !offer.piece->keep.load(std::memory_order_relaxed) || offer.piece->taken.load(std::memory_order_relaxed);
		});
		m_offers_look = std::max<size_t>(256, m_offers.size() * 2);
	}
	m_offered.store(static_cast<uint32_t>(m_offers.size()), std::memory_order_release);
}

// --- The GPU thread, in its waits ---

bool HiddenAhead::HeldWork() const {
	const auto flips = LiveControl::g_flips.load(std::memory_order_relaxed);
	return m_offered.load(std::memory_order_relaxed) != 0 && AtLimit(flips);
}

// The frames a second at which the emulated display holds the game: its own rate (60 unless it is set otherwise), or a part of it.
uint64_t HiddenAhead::Limit() {
	return std::max<uint64_t>(Config::GetVblankFrequency() / LiveControl::g_flip_periods.load(std::memory_order_relaxed), 1);
}

// By the flips' own times: as many as the limit in the last second, less one. (Not so: two loads, no clock read.)
bool HiddenAhead::AtLimit(uint64_t flips) {
	const uint64_t second = Limit() - 1;
	if (flips <= second) return false;
	const auto time = [](uint64_t flip) { return LiveControl::g_flip_times[flip % LiveControl::FlipTimes].load(std::memory_order_relaxed); };
	if (time(flips - 1) - time(flips - 1 - second) > 1'000'000'000) return false;
	// (And the last one no older than 2.4 frames: 20 ms at 120 a second.)
	return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now().time_since_epoch()).count() - time(flips - 1) < static_cast<int64_t>(2'400'000'000 / Limit());
}

void HiddenAhead::TakeHeld() {
	GpuThreadWork::Scope work(GpuThreadWork::Uploads); // (the performance panel's "Memory": nothing the game asked for)
	const auto start = Clock::now();
	while (TakeOne())
		if (Clock::now() - start >= HeldSlice) break;
	LiveCounters::Add(LiveCounters::HiddenAheadHeldNs,
	                  static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count()));
}

// False: none is offered.
bool HiddenAhead::TakeOne() {
	Offer offer;
	{
		const std::lock_guard lock(m_offers_mutex);
		if (!m_offers.empty()) {
			offer = std::move(m_offers.front());
			m_offers.pop_front();
		}
		m_offered.store(static_cast<uint32_t>(m_offers.size()), std::memory_order_release);
	}
	if (offer.piece == nullptr) return false;
	if (offer.piece->taken.load(std::memory_order_acquire)) return true; // (its first use came before: drawn, and not for a moment one nobody has drawn)
	Common::SlotId id {};
	offer.piece->early.store(true, std::memory_order_relaxed); // (before it is taken: GiveBack may end it at once)
	if (!offer.image) {
		// (One the cache wouldn't have now, a page of the hot constants in it, stays in the table for its first use, as they all do where the
		// game isn't held: taken and refused it would be let go, and made again with the next choice, every 5 s for as long as the player stands
		// there. One another buffer is over by now goes: nobody would ask for it.)
		if (auto& buffers = m_resources.GetBufferCache(); m_buffers.Untouched(*offer.piece) && !buffers.AheadWaits(offer.piece->begin, offer.piece->end))
			id = buffers.AheadTake(*this, offer.piece->begin, offer.piece->Size());
	} else if (const uint64_t whole = static_cast<const Texture&>(*offer.piece).Whole();
	           m_images.Untouched(*offer.piece) &&
	           (whole == 0 || LibKernel::Memory::IsUniqueGuestBackingRangeAcrossMappings(offer.piece->begin, whole))) {
		// (Where the game maps beside it just now it stays in the table for its first use: nothing is waited for in a wait.)
		auto&                  cache = m_resources.GetTextureCache();
		const std::scoped_lock lock {cache.m_lock};
		// (A lookup would have looked for these first.)
		if (cache.FindImagesInRegion(offer.piece->begin, offer.piece->Size(), false).empty())
			id = cache.AheadTake(*this, static_cast<const Texture&>(*offer.piece).info);
	}
	if (!id) {
		offer.piece->early.store(false, std::memory_order_relaxed);
		return true;
	}
	LiveCounters::Add(LiveCounters::HiddenAheadHeld);
	m_kept.push_back({std::move(offer), id});
	return true;
}

void HiddenAhead::NoteMoved(bool image, Common::SlotId from, Common::SlotId to) {
	for (auto& kept: m_kept) {
		if (kept.offer.image != image || kept.id != from) continue;
		kept.id = to;
		if (image) static_cast<Texture&>(*kept.offer.piece).slot.store(SlotOf(to), std::memory_order_relaxed);
		return;
	}
}

// Those not used yet touched in their caches, some a flip, whatever the frame rate: nothing else does, and they would go as stale while their
// scenery is still hidden, to be made again. One used, let go or gone is its cache's alone from then on.
void HiddenAhead::TouchKept() {
	if (m_kept.empty() || Clock::now() < m_next_touch) return;
	auto& buffers = m_resources.GetBufferCache();
	auto& images  = m_resources.GetTextureCache();
	const std::scoped_lock lock {images.m_lock};
	for (size_t n = 0; n < TouchAtOnce && m_kept_at < m_kept.size(); ++n) {
		auto& kept  = m_kept[m_kept_at];
		bool  still = kept.offer.piece->keep.load(std::memory_order_relaxed);
		if (still && kept.offer.image) {
			auto* const image = images.m_slot_images.try_get(kept.id);
			still             = image != nullptr && image->registered && image->info.data.address == kept.offer.piece->begin && !image->usage.texture;
			if (still) images.TouchImage(*image);
		} else if (still) {
			const auto* const buffer = buffers.m_slot_buffers.try_get(kept.id);
			still = buffer != nullptr && !buffer->is_deleted && buffer->CpuAddress() == kept.offer.piece->begin && buffer->used_tick == 0;
			if (still) buffers.m_lru_cache.Touch(buffer->lru_id, buffers.m_gc_tick);
		}
		if (still) {
			m_kept_at++;
		} else {
			// (No longer one of those nobody has drawn: its place there is another's, Undrawn.)
			kept.offer.piece->early.store(false, std::memory_order_relaxed);
			kept = std::move(m_kept.back());
			m_kept.pop_back();
		}
	}
	if (m_kept_at < m_kept.size()) return;
	m_kept_at    = 0;
	m_next_touch = Clock::now() + TouchEvery;
}

// --- The GPU thread: the buffer cache takes a run over ---

bool BufferCache::AheadCovered(uint64_t begin, uint64_t end) const {
	for (uint64_t at = begin; at < end; at += CACHING_PAGESIZE)
		if (FindLiveBuffer(at, 1).first != nullptr) return true;
	return false;
}

// (FindBuffer's, in place of CreateBuffer: a call for a call, so that FindBuffer keeps its shape.)
BufferId BufferCache::NewBuffer(uint64_t vaddr, uint64_t size) {
	if (auto* ahead = HiddenAhead::Active(); ahead != nullptr) [[unlikely]] {
		if (const auto id = AheadTake(*ahead, vaddr, size)) return id;
		LiveCounters::Add(LiveCounters::HiddenAheadMissed);
	}
	return CreateBuffer(vaddr, size);
}

// Whether the game's memory there is mapped, and shown there alone. (While the game maps beside it, the emulator has it out of the table of
// mappings for some milliseconds: a no is asked again once that is over. What the caches would make in its stead reads that memory, and waits for
// the same.)
static bool ShownOnce(uint64_t address, uint64_t size) {
	for (int waits = 0;; ++waits) { // (one mapping may follow the other)
		if (LibKernel::Memory::IsUniqueGuestBackingRangeAcrossMappings(address, size)) return true;
		if (waits == 3) return false;
		LibKernel::Memory::AwaitMappingChanges(address, size);
	}
}

// Whether a run made ahead can't be a buffer of this cache now, though none is over it.
bool BufferCache::AheadWaits(uint64_t begin, uint64_t end) {
	return !LightAheadTaken(begin, end) && LightAheadCheck(begin, end - begin, m_gc_tick) != LightAhead::Refusal::Count;
}

BufferId BufferCache::AheadTake(HiddenAhead& ahead, uint64_t vaddr, uint64_t size) {
	auto& table = ahead.Buffers();
	if (!table.MayHold(vaddr, size)) return {};
	using Answer = Ahead::Table::Answer;
	thread_local Ahead::Table::Runs watched;
	const auto                      start = HiddenAhead::Clock::now();
	std::shared_ptr<Ahead::Piece>   piece;
	BufferId                        id     = {};
	uint64_t                        pages  = 0;
	auto                            answer = table.BeginTake(vaddr, size, piece, watched);
	if (answer == Answer::Taken) {
		auto& run = static_cast<HiddenAhead::Run&>(*piece);
		// (As KYTY_LIGHT_AHEAD asks of a buffer it is about to make, now that this one is to be registered.)
		const auto fits = [&] { return LightAheadCheck(run.begin, run.Size(), m_gc_tick) == LightAhead::Refusal::Count; };
		if (LightAheadTaken(run.begin, run.end) || !(fits() || (ShownOnce(run.begin, run.Size()) && fits()))) {
			table.CancelTake(run);
			answer = Answer::Refused;
		} else {
			// The pages still watched: clean for the tracker, which watches them from here on (a second watcher first, then the
			// table's goes: no page is writable meanwhile). Those written since they were read, until the table's watch ended just
			// now: CPU-dirty, for this use's own upload (as they are already, but where a write didn't concern the tracker).
			for (const auto& [address, bytes]: watched) m_memory_tracker.AdoptClean(address, bytes);
			table.EndTake(run);
			run.ForEachWritten([this](uint64_t address, uint64_t bytes) {
				for (uint64_t at = address; at < address + bytes; at += PageSize)
					if (!m_memory_tracker.IsRegionCpuModified(at, PageSize)) m_memory_tracker.MarkRegionAsCpuModified(at, PageSize);
			});
			pages = run.WrittenPages();
			if (ahead.Mode() == 2) [[unlikely]] {
				for (uint64_t at = run.begin; at < run.end; at += PageSize) {
					if (run.WrittenSince(at) && HiddenAhead::Fault() != 2) continue;
					// (A write since is the tracker's by now: it says so.)
					if (!HiddenAhead::Proven(run, at, PageSize) && (HiddenAhead::Fault() == 2 || !m_memory_tracker.IsRegionCpuModified(at, PageSize)))
						HiddenAhead::NoteMismatch("a buffer taken over", at, PageSize);
				}
			}
			id    = m_slot_buffers.insert(m_graphics, m_scheduler, run.begin, run.Size(), run.buffer, run.allocation, run.address);
			run.buffer = VK_NULL_HANDLE; // (the cache's now)
			Register(id);
		}
	}
	const auto ns = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(HiddenAhead::Clock::now() - start).count());
	switch (answer) {
		case Answer::Taken:
			LiveCounters::Add(LiveCounters::HiddenAheadTaken);
			LiveCounters::Add(LiveCounters::HiddenAheadTakenBytes, m_slot_buffers[id].Size());
			LiveCounters::Add(LiveCounters::HiddenAheadWrittenPages, pages);
			m_scheduler.WaitForCopies(ahead.Timeline(), ahead.Reached());
			break;
		case Answer::NotReady: LiveCounters::Add(LiveCounters::HiddenAheadLate); break;
		case Answer::Busy: LiveCounters::Add(LiveCounters::HiddenAheadBusy); break;
		case Answer::Refused: LiveCounters::Add(LiveCounters::HiddenAheadRefused); break;
		case Answer::None: break;
	}
	NoteAhead(ns, answer == Answer::Taken);
	return id;
}

// (Its time by frame: that of a frame that took nothing is the one that must read 0.)
void BufferCache::NoteAhead(uint64_t ns, bool took) {
	LiveCounters::Add(LiveCounters::HiddenAheadTakeNs, ns);
	if (m_ahead_tick != m_gc_tick) {
		if (!m_ahead_took) LiveCounters::Add(LiveCounters::HiddenAheadCalmNs, m_ahead_ns);
		m_ahead_tick = m_gc_tick, m_ahead_ns = 0, m_ahead_took = false;
	}
	m_ahead_ns += ns;
	m_ahead_took |= took;
}

// --- The GPU thread: the texture cache takes an image over ---

ImageId TextureCache::ImageStartingAt(uint64_t address) {
	if (!HasImageStartingAt(address)) return {}; // (mostly without the lock)
	const std::scoped_lock lock {m_lock};
	for (const auto id: FindImagesInRegion(address, 1, false))
		if (const auto* image = m_slot_images.try_get(id); image != nullptr && image->info.data.address == address) return id;
	return {};
}

// The same texture in the same bytes: what an image made of one serves as if made of the other.
bool HiddenAhead::SameTexture(const ImageInfo& a, const ImageInfo& b) {
	return a.data == b.data && a.pixel_format == b.pixel_format && a.guest_format == b.guest_format && a.type == b.type &&
	       a.extent == b.extent && a.resources == b.resources && a.pitch == b.pitch && a.bytes_per_block == b.bytes_per_block &&
	       a.samples == b.samples && a.tile_mode == b.tile_mode && a.bgra16 == b.bgra16 && a.metadata == b.metadata &&
	       !a.HasStencil() && !b.HasStencil() && a.mip_layout == b.mip_layout;
}

// (FindImage's, in place of InsertImage: a call for a call, so that FindImage keeps its shape. m_lock is held.)
ImageId TextureCache::MakeImage(const ImageDesc& desc, bool may_fail) {
	NoteTextureMade(desc); // (KYTY_OLD_WORLD_FIRST; a call, so that this keeps its shape)
	if (auto* ahead = HiddenAhead::Active(); ahead != nullptr && desc.type == BindingType::Texture) [[unlikely]] {
		if (const auto id = AheadTake(*ahead, desc.info)) return id;
		LiveCounters::Add(LiveCounters::HiddenAheadImageMissed);
		ahead->NoteMissed(desc.info.data.address, desc.info.data.size);
	}
	if (desc.type == BindingType::Texture) NoteLevelsTexture(desc.info.data.size), NoteIdleMade(desc.info, false);
	return InsertImage(desc.info, may_fail);
}

ImageId TextureCache::AheadTake(HiddenAhead& ahead, const ImageInfo& info) {
	auto&          table = ahead.Images();
	const uint64_t begin = info.data.address;
	if (!table.MayHold(begin, info.data.size)) return {};
	using Answer = Ahead::Table::Answer;
	thread_local Ahead::Table::Runs watched;
	const auto                      start = HiddenAhead::Clock::now();
	std::shared_ptr<Ahead::Piece>   piece;
	ImageId                         id     = {};
	auto                            answer = table.BeginTake(begin, info.data.size, piece, watched);
	if (answer == Answer::Taken) {
		auto&          made  = static_cast<HiddenAhead::Texture&>(*piece);
		const uint64_t whole = begin + made.Whole();
		// (Nor where its memory is shown at another address by now, as LightAheadCheck asks of a buffer: a write there since the copy met no
		// watch.)
		if (!HiddenAhead::SameTexture(made.info, info) || m_buffer_cache.HasGpuDirtyBytes(begin, info.data.size) ||
		    (whole != begin && !ShownOnce(begin, whole - begin))) {
			table.CancelTake(made);
			answer = Answer::Refused;
		} else {
			// As InsertImage registers a new one.
			id = m_slot_images.insert(m_graphics, m_scheduler, info, made.image);
			ImageSerials::Ensure(id.index);
			ImageSerials::Move(id.index);
			auto& image       = m_slot_images[id];
			image.serial_slot = id.index;
			RegisterImage(id);
			// The pages of its levels still watched: watched for the image from here on (a second watcher first, then the table's
			// goes: no page is writable meanwhile). Those written since they were read, until the table's watch ended just now:
			// left as a write to a texture leaves them, dirty and unwatched.
			for (auto& [address, bytes]: watched) {
				bytes = address < whole ? std::min(bytes, whole - address) : 0;
				if (bytes != 0) m_page_manager.UpdatePageWatchers<true>(address, bytes);
			}
			NoteLevelsTexture(info.data.size);
			NoteIdleMade(info, true);
			made.slot.store(HiddenAhead::SlotOf(id), std::memory_order_relaxed); // (before it counts as taken)
			table.EndTake(made);
			std::vector<std::pair<uint64_t, uint64_t>> clean; // [begin, end)
			for (const auto& [address, bytes]: watched) {
				for (uint64_t at = address; at < address + bytes;) {
					const uint64_t from    = at;
					const bool     written = made.WrittenSince(at);
					while (at < address + bytes && made.WrittenSince(at) == written) at += TRACKER_PAGE_SIZE;
					if (written) m_page_manager.UpdatePageWatchers<false>(from, at - from);
					else Image::AddRange(clean, from, at);
				}
			}
			AdoptPages(image, clean);
			if (ahead.Mode() == 2) [[unlikely]] {
				// (A write to one of them waits for m_lock with its page protected, this thread's.)
				for (const auto& [from, to]: clean)
					for (uint64_t at = from; at < to; at += TRACKER_PAGE_SIZE)
						if (!HiddenAhead::Proven(made, at, TRACKER_PAGE_SIZE)) HiddenAhead::NoteMismatch("an image taken over", at, TRACKER_PAGE_SIZE);
				if (HiddenAhead::Fault() == 2)
					made.ForEachWritten([&](uint64_t address, uint64_t bytes) {
						if (!HiddenAhead::Proven(made, address, bytes)) HiddenAhead::NoteMismatch("an image's written page", address, bytes);
					});
			}
			LiveCounters::Add(LiveCounters::HiddenAheadImageTaken);
			if (image.IsCpuDirty()) LiveCounters::Add(LiveCounters::HiddenAheadImagePartly);
		}
	}
	const auto ns = static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(HiddenAhead::Clock::now() - start).count());
	switch (answer) {
		case Answer::Taken: m_scheduler.WaitForCopies(ahead.Timeline(), ahead.Reached()); break;
		case Answer::NotReady: LiveCounters::Add(LiveCounters::HiddenAheadLate); break;
		case Answer::Busy: LiveCounters::Add(LiveCounters::HiddenAheadBusy); break;
		case Answer::Refused: LiveCounters::Add(LiveCounters::HiddenAheadRefused); break;
		case Answer::None: break;
	}
	m_buffer_cache.NoteAhead(ns, answer == Answer::Taken);
	LiveCounters::Add(LiveCounters::HiddenAheadImageTakeNs, ns);
	return id;
}

// A new image that holds the bytes of the pages `clean` (watched once for it already) and no others': as RefreshTextureLevels leaves
// one it uploaded these levels of. Where a texture isn't refreshed by parts: whole, or as new.
void TextureCache::AdoptPages(Image& image, const std::vector<std::pair<uint64_t, uint64_t>>& clean) {
	const uint64_t begin = image.info.data.address, end = image.info.data.End();
	const bool     whole = clean.size() == 1 && clean.front().first == begin && clean.front().second == end;
	// (Below 2 MiB a texture is refreshed whole: one write's granule is half of it. But this one's other levels aren't there: whole,
	// its first use would send all of it, the levels the helper copied and memory the game hasn't given it.)
	if (!whole) image.parts_allowance = uint64_t {1} << 40u;
	if (!whole && (clean.empty() || !LevelRefreshCandidate(image))) {
		for (const auto& [from, to]: clean) m_page_manager.UpdatePageWatchers<false>(from, to - from);
		return;
	}
	image.track_addr     = begin;
	image.track_addr_end = end;
	if (whole) {
		image.RefreshComplete();
		return;
	}
	uint64_t at = begin;
	for (const auto& [from, to]: clean) {
		if (at < from) Image::AddRange(image.untracked_holes, at, from);
		at = to;
	}
	if (at < end) Image::AddRange(image.untracked_holes, at, end);
	image.NarrowCpuDirty();
	for (const auto& [from, to]: clean) image.RefreshRangeComplete(from, to);
}

// Pages another watcher holds write-protected, whose bytes a buffer has: no longer CPU-dirty, the tracker's watch beside that
// one (no protection changes).
void MemoryTracker::AdoptClean(uint64_t vaddr, uint64_t size) {
	Iterate<true>(vaddr, size, [](RegionManager* manager, uint64_t offset, uint64_t bytes) {
		const std::scoped_lock lock(manager->lock);
		manager->ForEachModifiedRange<DirtySource::Cpu, true>(manager->GetCpuAddr() + offset, bytes, [](uint64_t, uint64_t) {});
	});
}

// A mapping gone: after UnmapOnGpuThread, whose lock over the mapped ranges the table's must not come under. (A watch it ends
// inside a range being released needs no change of the pages' protection: they go.)
void GpuResourceManager::AheadUnmapped(uint64_t vaddr, uint64_t size, bool releasing) {
	auto* const ahead = HiddenAhead::Active();
	if (ahead == nullptr || size == 0) return;
	if (releasing && kyty_local_unmap_protect_skip_mode.load(std::memory_order_relaxed) != 0) PageManager::SetUnmappingRange(vaddr, vaddr + size);
	ahead->Unmapped(vaddr, size);
	PageManager::SetUnmappingRange(0, 0);
}

// (GuestGpu::ThreadRun's two waits ask these where they asked for a freed readback and for a deferred flush, and do them in the same
// places: a call for a call, so that the thread's loop keeps its shape.)
bool GpuResourceManager::WaitWork() {
	return FreedReadbackReady() || HiddenAhead::HeldReady();
}
void GpuResourceManager::DoWaitWork() {
	if (FreedReadbackReady()) ServiceFreedReadback();
	else if (HiddenAhead::HeldReady()) m_hidden_ahead.TakeHeld();
}
// (One slice, then the wait as ever: only after it the thread looks again whether a blocked front may go on.)
bool GpuResourceManager::BlockedWork() {
	if (m_scheduler.FlushPending()) return true;
	m_blocked_slice = !m_blocked_slice && HiddenAhead::HeldReady();
	return m_blocked_slice;
}
void GpuResourceManager::DoBlockedWork() {
	if (m_scheduler.FlushPending()) m_scheduler.FlushDeferred();
	else m_hidden_ahead.TakeHeld();
}

// (The pipeline cache outlives the helper: RenderContext's members.)
void GpuResourceManager::UsePipelinesAhead(PipelineCache& pipelines) {
	m_hidden_ahead.UsePipelines(pipelines);
}

// Any thread: a write fault first ends a watch of the helper's, then is the caches', unless nobody else watches the
// page: it is writable then, and the write goes on. (A page only the helper watched would else stay protected for ever: no
// cache has anything to drop there.)
bool GpuResourceManager::HandleFaultFirst(PageFaultAccess access, uint64_t fault_vaddr) noexcept {
	if (access == PageFaultAccess::Write) {
		if (auto* ahead = HiddenAhead::Active(); ahead != nullptr && ahead->WriteFault(fault_vaddr)) [[unlikely]] {
			uint64_t first = 0, end = 0;
			if (!m_page_manager.WatchedSpan(fault_vaddr & ~(PageSize - 1), PageSize, &first, &end)) return true;
		}
	}
	return HandleFault(access, fault_vaddr);
}

} // namespace Libs::Graphics
