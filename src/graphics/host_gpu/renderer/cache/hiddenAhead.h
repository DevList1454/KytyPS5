#ifndef EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_HIDDENAHEAD_H_
#define EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_HIDDENAHEAD_H_
// KYTY_HIDDEN_AHEAD (live hidden_ahead; 0 without the weave): scenery the game holds in memory without showing it gets its
// buffers, its textures and its shaders' plans before the frame that shows it, drawing nothing.
//
// Why. Demon's Souls keeps what lies behind the next line in memory, hidden, and switches it on in one frame: a hall (m02_01) of
// some 1,100 buffers and 106 textures the emulator had never met, made, copied and write-protected there, 47 ms where a frame
// takes 9. The game's own lists name them (src/local/section-lists.h) from the moment a zone is entered.
//
// One helper thread reads the lists and makes what they name, near things first:
// - what the player would see from here by the game's own rule for size, asked again each second as they walk;
// - buffers: the ranges that share a 16 KiB page as one run (the buffer cache gives such a page one buffer);
// - each run's pages watched before they are read (src/local/ahead-table.h), its bytes copied over the card's copy engine in
//   batches of some 256 KB. The graphics queue does nothing for it.
// - then the textures: those of one layer in a block-compressed format and the 64 KB standard tiling (104 of that hall's 106),
//   their tiling undone here, a 64 KB block at a time (src/local/ahead-untile.h: the copy engine has no shaders). Only the
//   levels the game has streamed in, whose bytes come first in its memory; each further one as it comes in, while the
//   scenery stays hidden. The game gives a hidden texture memory for those levels alone (449 of the 500 round that hall), so the
//   memory is asked after part by part, never of the whole texture. One that can't be made now is asked for again, every half second.
//   Their images belong to both queues (made so, concurrent: nothing to hand over at the first use).
// - then what its shaders need (KYTY_PLAN_AHEAD, pipeline/shaderAhead.h): the technique sets of what would be seen name them, for
//   the passes that draw scenery. A plan in memory now may be swept out before its draw: the shader cache's count of such news
//   (PipelineCache::AheadNews) says when the names are worth asking for again, at most every 10 s, so that at rest its lock isn't taken.
// What is finished waits in a table of its own. No cache knows of it, so a frame that uses none of it pays nothing. The first
// draw that would have made a buffer (BufferCache::NewBuffer) takes the finished one: registered, its watch handed to the
// memory tracker, pages the game wrote since left CPU-dirty for that draw's own upload. So does the first lookup that would
// have made a texture's image (TextureCache::MakeImage), the levels not copied and the pages written since left dirty.
//
// Held at the game's frame limit (the emulated display's: 60 a second, or what is set, or a part of it, as with frames held at 30), the GPU thread waits for the game some of each
// frame, and takes finished things over in those waits, 5 us at a time (TakeHeld): their first use then finds them in the caches. Only
// while the last second had as many flips as that, less one; else a thing waits in the table for its first use, and the thread does
// nothing for it before.
//
// Whatever is in doubt is made as it would have been: a run not ready, one a registered buffer reaches into, GPU-written bytes,
// a page mapped twice, a texture of another shape at that address. Textures are left alone where a T# isn't held whole (a card
// that leaves their largest levels out, or holds a texture from its T#'s first level).
//
// Checks and tests. Value 2: every buffer and image is read back over the copy engine once it is filled and compared with what was
// staged, and at its take-over the game's memory with what was copied, page by page (hidden_ahead_mismatch must read 0;
// KYTY_HIDDEN_AHEAD_FAULT=1|2 plants a wrong byte in every 50th copy, or takes pages written since for clean: both must be caught).
// Value 3, for a test of the frame rate: what is made is let go and made again without end.
//
// Which processor time. The helper runs off the GPU thread's core, and only while the weave's workers have no parcel to make
// (Weave::WorkLeft), which it asks between two pieces of a batch and as it reads. (A look at
// the lists goes on beside them all the same, 40 us in five milliseconds.) At the priority of the game's threads: nearly all
// it does holds something others wait for, a lock, or (as it copies a thing's bytes) the slot of a reader of the memory's second view,
// which keeps every writer of it waiting, the GPU thread's too. Below it, on a PC whose processors are busy, it would be put aside holding
// that for some 15 ms. The lists it reads in a way nobody waits for (ReadLists). So at rest, when it looks at them and does nothing else, it
// holds nothing at all. Its processor it gives up every 7 us or so of such a look (HiddenAhead::Turn), for whoever is ready for it: on a PC with
// none to spare a thread whose turn it takes waits that long, not for a whole look. (A lower priority instead would leave it without a
// processor there for seconds, and so would giving it up as it reads what is new: nothing would be ready.)
// How many protections. Each changes the page tables of a process whose other threads run (the game's and the emulator's own are some
// 900 a frame at the Inner Ward). While the game runs below its limit the helper makes, or ends, at most three a frame (Pace): a
// zone's 2,300 buffers take some 10 s then, the nearest first. Held at the limit, where frames have time to spare, it is 24 (2,880 a
// second at the most), and without a cap while nothing is shown (a level loading).
//
// What it can't help: a section the game loads to show at once. The game fills its lists as it creates it, in the last 40 ms before
// its first draw (38 before, one of its 25 technique sets was there), and hides it for no frame: it is met as shown, and left alone.
// Which video memory. An image is made at its full size, though the game has loaded its small levels alone: the 500 round that hall
// take 1.7 GB for 230 MB of bytes, the nearest 270 of them, with nearly all it needs, 0.95. So the nearest first, and at most 2 GiB
// that nobody has drawn: once that is full a nearer one takes the place of the farthest. And only while what is in use stays 1 GiB
// (1.5 where small things have blocks of their own, below) under the line where the caches' collectors begin to take things, whose work is the GPU thread's: a hall's frame alone can ask for half
// of that. A 16 GB card leaves about 4 GiB under the line there in play. Within 768 MiB of it the farthest go again, before a collector
// starts; past it all goes, the images first, 24 protections a frame (those of two at most).
// What finds a place in the room between the things in the card's small blocks takes nothing of the card (KYTY_HOLES_FIRST, vma.cpp):
// textures of 16 MiB and less are made there first, past the line too (KYTY_HOLES_PAST), where only what has memory of its own goes. Where the
// nearest finds none, a smaller one may. But that room is what the textures drawn next need, or each fetches a block for good: from 1.5 GiB
// under the line on the more of it is left the closer the line is (RoomKept): the dead textures kept for reuse go for that, then what is
// farthest away; no image gets memory of its own any more.
// A buffer, small beside them, needs 256 MiB under the line (512 once it was short); without those one of 2 MiB and less goes into such
// room too, and the textures don't wait for the others. Where a T# isn't held whole (12 GB cards and less) buffers alone are made, as long as they fit under the same line.
#include "ahead-table.h"
#include "common/slotVector.h"
#include "section-lists.h"

