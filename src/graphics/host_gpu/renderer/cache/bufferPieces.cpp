// KYTY_BUFFER_PIECES (buffer_pieces, 1 with the weave, 0 without; `set` live; 2: compared): one memory of the card's for a piece of
// the game's memory, and the game buffers over it bound into that, each at its own place.
//
// A 16 KiB page has one buffer, so a buffer that meets another, or grows, is made anew over both (BufferCache::CreateBuffer), and each
// had memory of its own: the old and the new at once, and a copy of all the old bytes. The game fills its areas for a frame's data,
// 120 MiB each, piece by piece from several ends: in ten recorded walks through m02_01's hall 188 buffers of 16 MiB and more were made
// anew, 8,074 MiB of memory asked for, 86 of them for bytes that weren't there before (KytyPS5 v3 S416). On a card with 256 MiB blocks
// each second or third of them had the GPU thread fetch a block from the driver, 5 to 10 ms on AMD's Windows driver, while another was
// given back; where blocks are 64 MiB (cards under 13 GiB) every one over 32 MiB was a fetch of its own.
// - What a piece is: the memory mapped in one stretch round the buffer, up to the edges of the game's area there (m_areas), 16 to 256
//   MiB. An area is what the game reserved in one call: its page allocator reserves each block so, then maps it with whatever runs of
//   pages are free, in one call in the first world, in 100 to 1,300 later. (KytyPS5 v3 S418: its code; of 504 areas its code made at
//   the desk 468 had a reservation of their very size, the others were cut from a freed one still mapped, whose rest the piece then
//   holds too.) Where no such area is known: what it mapped in one call.
// - The memory comes with the piece's first buffer of 16 MiB and an eighth of it; every buffer CreateBuffer makes there after that is
//   bound into it, but for what follows. Joined there, a buffer takes no memory and copies nothing: the old bytes lie where the new one
//   looks. One that has its own memory (made before the piece's came, or over its edge, or where the card was short, or by another road:
//   SplitUnmappedBuffers, the hidden scenery's) is copied as before.
// - Bytes unmapped since the memory was made take no new buffer (Piece::gone); the rest goes on. So memory the game unmaps and maps
//   again never comes to lie on bytes the GPU may still read for what stood there before. They get another memory with the next large
//   buffer over them once no older one has bytes of that stretch that may still take one.
// - A memory whose last buffer has gone takes no new one either: it goes as soon as the GPU is done. One whose buffers use less than an
//   eighth of it for some seconds, less than it is made for, takes no small one: a few of those, each made while the last still lay
//   there, would hold all of it for good. (A large one is bound into it as ever, and it is in use again.)
// - The same bytes through two buffers one after the other are as through one buffer that was large enough from the start: the page
//   states, the guest's barriers and the readbacks go by guest address. But the open command buffer may use them through the old one: a
//   full barrier then. One joined hands on whether a copy was recorded into it there (Buffer::written_serial: uploads into it stay in
//   order in that command buffer); after one let go in it over the same bytes they stay in order whatever it was.
// - It costs the piece's size from the start, where the buffers in it come to most of that in time (89 to 92 % in three recorded launches),
//   and saves holding a growing buffer twice: over a walk 150 MiB less to 140 more. Not where the card is short: 256 MiB beside it must be
//   free, where the driver says so, and the caches not come by it to where they let go of everything unused (m_critical_gc_memory). It
//   goes with its last buffer
//   only: what is unmapped or let go inside it before frees nothing.
// - The room a growing buffer gets stops at the piece's edge. A buffer reaching past it all the same (a request over two pieces) gets
//   its own memory, as without this.
// What is mapped is GpuResourceManager's table. (An aperture, KernelSetPrtAperture, counts there as mapped whole until something is
// placed in it; the game sets its one before it places anything there. A mistake there, or in the areas, costs video memory or a copy,
// never a byte: a buffer is bound only where nothing was unmapped since.)

#include "graphics/host_gpu/renderer/cache/bufferCache.h"

#include "graphics/host_gpu/graphicContext.h"
#include "graphics/host_gpu/renderer/cache/gpuResourceManager.h"
#include "graphics/host_gpu/renderer/commandScheduler.h"
#include "graphics/host_gpu/vulkanCommon.h"
#include "live-counters.h"
#include "live-switch.h"

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstring>

