#ifndef EMULATOR_SRC_LOCAL_SECTION_LISTS_H_
#define EMULATOR_SRC_LOCAL_SECTION_LISTS_H_
// The game's own lists of scenery it holds in memory without showing it (KYTY_HIDDEN_AHEAD, cache/hiddenAhead.h), read without
// changing anything and without a fault.
//
// Demon's Souls (01.007.000) divides a world into sections, each a few packages of scenery. A package comes into memory long
// before the player reaches the zone that shows it, and stands there hidden, whole, until one frame shows it. The chain, every
// step of it found by the objects' own classes (their vtables) or, where a block has none, by a pointer back to its owner or by
// numbers that must agree:
//   manager     + 0x298 the zone in use, + 0x29c the pending one, + 0x1e8 its controllers (0x20 each, the object at + 0x10)
//   controller  + 0xe8 + 0x60 k + 8, k < 3: its packages (0x20 each, the object at + 0x10)
//   package     + 0x1b8 its state, + 0x1bc the one it goes to, + 0x158 its entity, which holds its scene part
//               at + 0x810
//   scene part  + 0xf8, + 0x2c0: two groups of lists: + 0xa0, + 0xc8 single objects, + 0xf0 batches
//   object      + 0xa8 its table's buffer, + 0xd0 its place's (two 3x4 matrices, this frame's and the last's), + 0x130 its
//               levels of detail (0x48 each: + 8 its parts, + 0x12 their number, + 0x14 the size it is drawn from, + 0x20 its
//               mesh, + 0x28 the object again, + 0x38 a skinned one's bent streams), + 0x14a their number, + 0x138 its sphere, + 0x9c the size it fades out at,
//               + 0x178 its size now, + 0x198 flags (8: the size rule holds for it); a part (0x38): + 0 its material, + 0x10 the object again
//               + 0x150 not 0: skinned, + 0x1a0 its bones (two buffers at + 0x58, + 0x80)
//   bent        three buffers from + 0x1a8
//   mesh        + 0x70 a block with 17 buffers from + 8
//   material    + 0x20 its technique set
//   batch       five buffers from + 0x48 (rows, opacities, parts, pieces, states; a part, 64 bytes: + 0x30 its piece, + 0x34 its
//               level; a piece, 64 bytes: + 4 its levels, + 8 the size it fades out at, + 0x10 the levels' sizes, + 0x30 its
//               sphere); + 0x38 its draw object, which names the same five, the draws' pointer lists (+ 0x38: six a
//               list, the first to its mesh's 11 stream descriptors, the fifth to its own data's),
//               their indirect arguments (+ 0x40, 20 bytes a part), their meshes' descriptors (+ 0x48, two a draw record), and at
//               + 0x50 each set's and each record's first part, the technique sets and the draw records (0x20 each); + 0x60
//               the numbers of sets, draw records and parts
//   set         + 0x4d8 its textures, + 0x514 their number; + 0x78 + 0x38 i technique i (+ 0 its vertex, + 0x20 its pixel program), + 0x3d0 which exist
//   program     + 0 its shader as the graphics library has it: 0x34333231, + 0x10 its code, + 0x44 its size in bytes
//   buffer      0x28 bytes: a descriptor (16), + 0x18 flags (a mesh's: 0x800, a real stream), + 0x20 its size
//   texture     + 0xbc its descriptor (8 dwords) as the draws get it: the streamer lowers its first level as levels arrive
#include <array>
#include <atomic>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace SectionLists {

// The manager the game made last (0: none yet; Loader::DemonsSoulsSections), and where its eboot lies.
inline std::atomic<uint64_t> g_manager {0};
inline uint64_t              g_eboot = 0;

// How the lists are read: all of [address, address + size) or false. (Words a write is under way over may come old or new.)
struct Memory {
	virtual ~Memory()                                                   = default;
	virtual bool Read(uint64_t address, void* data, uint64_t size) = 0;
};

// The classes' vtables in the game's memory.
struct Classes {
	uint64_t manager = 0, controller = 0, package[2] {}, part = 0, object = 0, batch = 0, mesh = 0, skinned = 0, bent = 0, bones = 0, set[2] {}, texture = 0;
	uint64_t visit = 0; // (the function a scene part names as its own)
};
// ... of the eboot loaded at `base` (01.007.000).
[[nodiscard]] Classes ClassesAt(uint64_t base);