#include "graphics/guest_gpu/tile.h"
#include "graphics/host_gpu/graphicContext.h"
#include "graphics/host_gpu/renderer/image/imageInfo.h"
#include "graphics/host_gpu/renderer/pipeline/shaderAhead.h"
#include "graphics/host_gpu/vulkanCommon.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <unordered_map>
#include <vector>
#include <vk_mem_alloc.h>

namespace Libs::Graphics {

class Buffer;
class BufferCache;
class CommandScheduler;
class GpuResourceManager;
class PageManager;
class PipelineCache;

// A texture's T# as its image would be made at a sampled use (descriptors.cpp, ResolveTextureUncached), and the first level it lets
// shaders read; false where that image isn't one the helper makes (above).
[[nodiscard]] bool AheadTextureInfo(const GraphicContext& graphics, const std::array<uint32_t, 8>& descriptor, ImageInfo& info,
                                    TileSurfaceLayout& surface, uint32_t& first_level);

class HiddenAhead final: private Ahead::Pages {
public:
	using Clock = std::chrono::steady_clock;

	// A buffer over a run of the game's memory, made and filled by the helper.
	struct Run final: Ahead::Piece {
		VkBuffer              buffer     = VK_NULL_HANDLE;
		VmaAllocation         allocation = nullptr;
		VkDeviceAddress       address    = 0;
		uint64_t              copied     = 0; // its bytes on the card so far
		uint64_t              changes    = 0; // how often mappings had changed before its memory was last asked after
		std::vector<uint32_t> owners;         // the packages that name it (their serials)
		bool                  in_hole = false; // (as a texture's: letting it go gives the card nothing back)
		VkDeviceMemory        lies_in = VK_NULL_HANDLE; // (... the block's memory)
	};

