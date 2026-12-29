// KYTY_BUFFER_PIECES (buffer_pieces, 1 with the weave, 0 without; `set` live; 2: compared): one memory of the card's for a piece of
// the game's memory, and the game buffers over it bound into that, each at its own place.
//
// A 16 KiB page has one buffer, so a buffer that meets another, or grows, is made anew over both (BufferCache::CreateBuffer). Without a
// piece each has memory of its own: the old and the new at once, and a copy of all the old bytes. The game fills its areas for a frame's data,
// 120 MiB each, piece by piece from several ends: in ten recorded walks through one hall 188 buffers of 16 MiB and more are made
// anew so, 8,074 MiB of memory asked for, 86 of them for bytes that weren't there before. On a card with 256 MiB blocks
// each second or third of them has the GPU thread fetch a block from the driver, 5 to 10 ms on AMD's Windows driver, while another is
// given back; where blocks are 64 MiB (cards under 13 GiB) every one over 32 MiB is a fetch of its own.
// - What a piece is: the memory mapped in one stretch round the buffer, up to the edges of the game's area there (m_areas), 16 to 256
//   MiB. An area is what the game reserved in one call: its page allocator reserves each block so, then maps it with whatever runs of
//   pages are free, in one call in the first world, in 100 to 1,300 later. Where no such area is known: what
//   it mapped in one call.
// - But one block in eleven of 16 to 256 MiB has no call of its own: it is cut from ground given
//   back before, which stays mapped and is joined with free ground of other reservations. By the calls alone it would get two memories over an
//   old edge, in a reservation too large none. So the allocator itself is heard, by hooks on its free and its hand-out (PieceBlock): a block given back is
//   no area any more, one handed out is, with its own edges. (Another version of the game, not hooked: the calls alone.)
// - The memory comes with the piece's first buffer of 16 MiB and an eighth of it; every buffer CreateBuffer makes there after that is
//   bound into it, but for what follows. Joined there, a buffer takes no memory and copies nothing: the old bytes lie where the new one
//   looks. One that has its own memory (made before the piece's came, or over its edge, or where the card was short, or by another road:
//   SplitUnmappedBuffers, the hidden scenery's) is copied.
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
//   and saves holding a growing buffer twice: over a walk from some 110 MiB less to 140 more. Where the card's blocks have room for it, there
//   (KYTY_HOLES_FIRST). Else not where the card is short: 256 MiB beside it must be
//   free, where the driver says so, and the caches not come by it to where they let go of everything unused (m_critical_gc_memory). It
//   goes with its last buffer
//   only: what is unmapped or let go inside it before frees nothing.
// - The room a growing buffer gets stops at the piece's edge, and that of one beside an area at the area's.
// - A buffer reaching past it all the same gets its own memory, as without this, and so does every one that grows over it: one such buffer
//   takes the whole area out of its piece, with a copy of all of it and up to 15 MiB of padding. So what asks for one is served otherwise:
//   - What shaders read through pointers finds each page by itself: a buffer on each side of the edge (PagesToEdge).
//   - A descriptor that only reads. The game's draws of a few points say 3,072 records whatever they draw (36 KiB, four thousand of them in
//     a picture of its memory), and one near an area's end claims bytes behind it. A binding needs one buffer: the area's own, whose
//     memory goes on for another 512 KiB behind the edge. There lie, once more, the bytes that the buffers behind the edge own (FindPast),
//     copied when a binding first claims them. What the game writes there is sent to both (MirrorUpload), an image brought in too
//     (MirrorImage); once the card has written there they are copied again (BehindChanged). The claim reads what it would have read, and
//     each page keeps its one owner. Nobody asking, they are forgotten (BehindFrame).
//   - What writes across an edge, claims more than that room, or starts with an image the card wrote that goes on behind the edge
//     (ImageOver) is one buffer over both, as without this: counted, and told in the log.
// What is mapped is GpuResourceManager's table. (An aperture, KernelSetPrtAperture, counts there as mapped whole until something is
// placed in it; the game sets its one before it places anything there. A mistake there, or in the areas, costs video memory or a copy,
// never a byte: a buffer is bound only where nothing was unmapped since.)

#include "graphics/host_gpu/renderer/cache/bufferCache.h"

#include "graphics/host_gpu/graphicContext.h"
#include "graphics/host_gpu/renderer/cache/gpuResourceManager.h"
#include "graphics/host_gpu/renderer/cache/hiddenAhead.h"
#include "graphics/host_gpu/renderer/cache/textureCache.h"
#include "graphics/host_gpu/renderer/commandScheduler.h"
#include "graphics/host_gpu/vulkanCommon.h"
#include "kernel/memory.h"
#include "live-counters.h"
#include "live-switch.h"

#include <algorithm>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <utility>

