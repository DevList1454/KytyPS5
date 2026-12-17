#include "loader/startupMovies.h"

#include "common/file.h"
#include "common/stringUtils.h"
#include "graphics/host_gpu/renderer/demonsSouls.h"
#include "local/local-platform.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace Loader::StartupMovies {
namespace {

std::string Lower(std::string text) {
	for (auto& c: text) {
		if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
	}
	return text;
}

// KYTY_SKIP_INTRO: 1 or 2, else 0. Spaces round the value are dropped (`set KYTY_SKIP_INTRO=2 && ...` in a batch file
// sets "2 "), and a value other than "", 0, 1 or 2 as set gets a line: what it was read as, or that it is ignored.
int Mode() {
	static const int mode = [] {
		const char* value = std::getenv("KYTY_SKIP_INTRO");
		if (value == nullptr) return 0;
		const std::string_view set(value);
		std::string_view       text = set;
		while (!text.empty() && Common::IsSpace(text.front())) text.remove_prefix(1);
		while (!text.empty() && Common::IsSpace(text.back())) text.remove_suffix(1);
		const int  read  = text == "1" ? 1 : text == "2" ? 2 : 0;
		const bool known = text.empty() || text == "0" || text == "1" || text == "2"; // (spaces dropped: "0 " is 0)
		if (set != "" && set != "0" && set != "1" && set != "2") {
			if (known) {
				std::printf("Start-up movies: KYTY_SKIP_INTRO=\"%s\" read as %d\n", value, read);
			} else {
				std::printf("Start-up movies: KYTY_SKIP_INTRO=\"%s\" is not 0, 1 or 2: the start-up as it is\n", value);
			}
			std::fflush(stdout);
		}
		return read;
	}();
	return mode;
}

// The file names to cut, in lower case. 1 cuts none: the game's own setting skips the splash screens, the logo's movie
// among them (SkipsSplashScreens). 2 cuts the opening cinematic, and the music, voice and sound effects the sound
// engine plays beside it (the voice in the folder of the game's language: the name is the same in each).
const std::vector<std::string>& Names() {
	static const std::vector<std::string> names =
	    Mode() == 2 ? std::vector<std::string> {"attract_movie.bk2", "pr_demons_souls_intro_music.at9",
	                                            "pr_demons_souls_intro_vo.at9", "pr_demons_souls_intro_sfx.at9"}
	                : std::vector<std::string> {};
	return names;
}

// Every file read goes past here, and the game resolves ~250K paths at start-up: the name is looked at only for a
// path ending in .bk2 (a Bink movie) or .at9 (a sound stream).
enum class Kind { None, Bink, At9 };

template <typename C>
Kind KindOf(const std::basic_string<C>& path) {
	if (path.size() < 4) return Kind::None;
	const C* end = path.data() + path.size() - 4;
	if (end[0] != C('.')) return Kind::None;
	if ((end[1] | 0x20) == C('b') && (end[2] | 0x20) == C('k') && end[3] == C('2')) return Kind::Bink;
	if ((end[1] | 0x20) == C('a') && (end[2] | 0x20) == C('t') && end[3] == C('9')) return Kind::At9;
	return Kind::None;
}

void Note(const std::string& name, const char* what) {
	std::printf("Start-up movies: %s %s\n", name.c_str(), what);
	std::fflush(stdout);
}

struct Cut {
	std::filesystem::path copy; // (empty: the file is served as it is)
	uint64_t              size = 0;
};

// The copy of `real` with its first frame only. The layout is that of the game's start-up movies, Bink 2 revision
// 'j': 11 words (signature, size - 8, frames, largest frame, frames again, width, height, frame rate, video flags,
// sound tracks), one more, 12 bytes a sound track, then frames + 1 offsets (bit 0 a key frame), the last the file's
// end; each frame holds its sound packets, then its picture. Anything else is served as it is.
Cut Fail(const std::string& name, const char* why) {
	std::printf("Start-up movies: %s served as it is: %s\n", name.c_str(), why);
	std::fflush(stdout);
	return Cut {};
}

// The copies' folder, the process's own: <base>/kyty-movies-<process id>, <base> $XDG_RUNTIME_DIR when set (a folder
// of the user's own on Linux), else the temporary folder (the user's own on Windows). No other process writes or
// truncates a file in it. It is made by create_directory, which makes nothing over a name already there, a planted
// link included: nothing is cut then. Before it, every kyty-movies-<id> folder in <base> whose process has ended
// (this process's id among them: no folder is its yet) is removed, so a killed launch's copies go at the next start
// that cuts. The folder made is removed again at the process's exit (RemoveOwnFolder). Empty: none could be made.
std::filesystem::path MakeCopyFolder();

// The copies' folder this process made, removed at its exit: the game's window closes by std::quick_exit
// (emulator.cpp), a return from main exits by std::exit, so both handlers are registered. Kept on the heap and never
// freed, so no handler runs after its destructor. A copy the game still holds open stays (on Windows), and goes with
// its folder at a later start that cuts, as a killed launch's do.
std::filesystem::path* g_own_folder = nullptr;

void RemoveOwnFolder() {
	if (g_own_folder == nullptr) return;
	std::error_code error;
	std::filesystem::remove_all(*g_own_folder, error);
}

std::filesystem::path MakeCopyFolder() {
	std::error_code       error;
	std::filesystem::path base;
	if (const char* runtime = std::getenv("XDG_RUNTIME_DIR"); runtime != nullptr && *runtime != '\0' &&
	                                                            std::filesystem::is_directory(Common::PathFromUtf8(runtime), error)) {
		base = Common::PathFromUtf8(runtime);
	} else {
		base = std::filesystem::temp_directory_path(error);
		if (error) return {};
	}
	const std::string  prefix = "kyty-movies-";
	const uint32_t     own    = LocalPlatform::CurrentProcessId();
	std::vector<std::filesystem::path> ended;
	for (std::filesystem::directory_iterator it(base, error), end; !error && it != end; it.increment(error)) {
		const auto name = Common::PathToString(it->path().filename());
		if (!name.starts_with(prefix) || name.size() == prefix.size() || name.size() > prefix.size() + 10) continue;
		uint64_t id     = 0;
		bool     digits = true;
		for (size_t i = prefix.size(); i < name.size() && digits; ++i) {
			digits = name[i] >= '0' && name[i] <= '9';
			id     = id * 10 + static_cast<uint64_t>(name[i] - '0');
		}
		if (!digits || id > UINT32_MAX) continue;
		if (id == own || !LocalPlatform::ProcessRunning(static_cast<uint32_t>(id))) ended.push_back(it->path());
	}
	for (const auto& folder: ended) {
		std::error_code gone;
		std::filesystem::remove_all(folder, gone); // (one another user's stays: then the name is taken, below)
	}
	auto folder = base / (prefix + std::to_string(own));
	error.clear();
	if (!std::filesystem::create_directory(folder, error) || error) return {};
	std::filesystem::permissions(folder, std::filesystem::perms::owner_all, std::filesystem::perm_options::replace, error);
	g_own_folder = new std::filesystem::path(folder);
	std::at_quick_exit(RemoveOwnFolder);
	std::atexit(RemoveOwnFolder);
	return folder;
}

const std::filesystem::path& CopyFolder() {
	static const std::filesystem::path folder = MakeCopyFolder();
	return folder;
}

// Writes the copy of `real` into the copies' folder (nothing if it can't be written). Its name holds a hash of the
// whole path: one name is in many folders (a voice stream in each language's).
std::filesystem::path WriteCopy(const std::filesystem::path& real, const std::string& name,
                                const std::vector<std::pair<const char*, size_t>>& parts) {
	const auto& folder = CopyFolder();
	if (folder.empty()) return {};
	char tag[24] = {};
	std::snprintf(tag, sizeof(tag), "%016llx", static_cast<unsigned long long>(std::hash<std::filesystem::path::string_type> {}(real.native())));
	const auto    copy = folder / ("kyty-movie-" + std::string(tag) + "-" + name);
	std::ofstream out(copy, std::ios::binary | std::ios::trunc);
	for (const auto& [data, size]: parts) out.write(data, static_cast<std::streamsize>(size));
	out.close();
	return out ? copy : std::filesystem::path {};
}

Cut MakeBinkCut(const std::filesystem::path& real, const std::string& name) {
	const auto fail = [&](const char* why) { return Fail(name, why); };
	Common::File in;
	if (!in.Open(real, Common::File::Mode::Read)) return fail("it could not be opened");
	const uint64_t size     = in.Size();
	uint32_t       head[12] = {};
	uint32_t       read     = 0;
	in.Read(head, sizeof(head), &read);
	if (read != sizeof(head)) return fail("its header is short");
	const uint32_t frames = head[2];
	const uint32_t tracks = head[10];
	if (head[0] != 0x6a32424bu) return fail("it isn't a Bink 2 movie of revision j");
	if (uint64_t {head[1]} + 8 != size || frames < 2 || head[4] != frames || tracks > 8) {
		return fail("its header doesn't fit");
	}
	const uint64_t table_at = 48 + 12 * uint64_t {tracks};
	uint32_t       first_two[2] = {};
	uint32_t       end_entry    = 0;
	if (!in.Seek(table_at)) return fail("its frame table can't be read");
	in.Read(first_two, sizeof(first_two), &read);
	if (read != sizeof(first_two) || !in.Seek(table_at + 4 * uint64_t {frames})) return fail("its frame table is short");
	in.Read(&end_entry, sizeof(end_entry), &read);
	const uint64_t first  = first_two[0] & ~1u;
	const uint64_t second = first_two[1] & ~1u;
	if (read != sizeof(end_entry) || (first_two[0] & 1u) == 0 || first != table_at + 4 * (uint64_t {frames} + 1) ||
	    second <= first || (end_entry & ~1u) != size) {
		return fail("its frame table doesn't fit");
	}
	const uint64_t frame_size = second - first;
	if (frame_size > (64u << 20)) return fail("its first frame is too large");
	std::vector<char> front(table_at);
	std::vector<char> frame(frame_size);
	in.Seek(0);
	in.Read(front.data(), static_cast<uint32_t>(front.size()), &read);
	if (read != front.size() || !in.Seek(first)) return fail("its header can't be read");
	in.Read(frame.data(), static_cast<uint32_t>(frame.size()), &read);
	if (read != frame.size()) return fail("its first frame can't be read");
	in.Close();

	// One frame: the header's size, frame counts and largest frame, a table of that frame and the end, the frame.
	const uint64_t copy_first = table_at + 8;
	const uint64_t copy_size  = copy_first + frame_size;
	const auto     put        = [&](size_t at, uint64_t v) {
		const auto word = static_cast<uint32_t>(v);
		std::memcpy(front.data() + at, &word, sizeof(word));
	};
	put(4, copy_size - 8);
	put(8, 1);
	put(12, frame_size);
	put(16, 1);
	const uint32_t table[2] = {static_cast<uint32_t>(copy_first) | 1u, static_cast<uint32_t>(copy_size)};

	const auto copy = WriteCopy(real, name, {{front.data(), front.size()},
	                                         {reinterpret_cast<const char*>(table), sizeof(table)},
	                                         {frame.data(), frame.size()}});
	if (copy.empty()) return fail("its copy could not be written");

	std::printf("Start-up movies: %s cut to its first frame (of %u; %llu bytes, the copy %llu): %s\n", name.c_str(),
	            frames, static_cast<unsigned long long>(size), static_cast<unsigned long long>(copy_size),
	            Common::PathToString(copy).c_str());
	std::fflush(stdout);
	return Cut {copy, copy_size};
}

// The copy of a sound stream `real` with its first few blocks. The layout is that of the game's streams: RIFF WAVE
// with a 'fmt ' chunk (extensible, ATRAC9; its block align is one superframe), a 'fact' chunk (the sample count, then
// the encoder's delay), and a 'data' chunk of whole blocks, the file's last. The copy keeps the chunks before 'data',
// says its sample count, and holds the first blocks: the stream plays and ends at once.
Cut MakeAt9Cut(const std::filesystem::path& real, const std::string& name) {
	const auto fail = [&](const char* why) { return Fail(name, why); };
	Common::File in;
	if (!in.Open(real, Common::File::Mode::Read)) return fail("it could not be opened");
	const uint64_t    size = in.Size();
	std::vector<char> head(static_cast<size_t>(std::min<uint64_t>(size, 4096)));
	uint32_t          read = 0;
	in.Read(head.data(), static_cast<uint32_t>(head.size()), &read);
	if (read != head.size() || head.size() < 12 || std::memcmp(head.data(), "RIFF", 4) != 0 ||
	    std::memcmp(head.data() + 8, "WAVE", 4) != 0) {
		return fail("it isn't a RIFF WAVE stream");
	}
	const auto word = [&](size_t at) {
		uint32_t v = 0;
		std::memcpy(&v, head.data() + at, sizeof(v));
		return v;
	};
	size_t   fact_at = 0;
	size_t   data_at = 0;
	uint32_t align   = 0;
	for (size_t at = 12; at + 8 <= head.size();) {
		const uint32_t length = word(at + 4);
		if (std::memcmp(head.data() + at, "fmt ", 4) == 0 && length >= 16 && at + 8 + 16 <= head.size()) {
			uint16_t tag = 0;
			uint16_t block = 0;
			std::memcpy(&tag, head.data() + at + 8, sizeof(tag));
			std::memcpy(&block, head.data() + at + 8 + 12, sizeof(block));
			if (tag != 0xfffe) return fail("its format isn't the extensible one of ATRAC9");
			align = block;
		} else if (std::memcmp(head.data() + at, "fact", 4) == 0 && length >= 8 && at + 16 <= head.size()) {
			fact_at = at;
		} else if (std::memcmp(head.data() + at, "data", 4) == 0) {
			data_at = at;
			break;
		}
		at += 8 + length + (length & 1u);
	}
	if (align == 0 || fact_at == 0 || data_at == 0) return fail("its chunks don't fit");
	const uint64_t data_length = word(data_at + 4);
	const uint64_t samples     = word(fact_at + 8);
	const uint64_t delay       = word(fact_at + 12);
	const uint64_t blocks      = data_length / align;
	if (data_at + 8 + data_length != size || data_length % align != 0 || blocks < 8 || samples == 0) {
		return fail("its data doesn't fit");
	}
	// Four blocks (four superframes, about 85 ms at 48 kHz), the samples they hold less the encoder's delay.
	const uint64_t keep         = 4;
	const uint64_t per_block    = (samples + delay + blocks - 1) / blocks;
	const uint64_t keep_bytes   = keep * align;
	const uint64_t keep_samples = keep * per_block > delay ? keep * per_block - delay : 1;
	std::vector<char> data(static_cast<size_t>(keep_bytes));
	if (!in.Seek(data_at + 8)) return fail("its data can't be read");
	in.Read(data.data(), static_cast<uint32_t>(data.size()), &read);
	if (read != data.size()) return fail("its data can't be read");
	in.Close();

	head.resize(data_at + 8);
	const auto put = [&](size_t at, uint64_t v) {
		const auto w = static_cast<uint32_t>(v);
		std::memcpy(head.data() + at, &w, sizeof(w));
	};
	put(4, head.size() + keep_bytes - 8);
	put(fact_at + 8, std::min(samples, keep_samples));
	put(data_at + 4, keep_bytes);
	const auto copy = WriteCopy(real, name, {{head.data(), head.size()}, {data.data(), data.size()}});
	if (copy.empty()) return fail("its copy could not be written");

	const uint64_t copy_size = head.size() + keep_bytes;
	std::printf("Start-up movies: %s cut to its first %llu blocks (of %llu; %llu bytes, the copy %llu): %s\n", name.c_str(),
	            static_cast<unsigned long long>(keep), static_cast<unsigned long long>(blocks),
	            static_cast<unsigned long long>(size), static_cast<unsigned long long>(copy_size),
	            Common::PathToString(copy).c_str());
	std::fflush(stdout);
	return Cut {copy, copy_size};
}

// The cuts made, by the real file's path, and their copies' paths in UTF-8 (IsCopy).
struct Cuts {
	std::mutex                                               mutex;
	std::map<std::filesystem::path::string_type, Cut>        by_real;
	std::set<std::string, std::less<>>                       copies;
};
Cuts& TheCuts() {
	static Cuts cuts;
	return cuts;
}

// The cut of `real` if it is one of the files KYTY_SKIP_INTRO cuts (nothing otherwise), made at the first need.
const Cut* CutOf(const std::filesystem::path& real, std::string* name) {
	if (Names().empty()) return nullptr;
	const auto kind = KindOf(real.native());
	if (kind == Kind::None) return nullptr;
	*name = Lower(Common::PathToString(real.filename())); // (UTF-8: a name the ANSI code page lacks doesn't throw)
	if (std::find(Names().begin(), Names().end(), *name) == Names().end()) return nullptr;
	// (Asked only now: the game's identity is known once it reads its own files, and the answer is kept.)
	if (!Libs::Graphics::DemonsSouls::IsSupportedGame()) return nullptr;
	auto&           cuts = TheCuts();
	std::lock_guard lock(cuts.mutex);
	auto [it, added] = cuts.by_real.try_emplace(real.native());
	if (added) {
		it->second = kind == Kind::Bink ? MakeBinkCut(real, *name) : MakeAt9Cut(real, *name);
		if (!it->second.copy.empty()) cuts.copies.insert(Common::PathToString(it->second.copy));
	}
	return &it->second;
}

} // namespace

std::filesystem::path RedirectRead(const std::filesystem::path& real) {
	std::string name;
	const auto* cut = CutOf(real, &name);
	if (cut == nullptr) return {};
	Note(name, cut->copy.empty() ? "opened as it is" : "opened, cut short");
	return cut->copy;
}

bool IsCopy(std::string_view host_path) {
	if (Names().empty()) return false;
	auto&           cuts = TheCuts();
	std::lock_guard lock(cuts.mutex);
	return cuts.copies.find(host_path) != cuts.copies.end();
}

bool SkipsSplashScreens() {
	return Mode() != 0;
}

std::optional<uint64_t> RedirectedSize(const std::filesystem::path& real) {
	std::string name;
	const auto* cut = CutOf(real, &name);
	if (cut == nullptr || cut->copy.empty()) return std::nullopt;
	return cut->size;
}

} // namespace Loader::StartupMovies