	// A texture's image over the whole of its memory, filled from the smallest levels on (their bytes come first). Between two
	// batches it is Ready with what it has.
	struct Texture final: Ahead::Piece {
		std::array<uint32_t, 8> descriptor {}; // the game's T#, as it was read last
		ImageInfo               info;
		TileSurfaceLayout       surface;
		VulkanImage             image;
		uint64_t                object = 0; // the game's
		uint64_t                copied = 0; // its bytes on the card so far (whole 64 KB blocks)
		uint64_t                wanted = 0; // ... and to be: up to the largest level streamed in
		bool                    queued = false, begun = false; // (the helper's: in its queue; its image made)
		bool                    in_hole = false; // (its image lies in room the card's blocks had: letting it go gives the card nothing back)
		VkDeviceMemory          lies_in = VK_NULL_HANDLE; // (... the block's memory)
		float                   distance = 0.0f;               // (the nearest package's that names it, at the last choice)
		std::vector<uint32_t>   owners;
		std::atomic<uint64_t>   slot {0}; // (taken: its image's in the texture cache, as SlotOf has it)
		uint32_t                unread = 0; // looks in a row that couldn't read its object
		uint64_t                shared = 0; // (a further level's memory is shown elsewhere too: how often mappings had changed then)
		[[nodiscard]] uint64_t LevelEnd(uint32_t level) const { return surface.mips[level].offset + surface.mips[level].size; }
		// The levels that are on the card whole: the first bytes of it.
		[[nodiscard]] uint64_t Whole() const;
	};

	HiddenAhead(GraphicContext& graphics, CommandScheduler& scheduler, PageManager& pages, GpuResourceManager& resources);
	// (Never destroyed: a game thread may still ask it about a write while the caches go. Stop leaves it empty.)

	// Where the weave is meant to run, or the switch's variable asks for it: the helper started.
	void Start();
	// The helper joined and all it made let go, before the caches and the page manager go.
	void Stop();
	// The process is to end without that (the window's close): the helper leaves the driver and does nothing more. All stays as it is, for the
	// other threads still run.
	void End();
	// The cache its shaders' names go to, which outlives this one's helper.
	void UsePipelines(PipelineCache& pipelines) { m_pipelines.store(&pipelines, std::memory_order_release); }

	// The one that runs, for any thread's writes; null while nothing is made ahead.
	[[nodiscard]] static HiddenAhead* Active() noexcept { return s_active.load(std::memory_order_acquire); }
	// The emulator wrote guest memory through its second view, or makes it writable: see Ahead::Table::Written.
	static void NoteWrite(uint64_t address, uint64_t size) {
		if (auto* ahead = Active(); ahead != nullptr) [[unlikely]] {
			ahead->m_buffers.Written(address, size);
			ahead->m_images.Written(address, size);
		}
	}
	// Whether something made ahead may lie over it, without a lock (Ahead::Table::MayHold).
	[[nodiscard]] static bool MayHold(uint64_t address, uint64_t size) {
		const auto* ahead = Active();
		return ahead != nullptr && (ahead->m_buffers.MayHold(address, size) || ahead->m_images.MayHold(address, size));
	}
	// A write fault: true when a watch here ended with it.
	[[nodiscard]] bool WriteFault(uint64_t address);
	void               Unmapped(uint64_t address, uint64_t size);
	// (KYTY_MOVE_TEXTURES, the GPU thread) What is made here and lies in that memory of the card is to go, to be made again elsewhere, and nothing new
	// goes there; null: no such memory any more.
	void               Leave(VkDeviceMemory memory) noexcept { m_leave.store(memory, std::memory_order_release); }
	// ... A cache's thing is another one there now: one taken over in a wait and not used yet is kept from going stale as that.
	void               NoteMoved(bool image, Common::SlotId from, Common::SlotId to);

