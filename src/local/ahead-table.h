#ifndef EMULATOR_SRC_LOCAL_AHEAD_TABLE_H_
#define EMULATOR_SRC_LOCAL_AHEAD_TABLE_H_
// What a helper has copied out of the game's memory ahead of its first use (KYTY_HIDDEN_AHEAD, cache/hiddenAhead.h), by address, with a
// watch of its own on the pages copied.
//
// A piece is a range of guest memory and what was made of it. Its pages are watched before they are read, so that any write
// after the read is seen, and each page is then one of two things at its first use:
// - still watched: what was made holds the page's bytes. The one who takes the piece over goes on watching the page itself
//   (the memory tracker, the texture cache) before the watch here ends.
// - written since: the watch ended with the write and isn't renewed. The page is left to the one who takes it over as it is,
//   changed, and is copied then as it would have been without a helper.
// So a page the game rewrites costs one fault at most, and spoils nothing beside it.
//
// The watch is a third client of the page manager, beside the tracker and the texture cache, whose own marks stay as they are:
// - A write that faults: WriteFault, before the others are asked. A page nobody but this table watches would else stay
//   write-protected, and the write would fault on it for ever.
// - A write through the emulator's second view of the memory, which no protection stops: Written, after the bytes are there. (A
//   copy taken before them then finds its page marked; one taken after has them.) And before them too where another thread may take
//   the piece over meanwhile, or where the pages are made writable for a write to come.
// - Memory unmapped: Unmapped, once the pages no longer count as mapped (Watch asks that of pages of a piece the table has). Under
//   pages copied, the piece is over: other memory comes there. Elsewhere in it, nothing is lost: the game reserves a texture's
//   whole range and gives each larger level its memory as it streams it in, and the emulator clears those addresses first.
//
// Locks: the table's own mutex, and inside it the page manager's, never another: a write-back calls Written with a tracker region's
// held. Nothing here reads guest memory. The helper holds it for one protection change of at most PartBytes at a time, and asks for it once no
// mapping is being made or taken away (Settle), for which that change would wait with the lock in hand: some milliseconds, and the GPU thread
// behind it at its take-over.
#include <algorithm>
#include <atomic>
#include <compare>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

namespace Ahead {

inline constexpr uint64_t PageSize = 4096, GranuleSize = 16384, WatchBytes = 256 * 1024, PartBytes = 1024 * 1024; // (PartBytes: unwatched at a time)

// Ranges (address, size; in order of address) as whole 16 KiB granules, those that share one joined: the buffer cache gives a
// granule one buffer, so two runs in it would be in each other's way, and the second lost. (Two that only touch stay two.)
struct Span {
	uint64_t begin = 0, end = 0;
	auto     operator<=>(const Span&) const = default;
};
[[nodiscard]] std::vector<Span> Join(const std::vector<std::pair<uint64_t, uint64_t>>& ranges);

// The emulator's pages. (An interface: the tests have their own.)
struct Pages {
	virtual ~Pages()                                            = default;
	virtual bool Mapped(uint64_t address, uint64_t size)  = 0;
	virtual bool Alone(uint64_t address, uint64_t size)   = 0; // no byte of it shown at another address too: a write there meets no watch
	virtual void Settle(uint64_t /*address*/, uint64_t /*size*/) {} // returns once no mapping is being made or taken away: a protection change would wait for that
	virtual void Watch(uint64_t address, uint64_t size)   = 0; // one more watcher of writes to whole pages
	virtual void Unwatch(uint64_t address, uint64_t size) = 0; // ... one less
};

// Why a piece was given up, or never made.
enum class Why : uint8_t {
	Unwanted,  // nobody's any more
	Joined,    // part of a larger run now
	NotThere,  // its memory isn't there (yet)
	Shared,    // ... or shown at another address too
	Remapped,  // memory taken away under pages copied
	TooLate,   // its first use came before it was ready
	Different, // its first use wanted another thing there, or the GPU wrote it
	InTheWay,  // another piece lies there
	NoMemory,  // no video memory for it
	System,    // the driver gave it system memory
	Displaced, // nearer things needed its room
	Unread,    // its bytes couldn't be read
	Moved,     // the block of the card it lay in is emptied: made again elsewhere
	Count,
};

struct Piece {
	enum class State : uint8_t {
		Waiting, // the helper's: not begun, or its copy on the way
		Ready,   // the card holds the bytes its pages had when they were read
		Taking,  // between BeginTake and EndTake
		Taken,   // the caches have it (it has left the table)
		Gone,    // nobody will take it: the helper lets go what it made
	};
	uint64_t begin = 0, end = 0; // whole pages
	State    state = State::Waiting;
	Why      why   = Why::Unwanted; // (Gone)
	std::atomic<bool> taken {false};  // the caches have it, or had it (set by EndTake; any thread reads it)
	std::atomic<bool> early {false};  // ... before any use of it (set by the one who took it)
	std::atomic<bool> keep {true};    // the helper would have it kept there though nothing has used it yet
	// (KYTY_HIDDEN_AHEAD=2) Each 4 KiB page's bytes as they were copied, by their hash.
	std::vector<uint64_t> proof;

