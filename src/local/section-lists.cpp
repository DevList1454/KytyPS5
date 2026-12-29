#include "section-lists.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

namespace SectionLists {
namespace {

// (Guest addresses: above 4 GiB, below the 40 bits the GPU's descriptors hold.)
[[nodiscard]] bool Plausible(uint64_t address) {
	return address >= (uint64_t {1} << 32u) && address < (uint64_t {1} << 40u);
}
[[nodiscard]] bool Pointer(uint64_t address) {
	return Plausible(address) && address % 8 == 0;
}
template <typename T>
[[nodiscard]] T At(const uint8_t* bytes, uint64_t offset) {
	T value {};
	std::memcpy(&value, bytes + offset, sizeof(value));
	return value;
}

// (By its bits: 0 for what is no number, which would equal nothing, itself neither, and a package's lists count only once they read the same twice.)
[[nodiscard]] float Number(uint32_t bits) {
	return (bits & 0x7fffffffu) > 0x7f800000u ? 0.0f : std::bit_cast<float>(bits);
}
[[nodiscard]] Contents::Sphere SphereAt(const uint8_t* bytes, uint64_t offset) {
	const auto words = At<std::array<uint32_t, 4>>(bytes, offset);
	return {{Number(words[0]), Number(words[1]), Number(words[2])}, Number(words[3])};
}

constexpr uint64_t MaxBuffer = uint64_t {256} << 20u;
constexpr uint32_t None = ~0u;
constexpr uint32_t Real = 0x800; // (a mesh's streams: the others hold none)

} // namespace

Classes ClassesAt(uint64_t base) {
	return {.manager    = base + 0x25e6750,
	        .controller = base + 0x25e56d0,
	        .package    = {base + 0x25e4c90, base + 0x25e4ab8},
	        .part       = base + 0x25e0628,
	        .object     = base + 0x25b3b80,
	        .batch      = base + 0x25b3298,
	        .mesh       = base + 0x25b3c10,
	        .skinned    = base + 0x25b3c58,
	        .bent       = base + 0x25b3220,
	        .bones      = base + 0x25b3190,
	        .set        = {base + 0x25b3730, base + 0x25b3770},
	        .texture    = base + 0x25afc20,
	        .visit      = base + 0xe94ff0};
}

bool Reader::Bytes(uint64_t address, void* data, uint64_t size) {
	if (!Plausible(address) || !Plausible(address + size)) return false;
	reads++;
	bytes += size;
	return m_memory.Read(address, data, size);
}

bool Reader::Is(uint64_t object, uint64_t vtable) {
	uint64_t value = 0;
	return Pointer(object) && Value(object, value) && value == vtable;
}

// A vector of the game's: where it begins and where it ends.
bool Reader::ReadVector(const uint8_t* bytes, uint64_t step, uint64_t most, Vector& vector) {
	const auto begin = At<uint64_t>(bytes, 0), end = At<uint64_t>(bytes, 8);
	vector = {};
	if (begin == end) return true;
	if (!Pointer(begin) || end < begin || (end - begin) % step != 0 || (end - begin) / step > most) return false;
	vector = {begin, (end - begin) / step};
	return true;
}

// A buffer's record; size 0: none, or its descriptor doesn't agree with its size.
Reader::Buffer Reader::DecodeBuffer(const uint8_t* bytes) {
	const auto low = At<uint64_t>(bytes, 0), high = At<uint64_t>(bytes, 8);
	Buffer     buffer {.address = low & 0xffffffffffffull, .size = At<uint32_t>(bytes, 0x20), .flags = At<uint32_t>(bytes, 0x18)};
	const auto stride = low >> 48u & 0x3fffu, records = high & 0xffffffffu;
	if (buffer.size > MaxBuffer || !Plausible(buffer.address) || stride * records != buffer.size) buffer.size = 0;
	return buffer;
}

// A mesh's descriptor alone (a batch's table of them).
bool Reader::DecodeDescriptor(const uint32_t* words, Range& range) {
	const uint64_t address = words[0] | uint64_t {words[1] & 0xffffu} << 32u, stride = words[1] >> 16u & 0x3fffu;
	if (!Plausible(address) || stride == 0 || stride > 256 || words[2] == 0 || stride * words[2] > MaxBuffer) return false;
	range = {address, stride * words[2], Kind::Mesh};
	return true;
}

bool Reader::ReadPackage(uint64_t object, Package& package) {
	package = {.object = object};
	std::array<uint8_t, 0x1c0> bytes {};
	if (!Bytes(object, bytes.data(), bytes.size())) return false;
	const auto vtable = At<uint64_t>(bytes.data(), 0);
	if (vtable != m_classes.package[0] && vtable != m_classes.package[1]) return false;
	package.state  = At<State>(bytes.data(), 0x1b8);
	package.target = At<State>(bytes.data(), 0x1bc);
	// (The scene part lies in the package's entity; it names itself and its own function.)
	const auto entity = At<uint64_t>(bytes.data(), 0x158);
	if (std::array<uint64_t, 2> self {}; Pointer(entity) && Is(entity + 0x810, m_classes.part) && Value(entity + 0x810 + 0x340, self) &&
	                                     self[0] == entity + 0x810 && self[1] == m_classes.visit)
		package.part = entity + 0x810;
	return true;
}

bool Reader::ReadWorld(uint64_t manager, World& world) {
	world.packages.clear();
	std::array<uint8_t, 0x2a0> bytes {};
	Vector                     controllers;
	if (!Bytes(manager, bytes.data(), bytes.size()) || At<uint64_t>(bytes.data(), 0) != m_classes.manager ||
	    !ReadVector(bytes.data() + 0x1e8, 0x20, 4096, controllers))
		return false;
	world.zone    = At<uint32_t>(bytes.data(), 0x298);
	world.pending = At<uint32_t>(bytes.data(), 0x29c);
	auto &list = m_controllers, &packages = m_packages;
	if (!Values(controllers.begin, controllers.count, list)) return false;
	for (const auto& entry: list) {
		std::array<uint8_t, 0x208> controller {};
		if (!Pointer(entry[2]) || !Bytes(entry[2], controller.data(), controller.size()) ||
		    At<uint64_t>(controller.data(), 0) != m_classes.controller)
			return false;
		for (uint64_t k = 0; k < 3; ++k) {
			Vector vector;
			if (!ReadVector(controller.data() + 0xe8 + 0x60 * k + 8, 0x20, 256, vector) ||
			    !Values(vector.begin, vector.count, packages))
				return false;
			for (const auto& item: packages)
				if (Package package; !Pointer(item[2]) || !ReadPackage(item[2], package)) return false;
				else world.packages.push_back(package);
		}
	}
	return true;
}

bool Reader::ReadContents(uint64_t part, Contents& out) {
	out = {};
	m_meshes.clear(), m_materials.clear(), m_sets.clear();
	uint64_t vtable = 0;
	if (!Value(part, vtable) || vtable != m_classes.part) return false;
	std::vector<uint64_t> list;
	for (const uint64_t at: {0xf8, 0x2c0}) {
		uint64_t                   group = 0;
		std::array<uint8_t, 0x100> lists {};
		if (!Value(part + at, group)) return false;
		if (group == 0) continue;
		if (!Pointer(group) || !Bytes(group, lists.data(), lists.size())) return false;
		for (const uint64_t of: {0xa0, 0xc8, 0xf0}) {
			Vector vector;
			if (!ReadVector(lists.data() + of, 8, 65536, vector) || !Values(vector.begin, vector.count, list)) return false;
			for (const auto item: list)
				if (of == 0xf0) Batch(item, out);
				else Object(item, of == 0xa0, out);
		}
	}
	return true;
}

// `sized`: of a list whose things the size rule holds for (its flag decides then).
void Reader::Object(uint64_t object, bool sized, Contents& out) {
	std::array<uint8_t, 0x1a8> bytes {};
	if (!Pointer(object) || !Bytes(object, bytes.data(), bytes.size()) || At<uint64_t>(bytes.data(), 0) != m_classes.object) {
		out.refused++;
		return;
	}
	const auto levels  = At<uint64_t>(bytes.data(), 0x130);
	const auto count   = At<int8_t>(bytes.data(), 0x14a);
	bool       skinned = At<uint64_t>(bytes.data(), 0x150) != 0;
	std::vector<std::array<uint64_t, 9>> records;
	if (count < 0 || count > 8 || (count != 0 && (!Pointer(levels) || !Values(levels, static_cast<uint64_t>(count), records)))) {
		out.refused++;
		return;
	}
	Contents::Object made;
	made.sphere = SphereAt(bytes.data(), 0x138);
	made.least  = sized && (At<uint32_t>(bytes.data(), 0x198) & 8u) != 0 ? Number(At<uint32_t>(bytes.data(), 0x9c)) : 0.0f;
	std::vector<std::array<uint64_t, 7>> parts;
	for (const auto& record: records) {
		const auto number = record[2] >> 16u & 0xffffu;
		if (uint64_t vtable = 0; record[5] != object || number > 256 || !Pointer(record[1]) || !Values(record[1], number, parts) ||
		                         !Pointer(record[4]) || !Value(record[4], vtable) ||
		                         (vtable != m_classes.mesh && vtable != m_classes.skinned)) {
			out.refused++;
			return;
		} else {
			skinned |= vtable == m_classes.skinned;
		}
		auto& level = made.levels.emplace_back();
		level.size  = Number(static_cast<uint32_t>(record[2] >> 32u));
		level.mesh  = Mesh(record[4], out);
		if (record[7] != 0) Own(record[7], m_classes.bent, 0x1a8, 3, level.own, out);
		for (const auto& item: parts) {
			if (item[2] != object || !Pointer(item[0])) {
				out.refused++;
				continue;
			}
			auto [known, first] = m_materials.try_emplace(item[0], None);
			if (uint64_t set = 0; first && Value(item[0] + 0x20, set)) known->second = Set(set, out);
			if (known->second != None && std::find(level.sets.begin(), level.sets.end(), known->second) == level.sets.end())
				level.sets.push_back(known->second);
		}
	}
	// Its table and its place; a skinned one's bones.
	const auto table = DecodeBuffer(bytes.data() + 0xa8), place = DecodeBuffer(bytes.data() + 0xd0);
	for (const auto& buffer: {table, place})
		if (buffer.size != 0) made.own.push_back({buffer.address, buffer.size, Kind::Object});
	if (skinned) Own(At<uint64_t>(bytes.data(), 0x1a0), m_classes.bones, 0x58, 2, made.own, out);
	made.skinned = skinned;
	out.objects.push_back(std::move(made));
}

// The buffers of an object of class `vtable` that lie from + `at`, `count` of them.
void Reader::Own(uint64_t object, uint64_t vtable, uint64_t at, size_t count, std::vector<Range>& ranges, Contents& out) {
	std::array<uint8_t, 3 * 0x28> bytes {};
	if (!Is(object, vtable) || !Bytes(object + at, bytes.data(), count * 0x28)) {
		out.refused++;
		return;
	}
	for (size_t i = 0; i < count; ++i)
		if (const auto buffer = DecodeBuffer(bytes.data() + i * 0x28); buffer.size != 0)
			ranges.push_back({buffer.address, buffer.size, Kind::Object});
}

// A mesh's number (its buffers read the first time it is met).
uint32_t Reader::Mesh(uint64_t mesh, Contents& out) {
	const auto [known, first] = m_meshes.try_emplace(mesh, static_cast<uint32_t>(out.meshes.size()));
	if (!first) return known->second;
	auto&                              buffers = out.meshes.emplace_back();
	uint64_t                           block   = 0;
	std::array<uint8_t, 8 + 17 * 0x28> streams {};
	if (!Value(mesh + 0x70, block) || !Pointer(block) || !Bytes(block, streams.data(), streams.size())) {
		out.refused++;
		return known->second;
	}
	for (size_t i = 0; i < 17; ++i)
		if (const auto stream = DecodeBuffer(streams.data() + 8 + i * 0x28); stream.size != 0 && (stream.flags & Real) != 0)
			buffers.push_back({stream.address, stream.size, Kind::Mesh});
	return known->second;
}

// A technique set's number, or None.
uint32_t Reader::Set(uint64_t set, Contents& out) {
	if (!Pointer(set)) return None;
	const auto [known, first] = m_sets.try_emplace(set, None);
	if (!first) return known->second;
	uint64_t              vtable = 0, array = 0;
	uint32_t              count = 0;
	std::vector<uint64_t> list;
	if (!Value(set, vtable) || (vtable != m_classes.set[0] && vtable != m_classes.set[1]) || !Value(set + 0x4d8, array) ||
	    !Value(set + 0x514, count) || count > 256 || (count != 0 && (!Pointer(array) || !Values(array, count, list)))) {
		out.refused++;
		return None;
	}
	known->second = static_cast<uint32_t>(out.sets.size());
	out.sets.push_back(set);
	auto& textures = out.textures.emplace_back();
	for (const auto texture: list)
		if (Is(texture, m_classes.texture)) textures.push_back(texture);
		else out.refused += texture != 0 ? 1 : 0;
	return known->second;
}

void Reader::Batch(uint64_t batch, Contents& out) {
	std::array<uint8_t, 0x110> bytes {};
	if (!Pointer(batch) || !Bytes(batch, bytes.data(), bytes.size()) || At<uint64_t>(bytes.data(), 0) != m_classes.batch) {
		out.refused++;
		return;
	}
	const auto draw = At<uint64_t>(bytes.data(), 0x38);
	if (draw == 0) return; // (nothing to draw)
	enum { Rows, Opacities, Parts, Pieces, States };
	std::array<uint64_t, 13> names {};
	std::array<uint64_t, 5>  tables {}; // each set's first part, each record's, the sets, the records, ...
	std::array<Buffer, 5>    arrays {};
	for (size_t i = 0; i < arrays.size(); ++i) arrays[i] = DecodeBuffer(bytes.data() + 0x48 + i * 0x28);
	if (!Pointer(draw) || !Value(draw, names) || names[2] != arrays[Rows].address || names[3] != arrays[Opacities].address ||
	    names[6] != arrays[Parts].address || names[0] != arrays[Pieces].address || names[5] != arrays[States].address ||
	    !Pointer(names[10]) || !Value(names[10], tables)) {
		out.refused++;
		return;
	}
	const uint64_t sets = names[12] & 0xffffu, draws = names[12] >> 16u & 0xffffu, count = names[12] >> 32u & 0xffffu;
	std::vector<uint16_t>                 set_first, record_first;
	std::vector<uint64_t>                 definitions;
	std::vector<std::array<uint32_t, 8>>  records;
	std::vector<std::array<uint32_t, 4>>  meshes;
	std::vector<std::array<uint32_t, 16>> parts, pieces;
	bool                                  read = arrays[Parts].size == count * 64 && arrays[Pieces].size % 64 == 0 && Pointer(names[9]);
	for (size_t i = 0; i < 4; ++i) read = read && Plausible(tables[i]);
	if (!read || !Values(tables[0], sets, set_first) || !Values(tables[1], draws, record_first) || !Values(tables[2], sets, definitions) ||
	    !Values(tables[3], draws, records) || !Values(names[9], 2 * draws, meshes) || !Values(names[6], count, parts) ||
	    !Values(names[0], arrays[Pieces].size / 64, pieces) || !std::is_sorted(set_first.begin(), set_first.end()) ||
	    !std::is_sorted(record_first.begin(), record_first.end())) {
		out.refused++;
		return;
	}
	Contents::Batch made;
	for (const auto& words: pieces) {
		auto& piece  = made.pieces.emplace_back();
		piece.sphere = {{Number(words[12]), Number(words[13]), Number(words[14])}, Number(words[15])};
		piece.least  = Number(words[2]);
		piece.levels = std::min<uint32_t>(words[1] & 0xffffu, 8);
		for (size_t i = 0; i < piece.levels; ++i) piece.sizes[i] = Number(words[4 + i]); // (what lies past its levels is anything)
	}
	std::unordered_map<uint64_t, uint32_t> streams; // (a mesh's table of streams: read once, several records' share it)
	const auto add = [](std::vector<Range>& ranges, const std::array<uint32_t, 4>& words) {
		Range range;
		if (DecodeDescriptor(words.data(), range) && std::find(ranges.begin(), ranges.end(), range) == ranges.end()) ranges.push_back(range);
	};
	for (uint32_t i = 0; i < draws; ++i) {
		auto& record = made.records.emplace_back();
		for (const auto& words: {meshes[2 * i], meshes[2 * i + 1]}) add(record.ranges, words);
		if (record.ranges.size() != 2) out.refused++;
		// Its pointer list: the first names its streams' table, the fifth its own data's.
		std::array<uint64_t, 6>                 list {};
		std::array<std::array<uint32_t, 4>, 11> table {};
		std::array<std::array<uint32_t, 4>, 2>  own {};
		if (!Pointer(names[7]) || !Value(names[7] + uint64_t {records[i][6] & 0xffffffu} * 4, list) || !Pointer(list[0]) || !Pointer(list[4]) ||
		    !Value(list[4], own)) {
			out.refused++;
		} else {
			add(record.ranges, own[1]);
			const auto [known, first] = streams.try_emplace(list[0], static_cast<uint32_t>(made.streams.size()));
			if (first) {
				auto& ranges = made.streams.emplace_back();
				// (Its own index buffer and positions first, or it isn't such a table.)
				if (!Value(list[0], table) || table[0] != meshes[2 * i] || table[1] != meshes[2 * i + 1]) out.refused++;
				else
					for (const auto& words: table) add(ranges, words);
			}
			record.streams = known->second;
		}
		// (The set whose parts hold the record's first.)
		const auto set = std::upper_bound(set_first.begin(), set_first.end(), record_first[i]) - set_first.begin();
		record.set     = set != 0 ? Set(definitions[static_cast<size_t>(set) - 1], out) : None;
	}
	for (uint32_t i = 0; i < count; ++i) {
		const auto record = std::upper_bound(record_first.begin(), record_first.end(), i) - record_first.begin();
		if (record == 0 || parts[i][12] >= pieces.size()) {
			out.refused++;
			continue;
		}
		made.parts.push_back({parts[i][12], parts[i][13], static_cast<uint32_t>(record - 1)});
	}
	for (const auto& array: arrays)
		if (array.size != 0) made.own.push_back({array.address, array.size, Kind::Batch});
	// The draws' pointer lists (a record's word 6 says where its own begins, in dwords), their tables, the arguments.
	uint64_t last = 0;
	for (const auto& record: records) last = std::max<uint64_t>(last, record[6] & 0xffffffu);
	if (draws != 0 && Pointer(names[7])) made.own.push_back({names[7], last * 4 + 0x30, Kind::Batch});
	if (count != 0 && Pointer(names[8])) made.own.push_back({names[8], count * 20, Kind::Batch});
	if (draws != 0) made.own.push_back({names[9], draws * 32, Kind::Batch});
	// (The tables' block has no size of its own: it goes up to the arguments where those follow it, else its first part.)
	if (Pointer(names[1]))
		made.own.push_back({names[1], names[8] > names[1] && names[8] - names[1] <= 0x10000 ? names[8] - names[1] : 0x100, Kind::Batch});
	out.batches.push_back(std::move(made));
}

bool Reader::Agrees(const Seen& s, const std::array<double, 4>& x) {
	double d = 0;
	for (size_t k = 0; k < 3; ++k) d += (s.at[k] - x[k]) * (s.at[k] - x[k]);
	return x[3] > 0 && std::abs(s.size * std::sqrt(d) / (s.radius * std::sqrt(x[3])) - 1.0) < 0.01;
}

void Reader::Mark(const View& view, Marks& marks) const {
	marks.marks.clear();
	marks.scale = view.scale;
	const std::array<double, 4> x {view.eye[0], view.eye[1], view.eye[2], static_cast<double>(view.scale) * view.scale};
	// (A step across the line to an object hardly changes how far it is: some of them lie as nearly as any along each of four directions on
	// the ground, and some up or down.)
	constexpr double                                    Half = 0.70710678;
	constexpr std::array<std::pair<std::array<double, 3>, size_t>, 5> Along {{{{1, 0, 0}, 5}, {{Half, 0, Half}, 5}, {{0, 0, 1}, 5}, {{Half, 0, -Half}, 5}, {{0, 1, 0}, 4}}};
	static_assert(5 * 4 + 4 == Marks::Most);
	for (const auto& [axis, count]: Along) {
		for (size_t n = 0; n < count; ++n) {
			const Seen* best  = nullptr;
			double      along = 0.0;
			for (const auto& s: m_seen) {
				const double d = view.scale * s.radius / s.size;
				const double a = std::abs((s.at[0] - x[0]) * axis[0] + (s.at[1] - x[1]) * axis[1] + (s.at[2] - x[2]) * axis[2]) / d;
				if (a <= along || !Agrees(s, x) ||
				    std::any_of(marks.marks.begin(), marks.marks.end(), [&](const Marks::Mark& m) { return m.object == s.object; }))
					continue;
				best = &s, along = a;
			}
			if (best == nullptr) break;
			marks.marks.push_back({best->object, best->package,
			                       {{static_cast<float>(best->at[0]), static_cast<float>(best->at[1]), static_cast<float>(best->at[2])},
			                        static_cast<float>(best->radius)},
			                       static_cast<float>(view.scale * best->radius / best->size)});
		}
	}
}

bool Reader::Still(const World& world, const Marks& marks) {
	constexpr float  Moved = 0.15f;
	constexpr size_t Least = 8;
	size_t           there = 0, moved = 0;
	for (const auto& mark: marks.marks) {
		const auto package = std::find_if(world.packages.begin(), world.packages.end(), [&](const Package& p) { return p.object == mark.package; });
		if (package == world.packages.end() || package->state != State::Shown) continue;
		std::array<uint8_t, 0x44> bytes {}; // (+ 0x138 its sphere, + 0x178 its size)
		if (!Is(mark.object, m_classes.object) || !Bytes(mark.object + 0x138, bytes.data(), bytes.size())) continue;
		const Contents::Sphere sphere {At<std::array<float, 3>>(bytes.data(), 0), At<float>(bytes.data(), 0xc)};
		const float            size = At<float>(bytes.data(), 0x40);
		there++;
		moved += sphere == mark.sphere && size > 0.0f && std::abs(marks.scale * mark.sphere.radius / size - mark.distance) < Moved ? 0 : 1;
	}
	// (An object the game passes over keeps an older size: those that agreed then and are passed over since say nothing, so a few that
	// changed are enough.)
	return there >= Least && moved * 8 <= there;
}

// The game stores each shown object's size, scale x radius / distance: with q = (radius / size) ^ 2, |center - eye| ^ 2 =
// scale ^ 2 q, and the difference of two objects' is linear in the eye and scale ^ 2. Objects it passed over this frame hold an
// older frame's: the solution of four differences that the most objects agree with, then theirs all together.
bool Reader::Fit(const World& world, View& view) {
	view = {};
	auto& seen = m_seen;
	auto& list = m_items;
	seen.clear();
	for (const auto& package: world.packages) {
		if (package.part == 0 || package.state != State::Shown) continue;
		for (const uint64_t at: {0xf8, 0x2c0}) {
			uint64_t                group = 0;
			std::array<uint8_t, 16> bytes {};
			Vector                  vector;
			if (!Value(package.part + at, group) || !Pointer(group) || !Bytes(group + 0xa0, bytes.data(), bytes.size()) ||
			    !ReadVector(bytes.data(), 8, 65536, vector) || !Values(vector.begin, vector.count, list))
				continue;
			for (const auto item: list) {
				std::array<uint8_t, 0x1a0> object {};
				if (seen.size() >= 4096 || !Pointer(item) || !Bytes(item, object.data(), object.size()) ||
				    At<uint64_t>(object.data(), 0) != m_classes.object || (At<uint32_t>(object.data(), 0x198) & 8u) == 0)
					continue;
				const auto center = At<std::array<float, 3>>(object.data(), 0x138);
				const auto radius = At<float>(object.data(), 0x144), size = At<float>(object.data(), 0x178);
				if (!(size > 0.0f && size < 50.0f && radius > 0.05f && radius < 1e5f)) continue;
				const double q = static_cast<double>(radius) / size;
				seen.push_back({{center[0], center[1], center[2]}, q * q, radius, size, item, package.object});
			}
		}
	}
	view.objects = static_cast<uint32_t>(seen.size());
	if (seen.size() < 12) return false;
	// Solves n equations a x = b of four unknowns by elimination with pivots; false: no single solution.
	const auto solve = [](std::array<std::array<double, 5>, 4>& m, std::array<double, 4>& x) {
		for (size_t c = 0; c < 4; ++c) {
			size_t best = c;
			for (size_t r = c + 1; r < 4; ++r)
				if (std::abs(m[r][c]) > std::abs(m[best][c])) best = r;
			std::swap(m[c], m[best]);
			if (std::abs(m[c][c]) < 1e-12) return false;
			for (size_t r = 0; r < 4; ++r)
				if (r != c)
					for (size_t k = 5; k-- > c;) m[r][k] -= m[c][k] * m[r][c] / m[c][c];
		}
		for (size_t c = 0; c < 4; ++c) x[c] = m[c][4] / m[c][c];
		return true;
	};
	const auto row = [](const Seen& a, const Seen& b) {
		std::array<double, 5> r {0, 0, 0, a.q - b.q, 0};
		for (size_t k = 0; k < 3; ++k) r[k] = 2.0 * (a.at[k] - b.at[k]), r[4] += a.at[k] * a.at[k] - b.at[k] * b.at[k];
		return r;
	};
	const auto agrees = [](const Seen& s, const std::array<double, 4>& x) { return Agrees(s, x); };
	std::array<double, 4> best {};
	size_t                most = 0;
	uint64_t              random = 0x9e3779b97f4a7c15ull;
	const auto            pick   = [&] {
		random ^= random << 13u, random ^= random >> 7u, random ^= random << 17u;
		return static_cast<size_t>(random % seen.size());
	};
	for (int trial = 0; trial < 200 && most * 20 < seen.size() * 19; ++trial) {
		std::array<std::array<double, 5>, 4> m {};
		std::array<double, 4>                x {};
		const auto&                          from = seen[pick()];
		for (auto& r: m) r = row(seen[pick()], from);
		if (!solve(m, x)) continue;
		size_t agree = 0;
		for (const auto& s: seen) agree += agrees(s, x) ? 1 : 0;
		if (agree > most) most = agree, best = x;
	}
	if (most < 12 || most * 2 < seen.size()) return false;
	// (All that agree, by least squares about the first of them.)
	const auto                           anchor = std::find_if(seen.begin(), seen.end(), [&](const Seen& s) { return agrees(s, best); });
	std::array<std::array<double, 5>, 4> m {};
	for (const auto& s: seen) {
		if (!agrees(s, best)) continue;
		const auto r = row(s, *anchor);
		for (size_t i = 0; i < 4; ++i)
			for (size_t k = 0; k < 5; ++k) m[i][k] += r[i] * r[k];
	}
	if (std::array<double, 4> x {}; solve(m, x) && x[3] > 0) best = x;
	view.agree = static_cast<uint32_t>(most);
	view.scale = static_cast<float>(std::sqrt(best[3]));
	for (size_t k = 0; k < 3; ++k) view.eye[k] = static_cast<float>(best[k]);
	return true;
}

namespace {

constexpr float FadeRange = 15.3f; // (metres over which a thing fades out past its distance)
constexpr float Margin    = 1.25f;
constexpr float Walked    = 8.0f; // (metres until the next choice counts, for what begins or ends to fade)

struct Sized {
	float size  = 0.0f; // scale x radius / distance
	bool  drawn = false, whole = false, fading = false; // (one or both of the last)
};
Sized SizeOf(const Contents::Sphere& sphere, float least, const View& view) {
	float d = 0.0f;
	for (size_t k = 0; k < 3; ++k) d += (sphere.center[k] - view.eye[k]) * (sphere.center[k] - view.eye[k]);
	d = std::max(std::sqrt(d), 1e-3f);
	const float size = view.scale * sphere.radius / d;
	if (!(least > 0.0f)) return {size, true, true, false};
	const float whole = view.scale * sphere.radius / least; // (up to this distance; gone FadeRange past it)
	return {size, d < whole + FadeRange, d < whole + Walked, d > whole - Walked};
}
// The passes a thing's set is drawn in, at the level drawn or only at its last, which shadows take.
uint8_t PassesOf(const Sized& sized, bool level) {
	using Use      = Choice::Use;
	uint8_t passes = 0;
	if (level) passes |= Use::Main | (sized.whole ? Use::Depth : 0) | (sized.fading ? Use::DepthFading : 0);
	return passes | (sized.whole ? Use::Shadow : 0) | (sized.fading ? Use::ShadowFading : 0);
}

template <typename T>
void SortUnique(std::vector<T>& v) {
	std::sort(v.begin(), v.end());
	v.erase(std::unique(v.begin(), v.end()), v.end());
}

} // namespace

float Nearest(const Contents& contents, const View& view) {
	float      nearest = std::numeric_limits<float>::max();
	const auto look    = [&](const Contents::Sphere& sphere) {
		float d = 0.0f;
		for (size_t k = 0; k < 3; ++k) d += (sphere.center[k] - view.eye[k]) * (sphere.center[k] - view.eye[k]);
		nearest = std::min(nearest, std::sqrt(d) - sphere.radius);
	};
	for (const auto& object: contents.objects) look(object.sphere);
	for (const auto& batch: contents.batches)
		for (const auto& piece: batch.pieces) look(piece.sphere);
	return nearest;
}

void Choose(const Contents& contents, const View& view, Choice& choice) {
	choice = {};
	std::vector<uint8_t> meshes(contents.meshes.size()), sets(contents.sets.size());
	const auto           take_set = [&](uint32_t set, uint8_t passes) {
		if (set < sets.size()) sets[set] |= passes;
	};
	for (const auto& object: contents.objects) {
		const auto sized = SizeOf(object.sphere, object.least, view);
		const auto size  = sized.size;
		const bool drawn = sized.drawn;
		// (A skinned one is bent by compute work when its section comes on, faded out or not.)
		if ((!drawn && !object.skinned) || object.levels.empty()) continue;
		choice.objects++;
		const auto count = static_cast<uint32_t>(object.levels.size());
		const auto level = [&](float at) {
			for (uint32_t i = 0; i < count; ++i)
				if (at >= object.levels[i].size) return i;
			return count - 1;
		};
		const auto nearest = level(size * Margin), farthest = level(size / Margin);
		for (uint32_t i = 0; i < count; ++i) {
			if ((i < nearest || i > farthest) && i != count - 1) continue;
			const auto& taken  = object.levels[i];
			meshes[taken.mesh] = 1;
			for (const auto set: taken.sets) take_set(set, PassesOf(sized, i >= nearest && i <= farthest));
			choice.buffers.insert(choice.buffers.end(), taken.own.begin(), taken.own.end());
		}
		choice.buffers.insert(choice.buffers.end(), object.own.begin(), object.own.end());
	}
	for (const auto& batch: contents.batches) {
		std::vector<std::array<uint32_t, 2>> levels(batch.pieces.size()); // ({1, 0}: not drawn)
		std::vector<Sized>                   sizes(batch.pieces.size());
		std::vector<uint8_t>                 records(batch.records.size()); // (the passes a part of it is drawn in)
		for (size_t i = 0; i < levels.size(); ++i) {
			const auto& piece        = batch.pieces[i];
			const auto  sized = SizeOf(piece.sphere, piece.least, view);
			const auto  size  = sized.size;
			const auto  level = [&](float at) {
				for (uint32_t k = 0; k + 1 < piece.levels; ++k)
					if (at >= piece.sizes[k]) return k;
				return piece.levels != 0 ? piece.levels - 1 : 0u;
			};
			sizes[i]  = sized;
			levels[i] = sized.drawn ? std::array<uint32_t, 2> {level(size * Margin), level(size / Margin)} : std::array<uint32_t, 2> {1, 0};
		}
		uint32_t parts = 0;
		for (const auto& part: batch.parts) {
			const auto [nearest, farthest] = levels[part.piece];
			if (nearest > farthest || ((part.level < nearest || part.level > farthest) && part.level + 1 != batch.pieces[part.piece].levels))
				continue;
			parts++;
			records[part.record] |= PassesOf(sizes[part.piece], part.level >= nearest && part.level <= farthest);
		}
		if (parts == 0) continue;
		choice.parts += parts;
		choice.buffers.insert(choice.buffers.end(), batch.own.begin(), batch.own.end());
		for (size_t i = 0; i < records.size(); ++i) {
			if (records[i] == 0) continue;
			const auto& record = batch.records[i];
			choice.buffers.insert(choice.buffers.end(), record.ranges.begin(), record.ranges.end());
			if (record.streams < batch.streams.size())
				choice.buffers.insert(choice.buffers.end(), batch.streams[record.streams].begin(), batch.streams[record.streams].end());
			take_set(record.set, records[i]);
		}
	}
	for (size_t i = 0; i < meshes.size(); ++i)
		if (meshes[i] != 0) choice.buffers.insert(choice.buffers.end(), contents.meshes[i].begin(), contents.meshes[i].end());
	for (size_t i = 0; i < sets.size(); ++i) {
		if (sets[i] == 0) continue;
		choice.sets.push_back({contents.sets[i], sets[i]});
		choice.textures.insert(choice.textures.end(), contents.textures[i].begin(), contents.textures[i].end());
	}
	SortUnique(choice.buffers);
	SortUnique(choice.textures);
}

bool Reader::Code(uint64_t program, uint64_t& code) {
	uint64_t                  shader = 0;
	std::array<uint8_t, 0x48> header {};
	code = 0;
	if (!Pointer(program)) return true;
	if (!Value(program, shader) || (Pointer(shader) && !Bytes(shader, header.data(), header.size()))) return false;
	const auto size = At<uint32_t>(header.data(), 0x44);
	if (At<uint32_t>(header.data(), 0) == 0x34333231u && size != 0 && size < (1u << 20u)) code = At<uint64_t>(header.data(), 0x10);
	return true;
}

bool Reader::ReadPrograms(uint64_t set, uint8_t passes, std::vector<Programs>& programs) {
	using Use = Choice::Use;
	static constexpr std::array<std::pair<uint8_t, uint32_t>, 5> Techniques {
	    {{Use::Main, 2}, {Use::Depth, 1}, {Use::DepthFading, 9}, {Use::Shadow, 0}, {Use::ShadowFading, 12}}};
	std::array<uint8_t, 0x3d4> bytes {};
	if (!Pointer(set) || !Bytes(set, bytes.data(), bytes.size())) return false;
	if (const auto vtable = At<uint64_t>(bytes.data(), 0); vtable != m_classes.set[0] && vtable != m_classes.set[1]) return false;
	if (At<uint32_t>(bytes.data(), 0x3d0) == 0) return true;
	bool all = true;
	for (const auto& [pass, technique]: Techniques) {
		if ((passes & pass) == 0) continue;
		const auto vertex = At<uint64_t>(bytes.data(), 0x78 + 0x38 * technique), pixel = At<uint64_t>(bytes.data(), 0x98 + 0x38 * technique);
		if (vertex == 0) continue;
		Programs found;
		if (!Code(vertex, found.vertex) || (pixel != 0 && !Code(pixel, found.pixel))) all = false;
		else if (found.vertex != 0) programs.push_back(found);
	}
	return all;
}

bool Reader::ReadTexture(uint64_t object, Texture& texture) {
	return Is(object, m_classes.texture) && Value(object + 0xbc, texture.descriptor);
}

} // namespace SectionLists
