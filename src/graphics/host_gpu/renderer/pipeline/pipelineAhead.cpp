#include "graphics/host_gpu/renderer/pipeline/pipelineAhead.h"

#include "common/assert.h"
#include "graphics/host_gpu/graphicContext.h"
#include "graphics/shader/recompiler/ShaderRecompiler.h"

#include "device-fault.h"
#include "live-counters.h"
#include "local-platform.h"
#include "shader-warmup-cache.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <utility>
#include <xxhash.h>

namespace Libs::Graphics::PipelineAhead {

namespace {

uint64_t DigestWords(std::span<const uint32_t> words) {
	return XXH3_64bits(words.data(), words.size_bytes());
}

// What pipeline creation reads of a translated program (CreatePipelineInternal in shaders.cpp, its layouts, and the rect
// list's shaders, BuildRectListShaders): the stage, the wave size, the descriptor bindings, the components fetched of each
// vertex attribute, the parameters exported and read. The hash and the table flag are for its log lines. Creation reading
// more of it one day needs it here and in SameProgram.
// All of it in words, one after another: the record keeps 20,000 of them (some 40 words each, where a CompiledInfo and its
// vectors take 1.2 KB), and two are compared as they lie.
bool IsParameter(const ShaderRecompiler::IR::StageInput& input) {
	return input.kind == ShaderRecompiler::IR::StageInputKind::Parameter;
}
constexpr size_t HashWords = 2; // (the shader's, which follow the number of words)
void Pack(const CompiledInfo& program, std::vector<uint32_t>& words) {
	words.assign({0u, static_cast<uint32_t>(program.shader_hash), static_cast<uint32_t>(program.shader_hash >> 32u),
	              static_cast<uint32_t>(program.stage), program.wave_size, program.param_export_mask, program.table_mode ? 1u : 0u});
	const auto& fetched = program.info.vertex_fetch_components;
	static_assert(sizeof(fetched) % sizeof(uint32_t) == 0);
	words.resize(words.size() + sizeof(fetched) / sizeof(uint32_t));
	std::memcpy(&words[words.size() - sizeof(fetched) / sizeof(uint32_t)], fetched.data(), sizeof(fetched));
	words.push_back(static_cast<uint32_t>(program.bindings.descriptors.size()));
	for (const auto& binding: program.bindings.descriptors) {
		words.push_back(static_cast<uint32_t>(binding.kind));
		words.push_back(static_cast<uint32_t>(binding.resources.size()));
		words.insert(words.end(), binding.resources.begin(), binding.resources.end());
	}
	for (const auto& input: program.info.inputs)
		if (IsParameter(input)) words.push_back(input.location);
	words[0] = static_cast<uint32_t>(words.size());
}
CompiledInfo Unpack(const uint32_t* words) {
	CompiledInfo          info;
	const uint32_t* const end = words + words[0];
	info.shader_hash          = words[1] | uint64_t {words[2]} << 32u;
	info.stage                = static_cast<ShaderType>(words[3]);
	info.wave_size            = words[4];
	info.param_export_mask    = words[5];
	info.table_mode           = words[6] != 0;
	auto& fetched             = info.info.vertex_fetch_components;
	std::memcpy(fetched.data(), words + 7, sizeof(fetched));
	const uint32_t* at = words + 7 + sizeof(fetched) / sizeof(uint32_t);
	info.bindings.descriptors.resize(*at++);
	for (auto& binding: info.bindings.descriptors) {
		binding.kind         = static_cast<decltype(binding.kind)>(*at++);
		const uint32_t count = *at++;
		binding.resources.assign(at, at + count);
		at += count;
	}
	for (; at != end; ++at) info.info.inputs.push_back({.kind = ShaderRecompiler::IR::StageInputKind::Parameter, .location = *at});
	return info;
}
// Whether creation reads the same of both (`kept`: Pack's). Not the shader's hash: two shaders of one translation have one pipeline.
bool SameProgram(const uint32_t* kept, const CompiledInfo& drawn) {
	thread_local std::vector<uint32_t> words;
	Pack(drawn, words);
	return kept[0] == words[0] &&
	       std::memcmp(kept + 1 + HashWords, words.data() + 1 + HashWords, (words.size() - 1 - HashWords) * sizeof(uint32_t)) == 0;
}

// A form's stored module, for a helper: made of its place the first time (one of two made at once is left over: an entry of
// 88 bytes). Null: its SPIR-V doesn't read back.
vk::ShaderModule ModuleOf(Form& form) {
	if (const auto made = form.module.load(std::memory_order_acquire); made != VK_NULL_HANDLE) return vk::ShaderModule(made);
	if (form.damaged.load(std::memory_order_relaxed)) return nullptr;
	auto& place = form.place;
	auto  module = place.module;
	if (!module) {
		auto identifier = place.identifier;
		if (place.kept) {
			// (Written by an earlier session: whole, or the driver's key of it is another shader's.)
			std::vector<uint32_t> spirv(place.content.words);
			const auto            bytes = spirv.size() * sizeof(uint32_t);
			std::vector<char>     packed(place.compressed ? place.stored : 0u);
			const bool            read =
			    place.compressed ? LocalPlatform::ReadScratchFile(place.file, place.offset, packed.data(), packed.size()) &&
			                           ZstdUnpack(packed, spirv.data(), bytes)
			                     : LocalPlatform::ReadScratchFile(place.file, place.offset, spirv.data(), bytes);
			if (!read || XXH3_64bits(spirv.data(), bytes) != place.content.hash) {
				form.damaged.store(true, std::memory_order_relaxed);
				return nullptr;
			}
			identifier = PipelineKeyIds::Of(spirv);
		}
		module = ModuleStore::AddFrom(place.file, place.offset, place.stored, place.content.words, place.compressed, identifier,
		                              place.content.hash);
		if (!module) return nullptr;
		// (As StoredModule: where identities are made, for the cache blobs or the source log.)
		if (ModuleSpirvHashesRecorded())
			NotePipelineKeyModule(module, form.hash, place.content.hash, place.content.words * sizeof(uint32_t));
	}
	VkShaderModule none = VK_NULL_HANDLE;
	const auto     mine = static_cast<VkShaderModule>(module);
	return form.module.compare_exchange_strong(none, mine, std::memory_order_acq_rel) ? module : vk::ShaderModule(none);
}

} // namespace

// One recorded pipeline made of the stores. It reads its forms, its state and the record's words, which stay as they are for
// the record's life; the helpers are joined before the record goes.
class PipelineJob final: public ShaderAhead::Job {
public:
	PipelineJob(Recorded& from, const Recorded::Recipe& recipe)
	    : m_record(from), m_forms {&from.m_forms[recipe.first], recipe.pixel != Recorded::None ? &from.m_forms[recipe.pixel] : nullptr},
	      m_state(recipe.state != Recorded::None ? &from.m_states[recipe.state] : nullptr) {}
	~PipelineJob() override {
		if (!pipeline.pipeline) return;
		DeviceFault::ForgetPipeline(static_cast<VkPipeline>(pipeline.pipeline));
		m_record.m_graphics.device.destroyPipeline(pipeline.pipeline, nullptr);
	}