namespace Libs::Graphics {

namespace {

constexpr uint64_t Least    = uint64_t {16} << 20u;  // a piece, and the buffer its memory comes with
constexpr uint64_t Most     = uint64_t {256} << 20u; // a piece
constexpr uint64_t Headroom = uint64_t {256} << 20u; // free on the card beside it (as BufferCache::MoveSpilledBufferBack leaves)
constexpr uint32_t Seldom   = 8;                     // looks in a row, 64 flips apart (some 6 s at 90 fps), at which hardly any of a piece was used
constexpr uint64_t Looked   = uint64_t {4} << 20u;   // of each join compared at 2, from its end (so the place is shown, not the order)

constexpr bool Fits(uint64_t bytes) {
	return bytes >= Least && bytes <= Most;
}

int64_t Mode() {
	static auto& mode = LiveSwitch::FindBase("buffer_pieces");
	return mode.load(std::memory_order_relaxed);
}

} // namespace

// (Tens of thousands of these while a later world loads, nearly all for an area known already.)
void BufferCache::PieceMapped(uint64_t vaddr, uint64_t size, uint64_t area, uint64_t area_size) {
	PieceGone(vaddr, size); // (mapped over what was there: as if unmapped first, which nearly every caller does)
	if (Fits(area_size)) vaddr = area, size = area_size;
	auto it = m_areas.upper_bound(vaddr);
	if (it != m_areas.begin()) --it;
	if (it != m_areas.end() && it->first == vaddr && it->second == vaddr + size) return;
	// Older ones it lies over: what is left of each on either side stays one.
	while (it != m_areas.end() && it->first < vaddr + size) {
		const auto [from, to] = *it;
		if (to <= vaddr) {
			++it;
			continue;
		}
		it = m_areas.erase(it);
		if (from < vaddr && Fits(vaddr - from)) m_areas[from] = vaddr;
		if (to > vaddr + size && Fits(to - vaddr - size)) m_areas[vaddr + size] = to;
	}
	if (Fits(size)) m_areas[vaddr] = vaddr + size;
}

void BufferCache::PieceUnmapped(uint64_t vaddr, uint64_t size) {
	PieceGone(vaddr, size);
	for (auto it = m_areas.lower_bound(vaddr); it != m_areas.end() && it->first < vaddr + size;)
		it = it->second <= vaddr + size ? m_areas.erase(it) : std::next(it);
}

void BufferCache::PieceGone(uint64_t vaddr, uint64_t size) {
	for (auto& piece: m_pieces) {
		const auto from = std::max(piece.begin, vaddr), to = std::min(piece.end, vaddr + size);
		if (from >= to || piece.gone.Contains(from, to - from)) continue;
		const auto memory = piece.memory.lock();
		if (memory == nullptr) continue;
		if (memory->Users() != 0) LiveCounters::Add(LiveCounters::PieceCut);
		piece.gone.Add(from, to - from);
	}
}

uint64_t BufferCache::EdgeIn(uint64_t from, uint64_t to) const {
	const auto next = m_areas.upper_bound(from);
	uint64_t   edge = next != m_areas.end() ? next->first : to;
	if (next != m_areas.begin())
		if (const auto end = std::prev(next)->second; end > from) edge = std::min(edge, end);
	return edge < to && edge % CACHING_PAGESIZE == 0 ? edge : 0; // (a buffer's place is a page's)
}

uint64_t BufferCache::PagesToEdge(uint64_t page, uint64_t end) const {
	if (Mode() == 0) return end;
	const auto edge = EdgeIn(page << CACHING_PAGEBITS, end << CACHING_PAGEBITS);
	if (edge == 0) return end;
	LiveCounters::Add(LiveCounters::PieceRunsCut);
	return edge >> CACHING_PAGEBITS;
}

BufferCache::PieceRoom BufferCache::PieceThere(uint64_t vaddr, uint64_t size) const {
	for (const auto& piece: m_pieces) {
		if (vaddr < piece.begin || vaddr + size > piece.end || (piece.seldom == Seldom && size < (piece.end - piece.begin) / 8)) continue;
		auto memory = piece.memory.lock();
		if (memory == nullptr || memory->Users() == 0) continue;
		auto begin = piece.begin, end = piece.end;
		bool there = true;
		piece.gone.ForEach([&](uint64_t from, uint64_t to) {
			if (to <= vaddr) begin = std::max(begin, to);
			else if (from >= vaddr + size) end = std::min(end, from);
			else there = false;
		});
		if (there) return {begin, end, std::move(memory)};
	}
	return {};
}

BufferCache::PieceRoom BufferCache::PieceStretch(uint64_t vaddr, uint64_t size) const {
	PieceRoom  none {.why = LiveCounters::PieceNoArea};
	const auto at = m_areas.upper_bound(vaddr);
	if (at == m_areas.begin() || std::prev(at)->second <= vaddr) return none;
	const auto [from, to] = *std::prev(at);
	none.why              = LiveCounters::PieceOverEdge;
	if (vaddr + size > to) return none;
	if (m_resources == nullptr || m_resources->IsMapped(from, to - from)) return {from, to}; // (whole, as while the game uses it)
	none.why = LiveCounters::PiecePartMapped;
	RangeSet mapped;
	m_resources->MappedRanges(from, to - from, mapped);
	mapped.ForEach([&](uint64_t begin, uint64_t end) {
		begin = (begin + CACHING_PAGESIZE - 1) & ~(CACHING_PAGESIZE - 1), end &= ~(CACHING_PAGESIZE - 1); // (a buffer's place is a page's)
		if (begin <= vaddr && vaddr + size <= end) none = {begin, end};
	});
	return none;
}

std::pair<uint64_t, uint64_t> BufferCache::PieceEdges(uint64_t vaddr, uint64_t size) const {
	if (Mode() == 0) return {0, UINT64_MAX};
	auto room = PieceThere(vaddr, size);
	if (room.memory != nullptr) return {room.begin, room.end};
	room = PieceStretch(vaddr, size);
	// Nor into a piece beside it, whose buffers would be copied out for it: up to the next of its bytes that may still take one.
	for (const auto& piece: m_pieces) {
		if (piece.memory.expired()) continue;
		const auto keep_out = [&](uint64_t from, uint64_t to) {
			if (from >= to) return;
			if (to <= vaddr) room.begin = std::max(room.begin, to);
			else if (from >= vaddr + size) room.end = std::min(room.end, from);
		};
		uint64_t at = piece.begin;
		piece.gone.ForEach([&](uint64_t from, uint64_t to) {
			keep_out(at, from);
			at = to;
		});
		keep_out(at, piece.end);
	}
	return {room.begin, room.end};
}

void BufferCache::PieceFrame(uint64_t tick) {
	constexpr uint64_t Look = 64, Report = 2048; // flips
	if (tick % Look != 0 || m_pieces.empty()) return;
	uint64_t held = 0, used = 0, count = 0;
	for (auto& piece: m_pieces) {
		const auto memory = piece.memory.lock();
		if (memory == nullptr) continue;
		held += memory->Size(), used += memory->Used(), count++;
		if (memory->Used() >= memory->Size() / 8) {
			piece.seldom = 0;
		} else if (piece.seldom < Seldom && ++piece.seldom == Seldom) {
			LiveCounters::Add(LiveCounters::PieceSeldom);
		}
	}
	static uint64_t told = 0, lines = 0; // (the GPU thread's; how much had no buffer over it at the last line)
	const uint64_t  idle = held - used;
	if (tick % Report != 0 || (idle >> 24u) == (told >> 24u) || lines++ >= 400) return;
	told = idle;
	std::printf("Buffer pieces: %" PRIu64 " now, %" PRIu64 " MiB, buffers over %" PRIu64 " of them\n", count, held >> 20u, used >> 20u);
	std::fflush(stdout);
}

std::shared_ptr<BufferMemory> BufferCache::PieceMemory(uint64_t begin, uint64_t size) {
	if (Mode() == 0) return nullptr;
	if (auto there = PieceThere(begin, size); there.memory != nullptr) return std::move(there.memory);
	if (size < Least) return nullptr;
	auto room = PieceStretch(begin, size);
	if (room.why == 0) {
		for (const auto& piece: m_pieces) { // (one memory for the same bytes at a time: another once the older one is gone)
			const auto from = std::max(piece.begin, room.begin), to = std::min(piece.end, room.end);
			if (from < to && !piece.memory.expired() && !piece.gone.Contains(from, to - from)) room.why = LiveCounters::PieceOldLives;
		}
	}
	if (room.why != 0) {
		LiveCounters::Add(static_cast<LiveCounters::Id>(room.why));
		return nullptr;
	}
	const auto bytes = room.end - room.begin;
	if (size < bytes / 8) return nullptr;
	const auto start = std::chrono::steady_clock::now();
	const auto takes = GraphicContext::VideoMemoryTaken(bytes); // (for 120 MiB a block of 256, or these alone where blocks are 64)
	auto       memory =
	    m_retire_pressure || (m_graphics.CanReportMemoryUsage() && (m_graphics.GetVideoMemoryRoom() < takes + Headroom ||
	                                                                m_graphics.GetDeviceMemoryUsage() + takes > m_critical_gc_memory))
	              ? nullptr
	              : BufferMemory::Make(m_graphics, room.begin, AllFlags | vk::BufferUsageFlagBits::eShaderDeviceAddress, bytes);
	const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
	if (memory == nullptr) {
		LiveCounters::Add(LiveCounters::PieceRefused);
		return nullptr;
	}
	LiveCounters::Add(LiveCounters::PieceMemories);
	LiveCounters::Add(LiveCounters::PieceMemoryBytes, bytes);
	LiveCounters::Add(LiveCounters::PieceMemoryUs, static_cast<uint64_t>(us));
	std::erase_if(m_pieces, [](const Piece& piece) { return piece.memory.expired(); });
	m_pieces.push_back({room.begin, room.end, memory, {}});
	if (static uint32_t lines = 0; lines++ < 200) { // (the GPU thread's)
		uint64_t held = 0, used = size; // (this first buffer: not made yet)
		for (const auto& piece: m_pieces)
			if (const auto one = piece.memory.lock()) held += one->Size(), used += one->Used();
		std::printf("Buffer pieces: one memory of %" PRIu64 " MiB for the game's at 0x%" PRIx64 ", made in %.2f ms with a buffer of %.1f MiB; %zu now, %" PRIu64
		            " MiB, buffers over %" PRIu64 ", unix_ms=%lld\n",
		            bytes >> 20u, room.begin, static_cast<double>(us) / 1000.0, static_cast<double>(size) / 1048576.0, m_pieces.size(), held >> 20u, used >> 20u,
		            static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count()));
		std::fflush(stdout);
	}
	return memory;
}

