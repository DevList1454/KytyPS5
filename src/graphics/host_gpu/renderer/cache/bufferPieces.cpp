// KYTY_BUFFER_PIECES (buffer_pieces, 1 with the weave, 0 without; `set` live; 2: compared): one memory of the card's for a piece of
// guest memory the game mapped in one call, and the game buffers over it bound into that, each at its own place.
//
// A 16 KiB page has one buffer, so a buffer that meets another, or grows, is made anew over both (BufferCache::CreateBuffer), and each
// had memory of its own: the old and the new at once, and a copy of all the old bytes. The game fills its arenas for a frame's data,
// 120 MiB each and mapped in one call, piece by piece from several ends: in ten recorded walks through m02_01's hall 188 buffers of
// 16 MiB and more were made anew, 8,074 MiB of memory asked for, 86 of them for bytes that weren't there before (KytyPS5 v3 S416). On
// a card with 256 MiB blocks each second or third of them had the GPU thread fetch a block from the driver, 5 to 10 ms on AMD's Windows
// driver, while another was given back; where blocks are 64 MiB (cards under 13 GiB) every one over 32 MiB was a fetch of its own.
// - The memory comes with the piece's first buffer of 16 MiB and an eighth of it; every buffer made there after that is bound into it.
//   Joined there, a buffer takes no memory and copies nothing: the old bytes lie where the new one looks. One that has its own memory
//   (made before the piece's came, or over its edge, or where the card was short) is copied as before.
// - The same bytes through two buffers one after the other are as through one buffer that was large enough from the start: the page
//   states, the guest's barriers and the readbacks go by guest address. But the open command buffer may use them through the old one: a
//   full barrier then. One joined hands on whether a copy was recorded into it there (Buffer::written_serial: uploads into it stay in
//   order in that command buffer); after one let go in it over the same bytes they stay in order whatever it was.
// - It costs the piece's size from the start, where the buffers in it come to most of that in time (89 to 92 % in three recorded launches),
//   and saves holding a growing buffer twice: over a walk 150 MiB less to 140 more. Not where the card is short: 256 MiB beside it must be
//   free, and the caches not come by it to where they let go of everything unused (m_critical_gc_memory).
// - The room a growing buffer gets stops at the piece's edge. A buffer reaching past it all the same (a request over two pieces) gets
//   its own memory, as without this.

#include "graphics/host_gpu/renderer/cache/bufferCache.h"

#include "graphics/host_gpu/graphicContext.h"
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
constexpr uint64_t Looked   = uint64_t {4} << 20u;   // of each join compared at 2, from its end (so the place is shown, not the order)

int64_t Mode() {
	static auto& mode = LiveSwitch::FindBase("buffer_pieces");
	return mode.load(std::memory_order_relaxed);
}

} // namespace

void BufferCache::PieceMapped(uint64_t vaddr, uint64_t size, uint64_t /*area*/, uint64_t /*area_size*/) {
	PieceUnmapped(vaddr, size); // (mapped anew over what was there)
	if (size >= Least && size <= Most) m_pieces[vaddr].size = size;
}

void BufferCache::PieceUnmapped(uint64_t vaddr, uint64_t size) {
	auto it = m_pieces.upper_bound(vaddr);
	if (it != m_pieces.begin() && std::prev(it)->first + std::prev(it)->second.size > vaddr) --it;
	while (it != m_pieces.end() && it->first < vaddr + size) it = m_pieces.erase(it);
}

std::pair<uint64_t, uint64_t> BufferCache::PieceEdges(uint64_t vaddr, uint64_t size) const {
	constexpr std::pair<uint64_t, uint64_t> none {0, UINT64_MAX};
	if (Mode() == 0) return none;
	auto it = m_pieces.upper_bound(vaddr);
	if (it == m_pieces.begin()) return none;
	--it;
	const auto& piece = it->second;
	return size > piece.size || vaddr - it->first > piece.size - size ? none : std::pair {it->first, it->first + piece.size};
}

std::shared_ptr<BufferMemory> BufferCache::PieceMemory(uint64_t begin, uint64_t size) {
	if (PieceEdges(begin, size).second == UINT64_MAX) return nullptr;
	const auto it    = std::prev(m_pieces.upper_bound(begin));
	auto&      piece = it->second;
	if (auto memory = piece.memory.lock()) return memory;
	if (size < std::max(Least, piece.size / 8)) return nullptr;
	const auto start = std::chrono::steady_clock::now();
	const auto takes = GraphicContext::VideoMemoryTaken(piece.size); // (for 120 MiB a block of 256, or these alone where blocks are 64)
	auto       memory =
	    m_retire_pressure || (m_graphics.CanReportMemoryUsage() && (m_graphics.GetVideoMemoryRoom() < takes + Headroom ||
	                                                                m_graphics.GetDeviceMemoryUsage() + takes > m_critical_gc_memory))
	              ? nullptr
	              : BufferMemory::Make(m_graphics, it->first, AllFlags | vk::BufferUsageFlagBits::eShaderDeviceAddress, piece.size);
	const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
	if (memory == nullptr) {
		LiveCounters::Add(LiveCounters::PieceRefused);
		return nullptr;
	}
	LiveCounters::Add(LiveCounters::PieceMemories);
	LiveCounters::Add(LiveCounters::PieceMemoryBytes, piece.size);
	LiveCounters::Add(LiveCounters::PieceMemoryUs, static_cast<uint64_t>(us));
	piece.memory = memory;
	if (static uint32_t lines = 0; lines++ < 200) { // (the GPU thread's)
		std::printf("Buffer pieces: one memory of %" PRIu64 " MiB for the game's at 0x%" PRIx64 ", made in %.2f ms with a buffer of %.1f MiB, unix_ms=%lld\n",
		            piece.size >> 20u, it->first, static_cast<double>(us) / 1000.0, static_cast<double>(size) / 1048576.0,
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
