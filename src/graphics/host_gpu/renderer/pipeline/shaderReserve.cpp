#include "graphics/host_gpu/renderer/pipeline/shaderReserve.h"

#include "gpu_tiler_shaders/shader_reserve_spv.h"
#include "graphics/host_gpu/graphicContext.h"
#include "graphics/host_gpu/renderer/pipeline/pipelineCache.h"
#include "live-control.h"
#include "live-counters.h"
#include "live-switch.h"
#include "local-platform.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <span>
#include <thread>
#include <utility>
#include <vector>
#include <xxhash.h>

namespace Libs::Graphics::ShaderReserve {
namespace {

using Clock = std::chrono::steady_clock;

constexpr uint32_t FillerMiB = 2;    // what the driver takes for one (shader-reserve.comp: 1 MiB of constants)
constexpr uint32_t WorldMiB  = 64;   // the room looked after at each change of world, of what the start took: the first block that is felt
constexpr uint64_t LeastRoom = 1024; // MiB of the video memory's budget unused: with less nothing is taken before it is needed
constexpr uint64_t LeastRam  = 1024; // MiB of the PC's memory free: the fillers take some 1 MiB each while they live
constexpr double   LongMs    = 5.0;  // (a stored pipeline takes 0.1-0.4 ms)
constexpr uint64_t FileMagic = 0x3145565253455253ull; // (the first word of the fillers' file, and its form)

std::atomic<uint32_t> g_events {0}; // moved for the thread to look
std::atomic<uint32_t> g_worlds {0};
std::atomic<uint32_t> g_made {0};   // pipelines of stored binaries
std::atomic<uint32_t> g_long {0};
std::atomic<bool>     g_running {false}, g_stop {false};

double Ms(Clock::duration d) { return std::chrono::duration<double, std::milli>(d).count(); }

long long UnixMs() {
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
}

#if defined(_WIN32)
// Whether the processor reaches the whole of the card's memory through one of its types.
bool WholeCardMapped(const vk::PhysicalDeviceMemoryProperties& memory) {
	uint32_t largest = UINT32_MAX;
	for (uint32_t heap = 0; heap < memory.memoryHeapCount; heap++)
		if ((memory.memoryHeaps[heap].flags & vk::MemoryHeapFlagBits::eDeviceLocal) &&
		    (largest == UINT32_MAX || memory.memoryHeaps[heap].size > memory.memoryHeaps[largest].size))
			largest = heap;
	constexpr auto both = vk::MemoryPropertyFlagBits::eDeviceLocal | vk::MemoryPropertyFlagBits::eHostVisible;
	for (uint32_t type = 0; type < memory.memoryTypeCount; type++)
		if (memory.memoryTypes[type].heapIndex == largest && (memory.memoryTypes[type].propertyFlags & both) == both) return true;
	return false;
}
#endif

// Why nothing is reserved on this PC, or null.
const char* WhyNot(const GraphicContext& graphics) {
#if defined(_WIN32)
	vk::PhysicalDeviceDriverProperties driver {};
	vk::PhysicalDeviceProperties2      properties {};
	properties.pNext = &driver;
	graphics.physical_device.getProperties2(&properties);
	if (driver.driverID != vk::DriverId::eAmdProprietary) return "not AMD's Windows driver, the one it was measured with";
	if (properties.properties.deviceType != vk::PhysicalDeviceType::eDiscreteGpu) return "no card of its own: its memory is the PC's";
	if (!graphics.pipeline_binaries_enabled) return "the driver hands out no pipeline binaries";
	if (!WholeCardMapped(graphics.GetPhysicalDeviceMemoryProperties()))
		return "the processor reaches only a part of the card's memory (no Resizable BAR), which the reserve would fill";
	return nullptr;
#else
	(void)graphics;
	return "not AMD's Windows driver, the one it was measured with";
#endif
}

// The fillers as the driver's binaries (VK_KHR_pipeline_binary), each packed.
class Fillers {
public:
	Fillers(vk::Device device, std::filesystem::path file, const std::string& signature): m_device(device), m_file(std::move(file)) {
		m_id = XXH3_64bits_withSeed(signature.data(), signature.size(), XXH3_64bits(SHADER_RESERVE_SPV, sizeof(SHADER_RESERVE_SPV)));
		if (!signature.empty() && !m_file.empty()) Load();
		if (signature.empty()) m_file.clear();
	}
	[[nodiscard]] size_t Known() const { return m_known.size(); }