void BufferCache::PieceTakeOver(Buffer& buffer, const OverlapResult& overlap) {
	const auto* memory = buffer.Memory();
	const auto  serial = m_scheduler.CommandSerial();
	const bool  let_go = memory->LetGoIn(serial, buffer.CpuAddress(), buffer.Size());
	bool        used   = let_go;
	if (let_go) buffer.written_serial = serial;
	for (auto it = overlap.first; it != overlap.last; ++it) {
		const auto& old = m_slot_buffers[it->second];
		if (old.Memory() != memory) continue; // (copied, JoinOverlap)
		used                  = true;
		buffer.written_serial = std::max(buffer.written_serial, old.written_serial);
	}
	if (!used) return;
	auto& command = m_scheduler.Current();
	command.EndRendering();
	VulkanMemoryBarrier all {};
	all.srcAccessMask = vk::AccessFlagBits::eMemoryWrite;
	all.dstAccessMask = vk::AccessFlagBits::eMemoryRead | vk::AccessFlagBits::eMemoryWrite;
	command.HandleForFullBarrier().pipelineBarrier(vk::PipelineStageFlagBits::eAllCommands, vk::PipelineStageFlagBits::eAllCommands,
	                                               {}, 1, &all, 0, nullptr, 0, nullptr);
	LiveCounters::Add(LiveCounters::PieceTakenOver);
}