	virtual ~Piece() = default;
	[[nodiscard]] uint64_t Size() const { return end - begin; }
	[[nodiscard]] bool     Watched(uint64_t address) const { return Bit(m_watched, address); }
	[[nodiscard]] bool     WrittenSince(uint64_t address) const { return Bit(m_written, address); }
	[[nodiscard]] uint64_t WrittenPages() const;
	// f(address, size) for each run of pages still watched; written since.
	template <typename F>
	void ForEachWatched(F&& f) const { ForEach(m_watched, f); }
	template <typename F>
	void ForEachWritten(F&& f) const { ForEach(m_written, f); }

private:
	friend class Table;
	template <typename F>
	void ForEach(const std::vector<uint64_t>& bits, F& f) const {
		for (uint64_t at = begin; at < end;) {
			if (!Bit(bits, at)) {
				at += PageSize;
				continue;
			}
			const uint64_t from = at;
			while (at < end && Bit(bits, at)) at += PageSize;
			f(from, at - from);
		}
	}
	// Whether any page of [from, to), whole pages of it, was watched, or is still: copied, or about to be.
	[[nodiscard]] bool Touched(uint64_t from, uint64_t to) const;
	[[nodiscard]] bool Bit(const std::vector<uint64_t>& bits, uint64_t address) const {
		const uint64_t page = (address - begin) / PageSize;
		return page / 64 < bits.size() && (bits[page / 64] >> (page % 64) & 1u) != 0;
	}
	void Set(std::vector<uint64_t>& bits, uint64_t address, bool on);
	std::vector<uint64_t> m_watched, m_written;
	std::atomic<uint32_t> m_unmaps {0}; // how often memory went anywhere in its range (Watch)
	bool                  m_in = false; // in the table
};

class Table {
public:
	explicit Table(Pages& pages);
	~Table();
	Table(const Table&)            = delete;
	Table& operator=(const Table&) = delete;

	// --- The helper's ---
	// False: a piece is over some of it already, or it isn't a new one.
	bool Add(const std::shared_ptr<Piece>& piece);
	// The pages of [begin, end), at most WatchBytes of the piece's own, watched from now on. Read them only after a Yes. The other
	// answers change nothing: the piece is Gone; not all of it is mapped (NotThere); some of it is shown elsewhere too (Shared).
	enum class Watched : uint8_t { Yes, Gone, NotThere, Shared };
	[[nodiscard]] Watched Watch(Piece& piece, uint64_t begin, uint64_t end);
	// The copy is there. False: it is Gone meanwhile.
	bool SetReady(Piece& piece);
	// More of a Ready piece is to be copied: Waiting until it is Ready again. False: it is taken, or Gone.
	bool Refill(Piece& piece);
	void GiveUp(Piece& piece, Why why);
	// A piece nobody will take, out of the table and unwatched: what was made of it is the caller's to let go. Null: none.
	std::shared_ptr<Piece> TakeGone(bool& watched); // (watched: pages of it were still)
	[[nodiscard]] bool     AnyGone() const { return m_gone_count.load(std::memory_order_acquire) != 0; }

	// --- Any thread ---
	// A write fault at `address`. True: the table watched the page and doesn't any more.
	bool WriteFault(uint64_t address);
	// The emulator wrote [address, address + size) through its second view, or is about to make it writable.
	void Written(uint64_t address, uint64_t size) {
		if (MayHold(address, size)) WrittenSlow(address, size);
	}
	void Unmapped(uint64_t address, uint64_t size);

