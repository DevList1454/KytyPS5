#include "ahead-table.h"

#include <algorithm>
#include <bit>
#include <chrono>
#include <thread>

#if defined(_M_X64) || defined(__x86_64__)
#include <immintrin.h>
#endif

namespace Ahead {

std::vector<Span> Join(const std::vector<std::pair<uint64_t, uint64_t>>& ranges) {
	std::vector<Span> spans;
	for (const auto& [address, size]: ranges) {
		const uint64_t begin = address & ~(GranuleSize - 1), end = (address + size + GranuleSize - 1) & ~(GranuleSize - 1);
		if (!spans.empty() && begin < spans.back().end) spans.back().end = std::max(spans.back().end, end);
		else spans.push_back({begin, end});
	}
	return spans;
}

void Piece::Set(std::vector<uint64_t>& bits, uint64_t address, bool on) {
	const uint64_t page = (address - begin) / PageSize;
	if (page / 64 >= bits.size()) {
		if (!on) return;
		bits.resize((Size() / PageSize + 63) / 64);
	}
	if (on) bits[page / 64] |= uint64_t {1} << (page % 64);
	else bits[page / 64] &= ~(uint64_t {1} << (page % 64));
}

bool Piece::Touched(uint64_t from, uint64_t to) const {
	from = std::max(from, begin), to = std::min(to, end);
	if (from >= to) return false;
	const uint64_t first = (from - begin) / PageSize, last = (to - 1 - begin) / PageSize;
	for (const auto* bits: {&m_watched, &m_written})
		for (uint64_t word = first / 64; word <= last / 64 && word < bits->size(); ++word) {
			uint64_t mask = ~uint64_t {0};
			if (word == first / 64) mask &= ~uint64_t {0} << (first % 64);
			if (word == last / 64) mask &= ~uint64_t {0} >> (63 - last % 64);
			if (((*bits)[word] & mask) != 0) return true;
		}
	return false;
}

uint64_t Piece::WrittenPages() const {
	uint64_t pages = 0;
	for (const auto bits: m_written) pages += static_cast<uint64_t>(std::popcount(bits));
	return pages;
}

Table::Table(Pages& pages)
    : m_pages(pages), m_granules(static_cast<std::atomic<uint64_t>*>(std::calloc(Granules / 64, sizeof(std::atomic<uint64_t>)))),
      m_shared(std::make_unique<std::map<uint64_t, uint32_t>>()) {}

Table::~Table() {
	const std::lock_guard lock(m_mutex);
	for (auto& [begin, piece]: m_pieces) Release(*piece);
	m_pieces.clear();
}

// A granule's bit is set while any piece lies in it (two can: their ends share one).
void Table::Mark(const Piece& piece, bool on) {
	for (uint64_t granule = piece.begin / GranuleSize; granule <= (piece.end - 1) / GranuleSize; ++granule) {
		auto&          word = m_granules[granule / 64];
		const uint64_t bit  = uint64_t {1} << (granule % 64);
		if (on) {
			if ((word.fetch_or(bit, std::memory_order_acq_rel) & bit) != 0) ++(*m_shared)[granule];
		} else if (const auto shared = m_shared->find(granule); shared != m_shared->end()) {
			if (--shared->second == 0) m_shared->erase(shared);
		} else {
			word.fetch_and(~bit, std::memory_order_acq_rel);
		}
	}
	m_count.fetch_add(on ? 1u : ~0u, std::memory_order_acq_rel);
}

// The first piece that ends after `address`.
Table::Map::iterator Table::FirstOver(uint64_t address) {
	auto at = m_pieces.upper_bound(address);
	if (at != m_pieces.begin() && std::prev(at)->second->end > address) --at;
	return at;
}

Table::Map::iterator Table::FindHolding(uint64_t address, uint64_t size) {
	const auto at = FirstOver(address);
	return at != m_pieces.end() && at->second->begin <= address && address + size <= at->second->end ? at : m_pieces.end();
}

// The pieces that lie over some of a range no piece holds whole: what is made for it now would be in their way.
bool Table::GiveUpOver(uint64_t address, uint64_t size, Why why) {
	bool any = false;
	for (auto at = FirstOver(address); at != m_pieces.end() && at->first < address + size; ++at) {
		Drop(*at->second, why);
		any = true;
	}
	return any;
}

// (The helper holds the lock for a protection change, some 4 to 10 us for WatchBytes, at the priority of the game's threads. Past that it
// isn't running: whoever asks for something made ahead does without. Said to be asking meanwhile, as in Ask: between two parts of a large
// thing let go the helper has the lock again at once.)
bool Table::LockSoon(std::unique_lock<std::mutex>& lock) {
	if (lock.try_lock()) return true;
	m_asking.fetch_add(1, std::memory_order_acq_rel);
	const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(30);
	while (!lock.owns_lock() && std::chrono::steady_clock::now() < until) {
		for (int spin = 0; spin < 16; ++spin) {
#if defined(_M_X64) || defined(__x86_64__)
			_mm_pause();
#endif
		}
		(void)lock.try_lock();
	}
	m_asking.fetch_sub(1, std::memory_order_acq_rel);
	return lock.owns_lock();
}

bool Table::Add(const std::shared_ptr<Piece>& piece) {
	const std::lock_guard lock(m_mutex);
	const auto            at = FirstOver(piece->begin);
	if (piece->state != Piece::State::Waiting || piece->m_in || (at != m_pieces.end() && at->first < piece->end)) return false;
	Mark(*piece, true);
	piece->m_in = true;
	m_pieces.emplace(piece->begin, piece);
	return true;
}

Table::Watched Table::Watch(Piece& piece, uint64_t begin, uint64_t end) {
	// (Asked without the table's lock: it takes the lock of the mapped ranges, which a thread that wants to change them keeps others
	// from, while it waits for one that holds it and wants a tracker region another holds as it calls Written. An unmap after the
	// answer finds the piece, which is in the table since Add: the count has moved by the second look, and it is asked again; or the
	// pages are watched by then, and the piece is over.)
	for (;;) {
		const uint32_t unmaps = piece.m_unmaps.load(std::memory_order_acquire);
		const bool     there = m_pages.Mapped(begin, end - begin), alone = there && m_pages.Alone(begin, end - begin);
		if (alone) m_pages.Settle(begin, end - begin);
		const std::lock_guard lock(m_mutex);
		if (piece.state == Piece::State::Gone) return Watched::Gone;
		if (piece.m_unmaps.load(std::memory_order_relaxed) != unmaps) continue;
		if (!alone) return there ? Watched::Shared : Watched::NotThere;
		m_pages.Watch(begin, end - begin);
		for (uint64_t at = begin; at < end; at += PageSize) piece.Set(piece.m_watched, at, true);
		return Watched::Yes;
	}
}

bool Table::SetReady(Piece& piece) {
	const std::lock_guard lock(m_mutex);
	if (piece.state != Piece::State::Waiting) return false;
	piece.state = Piece::State::Ready;
	return true;
}

bool Table::Refill(Piece& piece) {
	const std::lock_guard lock(m_mutex);
	if (piece.state != Piece::State::Waiting && piece.state != Piece::State::Ready) return false;
	piece.state = Piece::State::Waiting;
	return true;
}

void Table::GiveUp(Piece& piece, Why why) {
	const std::lock_guard lock(m_mutex);
	Drop(piece, why);
}

void Table::Drop(Piece& piece, Why why) {
	if (piece.state == Piece::State::Gone || piece.state == Piece::State::Taking || piece.state == Piece::State::Taken) return;
	piece.state = Piece::State::Gone;
	piece.why   = why;
	if (!piece.m_in) return;
	m_gone.push_back(piece.begin);
	m_gone_count.fetch_add(1, std::memory_order_acq_rel);
}

// The lock for any other thread than the helper: it says that it waits, or the helper, which takes the lock again at once for its next part, would
// have it back before the one that waits is awake.
std::unique_lock<std::mutex> Table::Ask() {
	std::unique_lock lock(m_mutex, std::try_to_lock);
	if (!lock.owns_lock()) {
		m_asking.fetch_add(1, std::memory_order_acq_rel);
		lock.lock();
		m_asking.fetch_sub(1, std::memory_order_acq_rel);
	}
	return lock;
}
void Table::StandBack() const {
	for (const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(200); m_asking.load(std::memory_order_acquire) != 0 && std::chrono::steady_clock::now() < until;)
		std::this_thread::yield();
}

// (Its watch ends a part at a time, the lock let go between two: whoever wants it meanwhile waits for one part, not for a texture of 64 MiB. The
// piece stays in the table until then, Gone: a write or an unmap there finds it as ever, and nobody takes it.)
std::shared_ptr<Piece> Table::TakeGone(bool& watched) {
	watched = false;
	std::shared_ptr<Piece> piece;
	{
		const std::lock_guard lock(m_mutex);
		if (m_gone.empty()) return nullptr;
		piece = m_pieces.find(m_gone.back())->second; // (a Gone piece leaves the table here alone)
		m_gone.pop_back();
	}
	for (uint64_t at = piece->begin, to = 0; at < piece->end; at = to) {
		to = std::min(piece->end, at + PartBytes);
		m_pages.Settle(at, to - at);
		StandBack();
		const std::lock_guard lock(m_mutex);
		for (uint64_t page = at; page < to && !watched; page += PageSize) watched = piece->Watched(page);
		Unwatch(*piece, at, to, false);
	}
	const std::lock_guard lock(m_mutex);
	Mark(*piece, false);
	piece->m_in = false;
	m_pieces.erase(piece->begin);
	m_gone_count.fetch_sub(1, std::memory_order_acq_rel);
	return piece;
}

Table::Answer Table::BeginTake(uint64_t address, uint64_t size, std::shared_ptr<Piece>& piece, Runs& watched) {
	if (!MayHold(address, size)) return Answer::None;
	std::unique_lock lock(m_mutex, std::defer_lock);
	if (!LockSoon(lock)) return Answer::Busy;
	const auto found = FindHolding(address, size);
	if (found == m_pieces.end()) return GiveUpOver(address, size, Why::TooLate) ? Answer::NotReady : Answer::None;
	if (found->second->state != Piece::State::Ready) {
		Drop(*found->second, Why::TooLate);
		return Answer::NotReady;
	}
	piece        = found->second;
	piece->state = Piece::State::Taking;
	watched.clear();
	piece->ForEachWatched([&](uint64_t at, uint64_t bytes) { watched.emplace_back(at, bytes); });
	return Answer::Taken;
}

void Table::EndTake(Piece& piece) {
	const auto lock = Ask();
	Release(piece);
	piece.state = Piece::State::Taken;
	piece.m_in  = false;
	piece.taken.store(true, std::memory_order_release);
	m_pieces.erase(piece.begin); // (the caller holds the piece)
}

bool Table::Untouched(const Piece& piece) {
	const auto lock = Ask();
	return piece.state == Piece::State::Ready && piece.WrittenPages() == 0;
}

void Table::CancelTake(Piece& piece) {
	const auto lock = Ask();
	piece.state = Piece::State::Ready;
	Drop(piece, Why::Different);
}

void Table::Unwatch(Piece& piece, uint64_t begin, uint64_t end, bool written) {
	begin = std::max(begin, piece.begin), end = std::min(end, piece.end);
	for (uint64_t at = begin; at < end;) {
		if (!piece.Watched(at)) {
			at += PageSize;
			continue;
		}
		const uint64_t from = at;
		for (; at < end && piece.Watched(at); at += PageSize) {
			piece.Set(piece.m_watched, at, false);
			if (written) piece.Set(piece.m_written, at, true);
		}
		m_pages.Unwatch(from, at - from);
	}
}

void Table::Release(Piece& piece) {
	Unwatch(piece, piece.begin, piece.end, false);
	Mark(piece, false);
}

bool Table::WriteFault(uint64_t address) {
	if (!MayHold(address, 1)) return false;
	const auto lock = Ask();
	const auto at   = FindHolding(address, 1);
	if (at == m_pieces.end()) return false;
	auto&          piece = *at->second;
	const uint64_t page  = address & ~(PageSize - 1);
	if (!piece.Watched(page)) return false;
	// (Two pages in a row: a stream of writes. The next 64 KiB go with it, not a fault each.)
	const bool stream = page > piece.begin && piece.WrittenSince(page - PageSize);
	Unwatch(piece, page, page + (stream ? 16 * PageSize : PageSize), true);
	return true;
}

void Table::WrittenSlow(uint64_t address, uint64_t size) {
	const uint64_t begin = address & ~(PageSize - 1), end = (address + size + PageSize - 1) & ~(PageSize - 1);
	const auto     lock  = Ask();
	for (auto at = FirstOver(begin); at != m_pieces.end() && at->first < end; ++at) Unwatch(*at->second, begin, end, true);
}

void Table::Unmapped(uint64_t address, uint64_t size) {
	if (!MayHold(address, size)) return;
	const auto lock = Ask();
	for (auto at = FirstOver(address); at != m_pieces.end() && at->first < address + size; ++at) {
		auto& piece = *at->second;
		piece.m_unmaps.fetch_add(1, std::memory_order_release);
		if (!piece.Touched(address, address + size)) continue; // (a part not copied: a level still to come, whose memory comes now)
		Drop(piece, Why::Remapped);
		Unwatch(piece, address & ~(PageSize - 1), (address + size + PageSize - 1) & ~(PageSize - 1), false); // (the watch of what goes ends here, with the mapping; the rest is the helper's: TakeGone)
	}
}

} // namespace Ahead