	// The `index`th filler, `info` its pipeline: of its binaries where they are known, else, if it may be (`compile`), compiled, and known
	// from then on.
	vk::Pipeline Make(uint32_t index, vk::ComputePipelineCreateInfo info, bool compile) {
		if (index < m_known.size())
			if (const auto pipeline = MakeOf(m_known[index], info)) return pipeline;
		if (!compile) return nullptr;
		vk::PipelineCreateFlags2CreateInfoKHR flags {};
		flags.flags = vk::PipelineCreateFlagBits2KHR::eCaptureDataKHR;
		info.pNext  = &flags;
		const auto pipeline = Create(info);
		if (!pipeline) return nullptr;
		Filler filler;
		if (Capture(pipeline, filler) && index <= m_known.size()) {
			if (index == m_known.size()) m_known.emplace_back();
			m_known[index] = std::move(filler);
			m_moved        = true;
		}
		return pipeline;
	}

	// Kept for the next start, where some were compiled now.
	void Save() {
		if (!std::exchange(m_moved, false) || m_file.empty()) return;
		std::vector<char> bytes;
		const auto        put = [&](const void* data, size_t size) { bytes.insert(bytes.end(), static_cast<const char*>(data), static_cast<const char*>(data) + size); };
		const auto        word = [&](uint32_t value) { put(&value, sizeof(value)); };
		word(static_cast<uint32_t>(m_known.size()));
		for (const auto& filler: m_known) {
			word(static_cast<uint32_t>(filler.size()));
			for (const auto& binary: filler) {
				word(binary.key.keySize);
				put(binary.key.key, binary.key.keySize);
				word(binary.bytes);
				word(static_cast<uint32_t>(binary.packed.size()));
				put(binary.packed.data(), binary.packed.size());
			}
		}
		const uint64_t head[3] {FileMagic, m_id, XXH3_64bits(bytes.data(), bytes.size())};
		auto           temporary = m_file;
		temporary += ".tmp";
		std::error_code error;
		std::filesystem::create_directories(m_file.parent_path(), error);
		std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
		out.write(reinterpret_cast<const char*>(head), sizeof(head));
		out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
		out.close();
		if (out) std::filesystem::rename(temporary, m_file, error);
		if (!out || error) std::filesystem::remove(temporary, error);
	}

private:
	struct Binary {
		VkPipelineBinaryKeyKHR key {VK_STRUCTURE_TYPE_PIPELINE_BINARY_KEY_KHR};
		uint32_t               bytes = 0; // (unpacked)
		std::vector<char>      packed;
	};
	using Filler = std::vector<Binary>;

	vk::Pipeline Create(const vk::ComputePipelineCreateInfo& info) const {
		vk::Pipeline pipeline = nullptr;
		return m_device.createComputePipelines(nullptr, 1, &info, nullptr, &pipeline) == vk::Result::eSuccess ? pipeline : nullptr;
	}

	void Load() {
		std::error_code error;
		if (const auto size = std::filesystem::file_size(m_file, error); error || size > (uint64_t {16} << 20u)) return; // (some 100 KiB)
		std::ifstream           in(m_file, std::ios::binary);
		const std::vector<char> bytes {std::istreambuf_iterator<char>(in), {}};
		uint64_t                head[3] {};
		if (bytes.size() < sizeof(head)) return;
		std::memcpy(head, bytes.data(), sizeof(head));
		auto left = std::span<const char>(bytes).subspan(sizeof(head));
		if (head[0] != FileMagic || head[1] != m_id || head[2] != XXH3_64bits(left.data(), left.size())) return;
		bool       good = true;
		const auto take = [&](void* to, size_t size) {
			if (!good || size > left.size()) return void(good = false);
			std::memcpy(to, left.data(), size);
			left = left.subspan(size);
		};
		const auto word = [&](uint32_t most) {
			uint32_t value = 0;
			take(&value, sizeof(value));
			if (value > most) good = false;
			return good ? value : 0u;
		};
		std::vector<Filler> known(word(1024));
		for (auto& filler: known) {
			filler.resize(word(16));
			for (auto& binary: filler) {
				binary.key.keySize = word(VK_MAX_PIPELINE_BINARY_KEY_SIZE_KHR);
				take(binary.key.key, binary.key.keySize);
				binary.bytes = word(64u << 20u);
				binary.packed.resize(word(64u << 20u));
				take(binary.packed.data(), binary.packed.size());
			}
		}
		if (good && left.empty()) m_known = std::move(known);
	}