namespace Libs::Graphics {

namespace {

constexpr uint64_t Least    = uint64_t {16} << 20u;  // a piece, and the buffer its memory comes with
constexpr uint64_t Most     = uint64_t {256} << 20u; // a piece
constexpr uint64_t Headroom = uint64_t {256} << 20u; // free on the card beside it (as BufferCache::MoveSpilledBufferBack leaves)
constexpr uint32_t Seldom   = 8;                     // looks in a row, 64 flips apart (some 6 s at 90 fps), at which hardly any of a piece was used
constexpr uint64_t Past     = uint64_t {512} << 10u; // room behind an area's end for what a binding claims there (the most the game's claim is 440 KiB)
constexpr uint64_t Looked   = uint64_t {4} << 20u;   // of each join compared at 2, from its end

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
	if (!PlaceArea(vaddr, size) || Mode() == 0) return;
	NoteFreedTaken(vaddr, size);
	(void)DeleteUnmappedBuffers(vaddr, size);
	TakeGround(vaddr, size);
}

bool BufferCache::PlaceArea(uint64_t vaddr, uint64_t size) {
	auto it = m_areas.upper_bound(vaddr);
	if (it != m_areas.begin()) --it;
	if (it != m_areas.end() && it->first == vaddr && it->second == vaddr + size) return false;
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
	if (!Fits(size)) return false;
	m_areas[vaddr] = vaddr + size;
	return true;
}

void BufferCache::PieceUnmapped(uint64_t vaddr, uint64_t size) {
	PieceGone(vaddr, size);
	RemoveAreas(vaddr, size);
}

// (What is given back keeps its buffers until the free itself lets them go, BufferCache::DropFreedRange. Those that hold bytes the GPU wrote
// stay until these are read back, and a new block is often cut from that ground before: its first buffer over an old one that reaches past
// its edge would be made over both, and its area be out of its piece for good. So what is left there of older ones goes, or is cut.)
// A block handed out takes none of the memory older pieces have there, as after an unmap: theirs ends elsewhere, and goes once the GPU is
// done. But where this very block was given back a moment ago and buffers are left in its piece, that goes on. Given back, a piece takes no
// new buffer: a small block handed out there (it isn't told) would hold all of it for its own time.
void BufferCache::PieceBlock(uint64_t vaddr, uint64_t size, bool handed_out) {
	if (!handed_out) {
		LiveCounters::Add(LiveCounters::PieceAreasFreed);
		RemoveAreas(vaddr, size);
		for (auto& piece: m_pieces) piece.freed |= piece.begin >= vaddr && piece.end <= vaddr + size;
		return;
	}
	LiveCounters::Add(LiveCounters::PieceAreasTold);
	const bool placed = PlaceArea(vaddr, size) && Mode() != 0;
	if (placed) NoteFreedTaken(vaddr, size), (void)DeleteUnmappedBuffers(vaddr, size);
	const auto same = std::ranges::find_if(m_pieces, [&](const Piece& piece) {
		const auto memory = piece.memory.lock();
		return piece.begin == vaddr && piece.end == vaddr + size && memory != nullptr && memory->Users() != 0 && piece.gone.Empty();
	});
	if (same != m_pieces.end()) same->freed = false;
	else PieceGone(vaddr, size);
	if (placed) TakeGround(vaddr, size);
}

// The older buffers left in an area just placed (all hold bytes of the GPU's, or reach over an edge): one over an edge is cut there, and none
// stays in an older piece's memory, which it would hold whole, and which might cover the area for good.
void BufferCache::TakeGround(uint64_t vaddr, uint64_t size) {
	if ((vaddr | size) % CACHING_PAGESIZE != 0) return; // (a buffer's place is a page's)
	std::vector<BufferId> old;
	auto                  it = m_buffers.upper_bound(vaddr);
	if (it != m_buffers.begin()) --it;
	for (; it != m_buffers.end() && it->first < vaddr + size; ++it) {
		const auto&       buffer = m_slot_buffers[it->second];
		const auto* const memory = buffer.Memory();
		if (buffer.End() <= vaddr) continue;
		if (buffer.CpuAddress() < vaddr || buffer.End() > vaddr + size || (memory != nullptr && (memory->CpuAddress() != vaddr || memory->Size() != size + Past))) old.push_back(it->second);
	}
	for (const auto id: old) CutBuffer(id, {vaddr, size});
}

// As SplitUnmappedBuffers: the parts' buffers first, then the copies, the old one out, the new ones in. A part in the area that holds
// nothing of the GPU's isn't made: the ground was nobody's until now. (One in the old one's own memory finds its bytes there.) Not where the
// card is short of room for them beside the old one: that stays as it is, and the area's first buffer is made over both.
void BufferCache::CutBuffer(BufferId id, GuestRange area) {
	const uint64_t begin = m_slot_buffers[id].CpuAddress(), end = m_slot_buffers[id].End(), from = area.address, to = area.address + area.size;
	if (const auto takes = GraphicContext::VideoMemoryTaken(end - begin);
	    m_retire_pressure || (m_graphics.CanReportMemoryUsage() && (m_graphics.GetVideoMemoryRoom() < takes + Headroom || m_graphics.GetDeviceMemoryUsage() + takes > m_critical_gc_memory)))
		return;
	std::vector<std::pair<BufferId, GuestRange>> parts;
	for (const auto& [first, last]: {std::pair {begin, std::min(end, from)}, std::pair {std::max(begin, from), std::min(end, to)}, std::pair {std::max(begin, to), end}}) {
		if (first >= last) continue;
		const auto bytes = last - first;
		if (first >= from && last <= to && !m_memory_tracker.IsRegionGpuModified(first, bytes)) {
			m_memory_tracker.UntrackMemory(first, bytes); // (as DeleteUnmappedBuffers: whatever is made there next sends these pages anew)
			continue;
		}
		constexpr auto flags = AllFlags | vk::BufferUsageFlagBits::eShaderDeviceAddress;
		// (What lies outside stays where it is: no copy, no memory fetched for ground that is mostly free.)
		std::shared_ptr<BufferMemory> memory;
		if (first < from || last > to)
			for (const auto& piece: m_pieces)
				if (auto one = piece.memory.lock(); one != nullptr && one.get() == m_slot_buffers[id].Memory()) memory = std::move(one);
		if (memory == nullptr) memory = PieceMemory(first, bytes);
		const auto room = RoomBehind(first, last, memory.get());
		const auto part = memory != nullptr ? m_slot_buffers.insert(m_graphics, m_scheduler, first, flags, bytes + room, std::move(memory))
		                                    : m_slot_buffers.insert(m_graphics, m_scheduler, MemoryUsage::DeviceLocal, first, flags, bytes + room);
		m_slot_buffers[part].KeepRoom(room);
		parts.emplace_back(part, GuestRange {first, bytes});
	}
	const auto& old = m_slot_buffers[id];
	for (const auto& [part, range]: parts) {
		auto& buffer      = m_slot_buffers[part];
		buffer.bda_read   = old.bda_read;
		buffer.table_kept = old.table_kept;
		buffer.used_tick  = old.used_tick;
		SetVulkanObjectNameF(m_graphics.device, buffer.Handle(), "Kyty.GameBuffer[guest=0x{:016x} size=0x{:x}]", range.address, range.size);
		if (buffer.Memory() != nullptr) {
			const auto here = m_buffers.find(begin);
			PieceTakeOver(buffer, {.first = here, .last = std::next(here), .begin = begin, .end = end});
			if (buffer.Memory() == old.Memory()) continue;
		}
		buffer.CopyFrom(m_scheduler.Current(), old, range.address - begin, 0, range.size);
		// (As JoinOverlap, but the bytes are the same: a freed range's copies under way are still right, and go home.)
		const auto low = std::exchange(m_freed_lo, UINT64_MAX), high = std::exchange(m_freed_hi, 0);
		NoteGpuWrite(range.address, range.size);
		m_freed_lo = low, m_freed_hi = high;
	}
	LiveCounters::Add(LiveCounters::PieceOldCut);
	DeleteBuffer(id);
	for (const auto& [part, range]: parts) Register(part);
}

// What is still free goes as ever. In what the game took again the buffers are its new owner's, and with the last of them would go the area's
// memory (the next draw would fetch it anew and send every byte again): there only those go that nobody used since, nor made ahead of a use.
uint64_t BufferCache::LetGoUntaken(GuestRange freed, const RangeSet& taken, uint64_t taken_tick, FreeBlocksQuery free_blocks, FreeBlockSplits* splits) {
	uint64_t gone = 0;
	RangeSet left;
	left.Add(freed.address, freed.size);
	taken.ForEach([&](uint64_t from, uint64_t to) {
		left.Subtract(from, to - from);
		std::vector<GuestRange> old;
		for (auto it = m_buffers.lower_bound(from); it != m_buffers.end() && it->first < to; ++it)
			if (const auto& buffer = m_slot_buffers[it->second]; buffer.End() <= to && buffer.used_tick < taken_tick && m_lru_cache.TickOf(buffer.lru_id) <= taken_tick) old.push_back({buffer.CpuAddress(), buffer.Size()});
		for (const auto& range: old) gone += DeleteUnmappedBuffers(range.address, range.size);
	});
	left.ForEach([&](uint64_t from, uint64_t to) {
		const auto first = (from + TRACKER_PAGE_SIZE - 1) & ~(TRACKER_PAGE_SIZE - 1), last = to & ~(TRACKER_PAGE_SIZE - 1);
		if (first < last && m_memory_tracker.IsRegionGpuModified(first, last - first)) {
			m_freed_counts.kept++;
			return;
		}
		m_memory_tracker.InvalidateRegion(from, to - from, [] {});
		gone += DeleteUnmappedBuffers(from, to - from);
		gone += SplitUnmappedBuffers(from, to - from, free_blocks, splits, false);
	});
	return gone;
}

// (SplitUnmappedBuffers': a call for a call, so that it keeps its shape.) The old buffer goes, and what of it is in none of its pieces counts as
// never sent, as where a whole buffer goes with its memory (DeleteUnmappedBuffers). Mapped since, and the GPU thread not told yet, it isn't in
// the table the pieces are cut by, though a draw that claimed past its own memory may have sent it already: the next buffer there would
// find its pages clean, and never be given their bytes.
void BufferCache::DeleteCutBuffer(BufferId id, const std::vector<std::pair<uint64_t, uint64_t>>& pieces) {
	const auto [begin, end] = std::pair {m_slot_buffers[id].CpuAddress(), m_slot_buffers[id].End()};
	auto       at           = begin;
	for (size_t i = 0; i <= pieces.size(); ++i) {
		const auto to = i < pieces.size() ? pieces[i].first : end;
		if (at < to && !m_memory_tracker.IsRegionGpuModified(at, to - at)) m_memory_tracker.UntrackMemory(at, to - at);
		if (i < pieces.size()) at = pieces[i].second;
	}
	DeleteBuffer(id);
}

// (TableUploadFrame's, for KYTY_TABLE_UPLOAD: calls for calls, so that it keeps its shape.) The buffers it makes ahead of a draw lie within one
// of the game's areas, as those for pointers do (PagesToEdge): one over an edge would take the area out of its piece as it is joined. A
// range over one stays on the ring.
bool BufferCache::TableRunFree(uint64_t from, uint64_t to) { return (Mode() == 0 || EdgeIn(from, to) == 0) && TableUploadFree(from, to); }
uint64_t BufferCache::TableRunEnd(uint64_t address) const {
	const auto end = LibKernel::Memory::BackingMappingEnd(address), edge = Mode() == 0 ? 0 : EdgeIn(address, end);
	return edge != 0 ? edge : end;
}

void BufferCache::RemoveAreas(uint64_t vaddr, uint64_t size) {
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

// (Nearly always the owner of the first page has it all, as in FindBuffer: one look answers both.)
BufferId BufferCache::FindBufferToRead(uint64_t vaddr, uint64_t size) {
	if (::kyty_local_speculate_mode.load(std::memory_order_relaxed) != 0) [[unlikely]] return FindBuffer(vaddr, size);
	DrainGuestReadback(vaddr, size, true);
	if (const auto owner = OwnerOf(vaddr); owner && m_slot_buffers[owner].IsInBounds(vaddr, size)) [[likely]] return owner;
	const auto id = PastEdge(vaddr, size);
	return id ? id : FindBuffer(vaddr, size);
}

// The buffer that serves [vaddr, vaddr + size) over an edge, if the owner of its first page doesn't already hold it all.
BufferId BufferCache::PastEdge(uint64_t vaddr, uint64_t size) {
	if (Mode() == 0 || ::kyty_local_speculate_mode.load(std::memory_order_relaxed) != 0 || vaddr == 0) return {};
	if (const auto owner = OwnerOf(vaddr); owner) {
		const auto& buffer = m_slot_buffers[owner];
		if (buffer.IsInBounds(vaddr, size)) return {};
		if (buffer.Serves(vaddr, size) && !m_memory_tracker.IsRegionCpuModified(buffer.End(), vaddr + size - buffer.End()) && !ImageOver(vaddr, size, buffer.End())) {
			if (Mode() == 2) [[unlikely]] CompareBehind(buffer, vaddr + size - buffer.End());
			return owner;
		}
	}
	return FindPast(vaddr, size);
}

// ObtainBuffer's, where the buffer found before the draw doesn't serve the range any more, or none was: a binding that only reads brought an
// id (ToRead).
BufferId BufferCache::FindAgain(BufferId id, uint64_t vaddr, uint64_t size, bool is_written) {
	return id && !is_written ? FindBufferToRead(vaddr, size) : FindBuffer(vaddr, size);
}

// Reading a claim brings an image the card wrote into its buffer if the image starts where the claim does (SynchronizeBufferFromImage), and
// no other: one that starts there and goes on behind `end` needs one buffer over both.
bool BufferCache::ImageOver(uint64_t vaddr, uint64_t size, uint64_t end) {
	if (!m_texture_cache.HasImageStartingAt(vaddr)) return false; // (nearly always, without the lock)
	const auto id = m_texture_cache.FindImageFromRange(vaddr, size);
	if (!id) return false;
	const std::scoped_lock lock(m_texture_cache.m_lock);
	const auto&            data = m_texture_cache.m_slot_images[id].info.data;
	return data.address + data.size > end;
}

BufferId BufferCache::FindPast(uint64_t vaddr, uint64_t size) {
	if (!GuestRange {vaddr, size}.Valid()) return {};
	const auto edge = EdgeIn(vaddr, vaddr + size);
	if (edge == 0) return {};
	const auto bytes = ((vaddr + size + CACHING_PAGESIZE - 1) & ~(CACHING_PAGESIZE - 1)) - edge;
	if (bytes > Past || ImageOver(vaddr, size, edge)) return {};
	// One buffer over the edge already: that one, made larger if it must.
	if (const auto over = OwnerOf(edge - 1); over && over == OwnerOf(edge)) return {};
	m_room_wanted = bytes;
	auto id       = FindBuffer(vaddr, edge - vaddr);
	if (m_slot_buffers[id].End() == edge && m_slot_buffers[id].Room() < bytes) id = CreateBuffer(edge - CACHING_PAGESIZE, CACHING_PAGESIZE);
	m_room_wanted = 0;
	if (m_slot_buffers[id].End() != edge || m_slot_buffers[id].Room() < bytes) return {};
	for (auto at = edge; at < edge + bytes;) { // (each stretch between two edges in buffers of its own)
		const auto next = EdgeIn(at, edge + bytes), to = next != 0 ? next : edge + bytes;
		const auto owner = FindBuffer(at, to - at);
		TouchBuffer(m_slot_buffers[owner]);
		(void)SynchronizeBuffer(m_slot_buffers[owner], at, to - at, false, false);
		at = to;
	}
	KeepBehind(id, edge, bytes);
	return id;
}

void BufferCache::KeepBehind(BufferId id, uint64_t edge, uint64_t bytes) {
	std::erase_if(m_behind, [&](const Behind& one) { return one.id != id && GetBufferIfLive(one.id) == nullptr; });
	auto at = std::ranges::find(m_behind, id, &Behind::id);
	if (at == m_behind.end()) at = m_behind.insert(m_behind.end(), {.id = id, .edge = edge});
	auto&      one    = *at;
	auto&      buffer = m_slot_buffers[id];
	const auto now    = m_scheduler.Actions();
	const bool copied = one.bytes >= bytes;
	one.asked         = true;
	// Bytes the card writes: a write noted before a copy may be the very draw's that is being made ready, and come after it. So a copy is
	// right only if one was made for an earlier draw and nothing was noted since; and one is enough for a draw.
	if (!copied || (!one.right && one.at != now)) {
		one.right = copied || !m_memory_tracker.IsRegionGpuModified(edge, bytes);
		one.bytes = std::max(one.bytes, bytes), one.at = now, one.span = std::max(one.span, one.bytes);
		CopyBehind(buffer, edge, edge + one.bytes);
		BehindMask();
	}
	// Told to the workers and to what is kept, which each change then has to take back (StampRegistration): bytes the card writes only once
	// they have stood still for some frames.
	constexpr uint64_t Still = uint64_t {1} << 14u; // draws and dispatches
	if (one.right && (now - one.at > Still || !m_memory_tracker.IsRegionGpuModified(edge, one.bytes))) buffer.past.store(one.bytes, std::memory_order_release);
}

void BufferCache::CopyBehind(const Buffer& buffer, uint64_t from, uint64_t to) {
	// (Not Buffer::CopyFrom: uploads into the buffer's own bytes, the area's, needn't stay behind this copy.)
	auto& command = m_scheduler.Current();
	command.EndRendering();
	const auto          native = command.Handle();
	VulkanMemoryBarrier barrier {};
	barrier.srcAccessMask = vk::AccessFlagBits::eMemoryWrite;
	barrier.dstAccessMask = vk::AccessFlagBits::eTransferRead | vk::AccessFlagBits::eTransferWrite;
	native.pipelineBarrier(vk::PipelineStageFlagBits::eAllCommands, vk::PipelineStageFlagBits::eTransfer, {}, 1, &barrier, 0, nullptr, 0, nullptr);
	for (auto at = from; at < to;) {
		const auto&          owner = m_slot_buffers[OwnerOf(at)];
		const vk::BufferCopy copy {owner.Offset(at), at - buffer.CpuAddress(), owner.OwnPart(at, to - at)};
		native.copyBuffer(owner.Handle(), buffer.Handle(), 1, &copy);
		at += copy.size;
	}
	barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
	barrier.dstAccessMask = vk::AccessFlagBits::eMemoryRead | vk::AccessFlagBits::eMemoryWrite;
	native.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eAllCommands, {}, 1, &barrier, 0, nullptr, 0, nullptr);
	LiveCounters::Add(LiveCounters::PieceBehindCopies);
	LiveCounters::Add(LiveCounters::PieceBehindBytes, to - from);
}

// An upload into `owner` (UploadDirtyRanges): what of it is also kept behind an edge goes there out of the same staging memory, ahead of the
// command buffer or in its order as the upload itself. (Behind one of the game's three areas for a frame's data bytes change in every
// frame: a copy after each change would end a pass and wait for the card each time.) Until `m_mirrored` falls again, the
// changes told are this upload's.
void BufferCache::MirrorUpload(const Buffer& owner, vk::Buffer source, const std::vector<vk::BufferCopy>& copies, uint64_t last_dirty) {
	m_mirrored = true;
	for (const auto& one: m_behind) {
		if (one.edge >= owner.End() || owner.CpuAddress() >= one.edge + one.bytes) continue;
		const auto* buffer = GetBufferIfLive(one.id);
		if (buffer == nullptr) continue;
		thread_local std::vector<vk::BufferCopy> mine;
		mine.clear();
		for (const auto& copy: copies) {
			const auto at = owner.CpuAddress() + copy.dstOffset, from = std::max(at, one.edge), to = std::min(at + copy.size, one.edge + one.bytes);
			if (from < to) mine.emplace_back(copy.srcOffset + (from - at), buffer->Size() + (from - one.edge), to - from);
		}
		if (mine.empty()) continue;
		LiveCounters::Add(LiveCounters::PieceBehindUploads);
		if (const auto prologue = m_scheduler.UploadPrologue(last_dirty, owner.written_serial)) {
			prologue.copyBuffer(source, buffer->Handle(), static_cast<uint32_t>(mine.size()), mine.data());
			continue;
		}
		auto& command = m_scheduler.Current();
		command.EndRendering();
		const auto          native = command.Handle();
		VulkanMemoryBarrier barrier {};
		barrier.srcAccessMask = vk::AccessFlagBits::eMemoryWrite;
		barrier.dstAccessMask = vk::AccessFlagBits::eTransferWrite;
		native.pipelineBarrier(vk::PipelineStageFlagBits::eAllCommands, vk::PipelineStageFlagBits::eTransfer, {}, 1, &barrier, 0, nullptr, 0, nullptr);
		native.copyBuffer(source, buffer->Handle(), static_cast<uint32_t>(mine.size()), mine.data());
		barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
		barrier.dstAccessMask = vk::AccessFlagBits::eMemoryRead | vk::AccessFlagBits::eMemoryWrite;
		native.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eAllCommands, {}, 1, &barrier, 0, nullptr, 0, nullptr);
	}
}