	// Whether this is the pipeline `drawn` needs: every input of it the same. (Once Done.)
	[[nodiscard]] bool Is(const Drawn& drawn) const {
		if ((m_state == nullptr) != (drawn.rendering == nullptr)) return false;
		if (m_state != nullptr && !(m_state->rendering == *drawn.rendering && m_state->vertex_input == *drawn.vertex_input &&
		                            m_state->static_params == *drawn.static_params))
			return false;
		for (size_t i = 0; i < m_forms.size(); ++i) {
			const auto* form = m_forms[i];
			if ((form == nullptr) != (drawn.program[i] == nullptr)) return false;
			if (form == nullptr) continue;
			if (!(form->place.content == drawn.content[i]) || m_static_key[i] != drawn.static_key[i] ||
			    !SameProgram(form->program.get(), *drawn.program[i]))
				return false;
		}
		return true;
	}

	PipelineCache::Pipeline pipeline;
	StoredUnder             stored;
	bool                    absent = false; // (Failed) the stores hold none; else a form is damaged, creation gave up or the driver refused

private:
	bool Run() override {
		std::array<vk::ShaderModule, 2>          modules;
		std::array<LocalShaderWarmup::Record, 2> records;
		std::array<CompiledInfo, 2>              programs;
		for (size_t i = 0; i < m_forms.size(); ++i) {
			auto* form = m_forms[i];
			if (form == nullptr) continue;
			modules[i] = ModuleOf(*form);
			if (!modules[i]) return false;
			LocalShaderWarmup::Reader reader {std::span<const uint32_t>(m_record.m_words).subspan(form->inputs, form->input_words)};
			if (!LocalShaderWarmup::Visit(reader, records[i])) return false;
			programs[i] = Unpack(form->program.get());
		}
		auto& graphics = m_record.m_graphics;
		if (m_state == nullptr) {
			auto& compute         = records[0].compute;
			compute.stage.program = &programs[0];
			BuildStageStaticKey(compute, m_static_key[0]);
			CreatePipelineInternal(graphics, pipeline, compute, modules[0], nullptr, PipelineBuild::Stored);
		} else {
			auto& vertex         = records[0].vertex;
			auto& pixel          = records[1].pixel;
			vertex.stage.program = &programs[0];
			BuildStageStaticKey(vertex, m_static_key[0]);
			if (m_forms[1] != nullptr) {
				pixel.stage.program = &programs[1];
				BuildStageStaticKey(pixel, m_static_key[1]);
			}
			// (A program's id is for the log's lines alone.)
			CreatePipelineInternal(graphics, pipeline, m_state->rendering, m_state->vertex_input, vertex, {1, modules[0]},
			                       m_forms[1] != nullptr ? &pixel : nullptr,
			                       m_forms[1] != nullptr ? ShaderProgram {2, modules[1]} : ShaderProgram {}, m_state->static_params,
			                       nullptr, false, PipelineBuild::Stored);
		}
		stored = LastPipelineStoredUnder();
		absent = !pipeline.pipeline && AbsentFromStores(graphics, stored);
		return pipeline.pipeline && pipeline.pipeline_layout;
	}