	bool Capture(vk::Pipeline pipeline, Filler& filler) const {
		const auto&                   d = VULKAN_HPP_DEFAULT_DISPATCHER;
		VkPipelineBinaryCreateInfoKHR create {VK_STRUCTURE_TYPE_PIPELINE_BINARY_CREATE_INFO_KHR};
		create.pipeline = pipeline;
		VkPipelineBinaryHandlesInfoKHR   made {VK_STRUCTURE_TYPE_PIPELINE_BINARY_HANDLES_INFO_KHR};
		std::vector<VkPipelineBinaryKHR> handles;
		bool good = d.vkCreatePipelineBinariesKHR(m_device, &create, nullptr, &made) == VK_SUCCESS && made.pipelineBinaryCount != 0;
		if (good) {
			handles.assign(made.pipelineBinaryCount, VK_NULL_HANDLE);
			made.pPipelineBinaries = handles.data();
			good                   = d.vkCreatePipelineBinariesKHR(m_device, &create, nullptr, &made) == VK_SUCCESS;
		}
		std::vector<char> data;
		for (const auto handle: handles) {
			VkPipelineBinaryDataInfoKHR info {VK_STRUCTURE_TYPE_PIPELINE_BINARY_DATA_INFO_KHR};
			info.pipelineBinary = handle;
			auto&  binary = filler.emplace_back();
			size_t size   = 0;
			good = good && handle != VK_NULL_HANDLE && d.vkGetPipelineBinaryDataKHR(m_device, &info, &binary.key, &size, nullptr) == VK_SUCCESS &&
			       size != 0 && size <= UINT32_MAX;
			if (good) data.resize(size);
			good = good && d.vkGetPipelineBinaryDataKHR(m_device, &info, &binary.key, &size, data.data()) == VK_SUCCESS;
			if (good) {
				const auto packed = ZstdPack(data.data(), size);
				binary.bytes      = static_cast<uint32_t>(size);
				binary.packed.assign(packed.begin(), packed.end());
				good = !packed.empty();
			}
			if (handle != VK_NULL_HANDLE) d.vkDestroyPipelineBinaryKHR(m_device, handle, nullptr);
		}
		VkReleaseCapturedPipelineDataInfoKHR release {VK_STRUCTURE_TYPE_RELEASE_CAPTURED_PIPELINE_DATA_INFO_KHR};
		release.pipeline = pipeline;
		(void)d.vkReleaseCapturedPipelineDataKHR(m_device, &release, nullptr);
		return good;
	}

	// (Null: the driver doesn't take them.)
	vk::Pipeline MakeOf(const Filler& filler, vk::ComputePipelineCreateInfo info) const {
		const auto&                          d     = VULKAN_HPP_DEFAULT_DISPATCHER;
		const auto                           count = static_cast<uint32_t>(filler.size());
		std::vector<std::vector<char>>       data(count);
		std::vector<VkPipelineBinaryKeyKHR>  keys(count);
		std::vector<VkPipelineBinaryDataKHR> datas(count);
		std::vector<VkPipelineBinaryKHR>     handles(count, VK_NULL_HANDLE);
		for (uint32_t i = 0; i < count; i++) {
			data[i].resize(filler[i].bytes);
			if (!ZstdUnpack(filler[i].packed, data[i].data(), data[i].size())) return nullptr;
			keys[i]  = filler[i].key;
			datas[i] = {data[i].size(), data[i].data()};
		}
		VkPipelineBinaryKeysAndDataKHR both {count, keys.data(), datas.data()};
		VkPipelineBinaryCreateInfoKHR  create {VK_STRUCTURE_TYPE_PIPELINE_BINARY_CREATE_INFO_KHR};
		create.pKeysAndDataInfo = &both;
		VkPipelineBinaryHandlesInfoKHR made {VK_STRUCTURE_TYPE_PIPELINE_BINARY_HANDLES_INFO_KHR};
		made.pipelineBinaryCount = count;
		made.pPipelineBinaries   = handles.data();
		vk::Pipeline pipeline    = nullptr;
		if (count != 0 && d.vkCreatePipelineBinariesKHR(m_device, &create, nullptr, &made) == VK_SUCCESS) {
			vk::PipelineBinaryInfoKHR from {};
			from.binaryCount       = count;
			from.pPipelineBinaries = reinterpret_cast<const vk::PipelineBinaryKHR*>(handles.data());
			info.pNext             = &from;
			pipeline               = Create(info);
		}
		for (const auto handle: handles)
			if (handle != VK_NULL_HANDLE) d.vkDestroyPipelineBinaryKHR(m_device, handle, nullptr);
		return pipeline;
	}