// Bytes of the card's changed, or their buffer went (InvalidateCopyFeedback's callers): copies of them behind an edge count no more, but an
// upload's, which went there too. What was proven with them (a held table entry, a worker's strand) is proven anew.
void BufferCache::BytesChanged(uint64_t vaddr, uint64_t size) {
	constexpr uint64_t Large = uint64_t {1} << 20u;
	if (size > Large ? m_behind_mask != 0 : ((m_behind_mask >> (vaddr >> 20u & 63u) | m_behind_mask >> ((vaddr + size - 1) >> 20u & 63u)) & 1u) != 0) [[unlikely]]
		BehindChanged(vaddr, size);
	if (m_snap_on) InvalidateResultSnapshots(vaddr, size); // (last: a jump, no call)
}

// An image the card wrote, just brought into the buffer that owns its bytes (SynchronizeBufferFromImage), for a binding of the draw being
// made ready: another of its bindings may have claimed them behind an edge already, and a third be about to write beside them.
void BufferCache::MirrorImage(uint64_t vaddr, uint64_t size) {
	for (const auto& one: m_behind) {
		const auto from = std::max(vaddr, one.edge), to = std::min(vaddr + size, one.edge + one.span);
		if (from >= to) continue;
		if (const auto* buffer = GetBufferIfLive(one.id); buffer != nullptr) CopyBehind(*buffer, from, to);
	}
}

