// KYTY_HIDDEN_AHEAD (hiddenAhead.h): the helper that makes hidden scenery's buffers, and the caches' side of taking them over.
// (A unit of its own: nothing the PGO profile covers is in it.)
#include "graphics/host_gpu/renderer/cache/hiddenAhead.h"

#include "common/assert.h"
#include "graphics/host_gpu/graphicContext.h"
#include "graphics/host_gpu/pageManager.h"
#include "graphics/host_gpu/renderer/cache/bufferCache.h"
#include "graphics/host_gpu/renderer/cache/gpuResourceManager.h"
#include "graphics/host_gpu/renderer/commandScheduler.h"
#include "kernel/memory.h"

#include "light-ahead.h"
#include "live-counters.h"
#include "live-switch.h"
#include "local-platform.h"
#include "slow-log.h" // (__rdtsc)
#ifdef KYTY_LOCAL_VULKAN_RECORDING
#include "vulkan-recording.h"
#endif
#include "weave.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <utility>

extern "C" {
extern volatile std::atomic<uint32_t> kyty_local_unmap_protect_skip_mode; // (gpuResourceManager.cpp)
}

namespace Libs::Graphics {
namespace {

using namespace std::chrono_literals;
using Ahead::GranuleSize;
using Ahead::PageSize;
using SectionLists::State;

constexpr uint64_t BatchBytes   = 256 * 1024;       // (one submission's, 10-20 us of the copy engine)
constexpr uint64_t PieceBytes   = 64 * 1024;        // read between two questions whether the workers have work
constexpr uint64_t StagingBytes = 512 * 1024;       // (a batch and its slices' padding)
constexpr size_t   BatchSlices  = 64;
constexpr auto     LookEvery = 100ms, LookSoon = 10ms, ChooseEvery = 1000ms, UsageEvery = 100ms;
constexpr auto     SureAfter = 500ms, SureSoon = 20ms; // the second reading of a package's lists, hidden or being shown
constexpr auto     HoldShown = 20s;                    // what was made for a package, once it is shown
constexpr uint64_t RoomLeft = uint64_t {256} << 20u, RoomAgain = uint64_t {512} << 20u;

enum Why : uint8_t { Unused, Covered, NoRoom, SystemMemory, Aliased };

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

} // namespace

HiddenAhead::HiddenAhead(GraphicContext& graphics, CommandScheduler& scheduler, PageManager& pages, GpuResourceManager& resources)
    : m_graphics(graphics), m_scheduler(scheduler), m_pages(pages), m_resources(resources), m_buffers(*this),
      m_switch(&LiveSwitch::FindBase("hidden_ahead")) {}

void HiddenAhead::Start() {
	// (No copy engine of its own, or one that isn't used: every first use as without this.)
	if (!Asked() || m_thread.joinable()) return;
	if (m_graphics.readback_family == static_cast<uint32_t>(-1)) {
		std::printf("Hidden scenery ahead: off, no copy queue\n");
		return;
	}
	m_thread = std::thread(&HiddenAhead::Main, this);
}

void HiddenAhead::Stop() {
	m_stop.store(true, std::memory_order_release);
	if (m_thread.joinable()) m_thread.join();
	s_active.store(nullptr, std::memory_order_release);
	const auto& d = Vk();
	if (m_semaphore != VK_NULL_HANDLE) d.vkDestroySemaphore(m_graphics.device, m_semaphore, nullptr);
	if (m_pool != VK_NULL_HANDLE) d.vkDestroyCommandPool(m_graphics.device, m_pool, nullptr);
	m_semaphore = VK_NULL_HANDLE, m_pool = VK_NULL_HANDLE;
	m_staging.reset();
}

// --- Any thread ---

bool HiddenAhead::WriteFault(uint64_t address) {
	if (!m_buffers.WriteFault(address)) return false;
	LiveCounters::Add(LiveCounters::HiddenAheadFaults);
	return true;
}

void HiddenAhead::Unmapped(uint64_t address, uint64_t size) {
	m_buffers.Unmapped(address, size);
}

bool HiddenAhead::Mapped(uint64_t address, uint64_t size) {
	return m_resources.IsMapped(address, size);
}
void HiddenAhead::Watch(uint64_t address, uint64_t size) {
	LiveCounters::Add(LiveCounters::HiddenAheadProtects);
	m_pages.UpdatePageWatchers<true>(address, size);
}
void HiddenAhead::Unwatch(uint64_t address, uint64_t size) {
	m_pages.UpdatePageWatchers<false>(address, size);
}

// --- The helper ---

bool HiddenAhead::Backing::Read(uint64_t address, void* data, uint64_t size) {
	auto* to = static_cast<uint8_t*>(data);
	for (uint64_t done = 0; done < size;) {
		const uint64_t bytes = std::min(size - done, PieceBytes);
		if (!LibKernel::Memory::TryReadBackingToHost(address + done, to + done, bytes)) return false;
		done += bytes;
	}
	return true;
}

bool HiddenAhead::Quiet() {
	while (!m_stop.load(std::memory_order_acquire)) {
		if (!Weave::WorkLeft()) return true;
		std::this_thread::sleep_for(100us);
	}
	return false;
}

void HiddenAhead::Main() {
	LocalPlatform::SetThreadName("Kyty.Ahead");
#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
	LocalPlatform::MakeBackgroundThread(std::getenv("KYTY_RENDER_CPUS"));
#else
	// (A thread there can't raise itself again while it holds a lock: at the game's priority throughout.)
	const LocalPlatform::NormalPriority normal;
	LocalPlatform::AvoidCpuList(std::getenv("KYTY_RENDER_CPUS"));
#endif
	while (!m_stop.load(std::memory_order_acquire)) {
		const auto manager = SectionLists::g_manager.load(std::memory_order_acquire);
		if (manager != m_manager) { // (another world)
			ForgetAll();
			m_manager   = manager;
			m_next_look = {};
		}
		if (m_manager == 0 || m_lane_failed || m_switch->load(std::memory_order_relaxed) == 0) {
			ForgetAll();
			LetGo();
			std::this_thread::sleep_for(LookEvery);
			continue;
		}
		if (!Quiet()) break;
		const auto now = Clock::now();
		// (At the collector's critical level what nobody uses goes first; nothing is made for a while.)
		if (!m_runs.empty()) (void)Room(0, now);
		if (!m_runs.empty() && m_usage >= m_resources.GetBufferCache().CriticalMemory()) {
			ForgetAll();
			m_next_look = now + 10s;
		}
		if (now >= m_next_look) {
			Look(now);
			m_next_look = now + (m_again ? LookSoon : LookEvery);
			LiveCounters::Add(LiveCounters::HiddenAheadReadUs, Us(Clock::now() - now));
		}
		LetGo();
		if (!Make(Clock::now())) {
			Report(now);
			std::this_thread::sleep_for(m_waiting.empty() ? 5ms : 20ms); // (runs wait for room, or for nothing)
		}
	}
	ForgetAll();
	LetGo();
}

// The packages' states, and the lists of those hidden or on their way; each second what of them would be seen from here.
void HiddenAhead::Look(Clock::time_point now) {
	SectionLists::Reader reader(m_backing, SectionLists::ClassesAt(SectionLists::g_eboot));
	m_again = false;
	if (!reader.ReadWorld(m_manager, m_world)) {
		// (The world gone, or in the middle of a change: read again at the next look.)
		uint64_t vtable = 0;
		if (!m_backing.Read(m_manager, &vtable, sizeof(vtable)) || vtable != SectionLists::ClassesAt(SectionLists::g_eboot).manager)
			ForgetAll();
		return;
	}
	std::set<uint64_t> there;
	bool               sure = false;
	for (const auto& package: m_world.packages) {
		const bool hidden = package.state == State::Hidden && package.target == State::Hidden;
		// (Loaded only now, to be shown at once: some 0.1 s are left.)
		const bool coming = package.target == State::Shown && (package.state == State::Loading || package.state == State::Loaded ||
		                                                       package.state == State::Creating);
		const bool shown = package.state == State::Shown || package.state == State::FadingIn;
		m_again |= coming;
		const auto known = m_entries.find(package.object);
		if (package.part == 0 || !(hidden || shown || (coming && package.state != State::Loading))) continue;
		if (shown && known == m_entries.end()) continue; // (shown before it was met: its first uses are over)
		there.insert(package.object);
		auto& entry = known != m_entries.end() ? known->second : m_entries[package.object];
		if (known == m_entries.end()) entry.serial = ++m_serials;
		entry.package = package;
		if (shown) {
			if (entry.shown == Clock::time_point {}) entry.shown = now;
			continue;
		}
		entry.shown = {};
		if (entry.sure || now < entry.read + (coming ? SureSoon : SureAfter)) continue;
		SectionLists::Contents contents;
		if (!Quiet() || !reader.ReadContents(package.part, contents)) continue;
		entry.sure = entry.read != Clock::time_point {} && contents == entry.contents;
		entry.read = now;
		if (!entry.sure) entry.contents = std::move(contents);
		sure |= entry.sure;
	}
	for (auto at = m_entries.begin(); at != m_entries.end();) {
		const auto entry = at++;
		const bool over  = entry->second.shown != Clock::time_point {} && now >= entry->second.shown + HoldShown;
		if (over || !there.contains(entry->first)) Forget(entry);
	}
	if (sure || now >= m_next_choice) Choose(now, sure);
}

void HiddenAhead::Choose(Clock::time_point now, bool sure) {
	m_next_choice = now + ChooseEvery;
	SectionLists::Reader reader(m_backing, SectionLists::ClassesAt(SectionLists::g_eboot));
	SectionLists::View   view;
	if (std::ranges::none_of(m_entries, [](const auto& entry) { return entry.second.sure; }) || !reader.Fit(m_world, view)) return;
	float moved = 0.0f;
	for (size_t k = 0; k < 3; ++k) moved += (view.eye[k] - m_view.eye[k]) * (view.eye[k] - m_view.eye[k]);
	if (!sure && moved < 0.25f) return; // (half a metre)
	m_view = view;
	// (The nearest package first: the one whose nearest thing is.)
	std::vector<std::pair<float, Entry*>> order;
	for (auto& [object, entry]: m_entries) {
		if (!entry.sure || entry.shown != Clock::time_point {}) continue;
		order.emplace_back(SectionLists::Nearest(entry.contents, view), &entry);
	}
	std::ranges::sort(order, {}, &std::pair<float, Entry*>::first);
	SectionLists::Choice choice;
	for (const auto& [distance, entry]: order) {
		SectionLists::Choose(entry->contents, view, choice);
		AddRuns(*entry, choice.buffers);
	}
}

// The ranges not asked for before, those that share a 16 KiB page as one run; a run made already that reaches into a new one's
// pages is made again as part of it.
void HiddenAhead::AddRuns(Entry& entry, const std::vector<SectionLists::Range>& ranges) {
	std::vector<std::pair<uint64_t, uint64_t>> wanted;
	for (const auto& range: ranges)
		if (entry.asked.insert(range).second) wanted.emplace_back(range.address, range.size);
	auto spans = Ahead::Join(wanted);
	for (auto span: spans) {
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
			m_buffers.GiveUp(run, Covered);
			at = m_runs.erase(at);
		}
		if (held) continue;
		// (A buffer is over some of it: the caches', for what is shown already. Its first use finds that, or joins it.)
		if (m_resources.GetBufferCache().AheadCovered(span.begin, span.end)) {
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

void HiddenAhead::Forget(std::map<uint64_t, Entry>::iterator entry) {
	const auto serial = entry->second.serial;
	for (auto at = m_runs.begin(); at != m_runs.end();) {
		auto& run = *at->second;
		std::erase(run.owners, serial);
		if (run.owners.empty()) {
			m_buffers.GiveUp(run, Unused);
			at = m_runs.erase(at);
		} else {
			++at;
		}
	}
	m_entries.erase(entry);
}

void HiddenAhead::ForgetAll() {
	for (const auto& [begin, run]: m_runs) m_buffers.GiveUp(*run, Unused);
	m_runs.clear();
	m_waiting.clear();
	m_entries.clear();
}

// What nobody will take: out of the table, its watch ended, what was made of it freed (the graphics queue never saw it).
void HiddenAhead::LetGo() {
	for (;;) {
		std::shared_ptr<Ahead::Piece> piece;
		{
			const LocalPlatform::GamePriority raised;
			piece = m_buffers.TakeGone();
		}
		if (piece == nullptr) return;
		auto& run = static_cast<Run&>(*piece);
		if (const auto known = m_runs.find(run.begin); known != m_runs.end() && known->second == piece) m_runs.erase(known);
		if (run.buffer != VK_NULL_HANDLE) vmaDestroyBuffer(m_graphics.allocator, run.buffer, run.allocation);
		run.buffer = VK_NULL_HANDLE;
		LiveCounters::Add(LiveCounters::HiddenAheadLetGo);
		m_told.let_go++;
		if (!Quiet()) return;
	}
}

bool HiddenAhead::Room(uint64_t bytes, Clock::time_point now) {
	if (now >= m_next_usage) {
		m_next_usage = now + UsageEvery;
		m_usage      = m_graphics.CanReportMemoryUsage() ? m_graphics.GetDeviceMemoryUsage() : UINT64_MAX;
	}
	const uint64_t critical = m_resources.GetBufferCache().CriticalMemory();
	m_short = m_usage > critical || m_usage + bytes + (m_short ? RoomAgain : RoomLeft) > critical;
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
	// The runs' own memory: VMA holds a pool's lock while the driver gives it a block (2.5 ms for 64 MiB), and the GPU
	// thread's buffers come from the default pools.
	if (m_graphics.ahead_buffer_pool == nullptr) {
		VkBufferCreateInfo buffer {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
		buffer.size  = GranuleSize;
		buffer.usage = static_cast<VkBufferUsageFlags>(AllFlags | vk::BufferUsageFlagBits::eShaderDeviceAddress);
		VmaAllocationCreateInfo allocation {};
		allocation.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
		VmaPoolCreateInfo memory {};
		if (vmaFindMemoryTypeIndexForBufferInfo(m_graphics.allocator, &buffer, &allocation, &memory.memoryTypeIndex) != VK_SUCCESS ||
		    vmaCreatePool(m_graphics.allocator, &memory, &m_graphics.ahead_buffer_pool) != VK_SUCCESS)
			m_graphics.ahead_buffer_pool = nullptr;
	}
	if (m_graphics.ahead_buffer_pool == nullptr || d.vkCreateCommandPool(m_graphics.device, &pool, nullptr, &m_pool) != VK_SUCCESS ||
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

// A run's buffer, as the buffer cache makes one (Buffer::Buffer), in the pool of its own.
bool HiddenAhead::Begin(Run& run) {
	if (!LibKernel::Memory::IsUniqueGuestBackingRangeAcrossMappings(run.begin, run.Size())) {
		m_buffers.GiveUp(run, Aliased); // (a write through another mapping of the memory meets no protection)
		return false;
	}
	VkBufferCreateInfo info {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	info.size  = run.Size();
	info.usage = static_cast<VkBufferUsageFlags>(AllFlags | vk::BufferUsageFlagBits::eShaderDeviceAddress);
	const uint32_t families[] {m_graphics.queue_family, m_graphics.readback_family};
	info.sharingMode           = VK_SHARING_MODE_CONCURRENT;
	info.queueFamilyIndexCount = 2;
	info.pQueueFamilyIndices   = families;
	VmaAllocationCreateInfo allocation {};
	allocation.pool  = m_graphics.ahead_buffer_pool;
	allocation.flags = VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT;
	if (vmaCreateBuffer(m_graphics.allocator, &info, &allocation, &run.buffer, &run.allocation, nullptr) != VK_SUCCESS) {
		run.buffer = VK_NULL_HANDLE;
		m_buffers.GiveUp(run, NoRoom);
		return false;
	}
	VkMemoryPropertyFlags properties = 0;
	vmaGetAllocationMemoryProperties(m_graphics.allocator, run.allocation, &properties);
	VkBufferDeviceAddressInfo address {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
	address.buffer = run.buffer;
	run.address    = Vk().vkGetBufferDeviceAddress(m_graphics.device, &address);
	if (run.address == 0 || (properties & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) == 0) {
		m_buffers.GiveUp(run, SystemMemory);
		return false;
	}
	return true;
}

// One batch: the next runs' bytes into the staging memory, each piece's pages watched first, then over the copy engine.
bool HiddenAhead::Make(Clock::time_point now) {
	if (m_waiting.empty() || !Room(BatchBytes, now) || !OpenLane()) return false;
	const auto start  = Clock::now();
	uint64_t   staged = 0, bytes = 0;
	m_slices.clear();
	while (!m_waiting.empty() && bytes < BatchBytes && m_slices.size() < BatchSlices) {
		auto run = m_waiting.front();
		if (run->copied == 0 && run->buffer == VK_NULL_HANDLE) {
			// (Its owners let it go meanwhile: it never came into the table.)
			if (run->owners.empty() || !m_runs.contains(run->begin) || m_runs[run->begin] != run) {
				m_waiting.pop_front();
				continue;
			}
			if (!Room(run->Size(), now)) break;
			if (!m_buffers.Add(run)) {
				m_told.refused++;
				m_runs.erase(run->begin);
				m_waiting.pop_front();
				continue;
			}
			if (!Begin(*run)) {
				m_told.refused++;
				m_waiting.pop_front();
				continue;
			}
			m_usage += run->Size();
		}
		const uint64_t size = std::min({run->Size() - run->copied, BatchBytes - bytes, Ahead::WatchBytes});
		const uint64_t from = run->begin + run->copied;
		bool           read = false;
		{
			const LocalPlatform::GamePriority raised;
			read = m_buffers.Watch(*run, from, from + size);
		}
		if (read) read = m_backing.Read(from, m_staging->Mapped().data() + staged, size);
		if (!read) {
			m_buffers.GiveUp(*run, Unused);
			m_waiting.pop_front();
			continue;
		}
		m_slices.push_back({run, run->copied, size, staged});
		run->copied += size;
		staged += (size + 255) & ~uint64_t {255};
		bytes += size;
		if (run->copied == run->Size()) m_waiting.pop_front();
		if (!Quiet()) return false;
	}
	if (m_slices.empty()) return !m_waiting.empty() && !m_short;
	Submit();
	for (const auto& slice: m_slices) {
		if (slice.offset + slice.size != slice.run->Size()) continue;
		if (!m_buffers.SetReady(*slice.run)) continue;
		m_told.runs++;
		m_told.bytes += slice.run->Size();
		LiveCounters::Add(LiveCounters::HiddenAheadMade);
		LiveCounters::Add(LiveCounters::HiddenAheadMadeBytes, slice.run->Size());
	}
	m_slices.clear();
	m_last_work = now;
	LiveCounters::Add(LiveCounters::HiddenAheadWorkUs, Us(Clock::now() - start));
	return true;
}

// The slices' copies recorded, submitted and waited for: the card has their bytes once it returns.
void HiddenAhead::Submit() {
	const auto& d     = Vk();
	const auto  check = [](VkResult result, const char* what) {
        if (result != VK_SUCCESS) EXIT("hidden scenery ahead: %s failed: %d\n", what, static_cast<int>(result));
	};
	m_staging->Flush(0, m_staging->Size());
	check(d.vkResetCommandBuffer(m_command, 0), "reset its commands");
	VkCommandBufferBeginInfo begin {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	check(d.vkBeginCommandBuffer(m_command, &begin), "begin its commands");
	for (const auto& slice: m_slices) {
		const VkBufferCopy copy {slice.staged, slice.offset, slice.size};
		d.vkCmdCopyBuffer(m_command, m_staging->Handle(), slice.run->buffer, 1, &copy);
	}
	check(d.vkEndCommandBuffer(m_command), "end its commands");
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
		const LocalPlatform::GamePriority raised;
		Common::LockGuard                 lock(m_graphics.readback_queue_mutex);
		check(d.vkQueueSubmit(m_graphics.readback_queue, 1, &submit, VK_NULL_HANDLE), "submit its copies");
	}
	VkSemaphoreWaitInfo wait {VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
	wait.semaphoreCount = 1;
	wait.pSemaphores    = &m_semaphore;
	wait.pValues        = &value;
	for (;;) {
		const auto result = d.vkWaitSemaphores(m_graphics.device, &wait, 5'000'000'000ull);
		if (result == VK_SUCCESS) break;
		if (result != VK_TIMEOUT) check(result, "wait for its copies");
		std::printf("STALL hidden scenery ahead: a copy of %zu pieces not done after 5 s\n", m_slices.size());
		std::fflush(stdout);
	}
	m_reached.store(value, std::memory_order_release);
	LiveCounters::Add(LiveCounters::HiddenAheadBatches);
}

// Nothing made for 2 s after something was: one line.
void HiddenAhead::Report(Clock::time_point now) {
	if (m_told.runs == 0 || m_last_work == Clock::time_point {} || now < m_last_work + 2s) return;
	size_t hidden = 0;
	for (const auto& [object, entry]: m_entries) hidden += entry.sure ? 1 : 0;
	std::printf("[tsc %llu] Hidden scenery ahead: %llu runs (%.1f MB) made of %zu packages' lists in zone 0x%x; %llu under buffers there "
	            "already, %llu refused, %llu let go; %zu wait%s\n",
	            static_cast<unsigned long long>(__rdtsc()), u(m_told.runs), MB(m_told.bytes), hidden, m_world.zone, u(m_told.skipped),
	            u(m_told.refused), u(m_told.let_go), m_waiting.size(), m_short ? " (video memory short)" : "");
	std::fflush(stdout);
	m_told      = {};
	m_last_work = {};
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
		if (LightAheadTaken(run.begin, run.end) ||
		    LightAheadCheck(run.begin, run.Size(), m_gc_tick) != LightAhead::Refusal::Count) {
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
	// (Its time by frame: that of a frame that took nothing is the one that must read 0.)
	LiveCounters::Add(LiveCounters::HiddenAheadTakeNs, ns);
	if (m_ahead_tick != m_gc_tick) {
		if (!m_ahead_took) LiveCounters::Add(LiveCounters::HiddenAheadCalmNs, m_ahead_ns);
		m_ahead_tick = m_gc_tick, m_ahead_ns = 0, m_ahead_took = false;
	}
	m_ahead_ns += ns;
	m_ahead_took |= answer == Answer::Taken;
	return id;
}

// Pages another watcher holds write-protected, whose bytes a buffer has: no longer CPU-dirty, the tracker's watch beside that
// one (no protection changes).
void MemoryTracker::AdoptClean(uint64_t vaddr, uint64_t size) {
	Iterate<true>(vaddr, size, [](RegionManager* manager, uint64_t offset, uint64_t bytes) {
		const std::scoped_lock lock(manager->lock);
		manager->ForEachModifiedRange<DirtySource::Cpu, true>(manager->GetCpuAddr() + offset, bytes, [](uint64_t, uint64_t) {});
	});
}

// Any thread: a write fault first ends a watch of the helper's, then is the caches' as before, unless nobody else watches the
// page: it is writable then, and the write goes on. (A page only the helper watched would else stay protected for ever: no
// cache has anything to drop there.)
// A mapping gone: after UnmapOnGpuThread, whose lock over the mapped ranges the table's must not come under. (A watch it ends
// inside a range being released needs no change of the pages' protection: they go.)
void GpuResourceManager::AheadUnmapped(uint64_t vaddr, uint64_t size, bool releasing) {
	auto* const ahead = HiddenAhead::Active();
	if (ahead == nullptr || size == 0) return;
	if (releasing && kyty_local_unmap_protect_skip_mode.load(std::memory_order_relaxed) != 0) PageManager::SetUnmappingRange(vaddr, vaddr + size);
	ahead->Unmapped(vaddr, size);
	PageManager::SetUnmappingRange(0, 0);
}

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