	// --- The GPU thread, in its waits for the game (GuestGpu::ThreadRun) ---
	// Whether something is to be taken over, and the game is held at its limit.
	[[nodiscard]] static bool HeldReady() {
		const auto* const ahead = Active();
		return ahead != nullptr && ahead->HeldWork();
	}
	void TakeHeld();
	// ... and once a flip, before the caches' collectors: what was taken over so, and nobody has drawn yet, kept from going stale.
	void TouchKept();

	[[nodiscard]] Ahead::Table& Buffers() { return m_buffers; }
	[[nodiscard]] Ahead::Table& Images() { return m_images; }
	[[nodiscard]] static bool   SameTexture(const ImageInfo& a, const ImageInfo& b);
	// (Instrument; the GPU thread) A sampled image it makes itself: told by the helper, with the reason, for a frame with several.
	void                        NoteMissed(uint64_t address, uint64_t size);
	// (Value 2, the one who takes) Whether the game's memory still holds what was copied of [address, address + size), whole pages.
	[[nodiscard]] static bool   Proven(const Ahead::Piece& piece, uint64_t address, uint64_t size);
	static void                 NoteMismatch(const char* what, uint64_t address, uint64_t size);
	[[nodiscard]] int64_t       Mode() const { return m_switch->load(std::memory_order_relaxed); }
	[[nodiscard]] static int    Fault(); // (KYTY_HIDDEN_AHEAD_FAULT)
	// An image's slot in one word (0: none).
	[[nodiscard]] static uint64_t       SlotOf(Common::SlotId id) { return id ? uint64_t {id.generation} << 32u | id.index : 0; }
	[[nodiscard]] static Common::SlotId IdOf(uint64_t slot) {
		return slot != 0 ? Common::SlotId {static_cast<uint32_t>(slot), static_cast<uint32_t>(slot >> 32u)} : Common::SlotId {};
	}
	// The copy engine's timeline and the value it has reached: what waits on it sees every finished run's bytes.
	[[nodiscard]] VkSemaphore Timeline() const { return m_semaphore; }
	[[nodiscard]] uint64_t    Reached() const { return m_reached.load(std::memory_order_acquire); }

private:
	// The lists' words, without a fault served and without anything another thread could wait for: through the game's own view, else the
	// second one by its table of offsets.
	struct Backing final: SectionLists::Memory {
		explicit Backing(HiddenAhead& ahead): owner(ahead) {}
		bool         Read(uint64_t address, void* data, uint64_t size) override;
		HiddenAhead& owner;
		uint32_t     reads = 0; // since the workers were asked after
	};
	// A package that is hidden, or was: what its lists hold, once they read the same twice.
	struct Entry {
		SectionLists::Package             package;
		SectionLists::Contents            contents;
		uint32_t                          serial = 0;
		uint64_t                          met    = 0;     // the look that found it last
		uint32_t                          partless = 0;   // looks in a row that found no lists in it
		bool                              sure   = false; // read the same twice
		Clock::time_point                 read {}, shown {}; // (`shown`: when it left the hidden state; 0: it hasn't)
		std::set<SectionLists::Range>     asked;          // the ranges runs were made of
		std::set<uint64_t>                asked_textures; // ... and the textures' objects
		std::set<uint64_t>                again;          // those of them that couldn't be made, asked for again (AskAgain)
		std::map<uint64_t, uint8_t>       asked_sets;     // ... and the technique sets, with their passes
		uint32_t                          unread = 0;     // choices that met a shader of theirs which couldn't be read
		std::vector<ShaderAhead::Name>    names;          // their shaders
		float                             distance = 0.0f; // its nearest thing's, at the last choice
	};
	struct Slice { // of a run, on its way in the batch
		std::shared_ptr<Run> run;
		uint64_t             offset = 0, size = 0, staged = 0;
	};
	struct ImageSlice { // a copy into a texture's image
		VkImage           image = VK_NULL_HANDLE;
		VkBufferImageCopy copy {};
	};