// Every 512 flips: what no draw claimed since the last look needn't be sent twice any more, and its entry goes: with none left, no proof kept
// and no bytes changed are looked at for them (so nothing of this is left some 12 s after the switch is 0 either). Who holds a proof
// made with one doesn't ask: so all are taken back here, and the next claim tells the bytes again, without a copy.
void BufferCache::BehindFrame() {
	for (const auto& one: m_behind)
		if (one.bytes != 0)
			if (auto* buffer = GetBufferIfLive(one.id); buffer != nullptr && buffer->past.exchange(0, std::memory_order_acq_rel) != 0) StampRegistration(one.edge, one.bytes);
	std::erase_if(m_behind, [](const Behind& one) { return !one.asked; });
	for (auto& one: m_behind) one.asked = false;
	BehindMask();
}

void BufferCache::BehindChanged(uint64_t vaddr, uint64_t size) {
	if (m_mirrored) return;
	for (auto& one: m_behind) {
		if (vaddr >= one.edge + one.bytes || one.edge >= vaddr + size) continue;
		if (auto* buffer = GetBufferIfLive(one.id); buffer != nullptr && buffer->past.exchange(0, std::memory_order_acq_rel) != 0) StampRegistration(one.edge, one.bytes);
		one.bytes = 0, one.right = false;
	}
	BehindMask();
}

