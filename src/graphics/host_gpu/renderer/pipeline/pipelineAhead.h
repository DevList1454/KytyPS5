#ifndef EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_PIPELINEAHEAD_H_
#define EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_PIPELINEAHEAD_H_

// KYTY_PIPELINE_AHEAD (live pipeline_ahead): the pipelines the release's recorded play holds of hidden scenery's shaders
// (KYTY_HIDDEN_AHEAD names them, cache/hiddenAhead.h), made of the static store by its helper (shaderAhead.h) before their draws. A
// new player's session has made none: the frame in which a hall of Demon's Souls comes into view fetched 91 one by one at their
// first draws, 20 ms, all of them recorded and stored (KytyPS5 v3 S391). The record, which the shader prefetch reads for its
// programs, names for each pair of shaders which translations play drew it with and in which state: 3.5 for a pair on average, of
// which up to four are fetched, those first whose state most of the session's last 400 pipelines had.
//
// A pair the warmup made a pipeline of gets none (NoteMade): a returning player's own recording has what they draw with it, and none
// of 510 fetched beside it in a walk was used (KytyPS5 v3 S393).
//
// The game's cache holds a pipeline for each pair of shader ids, so it wants several of one content: two shaders often have
// one translation, and so do two forms of one (42 of that frame's 99, S392). One is fetched for each recorded pipeline, not
// for each content, and any of a content serves any draw of it (Recorded::Take).
//
// A draw takes one only where every input a pipeline is made of is the same (Drawn, Recorded::Take): the state, the target
// formats, the vertex input and both stages' static inputs by value, what creation reads of both programs by value, and
// their SPIR-V by its hash and size. So the record, its order and the names decide what is fetched, never what is drawn.
// What the store doesn't hold is not made (PipelineBuild::Stored), and a draw whose pipeline isn't there makes it itself.

#include "graphics/host_gpu/renderer/pipeline/moduleStore.h"
#include "graphics/host_gpu/renderer/pipeline/pipelineCache.h"
#include "graphics/host_gpu/renderer/pipeline/shaderAhead.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <memory>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace LocalShaderWarmup {
struct Record;
}

namespace Libs::Graphics::PipelineAhead {

using CompiledInfo = ShaderRecompiler::IR::CompiledShaderInfo;

// Where a translation's SPIR-V is: a stored module of it, or a place in a scratch file (the shader prefetch's).
struct Place {
	vk::ShaderModule           module = nullptr;
	uint64_t                   file = 0, offset = 0;
	uint32_t                   stored = 0;
	bool                       compressed = false;
	bool                       kept       = false; // from an earlier session's file: its hash is checked before use
	PipelineKeyIds::Identifier identifier;
	ModuleStore::Content       content;
};

// A recorded translation of one program (its specialization and push data start): what its pipelines are made with. The
// record gives its inputs; who translates it (the prefetch, the warmup, a lookup) offers the rest, once (Recorded::Offer),
// and nothing of it changes after.
struct Form {
	ShaderType          stage = ShaderType::Unknown;
	uint64_t            hash  = 0;                 // the shader's
	uint64_t            static_digest = 0;         // of its static inputs (BuildStageStaticKey)
	uint32_t            inputs = 0, input_words = 0; // its record without the code, in Recorded's words
	std::atomic<uint32_t>               offered {0}; // 0 not yet, 1 being written, 2 there
	std::unique_ptr<const uint32_t[]>   program;     // what pipeline creation reads of it, nothing else (Pack; the first word: how many)
	Place                               place;
	std::atomic<VkShaderModule>         module {VK_NULL_HANDLE}; // the stored module helpers use, made at the first one
	std::atomic<bool>                   damaged {false};         // its SPIR-V doesn't read back as it was written