	struct Offer { // a finished thing, all of it
		std::shared_ptr<Ahead::Piece> piece;
		bool                          image = false;
	};
	struct Kept { // one taken over in a wait and not used yet, by its slot in its cache
		Offer          offer;
		Common::SlotId id;
	};

	[[nodiscard]] bool HeldWork() const;
	[[nodiscard]] static uint64_t Limit();
	[[nodiscard]] static uint64_t LimitShare(); // the protections a frame there
	[[nodiscard]] static bool AtLimit(uint64_t flips); // the game is held there
	void               Offers(std::shared_ptr<Ahead::Piece> piece, bool image);
	bool               TakeOne();
	void               FindLost();
	[[nodiscard]] bool PassedOverLeft();
	void               TellMissed();
	void               Unask(const Ahead::Span& span);
	void               Miss(const Ahead::Span& span, uint64_t changes);
	[[nodiscard]] static bool Flipping(); // a flip in the last 50 ms: something is shown
	[[nodiscard]] bool StillFull();
	void               Unask(uint64_t object);

	// Ahead::Pages
	bool Mapped(uint64_t address, uint64_t size) override;
	bool Alone(uint64_t address, uint64_t size) override;
	void Settle(uint64_t address, uint64_t size) override;
	void Watch(uint64_t address, uint64_t size) override;
	void Unwatch(uint64_t address, uint64_t size) override;