	Recorded&                            m_record;
	const std::array<Form*, 2>           m_forms;
	const FixedState* const              m_state;
	std::array<std::vector<uint32_t>, 2> m_static_key; // (as the draw builds its own: Drawn::static_key)
};

Recorded::~Recorded() = default;

uint64_t Recorded::Digest(uint64_t state, const std::array<ModuleStore::Content, 2>& content, const std::array<uint64_t, 2>& keys) {
	const std::array<uint64_t, 7> parts {state,           content[0].hash, content[0].words, content[1].hash,
	                                     content[1].words, keys[0],         keys[1]};
	const auto digest = XXH3_64bits(parts.data(), sizeof(parts));
	return digest != 0 ? digest : 1;
}

uint32_t Recorded::StateOf(const PipelineRenderingState& rendering, const PipelineVertexInputState& vertex_input,
                           const PipelineStaticParameters& static_params, uint64_t& digest) const {
	// (As a recipe holds it, field by field: its words after the three shaders.)
	LocalShaderWarmup::PipelineRecord record;
	record.vertex       = 0;
	record.pixel        = 0;
	record.rendering    = rendering;
	record.vertex_input = vertex_input;
	record.state        = static_params;
	LocalShaderWarmup::Writer writer;
	(void)LocalShaderWarmup::VisitPipeline(writer, record);
	digest           = DigestWords(writer.words);
	const auto found = m_by_state.find(digest);
	return found != m_by_state.end() ? found->second : None;
}

uint32_t Recorded::ListForm(uint64_t form, uint32_t push_cursor, LocalShaderWarmup::Record& record) {
	const auto [known, added] = m_by_form.try_emplace({form, push_cursor}, static_cast<uint32_t>(m_forms.size()));
	if (!added) return known->second;
	auto& made         = m_forms.emplace_back();
	made.stage         = record.stage;
	made.hash          = record.hash;
	made.static_digest = DigestWords(record.static_key);
	// Its inputs kept as a record without its code, its key and its specialization (which the program made of them holds).
	record.code.assign(1, 0u);
	record.back_code.clear();
	record.static_key.clear();
	record.specialization = {};
	LocalShaderWarmup::Writer writer;
	(void)LocalShaderWarmup::Visit(writer, record);
	made.inputs      = static_cast<uint32_t>(m_words.size());
	made.input_words = static_cast<uint32_t>(writer.words.size());
	m_words.insert(m_words.end(), writer.words.begin(), writer.words.end());
	return known->second;
}

void Recorded::AddPipelines(std::span<const std::vector<uint32_t>> recipes, std::span<const uint32_t> forms) {
	const auto begin   = ShaderAhead::NowNs();
	const auto form_of = [&](uint32_t record) { return record < forms.size() ? forms[record] : None; };
	std::unordered_map<PairKey, std::vector<Recipe>, KeyHash> pairs;
	for (uint32_t i = 0; i < recipes.size(); ++i) {
		LocalShaderWarmup::PipelineRecord record;
		LocalShaderWarmup::Reader         reader {recipes[i]};
		if (!LocalShaderWarmup::VisitPipeline(reader, record)) continue;
		Recipe recipe;
		recipe.newest = i;
		PairKey key {PairKey::ComputePair, 0};
		if (record.compute != LocalShaderWarmup::NoShader) {
			recipe.first = form_of(record.compute);
			if (recipe.first == None) continue;
			key.second = m_forms[recipe.first].hash;
		} else {
			recipe.first = form_of(record.vertex);
			recipe.pixel = record.pixel != LocalShaderWarmup::NoShader ? form_of(record.pixel) : None;
			if (recipe.first == None || (record.pixel != LocalShaderWarmup::NoShader && recipe.pixel == None)) continue;
			key             = {m_forms[recipe.first].hash, recipe.pixel != None ? m_forms[recipe.pixel].hash : 0};
			uint64_t digest = 0;
			recipe.state    = StateOf(record.rendering, record.vertex_input, record.state, digest);
			if (recipe.state == None) {
				recipe.state = static_cast<uint32_t>(m_states.size());
				m_by_state.emplace(digest, recipe.state);
				m_states.push_back({record.rendering, record.vertex_input, record.state});
				m_state_digests.push_back(digest);
			}
		}
		auto&      list = pairs[key];
		const auto same = std::ranges::find_if(list, [&](const Recipe& other) {
			return other.first == recipe.first && other.pixel == recipe.pixel && other.state == recipe.state;
		});
		if (same != list.end()) same->newest = i;
		else list.push_back(recipe);
	}
	size_t computes = 0;
	m_pairs.reserve(pairs.size());
	for (const auto& [key, list]: pairs) {
		m_pairs.emplace(key, Pair {.first = static_cast<uint32_t>(m_recipes.size()), .count = static_cast<uint32_t>(list.size())});
		m_recipes.insert(m_recipes.end(), list.begin(), list.end());
		computes += key.first == PairKey::ComputePair ? list.size() : 0;
	}
	m_state_draws.assign(m_states.size(), 0);
	m_asked.reserve(Keep); // (or it grows under the cache's lock)
	m_history.fill(None);
	m_words.shrink_to_fit();
	std::printf("Pipelines ahead: the release's record: %zu graphics pipelines and %zu compute ones, %zu shader pairs, %zu forms, "
	            "%zu states, %zu KiB of inputs, at most %u held unused, listed in %lld ms (KYTY_PIPELINE_AHEAD)\n",
	            m_recipes.size() - computes, computes, m_pairs.size(), m_forms.size(), m_states.size(),
	            m_words.size() * sizeof(uint32_t) >> 10u, Keep, static_cast<long long>((ShaderAhead::NowNs() - begin) / 1000000));
	std::fflush(stdout);
}

bool Recorded::Wants(uint64_t form, uint32_t push_cursor) const {
	const auto found = m_by_form.find({form, push_cursor});
	return found != m_by_form.end() && m_forms[found->second].offered.load(std::memory_order_relaxed) == 0;
}

void Recorded::Offer(uint64_t form, uint32_t push_cursor, const CompiledInfo& program, const Place& place) {
	const auto found = m_by_form.find({form, push_cursor});
	if (found == m_by_form.end() || place.content.hash == 0 || place.content.words == 0) return;
	auto&    wanted = m_forms[found->second];
	uint32_t none   = 0;
	if (wanted.stage != program.stage || !wanted.offered.compare_exchange_strong(none, 1, std::memory_order_acq_rel)) return;
	thread_local std::vector<uint32_t> words;
	Pack(program, words);
	auto kept = std::make_unique_for_overwrite<uint32_t[]>(words.size());
	std::memcpy(kept.get(), words.data(), words.size() * sizeof(uint32_t));
	wanted.program = std::move(kept);
	wanted.place   = place;
	wanted.offered.store(2, std::memory_order_release);
}

Drawn Recorded::Graphics(const PipelineRenderingState& rendering, const PipelineVertexInputState& vertex_input,
                         const PipelineStaticParameters& static_params, const ShaderVertexInputInfo& vertex,
                         vk::ShaderModule vertex_module, const ShaderPixelInputInfo* pixel, vk::ShaderModule pixel_module) const {
	Drawn drawn;
	drawn.rendering     = &rendering;
	drawn.vertex_input  = &vertex_input;
	drawn.static_params = &static_params;
	drawn.program       = {vertex.stage.program, pixel != nullptr ? pixel->stage.program : nullptr};
	drawn.pair          = {vertex.stage.program->shader_hash, pixel != nullptr ? pixel->stage.program->shader_hash : 0};
	drawn.content       = {ModuleStore::Of(vertex_module), pixel != nullptr ? ModuleStore::Of(pixel_module) : ModuleStore::Content {}};
	if (drawn.content[0].hash == 0 || (pixel != nullptr && drawn.content[1].hash == 0)) return drawn;
	std::array<uint64_t, 2> keys {};
	BuildStageStaticKey(vertex, drawn.static_key[0]);
	keys[0] = DigestWords(drawn.static_key[0]);
	if (pixel != nullptr) {
		BuildStageStaticKey(*pixel, drawn.static_key[1]);
		keys[1] = DigestWords(drawn.static_key[1]);
	}
	uint64_t state = 0;
	drawn.state    = StateOf(rendering, vertex_input, static_params, state);
	drawn.digest   = Digest(state, drawn.content, keys);
	return drawn;
}

Drawn Recorded::Compute(const ShaderComputeInputInfo& compute, vk::ShaderModule module) {
	Drawn drawn;
	drawn.program = {compute.stage.program, nullptr};
	drawn.pair    = {PairKey::ComputePair, compute.stage.program->shader_hash};
	drawn.content = {ModuleStore::Of(module), {}};
	if (drawn.content[0].hash == 0) return drawn;
	BuildStageStaticKey(compute, drawn.static_key[0]);
	drawn.digest = Digest(0, drawn.content, {DigestWords(drawn.static_key[0]), 0});
	return drawn;
}

bool Recorded::There(const Recipe& recipe) const {
	return m_forms[recipe.first].There() && (recipe.pixel == None || m_forms[recipe.pixel].There());
}

// The digest of what a recorded pipeline is made of, as a draw's (0: not known, one of its forms isn't translated yet).
uint64_t Recorded::ContentOf(Recipe& recipe) const {
	if (recipe.digest != 0 || !There(recipe)) return recipe.digest;
	const auto& first = m_forms[recipe.first];
	const auto* pixel = recipe.pixel != None ? &m_forms[recipe.pixel] : nullptr;
	recipe.digest     = Digest(recipe.state != None ? m_state_digests[recipe.state] : 0,
	                           {first.place.content, pixel != nullptr ? pixel->place.content : ModuleStore::Content {}},
	                           {first.static_digest, pixel != nullptr ? pixel->static_digest : 0});
	return recipe.digest;
}

Recorded::Pair* Recorded::PairOf(const PairKey& key) {
	const auto found = m_pairs.find(key);
	return found != m_pairs.end() ? &found->second : nullptr;
}

void Recorded::Name(const ShaderAhead::Name& name, uint32_t asking, Room room, std::vector<ShaderAhead::Asked>& jobs) {
	if (name.vertex == 0) return;
	NamePair({name.vertex, name.pixel}, asking, room.graphics, jobs);
	// (A draw can run without the pixel shader its registers name: DrawHasActivePixelShader. The release has 3 vertex
	// shaders recorded so, 9 pipelines.)
	if (name.pixel != 0) NamePair({name.vertex, 0}, asking, room.graphics, jobs);
}

void Recorded::NamePair(const PairKey& key, uint32_t asking, bool room, std::vector<ShaderAhead::Asked>& jobs) {
	auto* const found = PairOf(key);
	if (found == nullptr) return;
	auto& pair = *found;
	pair.named = asking;
	if (!pair.met) {
		pair.met = true;
		Choose(pair);
	}
	pair.turned = !room;
	if (pair.turned) return;
	for (auto& recipe: Of(pair))
		if (recipe.step == Chosen) Ask(recipe, pair, jobs);
}

// Those of a pair's recorded pipelines fetched: the ones first whose state the session's last pipelines had most often, of
// equals the last recorded. One the cache has keeps its place among the four (Ask): a returning player's warmup made what
// they drew, and what is left of the four is what else is likely, not four more. None of a pair the warmup made one of.
void Recorded::Choose(Pair& pair) {
	if (pair.made) return;
	const auto recipes = Of(pair);
	for (uint32_t round = 0; round < PerPair; ++round) {
		Recipe*  best       = nullptr;
		uint32_t best_draws = 0;
		for (auto& recipe: recipes) {
			if (recipe.step != Idle) continue;
			const uint32_t draws = recipe.state != None ? m_state_draws[recipe.state] : 0;
			if (best != nullptr && (draws < best_draws || (draws == best_draws && recipe.newest < best->newest))) continue;
			best = &recipe, best_draws = draws;
		}
		if (best == nullptr) return;
		best->step  = Chosen;
		best->round = static_cast<uint8_t>(round);
	}
}

void Recorded::Ask(Recipe& recipe, Pair& pair, std::vector<ShaderAhead::Asked>& jobs) {
	const auto digest = ContentOf(recipe);
	if (digest == 0) return; // (not translated yet: asked for again while its shaders are named)
	// (Those the game's cache got before their form was known, or before the pair was met: over now, as UseUp has it.)
	for (auto [had, end] = m_early.equal_range(digest); had != end;) {
		if (had->second != &pair) {
			++had;
			continue;
		}
		had = m_early.erase(had);
		const auto recipes = Of(pair);
		const auto idle    = std::ranges::find_if(recipes, [&](Recipe& other) { return other.step == Idle && ContentOf(other) == digest; });
		(idle != recipes.end() ? *idle : recipe).step = Over;
		if (recipe.step == Over) return;
	}
	if (m_lacking.contains(digest)) {
		recipe.step = Lacking;
		return;
	}
	if (m_asked.size() >= (recipe.round < 2 ? Keep : KeepLater)) {
		pair.turned = true;
		LiveCounters::Add(LiveCounters::PipelineAheadRefused);
		return;
	}
	auto job    = std::make_shared<PipelineJob>(*this, recipe);
	recipe.step = Asked;
	recipe.had  = true;
	jobs.push_back({job, ShaderAhead::Asked::LanePlans + 1u + recipe.round});
	m_asked.emplace(digest, HeldPipeline {std::move(job), static_cast<uint32_t>(&recipe - m_recipes.data()), &pair});
	LiveCounters::Add(LiveCounters::PipelineAheadAsked);
}

// The game's cache has one more pipeline of this content for this pair: one of the pair's recorded ones of it is over. Which
// of them the game has made doesn't matter, and isn't known (the ids are of their forms): one nobody has asked for, before
// one a helper has, whose job is then the caller's, let go. None left (its form isn't known yet, or it isn't recorded), or
// the pair's aren't chosen yet, among which it keeps its place: noted for Ask.
std::shared_ptr<PipelineJob> Recorded::UseUp(Pair& pair, uint64_t digest) {
	const auto order = [](const Recipe& recipe) { return recipe.step == Idle ? 0 : recipe.step == Asked ? 2 : 1; };
	Recipe*    used  = nullptr;
	for (auto& recipe: Of(pair)) {
		if (!pair.met || recipe.step == Over || ContentOf(recipe) != digest) continue;
		if (used == nullptr || order(recipe) < order(*used)) used = &recipe;
	}
	if (used == nullptr) {
		m_early.emplace(digest, &pair);
		return nullptr;
	}
	std::shared_ptr<PipelineJob> job;
	if (used->step == Asked) {
		auto held = m_asked.equal_range(digest).first;
		while (&m_recipes[held->second.recipe] != used) ++held;
		job = std::move(held->second.job);
		(void)job->Drop();
		m_asked.erase(held);
	}
	used->step = Over;
	return job;
}

// A job for `recipe` came to nothing. What the stores don't hold isn't asked for again for any of its content; what failed for a
// cause of its forms' own, not for this recipe; and one another pair's job was passed to (Take) asks for its own.
void Recorded::Lacks(Recipe& recipe, const HeldPipeline& held) {
	if (held.job->absent) m_lacking.insert(ContentOf(recipe));
	recipe.step = held.job->absent || held.its_own ? Lacking : Again(*held.pair);
}

Answer Recorded::Take(const Drawn& drawn, PipelineCache::Pipeline& pipeline) {
	auto* const pair = PairOf(drawn.pair);
	if (drawn.digest == 0) return {.missing = WhyNot(drawn, pair, false)};
	Answer answer {.twin = !m_made.insert(drawn.digest).second};
	if (drawn.state != None) {
		auto& place = m_history[m_drawn++ % History];
		if (place != None) --m_state_draws[place];
		place = drawn.state;
		++m_state_draws[place];
	}
	// Any helper's of this content serves: the pair's own, else another pair's. Else the pair's own that isn't there yet or
	// came to nothing: this draw makes it.
	auto taken = m_asked.end(), own = m_asked.end();
	bool different = false;
	for (auto [held, end] = m_asked.equal_range(drawn.digest); held != end; ++held) {
		const bool mine = held->second.pair == pair;
		if (held->second.job->Now() != ShaderAhead::Job::Done) {
			if (mine) own = held;
		} else if (!held->second.job->Is(drawn)) { // (two contents of one digest)
			different = true;
		} else if (taken == m_asked.end() || (mine && taken->second.pair != pair)) {
			taken = held;
		}
	}
	if (taken != m_asked.end()) {
		auto& job              = *taken->second.job;
		pipeline               = std::move(job.pipeline);
		job.pipeline.pipeline  = nullptr;
		answer.stored          = job.stored;
		answer.outcome         = Outcome::Taken;
		const auto lent        = taken->second;
		m_asked.erase(taken);
		answer.lent            = lent.pair != pair || !lent.its_own;
		if (lent.pair == pair) {
			m_recipes[lent.recipe].step = Over;
		} else if (own != m_asked.end() && own->second.job->Now() != ShaderAhead::Job::Failed) {
			m_recipes[own->second.recipe].step = Over; // (the other pair gets this one's, which is still being made)
			own->second.recipe                 = lent.recipe;
			own->second.pair                   = lent.pair;
			own->second.its_own                = false;
		} else {
			m_recipes[lent.recipe].step = Again(*lent.pair); // (asked for again when it is named)
			if (pair != nullptr) (void)UseUp(*pair, drawn.digest);
		}
		return answer;
	}
	if (own != m_asked.end()) {
		const auto held   = own->second;
		auto&      recipe = m_recipes[held.recipe];
		m_asked.erase(own);
		(void)held.job->Drop();
		answer.outcome = held.job->Now() == ShaderAhead::Job::Failed ? Outcome::Failed : Outcome::NotReady;
		if (answer.outcome == Outcome::Failed) Lacks(recipe, held);
		recipe.step = Over; // (the caller makes it)
		return answer;
	}
	if (different) answer.outcome = Outcome::Different;
	else answer.missing = WhyNot(drawn, pair, answer.twin);
	if (pair != nullptr) (void)UseUp(*pair, drawn.digest);
	return answer;
}

// (For the counters; before the draw's own recorded pipeline is used up. None of its content is asked for by its pair.)
Missing Recorded::WhyNot(const Drawn& drawn, Pair* pair, bool twin) {
	const bool room = drawn.rendering == nullptr ? m_room.compute : m_room.graphics;
	bool       form = false, choice = false, store = false;
	if (pair != nullptr) {
		for (auto& recipe: Of(*pair)) {
			if (recipe.step == Over || recipe.state != drawn.state) continue;
			const auto digest = ContentOf(recipe);
			form |= digest == 0;
			if (digest == 0 || digest != drawn.digest) continue;
			if (recipe.step == Chosen) {
				if (pair->turned || !room) return Missing::Room;
				// (Its shaders weren't named since it was let go or lent; or it was never asked for: translated since their last name.)
				return recipe.had ? Missing::Name : Missing::Form;
			}
			choice |= recipe.step == Idle;
			store |= recipe.step == Lacking;
		}
		if (choice) return pair->met ? Missing::Choice : Missing::Name;
		if (store) return Missing::Store;
	}
	if (twin) return Missing::Twin; // (or its own form was never offered)
	// (One of its state isn't translated yet: it may be this one.)
	return !form ? Missing::Record : pair->met ? Missing::Form : Missing::Name;
}

std::shared_ptr<ShaderAhead::Job> Recorded::NoteMade(uint64_t digest, const PairKey& pair) {
	if (digest == 0) return nullptr;
	m_made.insert(digest);
	auto* const found = PairOf(pair);
	if (found == nullptr) return nullptr;
	// (A dispatch's shader keeps its guesses: a player whose earlier session stopped short needs them, KytyPS5 v3 S393.)
	if (pair.first != PairKey::ComputePair && !found->made) {
		found->made = true;
		for (auto& recipe: Of(*found))
			if (recipe.step == Chosen) recipe.step = Idle; // (those asked for go with the next LetGo)
	}
	return UseUp(*found, digest);
}

void Recorded::LetGo(HeldMap::iterator held, std::vector<std::shared_ptr<ShaderAhead::Job>>& gone) {
	(void)held->second.job->Drop();
	// (Named again, asked for again; but not one the stores don't hold.)
	const bool failed = held->second.job->Now() == ShaderAhead::Job::Failed;
	auto&      recipe = m_recipes[held->second.recipe];
	if (failed) Lacks(recipe, held->second);
	else recipe.step = Again(*held->second.pair);
	LiveCounters::Add(failed ? LiveCounters::PipelineAheadFailed : LiveCounters::PipelineAheadLetGo);
	gone.push_back(std::move(held->second.job));
	m_asked.erase(held);
}

void Recorded::LetGo(uint32_t asking, Room room, ShaderAhead::Walk& walk, std::vector<std::shared_ptr<ShaderAhead::Job>>& gone) {
	m_room = room;
	std::vector<std::pair<uint64_t, const HeldPipeline*>> go;
	walk.Next(m_asked, [&](const HeldMap::value_type& held) {
		const auto& pair = *held.second.pair;
		const bool  kept = m_recipes[held.second.recipe].state == None ? room.compute : room.graphics;
		if (!kept || pair.made || pair.named != asking || held.second.job->Now() == ShaderAhead::Job::Failed)
			go.emplace_back(held.first, &held.second);
	});
	for (const auto& [content, pipeline]: go)
		for (auto [held, end] = m_asked.equal_range(content); held != end; ++held)
			if (&held->second == pipeline) {
				LetGo(held, gone);
				break;
			}
}

} // namespace Libs::Graphics::PipelineAhead