	// --- The one who takes (the GPU thread) ---
	// In two steps, since a cache's own marks must not be made with the table locked (a write-back holds the tracker's lock as it
	// calls Written):
	// 1. BeginTake: the piece that holds all of [address, address + size), and the runs of its pages still watched. The caller
	//    marks those clean and watches them itself.
	// 2. EndTake: the piece has left the table and its watch has ended. The caller marks every page written since (ForEachWritten:
	//    before BeginTake or after it) as changed, before anything reads what was made. Or CancelTake: the piece is Gone.
	// The watch goes on between the two, so no write is missed.
	// None: no piece is over any of it. NotReady: one is, and won't be needed any more (it is Gone). Busy: the table's lock wasn't
	// to be had soon; nothing was done.
	enum class Answer : uint8_t { None, NotReady, Busy, Refused, Taken };
	using Runs = std::vector<std::pair<uint64_t, uint64_t>>; // address, size
	Answer BeginTake(uint64_t address, uint64_t size, std::shared_ptr<Piece>& piece, Runs& watched);
	void   EndTake(Piece& piece);
	// Whether it is Ready, and none of its pages was written since: worth taking before its first use.
	[[nodiscard]] bool Untouched(const Piece& piece);
	void   CancelTake(Piece& piece);

	// Whether a piece may lie over any of it, without a lock: a bit a 16 KiB granule, set before its first page is watched.
	[[nodiscard]] bool MayHold(uint64_t address, uint64_t size) const {
		if (m_count.load(std::memory_order_relaxed) == 0 || size == 0) return false;
		const uint64_t first = address / GranuleSize, last = std::min((address + size - 1) / GranuleSize, Granules - 1);
		if (first > last) return false;
		// (A word a MiB.)
		for (uint64_t word = first / 64; word <= last / 64; ++word) {
			uint64_t mask = ~uint64_t {0};
			if (word == first / 64) mask &= ~uint64_t {0} << (first % 64);
			if (word == last / 64) mask &= ~uint64_t {0} >> (63 - last % 64);
			if ((m_granules[word].load(std::memory_order_acquire) & mask) != 0) return true;
		}
		return false;
	}

private:
	static constexpr uint64_t Granules = (uint64_t {1} << 40u) / GranuleSize;
	using Map                          = std::map<uint64_t, std::shared_ptr<Piece>>; // by `begin`, none over another

	static bool LockSoon(std::unique_lock<std::mutex>& lock);
	[[nodiscard]] std::unique_lock<std::mutex> Ask();
	void                                       StandBack() const; // (the helper: until nobody waits for the lock, 200 us at the most)
	Map::iterator FindHolding(uint64_t address, uint64_t size);
	Map::iterator FirstOver(uint64_t address);
	bool          GiveUpOver(uint64_t address, uint64_t size, Why why);
	void          WrittenSlow(uint64_t address, uint64_t size);
	// The piece's watched pages of [begin, end) let go: as written since, or not.
	void Unwatch(Piece& piece, uint64_t begin, uint64_t end, bool written);
	void Release(Piece& piece);
	void Drop(Piece& piece, Why why); // (Gone, and noted for TakeGone)
	void Mark(const Piece& piece, bool on);

	Pages&                 m_pages;
	std::mutex             m_mutex;
	Map                    m_pieces;
	std::vector<uint64_t>  m_gone; // (where the Gone ones begin)
	std::atomic<uint32_t>  m_count {0}, m_gone_count {0};
	std::atomic<uint32_t>  m_asking {0}; // threads that wait for the lock (Ask)
	struct Free {
		void operator()(void* memory) const { std::free(memory); }
	};
	// (8 MiB of address space, zeroed by the system as its pages are touched: some 8 KiB for each GiB of the game's memory.)
	std::unique_ptr<std::atomic<uint64_t>[], Free> m_granules;
	std::unique_ptr<std::map<uint64_t, uint32_t>>  m_shared; // granules two pieces lie in, and how many
};

} // namespace Ahead

#endif // EMULATOR_SRC_LOCAL_AHEAD_TABLE_H_