	[[nodiscard]] bool There() const noexcept { return offered.load(std::memory_order_acquire) == 2; }
};

// The fixed state of a recorded graphics pipeline (the release's 10,624 have 63).
struct FixedState {
	PipelineRenderingState   rendering;
	PipelineVertexInputState vertex_input;
	PipelineStaticParameters static_params;
};

// The shaders a pipeline is of, by their hashes as the game's lists name them: a vertex shader and its pixel shader (0:
// none), or a compute shader (`first` ComputePair).
struct PairKey {
	static constexpr uint64_t ComputePair = ~uint64_t {0};
	uint64_t                  first = 0, second = 0;
	bool                      operator==(const PairKey&) const = default;
};

// The pipeline a draw or dispatch needs, by all it is made of. Points into the caller's own.
struct Drawn {
	uint64_t                                  digest = 0; // its content: all below but the programs (0: a module's hash is not known)
	PairKey                                   pair;
	uint32_t                                  state  = UINT32_MAX; // the record's, where it has it
	const PipelineRenderingState*             rendering     = nullptr;
	const PipelineVertexInputState*           vertex_input  = nullptr;
	const PipelineStaticParameters*           static_params = nullptr; // (these three null: a compute pipeline)
	std::array<ModuleStore::Content, 2>       content;                 // the vertex or compute shader's, the pixel shader's
	std::array<std::vector<uint32_t>, 2>      static_key;
	std::array<const CompiledInfo*, 2>        program {};
};

class PipelineJob;

enum class Outcome { NotAsked, NotReady, Failed, Different, Taken };
// Why no job was asked for: the record hasn't the pipeline, its shaders weren't named (or not since it was let go), one of
// them isn't translated in the recorded form yet, there was no room or memory, it isn't among those fetched for its pair,
// the stores don't hold it, or it is a twin the record lacks: of a content the game has a pipeline of, and the record holds
// no more of it for these shaders.
enum class Missing { None, Record, Name, Form, Room, Choice, Store, Twin };
// Whether there is memory for pipelines nobody has drawn yet. The PC's decides for all; the video memory for compute ones
// alone, since a graphics pipeline takes almost none (PipelineCache's warmup caps them so too).
struct Room {
	bool graphics = true, compute = true;
};
struct Answer {
	Outcome     outcome  = Outcome::NotAsked;
	Missing     missing  = Missing::None; // (NotAsked)
	bool        twin     = false;         // the game had a pipeline of its content already
	bool        lent     = false;         // (Taken) made of another pair's shaders: a crash report has it under their names
	StoredUnder stored;                   // (Taken: what the helper found it under)
};

class Recorded {
public:
	static constexpr uint32_t None = UINT32_MAX;

	explicit Recorded(GraphicContext& graphics): m_graphics(graphics) {}
	~Recorded();
	Recorded(const Recorded&)            = delete;
	Recorded& operator=(const Recorded&) = delete;

	// --- While the record is read, on one thread, before any other looks. ---
	// The form of a record's translation, by its digest as a lookup has it and its push data start; `record` is used up.
	uint32_t ListForm(uint64_t form, uint32_t push_cursor, LocalShaderWarmup::Record& record);
	// The recorded pipelines (`forms`: each record's form, None where it has none), and the line that says what is there.
	void     AddPipelines(std::span<const std::vector<uint32_t>> recipes, std::span<const uint32_t> forms);

	// --- Any thread, from then on. ---
	// Whether a recorded form waits for its translation; and the translation, from who made it.
	[[nodiscard]] bool Wants(uint64_t form, uint32_t push_cursor) const;
	void               Offer(uint64_t form, uint32_t push_cursor, const CompiledInfo& program, const Place& place);
	[[nodiscard]] Drawn Graphics(const PipelineRenderingState& rendering, const PipelineVertexInputState& vertex_input,
	                             const PipelineStaticParameters& static_params, const ShaderVertexInputInfo& vertex,
	                             vk::ShaderModule vertex_module, const ShaderPixelInputInfo* pixel, vk::ShaderModule pixel_module) const;
	[[nodiscard]] static Drawn Compute(const ShaderComputeInputInfo& compute, vk::ShaderModule module);