	vk::Device            m_device;
	std::filesystem::path m_file;
	uint64_t              m_id = 0;
	std::vector<Filler>   m_known; // by their index
	bool                  m_moved = false;
};

class Reserve {
public:
	Reserve(GraphicContext& graphics, uint32_t mib, const std::filesystem::path& file, const std::string& signature)
	    : m_graphics(graphics), m_start((mib + FillerMiB - 1) / FillerMiB), m_fillers(graphics.device, file, signature) {
		vk::ShaderModuleCreateInfo code {};
		code.codeSize = sizeof(SHADER_RESERVE_SPV);
		code.pCode    = SHADER_RESERVE_SPV;
		vk::PushConstantRange        push {vk::ShaderStageFlagBits::eCompute, 0, 16};
		vk::PipelineLayoutCreateInfo layout {};
		layout.pushConstantRangeCount = 1;
		layout.pPushConstantRanges    = &push;
		m_whole = m_graphics.device.createShaderModule(&code, nullptr, &m_module) == vk::Result::eSuccess &&
		          m_graphics.device.createPipelineLayout(&layout, nullptr, &m_layout) == vk::Result::eSuccess;
		m_thread = std::thread(&Reserve::Work, this);
	}
	~Reserve() {
		g_stop.store(true, std::memory_order_relaxed);
		g_events.fetch_add(1, std::memory_order_release);
		g_events.notify_all();
		m_thread.join();
		m_graphics.device.destroyPipelineLayout(m_layout, nullptr);
		m_graphics.device.destroyShaderModule(m_module, nullptr);
	}
	Reserve(const Reserve&)            = delete;
	Reserve& operator=(const Reserve&) = delete;

private:
	void Work() {
		LocalPlatform::SetThreadName("Kyty.Reserve");
		// (Not below normal priority: a thread that waits for the processor with the driver's lock in hand holds up the others.)
		LocalPlatform::AvoidCpuList(std::getenv("KYTY_RENDER_CPUS"));
		if (m_whole) Fill(m_start, true, "at the start");
		uint32_t worlds = 0, hundreds = 0;
		for (uint32_t seen = g_events.load(std::memory_order_acquire); !g_stop.load(std::memory_order_relaxed);
		     g_events.wait(seen, std::memory_order_acquire), seen = g_events.load(std::memory_order_acquire)) {
			if (const auto now = g_worlds.load(std::memory_order_relaxed); now != worlds) {
				worlds = now;
				if (m_whole) Fill(std::min(m_start, WorldMiB / FillerMiB), false, "as a world loads"); // (nothing is compiled there: it would take a second)
			}
			if (const auto now = g_made.load(std::memory_order_relaxed) / 100; now != hundreds) {
				hundreds = now;
				Tell(now * 100);
			}
		}
	}

	vk::Pipeline Filler(uint32_t index, bool compile) {
		const float                      k = 1.0f + static_cast<float>(index) * 0.001f; // (each its own: one twice is one in memory)
		const vk::SpecializationMapEntry entry {0, 0, sizeof(k)};
		const vk::SpecializationInfo     constant {1, &entry, sizeof(k), &k};
		vk::ComputePipelineCreateInfo    info {};
		info.stage.stage               = vk::ShaderStageFlagBits::eCompute;
		info.stage.module              = m_module;
		info.stage.pName               = "main";
		info.stage.pSpecializationInfo = &constant;
		info.layout                    = m_layout;
		info.basePipelineIndex         = -1;
		return m_fillers.Make(index, info, compile);
	}

	// `count` fillers made, all alive at once, then freed: the driver has the room for them from then on. (Seen over minutes, with none
	// left alive and with most of the card's memory taken by others: it gives no block back.)
	void Fill(uint32_t count, bool compile, const char* when) {
		m_graphics.RefreshMemoryBudget();
		const auto room = m_graphics.GetVideoMemoryRoom() >> 20u, ram = LocalPlatform::AvailablePhysicalMemory() >> 20u;
		if (room < LeastRoom || (ram != 0 && ram < LeastRam)) {
			std::printf("Shader reserve: none %s, %llu MiB of video memory and %llu MiB of memory left\n", when,
			            static_cast<unsigned long long>(room), static_cast<unsigned long long>(ram));
			std::fflush(stdout);
			return;
		}
		const auto                before = m_graphics.DriverVideoMemory();
		const size_t              known  = std::min<size_t>(m_fillers.Known(), count);
		const auto                begun  = Clock::now();
		std::vector<vk::Pipeline> fillers;
		double                    longest = 0;
		for (uint32_t index = 0; index < count && !g_stop.load(std::memory_order_relaxed); index++) {
			const auto one      = Clock::now();
			const auto pipeline = Filler(index, compile);
			if (!pipeline) break; // (no memory, or none that is known: what there is counts)
			longest = std::max(longest, Ms(Clock::now() - one));
			fillers.push_back(pipeline);
		}
		const auto made  = Clock::now();
		const auto after = m_graphics.DriverVideoMemory();
		for (const auto pipeline: fillers) m_graphics.device.destroyPipeline(pipeline, nullptr);
		std::printf("Shader reserve: %s %zu fillers (%zu kept from before) in %.0f ms (the longest %.1f), freed in %.1f; the driver's video "
		            "memory %llu MiB before, %llu with them, %llu now; %llu flips so far, unix_ms=%lld\n",
		            when, fillers.size(), known, Ms(made - begun), longest, Ms(Clock::now() - made), static_cast<unsigned long long>(before >> 20u),
		            static_cast<unsigned long long>(after >> 20u), static_cast<unsigned long long>(m_graphics.DriverVideoMemory() >> 20u),
		            static_cast<unsigned long long>(LiveControl::g_flips.load(std::memory_order_relaxed)), UnixMs());
		std::fflush(stdout);
		m_fillers.Save();
	}