	void Main();
	[[nodiscard]] bool Quiet(); // waits until the workers have nothing to do, some milliseconds at the most; false: they still have, or stopping
	void               Turn();  // the processor given up, if this look has had it for 7 us
	void               Look(Clock::time_point now);
	void               Forget(std::map<uint64_t, Entry>::iterator entry);
	void               ForgetAll();
	void               ForgetThings(); // ... but the lists, and what the shaders need
	void               Choose(Clock::time_point now, bool sure); // (`sure`: a package's lists read the same twice just now)
	void               AddRuns(Entry& entry, const std::vector<SectionLists::Range>& ranges);
	void               AddTextures(Entry& entry, const std::vector<uint64_t>& objects);
	[[nodiscard]] Common::SlotId Held(uint64_t address);
	[[nodiscard]] bool Stands(uint64_t slot) const;
	void               AddNames(Entry& entry, const std::vector<SectionLists::Choice::Use>& sets);
	bool               Shaders(Clock::time_point now); // a few names asked for, or a job done; false: nothing to do
	void               ForgetShaders();
	void               FollowLevels();              // the textures whose further levels came in meanwhile
	void               AskAgain(Clock::time_point now);
	[[nodiscard]] bool Due(uint64_t object, Clock::time_point now); // (one of those: by what is known of it, without a lock or the heap)
	[[nodiscard]] bool Hidden(const std::vector<uint32_t>& owners) const; // whether any of these packages is still
	void               Refuse(uint64_t object);   // a texture not made, or given up: asked for again later
	void               Tell(bool image, Ahead::Why why); // (for the log: one not made, or given up)
	bool               Make(Clock::time_point now); // one batch; false: nothing to do
	void               StageRuns(Clock::time_point now);
	void               StageTextures(Clock::time_point now);
	// ... whose part comes next; null: none, or no room. `room`: for one without an image, whether the card has it (else only a hole will do).
	[[nodiscard]] std::shared_ptr<Texture> NextTexture(Clock::time_point now, bool& room);
	void               Rank();                                      // the textures' distances, and the queue in their order
	void               GiveBack(uint64_t bytes, float beyond, bool caches); // the farthest images nobody has drawn, farther than that
	[[nodiscard]] uint64_t Undrawn();                               // the bytes of images made and not drawn yet
	[[nodiscard]] uint64_t Line() const;                            // the video memory in use from which a collector works
	[[nodiscard]] bool Begin(Run& run);             // its buffer, if it has none; false: none for now
	[[nodiscard]] bool MakeBuffer(Run& run, bool in_hole); // ... in memory of the helper's own, or in room the card's blocks have
	void               Unmake(Run& run);
	[[nodiscard]] bool SmallRunFirst(Clock::time_point now); // (no room by the card's figure) one that a hole may take comes to the front
	[[nodiscard]] bool Begin(Texture& texture);     // its image
	[[nodiscard]] bool BeginInHole(Texture& texture, Clock::time_point now); // ... in room the card's blocks have; false: none found
	static void        Made(Texture& texture, const vk::ImageCreateInfo& create, VkImage image, VmaAllocation memory);
	[[nodiscard]] bool Within(const vk::ImageCreateInfo& create, uint64_t size) const; // the limits of such images
	[[nodiscard]] bool WorthAHole(uint64_t size, Clock::time_point now); // whether to look for one so large now
	[[nodiscard]] bool RoomInHoles(uint64_t size, Clock::time_point now); // ... whether that leaves enough for what is drawn
	[[nodiscard]] uint64_t RoomKept() const;                             // that much
	[[nodiscard]] bool HolesPast() const;                                // ... past the line too (KYTY_HOLES_PAST)
	[[nodiscard]] uint64_t SmallRoom(Clock::time_point now);             // the room in the small blocks, as of a moment ago
	void               KeepRoom(Clock::time_point now);                  // dead textures dropped, and the farthest images given back, for that
	void               GiveFarthest(uint64_t bytes, bool any, Clock::time_point now);
	[[nodiscard]] uint64_t UndrawnMost() const;                          // the bytes of images made and not drawn, at most
	[[nodiscard]] uint64_t OwnLeft() const;                              // what an image with memory of its own leaves under the line
	void               GiveBackOwn();                                    // (past the line) all that has memory of its own
	void               LeaveMemory();                                    // (Leave: what lies there and nobody has taken over)
	std::atomic<VkDeviceMemory> m_leave {VK_NULL_HANDLE};
	uint64_t                    m_leaving = 0; // what was on its way there as that room was read (GraphicContext::leaving)
	uint64_t                    m_moved_room = 0; // (bytes of the images let go for that and not made again yet)
	[[nodiscard]] bool Stuck();                                          // nothing that waits can have a place now
	void               LetGo(bool all); // (`all`: at once, not at the frames' pace)
	[[nodiscard]] bool Pace(); // a protection may be made, or ended, now
	void               Unspent(); // ... and wasn't: its share is another's
	[[nodiscard]] bool OpenLane();
	[[nodiscard]] bool MakeRunPool();
	void               ReturnPools(Clock::time_point now);
	Clock::time_point  m_next_return {};
	std::array<uint32_t, 2> m_empty_looks {}; // (looks in a row at which nothing lay in the images' pool, and the buffers')
	void               Submit();
	void               Finish();                      // the commands ended, submitted and waited for
	void               Verify();                      // (value 2) this batch read back
	void               Again();                       // (value 3)
	void               Report(Clock::time_point now);
	[[nodiscard]] const char* WhyWaits() const; // (for the log)
	[[nodiscard]] bool Room(uint64_t bytes, Clock::time_point now);
	[[nodiscard]] bool RoomUnderLine(uint64_t bytes, Clock::time_point now); // (as Room's figure has it, m_short left alone)
	void               AskUsage(Clock::time_point now); // the figure of this moment, ten times a second at most
	void               Usage(); // as the GPU thread found it at the last flip