uint64_t BufferCache::ProofEpoch(uint64_t vaddr, uint64_t size) const {
	// (Only a range over an entry's edge is served behind one; of a MiB and less, the edge lies in the MiB of its first byte or its last.)
	if (size <= (uint64_t {1} << 20u) && ((m_behind_edges >> (vaddr >> 20u & 63u) | m_behind_edges >> ((vaddr + size - 1) >> 20u & 63u)) & 1u) == 0) [[likely]]
		return RegistrationEpoch();
	return m_behind.empty() || FindLiveReader(vaddr, size).first != nullptr ? RegistrationEpoch() : 0;
}

bool BufferCache::NotAtTurn(uint64_t vaddr, uint64_t size, uint64_t unregistered) {
	return IsRegionCpuModified(vaddr, size) || m_unregister_epoch != unregistered; // (whatever the switch says: set to 0 in play, a claim kept from before makes a buffer here)
}

void BufferCache::BehindMask() {
	m_behind_mask = m_behind_edges = 0;
	for (const auto& one: m_behind) {
		m_behind_edges |= uint64_t {1} << (one.edge >> 20u & 63u);
		if (one.bytes != 0)
			for (const auto at: {one.edge, one.edge + one.bytes - 1}) m_behind_mask |= uint64_t {1} << (at >> 20u & 63u);
	}
	m_bytes_watched = m_snap_on || !m_behind.empty();
}

uint64_t BufferCache::RoomBehind(uint64_t begin, uint64_t end, const BufferMemory* memory) const {
	if (Mode() == 0 || EdgeIn(end - 1, end + 1) != end) return 0;
	if (memory != nullptr) return memory->CpuAddress() + memory->Size() == end + Past ? Past : 0; // (behind an edge inside an older piece are its own buffers' bytes)
	return end - begin >= (uint64_t {1} << 20u) ? Past : m_room_wanted; // (a large one isn't made anew for it, a small one gets no more than asked for)
}

void BufferCache::NoteAcross(uint64_t vaddr, uint64_t size) const {
	const auto edge = Mode() == 0 ? 0 : EdgeIn(vaddr, vaddr + size);
	if (edge == 0) return;
	LiveCounters::Add(vaddr + size - edge > Past ? LiveCounters::PieceAcrossFar : LiveCounters::PieceAcross);
	if (static uint32_t lines = 0; lines++ < 100) { // (the GPU thread's)
		std::printf("Buffer pieces: %" PRIu64 " KiB asked for in one across the edge of the game's area at 0x%" PRIx64 ", from %" PRIu64 " KiB before it\n", size >> 10u, edge,
		            (edge - vaddr) >> 10u);
		if (lines == 100) std::printf("Buffer pieces: no more lines like this one\n");
		std::fflush(stdout);
	}
}