	void Tell(uint32_t made) {
		if (m_told >= 400) return;
		if (++m_told == 400) std::printf("Shader memory: no more lines like the next\n");
		using L = LiveCounters::Id;
		const auto count = [](L id) { return static_cast<int64_t>(LiveCounters::Value(id)); };
		const auto held = count(L::PipelineAheadAsked) - count(L::PipelineAheadReady) - count(L::PipelineAheadDropped) -
		                  count(L::PipelineAheadFailed) - count(L::PipelineAheadLetGo);
		std::printf("Shader memory: %u stored pipelines made (some %lld held ahead), the driver's video memory %llu MiB, unix_ms=%lld\n", made,
		            static_cast<long long>(std::max<int64_t>(held, 0)), static_cast<unsigned long long>(m_graphics.DriverVideoMemory() >> 20u),
		            UnixMs());
		std::fflush(stdout);
	}

	GraphicContext&    m_graphics;
	const uint32_t     m_start;
	Fillers            m_fillers; // (the thread's)
	bool               m_whole  = false;
	vk::ShaderModule   m_module = nullptr;
	vk::PipelineLayout m_layout = nullptr;
	uint32_t           m_told = 0; // (lines of the log)
	std::thread        m_thread;
};

Reserve* g_reserve = nullptr; // (Start's and Stop's: the main thread's. No destructor of a static's runs it down, in whatever order they go)

} // namespace

void Start(GraphicContext& graphics, const std::filesystem::path& file, const std::string& signature) {
	const auto mib = std::clamp<int64_t>(LiveSwitch::AtStart("shader_reserve"), 0, 1024);
	if (mib == 0 || g_reserve != nullptr) return;
	if (const char* const why = WhyNot(graphics); why != nullptr) {
		std::printf("Shader reserve: off (%s)\n", why);
		std::fflush(stdout);
		return;
	}
	std::printf("Shader reserve: on, %lld MiB at the start, %u as a world loads (KYTY_SHADER_RESERVE=0: off)\n", static_cast<long long>(mib),
	            std::min(static_cast<uint32_t>(mib), WorldMiB));
	std::fflush(stdout);
	g_stop.store(false, std::memory_order_relaxed);
	g_reserve = new Reserve(graphics, static_cast<uint32_t>(mib), file, signature);
	g_running.store(true, std::memory_order_release);
}

void Stop() {
	g_running.store(false, std::memory_order_relaxed);
	delete std::exchange(g_reserve, nullptr);
}

void WorldLoads() noexcept {
	g_worlds.fetch_add(1, std::memory_order_relaxed);
	g_events.fetch_add(1, std::memory_order_release);
	g_events.notify_all();
}

void Made(Clock::time_point begun, bool made) noexcept {
	if (!made || !g_running.load(std::memory_order_relaxed)) return;
	const double ms    = Ms(Clock::now() - begun);
	const auto   count = g_made.fetch_add(1, std::memory_order_relaxed) + 1;
	if (ms > LongMs && g_long.fetch_add(1, std::memory_order_relaxed) < 64) {
		std::printf("Shader memory: a stored pipeline took the driver %.1f ms (the %uth, thread %u)\n", ms, count, LocalPlatform::ThreadId());
		std::fflush(stdout);
	} else if (count % 100 != 0) {
		return;
	}
	g_events.fetch_add(1, std::memory_order_release);
	g_events.notify_all();
}

} // namespace Libs::Graphics::ShaderReserve