void BufferCache::PieceJoin(const Buffer& buffer, const Buffer& overlap) {
	LiveCounters::Add(LiveCounters::PieceJoins);
	LiveCounters::Add(LiveCounters::PieceJoinBytes, overlap.Size());
	if (Mode() != 2) [[likely]] return;
	// The old buffer's last bytes read through both, one after the other, into memory the processor sees; compared once the GPU is done.
	const uint64_t bytes = std::min(overlap.Size(), Looked), from = overlap.CpuAddress() + overlap.Size() - bytes;
	const auto     look  = std::make_shared<Buffer>(m_graphics, m_scheduler, MemoryUsage::Download, 0, vk::BufferUsageFlagBits::eTransferDst, 2 * bytes);
	const Buffer*  sides[] {&overlap, &buffer};
	for (uint64_t side = 0; side < 2; ++side)
		look->CopyFrom(m_scheduler.Current(), *sides[side], sides[side]->Offset(from), side * bytes, bytes, vk::AccessFlagBits::eMemoryWrite,
		               vk::AccessFlagBits::eHostRead, vk::AccessFlagBits::eMemoryRead | vk::AccessFlagBits::eMemoryWrite, vk::AccessFlagBits::eHostRead);
	m_scheduler.DeferOperation([look, bytes, from] {
		look->Invalidate(0, 2 * bytes);
		LiveCounters::Add(LiveCounters::PieceCompared);
		if (std::memcmp(look->Mapped().data(), look->Mapped().data() + bytes, bytes) == 0) return;
		LiveCounters::Add(LiveCounters::PieceMismatch);
		std::printf("Buffer pieces: MISMATCH in the %" PRIu64 " bytes at 0x%" PRIx64 " (KYTY_BUFFER_PIECES=2)\n", bytes, from);
		std::fflush(stdout);
	});
}

} // namespace Libs::Graphics