	// --- Under the pipeline cache's m_mutex. ---
	// A draw's shaders named by hidden scenery: the jobs for their recorded pipelines that aren't asked for nor made. `asking`:
	// all that is wanted is named in one after another (PipelineCache::AskAhead).
	void Name(const ShaderAhead::Name& name, uint32_t asking, Room room, std::vector<ShaderAhead::Asked>& jobs);
	// The game's cache lacks `drawn` and gets it now: a helper's into `pipeline` (Taken), or why there is none, and the caller
	// makes it. Either way one of its pair's recorded pipelines of that content is over: not fetched (again).
	Answer Take(const Drawn& drawn, PipelineCache::Pipeline& pipeline);
	// The game's cache got a pipeline of this content for these shaders from elsewhere (the warmup): one of the pair's is over
	// too, and no more of the pair's are fetched. Returns a helper's that is wanted no more: the caller's to release.
	std::shared_ptr<ShaderAhead::Job> NoteMade(uint64_t digest, const PairKey& pair);
	// After an asking's last name: what it didn't name let go, into `gone`, a part at a time (`room`: what may be held, nothing with
	// the switch at 0).
	void LetGo(uint32_t asking, Room room, ShaderAhead::Walk& walk, std::vector<std::shared_ptr<ShaderAhead::Job>>& gone);
	[[nodiscard]] size_t Held() const noexcept { return m_asked.size(); }

private:
	friend class PipelineJob;
	struct KeyHash {
		size_t operator()(const PairKey& key) const noexcept { return static_cast<size_t>(key.first * 0x9e3779b97f4a7c15ull ^ key.second); }
	};
	// A recorded pipeline. `step`: not chosen among its pair's; chosen, not asked for now; asked for; the game has it (or one
	// of its content for its pair: which of them doesn't matter); not in the stores. `round`: its place among those chosen.
	enum Step : uint8_t { Idle, Chosen, Asked, Over, Lacking };
	struct Recipe {
		uint32_t first = None, pixel = None, state = None; // (forms: the vertex or compute shader's, the pixel shader's)
		uint32_t newest = 0;                               // its last place in the record
		uint64_t digest = 0;                               // its content's (Drawn's), once its forms are there (ContentOf)
		uint8_t  step = Idle, round = 0;
		bool     had  = false;                             // it has been asked for
	};
	struct Pair {
		uint32_t first = 0, count = 0; // its recipes
		uint32_t named = 0;            // the asking that named it last
		bool     met    = false;
		bool     made   = false;       // the warmup made a pipeline of it: none is fetched
		bool     turned = false;       // turned down at its last name: no room or no memory
	};
	struct HeldPipeline {
		std::shared_ptr<PipelineJob> job;
		uint32_t                     recipe = 0;
		Pair*                        pair   = nullptr;
		bool                         its_own = true; // made of this recipe's forms, not another's of its content (Take)
	};
	using HeldMap = std::unordered_multimap<uint64_t, HeldPipeline>;
	static constexpr uint32_t PerPair     = 4;    // pipelines fetched for a pair (KytyPS5 v3 S391: 94-96 % of what is drawn)
	static constexpr uint32_t History     = 400;  // the last pipelines drawn whose states count
	// What is held unused (NVIDIA's driver takes ~220 KB of RAM each, scene-tags.h). The nearest scenery is named first; the last
	// quarter is for the first two of a pair. (All that a hall and what lies round it names: 330 pairs the session hadn't met.)
	static constexpr uint32_t Keep        = 1000, KeepLater = 750;

	void     NamePair(const PairKey& key, uint32_t asking, bool room, std::vector<ShaderAhead::Asked>& jobs);
	void     Choose(Pair& pair);
	void     Ask(Recipe& recipe, Pair& pair, std::vector<ShaderAhead::Asked>& jobs);
	// Where one that came to nothing goes back to: asked for with the next name, or not (a pair the warmup made a pipeline of).
	static Step Again(const Pair& pair) { return pair.made ? Idle : Chosen; }
	void     LetGo(HeldMap::iterator held, std::vector<std::shared_ptr<ShaderAhead::Job>>& gone);
	void     Lacks(Recipe& recipe, const HeldPipeline& held);
	[[nodiscard]] std::span<Recipe> Of(const Pair& pair) { return std::span(m_recipes).subspan(pair.first, pair.count); }
	[[nodiscard]] Pair*             PairOf(const PairKey& key);
	std::shared_ptr<PipelineJob>    UseUp(Pair& pair, uint64_t digest);
	[[nodiscard]] bool     There(const Recipe& recipe) const;
	[[nodiscard]] uint64_t ContentOf(Recipe& recipe) const;
	[[nodiscard]] Missing  WhyNot(const Drawn& drawn, Pair* pair, bool twin);
	uint32_t StateOf(const PipelineRenderingState& rendering, const PipelineVertexInputState& vertex_input,
	                 const PipelineStaticParameters& static_params, uint64_t& digest) const;
	static uint64_t        Digest(uint64_t state, const std::array<ModuleStore::Content, 2>& content, const std::array<uint64_t, 2>& keys);

	GraphicContext& m_graphics;
	// Read-only once the record is read (but for what Offer writes in a form).
	std::deque<Form>                                 m_forms;
	std::unordered_map<PairKey, uint32_t, KeyHash>   m_by_form; // (a form's digest and push data start)
	std::vector<uint32_t>                            m_words;
	std::vector<FixedState>                          m_states;
	std::vector<uint64_t>                            m_state_digests;
	std::unordered_map<uint64_t, uint32_t>           m_by_state;
	// Under the cache's m_mutex.
	std::unordered_map<PairKey, Pair, KeyHash>       m_pairs;
	std::vector<Recipe>                              m_recipes;
	HeldMap                                          m_asked;   // by their content
	std::unordered_set<uint64_t>                     m_made;    // the contents the game got a pipeline of, since this record is there
	std::unordered_set<uint64_t>                     m_lacking; // the contents the stores don't hold
	// The pipelines the game had for a pair before the form of its recorded one was known, by their content (Ask).
	std::unordered_multimap<uint64_t, const Pair*>   m_early;
	std::vector<uint32_t>                            m_state_draws;
	std::array<uint32_t, History>                    m_history {};
	uint32_t                                         m_drawn = 0;
	Room                                             m_room; // (LetGo's last)
};

} // namespace Libs::Graphics::PipelineAhead

#endif // EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_PIPELINEAHEAD_H_