// A package's states: + 0x1b8, + 0x1bc.
enum class State : uint32_t { None = 1, Loaded = 2, Hidden = 3, Shown = 4, Loading = 5, Creating = 6, FadingIn = 7, FadingOut = 8 };

struct Package {
	uint64_t object = 0, part = 0; // (part 0: it has no scene part)
	State    state = State::None, target = State::None;
	bool     operator==(const Package&) const = default;
};
struct World {
	uint32_t             zone = 0, pending = 0;
	std::vector<Package> packages;
};

enum class Kind : uint8_t { Mesh, Object, Batch, Count };
struct Range {
	uint64_t address = 0, size = 0;
	Kind     kind    = Kind::Mesh;
	[[nodiscard]] uint64_t End() const { return address + size; }
	auto operator<=>(const Range&) const = default;
};

// Where the game looks from, as its rule for a thing's size has it: size = scale x radius / distance. Worked out from the sizes
// the game stored for the objects it shows (Reader::Fit): no camera of the game's is looked for.
struct View {
	std::array<float, 3> eye {};
	float                scale = 0.0f; // (0: not known)
	uint32_t             objects = 0, agree = 0;
};

// What a scene part's lists hold, whole; the numbers name entries of `meshes` and `sets`.
struct Contents {
	struct Sphere {
		std::array<float, 3> center {};
		float                radius = 0.0f;
		bool                 operator==(const Sphere&) const = default;
	};
	struct Level { // a level of detail of an object: drawn from this size on
		float                 size = 0.0f;
		uint32_t              mesh = 0;
		std::vector<uint32_t> sets;
		std::vector<Range>    own; // a skinned object's bent streams
		bool                  operator==(const Level&) const = default;
	};
	struct Object {
		Sphere             sphere;
		float              least = 0.0f; // the size under which it fades out by distance (0: never)
		std::vector<Level> levels;
		std::vector<Range> own;            // its table, its place, a skinned one's bones
		bool               skinned = false;
		bool               operator==(const Object&) const = default;
	};
	struct Piece {
		Sphere               sphere;
		float                least = 0.0f;
		uint32_t             levels = 0;
		std::array<float, 8> sizes {};
		bool                 operator==(const Piece&) const = default;
	};
	struct Part { // of a batch: a piece at a level, drawn by a record
		uint32_t piece = 0, level = 0, record = 0;
		bool     operator==(const Part&) const = default;
	};
	struct Record { // a draw of a batch: its own buffers, its mesh's streams, its set
		std::vector<Range> ranges;
		uint32_t           streams = ~0u, set = ~0u;
		bool               operator==(const Record&) const = default;
	};
	struct Batch {
		std::vector<Range>              own; // its arrays
		std::vector<Piece>              pieces;
		std::vector<Part>               parts;
		std::vector<Record>             records;
		std::vector<std::vector<Range>> streams;
		bool                            operator==(const Batch&) const = default;
	};
	std::vector<std::vector<Range>>    meshes; // each one's buffers
	std::vector<uint64_t>              sets;
	std::vector<std::vector<uint64_t>> textures; // each set's
	std::vector<Object>                objects;
	std::vector<Batch>                 batches;
	uint32_t refused = 0; // pointers whose target isn't of its class, or numbers that don't agree: not followed
	bool     operator==(const Contents&) const = default;
};

// Some of the objects a view came from, and how far each was then: whether the view has moved is asked of these.
struct Marks {
	struct Mark {
		uint64_t         object = 0, package = 0;
		Contents::Sphere sphere;
		float            distance = 0.0f;
	};
	static constexpr size_t Most = 24;
	std::vector<Mark>       marks;
	float                   scale = 0.0f;
};

// What of it would be drawn from `view`, by the game's own rule for size and level of detail and none for direction: each part
// and object that hasn't faded out, at the level its size gives (and at the ones 25 % to either side) and at its last, which
// far shadows take.
struct Choice {
	// A technique set and the passes it would be drawn in: whole or fading out by distance, each in the main pass and depth (the level
	// drawn), and in the sun's shadow (that one and the last).
	struct Use {
		enum : uint8_t { Main = 1, Depth = 2, DepthFading = 4, Shadow = 8, ShadowFading = 16 };
		uint64_t set    = 0;
		uint8_t  passes = 0;
	};
	std::vector<Range>    buffers;  // in order of address, none twice
	std::vector<uint64_t> textures; // their objects, none twice
	std::vector<Use>      sets;     // ... and the technique sets
	uint32_t              objects = 0, parts = 0;
};
void Choose(const Contents& contents, const View& view, Choice& choice);
// The distance to the nearest thing of it, in metres.
[[nodiscard]] float Nearest(const Contents& contents, const View& view);