	GraphicContext&     m_graphics;
	CommandScheduler&   m_scheduler;
	PageManager&        m_pages;
	GpuResourceManager& m_resources;
	Ahead::Table        m_buffers, m_images;

	static inline std::atomic<HiddenAhead*> s_active {nullptr};
	std::atomic<int64_t>*                   m_switch = nullptr;
	std::atomic<PipelineCache*>             m_pipelines {nullptr};
	std::atomic<bool>                       m_stop {false}, m_over {false}, m_ended {false}; // (over: End; ended: the thread is through)
	std::thread                             m_thread;

	std::mutex            m_offers_mutex; // (held for a push, a pop)
	std::deque<Offer>     m_offers;
	size_t                m_offers_look = 256; // (their number at which those nobody wants go)
	std::atomic<uint32_t> m_offered {0}; // their number
	// (The GPU thread's.)
	std::vector<Kept>     m_kept;
	size_t                m_kept_at   = 0;
	Clock::time_point     m_next_touch {}; // when they are touched again

	struct Missed {
		uint64_t address = 0, size = 0, flip = 0;
	};
	std::mutex            m_missed_mutex;
	std::vector<Missed>   m_missed_now; // (of the last few frames, until the helper has looked at them)

	// --- The helper's alone ---
	std::unordered_map<uint64_t, Ahead::Why>  m_went; // (instrument) the textures let go, by address: why
	uint32_t                                  m_missed_told = 0;
	Backing                                   m_backing;
	uint64_t                                  m_manager = 0;
	std::optional<SectionLists::Reader>       m_reader; // (one for as long as the world stands: a look takes no memory)
	uint64_t                                  m_looks = 0;
	Clock::time_point                         m_unread {}; // since when the world's lists can't be read (0: they can)
	bool                                      m_turns = true; // (what stands is looked at again: it can wait)
	Clock::time_point                         m_turn {};      // since when it has the processor
	SectionLists::World                       m_world;
	std::map<uint64_t, Entry>                 m_entries; // by their package's address
	uint32_t                                  m_serials = 0;
	SectionLists::View                        m_view;  // the last choice's
	SectionLists::Marks                       m_marks; // of the last view worked out
	std::map<uint64_t, std::shared_ptr<Run>>  m_runs;    // every run not let go, by where it begins
	std::deque<std::shared_ptr<Run>>          m_waiting;
	std::map<uint64_t, std::shared_ptr<Texture>> m_textures; // every texture not let go, by its address
	std::deque<std::shared_ptr<Texture>>      m_waiting_textures;
	bool                                      m_textures_on = false; // (this card's copy queue takes them)
	Clock::time_point                         m_next_look {}, m_next_choice {}, m_next_usage {}, m_last_work {}, m_reported {}, m_next_levels {};
	bool                                      m_lost  = false; // something is to be made again: a choice without a step taken
	struct Later {
		Clock::time_point       at {};
		std::array<uint32_t, 8> words {}; // (its T# as it was found to be of a kind that isn't made here)
		uint64_t                changes = 0; // (its memory shown elsewhere too: how often mappings had changed then; asked again once they do)
		std::array<uint32_t, 8> named {}; // (its memory wasn't there: its T# then, and where that lies)
		uint64_t                begin = 0, bytes = 0;
	};
	std::map<uint64_t, Later>                 m_later;           // the textures' objects that couldn't be made: when they are asked for again
	struct There {
		uint64_t begin = 0, slot = 0;
	};
	std::unordered_map<uint64_t, There>       m_there; // the textures' objects whose image the texture cache had already: where, and which
	std::vector<Ahead::Span>                  m_covered; // (the last choice's) ranges the buffer cache had buffers over
	bool                                      m_refused = false; // (runs that couldn't be made: with the next look for what was lost)
	struct Missing {
		Ahead::Span span;
		uint64_t    changes = 0; // (0: its memory isn't there; else it is shown elsewhere too: how often mappings had changed then)
	};
	std::vector<Missing>                      m_missing; // ranges no run can be made over now: asked for again once that may have changed
	Clock::time_point                         m_next_lost {};
	// The shaders: this asking's names (Shaders), and the jobs they gave.
	std::vector<ShaderAhead::Name>            m_names;
	size_t                                    m_name   = 0;
	uint32_t                                  m_asking = 0;
	bool                                      m_asks = false, m_asked = false; // under way; one with names has been
	ShaderAhead::Walk                         m_walk; // (its end: what it didn't name let go)
	Clock::time_point                         m_next_asking {};
	bool                                      m_names_moved = false; // since the last asking began: a name more or less, or its scenery shown
	uint64_t                                  m_news = 0;            // the shader cache's count of news then
	std::array<std::deque<std::shared_ptr<ShaderAhead::Job>>, ShaderAhead::Asked::Lanes> m_jobs;
	uint64_t                                  m_pace_flip = 0; // Pace: the flip it looked at last, and what is left of the frames' share
	uint32_t                                  m_pace_left = 0;
	bool                                      m_paced     = false; // it said no since the last batch
	bool                                      m_urgent    = false; // past the collectors' line: the full share a frame
	bool                                      m_pace_spent = false; // its last yes came out of the share
	bool                                      m_full = false; // the textures that wait have no room (as of the last batch)
	bool                                      m_capped = false; // ... for as many images are held as may be, not for the card
	Clock::time_point                         m_next_give {};
	Clock::time_point                         m_next_hole {}; // until then none is looked for as large as this, or larger: none was found
	uint64_t                                  m_no_hole = 0;
	Clock::time_point                         m_next_run_hole {}, m_next_room {}, m_next_keep {}, m_next_leave {}; // (the same for a buffer; when the small blocks' room is asked again, KeepRoom looks, one the cache has may be given)
	uint64_t                                  m_small_room = 0;
	bool                                      m_runs_wait = false; // for room, as of the last batch: the textures don't wait for them
	uint64_t                                  m_usage = 0, m_usage_flip = 0; // (and the flip it was read after: Usage)
	bool                                      m_short = false;
	bool                                      m_past  = false; // past the line where nothing goes into holes: no buffer or texture is made
	Clock::time_point                         m_past_until {}; // ... until then at the earliest
	std::string                               m_report_why; // the reasons of the last line that told of nothing made
	uint32_t                                  m_reports = 0;
	struct {
		uint64_t runs = 0, bytes = 0, textures = 0, texture_bytes = 0, shaders = 0, let_go = 0, skipped = 0;
		std::array<std::array<uint64_t, static_cast<size_t>(Ahead::Why::Count)>, 2> why {}; // (buffers, images)
	} m_told;

	// The lane: the copy engine's queue, a command buffer, a timeline, the staging memory.
	VkCommandPool           m_pool      = VK_NULL_HANDLE;
	VkCommandBuffer         m_command   = VK_NULL_HANDLE;
	VkSemaphore             m_semaphore = VK_NULL_HANDLE;
	uint64_t                m_value     = 0;
	std::atomic<uint64_t>   m_reached {0};
	std::unique_ptr<Buffer> m_staging, m_back; // (m_back: value 2's)
	uint64_t                m_staged = 0, m_batch = 0; // this batch's bytes in it, padded, and its bytes
	std::vector<Slice>      m_slices;
	std::vector<ImageSlice> m_image_slices;
	std::vector<VkImage>    m_new_images; // (to be given their layout by this batch)
	std::vector<std::shared_ptr<Texture>> m_filled;
	std::vector<uint8_t>    m_block;
	bool                    m_lane_failed = false;
};

} // namespace Libs::Graphics

#endif // EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_HIDDENAHEAD_H_