// At 2: the copy behind `buffer` against the bytes of the first buffer behind the edge, as PieceJoin compares.
void BufferCache::CompareBehind(const Buffer& buffer, uint64_t bytes) {
	static uint32_t asked = 0; // (the GPU thread's; one binding in eight)
	if (asked++ % 8 != 0) return;
	const auto edge  = buffer.End();
	const auto owner = OwnerOf(edge);
	if (!owner) return;
	const auto& from = m_slot_buffers[owner];
	bytes            = from.OwnPart(edge, bytes) & ~uint64_t {3};
	if (bytes == 0) return;
	const auto look = std::make_shared<Buffer>(m_graphics, m_scheduler, MemoryUsage::Download, 0, vk::BufferUsageFlagBits::eTransferDst, 2 * bytes);
	auto&      command = m_scheduler.Current();
	command.EndRendering();
	const auto           native = command.Handle();
	VulkanMemoryBarrier  barrier {};
	barrier.srcAccessMask = vk::AccessFlagBits::eMemoryWrite;
	barrier.dstAccessMask = vk::AccessFlagBits::eTransferRead;
	const vk::BufferCopy own {from.Offset(edge), 0, bytes}, copied {buffer.Size(), bytes, bytes};
	native.pipelineBarrier(vk::PipelineStageFlagBits::eAllCommands, vk::PipelineStageFlagBits::eTransfer, {}, 1, &barrier, 0, nullptr, 0, nullptr);
	native.copyBuffer(from.Handle(), look->Handle(), 1, &own);
	native.copyBuffer(buffer.Handle(), look->Handle(), 1, &copied);
	barrier.srcAccessMask = vk::AccessFlagBits::eTransferWrite;
	barrier.dstAccessMask = vk::AccessFlagBits::eHostRead;
	native.pipelineBarrier(vk::PipelineStageFlagBits::eTransfer, vk::PipelineStageFlagBits::eHost | vk::PipelineStageFlagBits::eAllCommands, {}, 1, &barrier, 0, nullptr, 0, nullptr);
	m_scheduler.DeferOperation([look, bytes, edge] {
		look->Invalidate(0, 2 * bytes);
		LiveCounters::Add(LiveCounters::PieceBehindCompared);
		if (std::memcmp(look->Mapped().data(), look->Mapped().data() + bytes, bytes) == 0) return;
		LiveCounters::Add(LiveCounters::PieceBehindMismatch);
		std::printf("Buffer pieces: MISMATCH in the %" PRIu64 " bytes behind the edge at 0x%" PRIx64 " (KYTY_BUFFER_PIECES=2)\n", bytes, edge);
		std::fflush(stdout);
	});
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
		if (piece.freed || vaddr < piece.begin || vaddr + size > piece.end || (piece.seldom == Seldom && size < (piece.end - piece.begin) / 8)) continue;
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
	if (room.why != 0) { // (in no area, or over an edge: up to the next edge on either side, else its room would run into an area from outside)
		const auto after = m_areas.lower_bound(vaddr + size), from = m_areas.upper_bound(vaddr);
		if (after != m_areas.end()) room.end = after->first;
		if (after != m_areas.begin() && std::prev(after)->second >= vaddr + size) room.end = std::min(room.end, std::prev(after)->second);
		if (from != m_areas.begin()) room.begin = std::prev(from)->second <= vaddr ? std::prev(from)->second : std::prev(from)->first;
	}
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

// KYTY_EMPTY_BLOCKS (empty_blocks, 1 with the weave, 0 without; `set` live; where the small things have blocks of their own, KYTY_SMALL_BLOCKS):
// near the caches' line a block that only a few small buffers and dead textures hold is emptied, and goes back to the driver.
//
// Why. The driver gets a block back once nothing lies in it, and small buffers live long: what the card wrote, or shaders read through pointers,
// goes by no age (RetireStaleBuffers), some 300 of 60 KiB after a minute's walk. They lie wherever there was room as they were made, and hold those
// blocks for good. Without this, at the end of 23 minutes through six worlds 42 of them, 1.5 MiB, hold 8 blocks of 64 MiB, and in the hidden scenery
// helper's own three lies one of 80 KiB; so the card stands past its line, where the caches clear what is still wanted.
// - Which: no living texture, nothing of the emulator's own, and no more than 4 MiB of buffers in it. The one with the least first.
// - How: the dead textures go, kept for reuse only. Then a new buffer in a hole of another block that holds more, never a new block; the bytes copied
//   on the card; the old one out, the new one in, as Defragment does on small cards. All their memory is freed by the reclaimer's thread, which
//   so pays the driver's 2.5 ms for the block; the one empty block the allocator keeps goes there too (SweepEmptyBlock).
// - When: from 1 GiB under the line on. One look a second, two things a flip: some 50 us each.
// - Not a buffer with room behind its end, nor one nobody has used yet, made ahead perhaps, which goes by its age: the next block then. One a game
//   thread waits for bytes of waits for the next flip.
//
// KYTY_MOVE_TEXTURES (move_textures, 1 with the weave, 0 without; `set` live; beside KYTY_EMPTY_BLOCKS): nearer the line, one in which textures live
// goes too.
//
// Why. The blocks fetched as two levels lay on the card together stay as long as one texture of the later one lies in each. Without this 90 blocks of
// 64 MiB hold 3.7 GiB at the end of those 23 minutes, for which 58 would do; over hours it is a little more with each load.
// - Which: no more than 38 MiB of living things in it, the one with the least first, when the others have room for them and a block more. Nothing whose
//   bytes a GPU buffer wrote and the texture hasn't yet, nothing bound at this moment.
// - How: the dead ones go, and the scratch buffers the tiler keeps for the next upload. What the hidden scenery's helper made there and nobody has
//   drawn it lets go, and makes again elsewhere. A texture gets an image as its own in a hole of a fuller block, its bytes copied on the card
//   (TextureCache::MoveTexture): none comes from the game's memory again, and no page's protection changes. The buffers as above.
// - When: from 768 MiB under the line on, 8 s after a load began at the earliest: what the level left used is let go before that (KYTY_OLD_WORLD_FIRST).
//   Four things a flip at the most, 20 MiB a second.
const Buffer* BufferCache::SmallBufferIn(uint64_t address, VkDeviceMemory memory) const {
	const auto        id     = OwnerOf(address);
	const auto* const buffer = id ? m_slot_buffers.try_get(id) : nullptr;
	return buffer != nullptr && !buffer->is_deleted && buffer->CpuAddress() == address && m_graphics.MemoryOf(buffer->Allocation()) == memory ? buffer : nullptr;
}

bool BufferCache::MayMove(const Buffer& buffer, bool unused) {
	if (buffer.Room() != 0 || buffer.past.load(std::memory_order_relaxed) != 0) return false;
	if (unused) return true;
	// (Never bound, but read through pointers or written by the card, it goes by no age: a piece of a cut buffer, one made for a pointer's fault.)
	return buffer.used_tick != 0 || buffer.bda_read || m_memory_tracker.IsRegionGpuModified(buffer.CpuAddress(), buffer.Size());
}

bool BufferCache::MoveSmallBuffer(BufferId id, const GraphicContext::SparseBlock& from) {
	const auto    address = m_slot_buffers[id].CpuAddress(), size = m_slot_buffers[id].Size();
	VkBuffer      native = VK_NULL_HANDLE;
	VmaAllocation memory = nullptr;
	if (!m_graphics.CreateBufferElsewhere(size, address, from, native, memory)) return false;
	VkBufferDeviceAddressInfo info {VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO};
	info.buffer         = native;
	const auto moved_id = m_slot_buffers.insert(m_graphics, m_scheduler, address, size, native, memory,
	                                            VULKAN_HPP_DEFAULT_DISPATCHER.vkGetBufferDeviceAddress(static_cast<VkDevice>(m_graphics.device), &info));
	auto&       moved   = m_slot_buffers[moved_id];
	const auto& old     = m_slot_buffers[id];
	moved.bda_read      = old.bda_read;
	moved.table_kept    = old.table_kept;
	moved.used_tick     = old.used_tick;
	moved.IncreaseStreamScore(old.StreamScore());
	SetVulkanObjectNameF(m_graphics.device, moved.Handle(), "Kyty.GameBuffer[guest=0x{:016x} size=0x{:x}]", address, size);
	moved.CopyFrom(m_scheduler.Current(), old, 0, 0, size);
	// (As CutBuffer: the bytes are the same, so a freed range's copies under way are still right.)
	const auto low = std::exchange(m_freed_lo, UINT64_MAX), high = std::exchange(m_freed_hi, 0);
	NoteGpuWrite(address, size);
	m_freed_lo = low, m_freed_hi = high;
	const auto aged           = m_slot_buffers[id].lru_id; // (as old as it was: one nobody uses goes when it would have)
	m_slot_buffers[id].lru_id = m_lru_cache.Insert(id, m_gc_tick);
	DeleteBuffer(id);
	Register(moved_id);
	m_lru_cache.Exchange(moved.lru_id, aged);
	m_lru_cache.Free(std::exchange(moved.lru_id, aged));
	if (auto* const ahead = HiddenAhead::Active(); ahead != nullptr) ahead->NoteMoved(/*image=*/false, id, moved_id);
	LiveCounters::Add(LiveCounters::EmptiedMoves);
	LiveCounters::Add(LiveCounters::EmptiedMoveBytes, size);
	m_emptied.moved++;
	return true;
}

void BufferCache::LeaveBlock(std::chrono::steady_clock::duration time) {
	m_emptied.refused.emplace_back(std::exchange(m_emptied.block.memory, VK_NULL_HANDLE), std::chrono::steady_clock::now() + time);
}

bool BufferCache::MayEmpty(const GraphicContext::SparseBlock& block) {
	const uint64_t room = m_graphics.SmallRoom(), own = GraphicContext::SmallBlock - std::min(block.bytes, GraphicContext::SmallBlock);
	if (room < own + block.bytes + GraphicContext::SmallBlock) return false;
	// (What isn't this cache's, or that one's: the helper's, who is asked, or gone since.)
	for (const auto address: block.buffers)
		if (const auto* const buffer = SmallBufferIn(address, block.memory); buffer != nullptr && !MayMove(*buffer, /*unused=*/true)) return false;
	auto& images = m_resources->GetTextureCache();
	for (const auto& texture: block.textures)
		if (images.MayMove(texture.address, texture.memory) == TextureCache::Moves::Never) return false;
	return m_graphics.HolesFor(block);
}

void BufferCache::EmptyWith() {
	using namespace std::chrono_literals;
	constexpr uint32_t AtOnce = 4;                    // (some at a time: a frame's work made ahead with a thing that moved is made again, once)
	constexpr uint64_t Most   = uint64_t {8} << 20u;  // (... and no more than so many bytes after the first)
	constexpr uint64_t Rate   = uint64_t {20} << 20u; // (bytes a second)
	constexpr auto     Soon = 5000ms, Later = 30000ms, Look = 50ms, Still = 8000ms; // (Still: so long without a move, and it is left)
	auto&              work = m_emptied;
	const auto         now  = std::chrono::steady_clock::now();
	if (now < work.next) return;
	// (What died there since, the old images of what moved: kept for reuse they would hold the block.)
	const auto dead = m_graphics.DropDeadTexturesIn(work.block.memory, AtOnce);
	work.dead += dead;
	GraphicContext::SparseBlock here;
	const auto                  lives = m_graphics.LivesIn(work.block.memory, here);
	bool                        done  = lives == GraphicContext::Lives::Gone || (lives == GraphicContext::Lives::Known && here.Empty() && dead == 0);
	bool                        fails = lives == GraphicContext::Lives::Other || now >= work.until;
	uint64_t                    bytes = 0;
	if (!done && !fails) {
		uint32_t moves  = 0;
		auto&    images = m_resources->GetTextureCache();
		if (here.scratch != 0) images.DropScratchIn(work.block.memory);
		GraphicContext::SortBlocks(m_graphics.small_pool); // (this one last: it was full of dead textures perhaps)
		for (const auto address: here.buffers) {
			const auto* const buffer = SmallBufferIn(address, work.block.memory);
			// (The helper's, or the old one of a moved buffer, until the card is done with it; or a game thread waits for bytes of it.)
			if (buffer == nullptr || GuestReadbackOver(address, buffer->Size())) continue;
			const uint64_t size = buffer->Size();
			if (fails = !MayMove(*buffer, /*unused=*/true) || !MoveSmallBuffer(OwnerOf(address), work.block); fails) break;
			bytes += size;
			if (++moves == AtOnce) break;
		}
		for (const auto& [address, memory, size_there, alignment]: here.textures) {
			if (fails || moves >= AtOnce || bytes >= Most) break;
			const auto answer = images.MayMove(address, memory);
			if (answer == TextureCache::Moves::Unknown) continue;
			const uint64_t size = answer == TextureCache::Moves::May ? images.MoveTexture(address, memory, work.block) : 0;
			if (fails = size == 0; fails) break;
			bytes += size;
			work.textures++, moves++;
			LiveCounters::Add(LiveCounters::MovedTextures);
			LiveCounters::Add(LiveCounters::MovedTextureBytes, size);
		}
		work.next = now + (moves != 0 ? std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::nanoseconds(bytes * 1'000'000'000u / Rate)) : Look);
		LiveCounters::Add(LiveCounters::MovedTextureNs,
		                  static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - now).count()));
		if (moves != 0) work.until = now + Still;
		if (!fails) return;
	}
	if (auto* const ahead = HiddenAhead::Active(); ahead != nullptr) ahead->Leave(VK_NULL_HANDLE);
	LeaveBlock(done ? Soon : Later);
	work.with = false;
	work.next = now + (done ? 150ms : 1000ms);
	if (done) {
		m_graphics.SweepEmptyBlock(/*look=*/false);
		LiveCounters::Add(LiveCounters::EmptiedBlocks);
		LiveCounters::Add(LiveCounters::EmptiedWith);
		LiveCounters::Add(LiveCounters::EmptiedDead, work.dead);
	}
	if (static uint32_t lines = 0; lines++ < 1000) { // (the GPU thread's)
		std::printf("Small blocks: one with textures %s, %u textures and %u buffers moved out of it (%" PRIu64 " MiB lived there), %u dead ones dropped; in use %" PRIu64
		            " MiB\n", done ? "emptied" : "given up", work.textures, work.moved, work.block.bytes >> 20u, work.dead,
		            m_resources->GetTextureCache().UsedAtFlip() >> 20u);
		if (lines == 1000) std::printf("Small blocks: no more lines like this one\n");
		std::fflush(stdout);
	}
}

void BufferCache::EmptyBlocks() {
	using namespace std::chrono_literals;
	constexpr uint64_t Under = uint64_t {1024} << 20u, Holds = uint64_t {4} << 20u, UnderWith = uint64_t {768} << 20u, HoldsWith = uint64_t {38} << 20u;
	constexpr uint32_t AtOnce = 2, Waits = 240;
	constexpr auto     Every = 1000ms, Swept = 150ms, Soon = 5000ms, Later = 30000ms;
	auto&              work = m_emptied;
	if (work.block.memory == VK_NULL_HANDLE) {
		static const auto& on = LiveSwitch::FindBase("empty_blocks");
		if (on.load(std::memory_order_relaxed) == 0 || m_graphics.small_pool == nullptr || m_resources == nullptr || !m_graphics.CanReportMemoryUsage()) return;
		const auto& images = m_resources->GetTextureCache();
		if (images.UsedAtFlip() + Under <= images.ClearsFrom()) return;
		const auto now = std::chrono::steady_clock::now();
		if (now < work.next) return;
		work.next = now + Every;
		m_graphics.SweepEmptyBlock();
		std::erase_if(work.refused, [&](const auto& refused) { return refused.second <= now; });
		std::vector<VkDeviceMemory> but;
		for (const auto& [memory, until]: work.refused) but.push_back(memory);
		// (The first whose buffers can all go, before anything does: not one the helper has just made something in, or whose old buffer the card isn't
		// done with.)
		static const auto& moves = LiveSwitch::FindBase("move_textures");
		const bool         with  = moves.load(std::memory_order_relaxed) != 0 && images.UsedAtFlip() + UnderWith > images.ClearsFrom() && images.SinceLoad() > 8s;
		uint32_t looked = 0;
		for (auto& block: m_graphics.SparseBlocks(Holds, with ? HoldsWith : 0, but)) {
			if (block.with) {
				if (!MayEmpty(block)) {
					work.refused.emplace_back(block.memory, now + Later); // (others at the next look, all of them before this one again)
					if (++looked == 4) break;
					continue;
				}
				if (auto* const ahead = HiddenAhead::Active(); ahead != nullptr) ahead->Leave(block.memory);
				work.block = std::move(block);
				work.with  = true;
				work.until = now + 8s;
				work.next  = now;
				break;
			}
			const bool all = std::ranges::all_of(block.buffers, [&](uint64_t address) {
				const auto* const buffer = SmallBufferIn(address, block.memory);
				return buffer != nullptr && MayMove(*buffer);
			});
			if (!all) continue;
			work.block = std::move(block);
			break;
		}
		LiveCounters::Add(LiveCounters::EmptiedLookNs, static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - now).count()));
		if (work.block.memory == VK_NULL_HANDLE) return;
		work.at = 0, work.moved = work.dead = work.waits = work.textures = 0, work.alone = false;
	}
	// (On the command buffer being recorded, outside a speculation: MoveSpilledBufferBack.)
	if (!m_scheduler.Active() || m_scheduler.Current().IsInvalid() || Spec::Current() != nullptr) return;
	// (The dead ones first: with them the block may be fuller than those with room for its buffers, and is what the allocator offers.)
	if (!work.alone) {
		const auto dead = m_graphics.DropDeadTexturesIn(work.block.memory, AtOnce);
		work.dead += dead;
		work.alone = dead < AtOnce;
		if (dead != 0 && !work.with && work.block.buffers.empty()) m_graphics.SweepEmptyBlock(/*look=*/false); // (these may be the last things in it)
		return;
	}
	if (work.with) return EmptyWith();
	for (uint32_t n = 0; n < AtOnce && work.at < work.block.buffers.size(); ++n) {
		const auto        address = work.block.buffers[work.at];
		const auto* const buffer  = SmallBufferIn(address, work.block.memory);
		if (buffer == nullptr) { // (gone since)
			work.at++;
			continue;
		}
		// (A game thread waits for bytes of it: what changes the registration there would wait for that thread. The next flip.)
		if (GuestReadbackOver(address, buffer->Size())) return ++work.waits < Waits ? void() : LeaveBlock(Later);
		if (!MayMove(*buffer) || !MoveSmallBuffer(OwnerOf(address), work.block)) return LeaveBlock(Later);
		work.at++;
	}
	if (work.at < work.block.buffers.size()) return;
	LeaveBlock(Soon); // (not looked at again before what was let go is freed)
	// (Behind its last buffer in the reclaimer's queue, before the GPU thread can free a thing in the pool: SweepEmptyBlock.)
	m_scheduler.DeferOperation([this] { m_graphics.SweepEmptyBlock(/*look=*/false); });
	work.next = std::chrono::steady_clock::now() + Swept;
	if (work.moved + work.dead == 0) return;
	LiveCounters::Add(LiveCounters::EmptiedBlocks);
	LiveCounters::Add(LiveCounters::EmptiedDead, work.dead);
	if (static uint32_t lines = 0; lines++ < 400) { // (the GPU thread's)
		std::printf("Small blocks: one emptied, %u buffers moved out of it (%" PRIu64 " KiB held it), %u dead textures dropped; in use %" PRIu64 " MiB\n", work.moved,
		            work.block.bytes >> 10u, work.dead, m_resources->GetTextureCache().UsedAtFlip() >> 20u);
		if (lines == 400) std::printf("Small blocks: no more lines like this one\n");
		std::fflush(stdout);
	}
}