struct Texture {
	std::array<uint32_t, 8> descriptor {};
	bool                    operator==(const Texture&) const = default;
};

// A technique's programs, by where their code lies (`pixel` 0: none).
struct Programs {
	uint64_t vertex = 0, pixel = 0;
};

class Reader {
public:
	Reader(Memory& memory, const Classes& classes): m_memory(memory), m_classes(classes) {
		m_controllers.reserve(512);
		m_packages.reserve(256);
	}

	// The packages of the world the manager holds. False: not its class, or its lists don't agree.
	[[nodiscard]] bool ReadWorld(uint64_t manager, World& world);
	// A package's state alone.
	[[nodiscard]] bool ReadPackage(uint64_t object, Package& package);
	[[nodiscard]] bool ReadContents(uint64_t part, Contents& contents);
	// The view from the sizes stored in the objects of the parts shown now. False: too few, or they don't agree.
	[[nodiscard]] bool Fit(const World& world, View& view);
	// Of the objects of the last Fit, which gave `view`: some that agree with it, on all sides of it.
	void               Mark(const View& view, Marks& marks) const;
	// Whether the view stands within some 0.3 m of where they were noted, by their sizes as the game stores them now (each frame, for
	// those it draws: one whose package isn't shown any more keeps an old one, and says nothing): two short reads of each, in place of
	// every shown object's record, whose lines the game's threads write.
	[[nodiscard]] bool Still(const World& world, const Marks& marks);
	[[nodiscard]] bool ReadTexture(uint64_t object, Texture& texture);
	// The programs a technique set has for these passes (Choice::Use). False: not of its class, or some of them can't be read now (the others
	// are there).
	[[nodiscard]] bool ReadPrograms(uint64_t set, uint8_t passes, std::vector<Programs>& programs);

	uint64_t reads = 0, bytes = 0; // (both of all calls)

private:
	struct Vector {
		uint64_t begin = 0, count = 0;
	};
	struct Buffer {
		uint64_t address = 0;
		uint32_t size = 0, flags = 0;
	};
	bool Bytes(uint64_t address, void* data, uint64_t size);
	template <typename T>
	bool Value(uint64_t address, T& value) {
		return Bytes(address, &value, sizeof(value));
	}
	template <typename T>
	bool Values(uint64_t address, uint64_t count, std::vector<T>& values) {
		values.resize(count);
		return count == 0 || Bytes(address, values.data(), count * sizeof(T));
	}
	bool        Is(uint64_t object, uint64_t vtable);
	bool        Code(uint64_t program, uint64_t& code); // where a program's code lies; 0: not one. False: it can't be read now
	static bool ReadVector(const uint8_t* bytes, uint64_t step, uint64_t most, Vector& vector);
	static Buffer DecodeBuffer(const uint8_t* bytes);
	static bool   DecodeDescriptor(const uint32_t* words, Range& range);

	void     Object(uint64_t object, bool sized, Contents& out);
	void     Batch(uint64_t batch, Contents& out);
	void     Own(uint64_t object, uint64_t vtable, uint64_t at, size_t count, std::vector<Range>& ranges, Contents& out);
	uint32_t Mesh(uint64_t mesh, Contents& out);
	uint32_t Set(uint64_t set, Contents& out);

	struct Seen { // (Fit: a shown object, its size as the game stored it)
		std::array<double, 3> at;
		double                q, radius, size;
		uint64_t              object, package;
	};
	// (That its size agrees with a view: `x` the eye, and the scale squared.)
	static bool Agrees(const Seen& seen, const std::array<double, 4>& x);

	Memory&                      m_memory;
	Classes                      m_classes;
	// (Room kept from one reading to the next: one that is made again and again takes no memory.)
	std::vector<std::array<uint64_t, 4>> m_controllers, m_packages;
	std::vector<uint64_t>                m_items;
	std::vector<Seen>                    m_seen;
	std::unordered_map<uint64_t, uint32_t> m_meshes, m_materials, m_sets; // (met in this ReadContents, with their numbers)
};

} // namespace SectionLists

#endif // EMULATOR_SRC_LOCAL_SECTION_LISTS_H_