void BufferCache::PieceFrame(uint64_t tick) {
	if (tick % 512 == 0) BehindFrame();
	EmptyBlocks();
	constexpr uint64_t Look = 64, Report = 2048; // flips
	if (tick % Look != 0 || m_pieces.empty()) return;
	uint64_t held = 0, used = 0, count = 0;
	for (auto& piece: m_pieces) {
		const auto memory = piece.memory.lock();
		if (memory == nullptr) continue;
		held += memory->Size(), used += memory->Used(), count++;
		if (memory->Used() >= (piece.end - piece.begin) / 8) {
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
	if (lines == 400) std::printf("Buffer pieces: no more lines like this one\n");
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
	if (size < (room.end - room.begin) / 8) return nullptr;
	const auto bytes = room.end - room.begin + Past;
	const auto start = std::chrono::steady_clock::now();
	const auto takes = GraphicContext::VideoMemoryTaken(bytes); // (for 120 MiB a block of 256, or these alone where blocks are 64)
	// (KYTY_HOLES_FIRST: in room the card's blocks have it takes nothing of the card, however little that has left.)
	auto memory = m_graphics.HolesFirst()
	                  ? BufferMemory::Make(m_graphics, room.begin, AllFlags | vk::BufferUsageFlagBits::eShaderDeviceAddress, bytes, /*in_hole=*/true)
	                  : nullptr;
	if (memory != nullptr) LiveCounters::Add(LiveCounters::PieceInHoles);
	else
		memory =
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
	if (static uint32_t lines = 0; lines++ < 1000) { // (the GPU thread's; some 190 in 23 minutes)
		if (lines == 1000) std::printf("Buffer pieces: no more lines like the next\n");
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
