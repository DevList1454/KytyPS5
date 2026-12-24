// Demon's Souls makes one section manager for a world as it loads (01.007.000 eboot+0xf0abb0, its constructor); nothing static
// names it. The constructor's end is hooked: the object's address is noted (SectionLists::g_manager), and the lists it leads to
// are read from there without a further hook (src/local/section-lists.h). The game's thread stores one word, once a world, and
// tells the driver's shader memory (shaderReserve.h).
//
// The classes of all that is read lie where this version of the game has them: the code that gives each class its vtable is
// looked at, and one that differs (another version, a patched one) means no hook.
#include "loader/demonsSoulsSections.h"

#include "common/abi.h"
#include "common/virtualMemory.h"
#include "graphics/host_gpu/renderer/demonsSouls.h"
#include "graphics/host_gpu/renderer/pipeline/shaderReserve.h"
#include "kernel/memory.h"
#include "loader/guestCode.h"
#include "loader/runtimeLinker.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <utility>

#include "section-lists.h"
#include "weave.h"

#ifndef XBYAK_NO_EXCEPTION
#define XBYAK_NO_EXCEPTION
#endif
#include <xbyak/xbyak.h>

namespace Loader::DemonsSoulsSections {
namespace {
constexpr uint64_t PageSize = 0x4000, CaveOffset = 0x8000000 + 20 * PageSize;

// 01.007.000 eboot+0xf0aca6, the constructor's end: mov dword [rbx + 0x2a9], 0x1000100; mov byte [rbx + 0x2ad], 1; vxorps xmm0,
// xmm0, xmm0; vmovups [rbx + 0x2b0], xmm0; mov dword [rbx + 0x2c0], 0 (the site); pop rbx; pop r14; pop rbp; ret.
constexpr const char* End = "c7 83 a9 02 00 00 00 01 00 01 c6 83 ad 02 00 00 01 c5 f8 57 c0 c5 f8 11 83 b0 02 00 00 "
                            "c7 83 c0 02 00 00 00 00 00 00 5b 41 5e 5d c3";
constexpr uint64_t SiteAt   = 29;
constexpr uint64_t SiteSize = 10; // (nothing jumps into it)

// Where each class gets its vtable: lea rax, [rip + d] at the first, of the second.
constexpr std::array<std::pair<uint32_t, uint32_t>, 14> Vtables {{{0xf0abc2, 0x25e6750},
                                                                  {0xeda162, 0x25e56d0},
                                                                  {0xed2682, 0x25e4c90},
                                                                  {0xed18f2, 0x25e4ab8},
                                                                  {0xe94342, 0x25e0628},
                                                                  {0xabae6a, 0x25b3b80},
                                                                  {0xa1eae3, 0x25b3298},
                                                                  {0xabf882, 0x25b3c10},
                                                                  {0xac36fe, 0x25b3c58},
                                                                  {0x9f6c36, 0x25b3220},
                                                                  {0x9f3923, 0x25b3190},
                                                                  {0xa827c2, 0x25b3730},
                                                                  {0xa85c78, 0x25b3770},
                                                                  {0x8fe871, 0x25afc20}}};
// ... and a scene part's own function, by its first bytes.
constexpr uint64_t                Visit = 0xe94ff0;
constexpr std::array<uint8_t, 26> VisitCode {0x55, 0x48, 0x89, 0xe5, 0x41, 0x57, 0x41, 0x56, 0x41, 0x55, 0x41, 0x54, 0x53,
                                             0x50, 0xc5, 0xfa, 0x10, 0x87, 0x98, 0x03, 0x00, 0x00, 0xc5, 0xf0, 0x57, 0xc9};

[[nodiscard]] bool Known(const Program& program) {
	const auto* const code = reinterpret_cast<const uint8_t*>(program.base_vaddr);
	for (const auto& [at, vtable]: Vtables) {
		int32_t displacement = 0;
		if (at + 7 > program.mapped_size || std::memcmp(code + at, "\x48\x8d\x05", 3) != 0) return false;
		std::memcpy(&displacement, code + at + 3, sizeof(displacement));
		if (static_cast<int64_t>(at) + 7 + displacement != vtable) return false;
	}
	return Visit + VisitCode.size() <= program.mapped_size && std::memcmp(code + Visit, VisitCode.data(), VisitCode.size()) == 0;
}

void KYTY_SYSV_ABI Made(uint64_t manager) {
	SectionLists::g_manager.store(manager, std::memory_order_release);
	Libs::Graphics::ShaderReserve::WorldLoads(); // (the screen is dark: the world's first section comes after this)
}

// Made(rbx) with every register, the flags and the guest's red zone kept.
void EmitHostCall(Xbyak::CodeGenerator& c) {
	using namespace Xbyak::util;
	c.lea(rsp, ptr[rsp - 128]);
	c.pushfq();
	for (const auto& reg: {rax, rcx, rdx, rsi, rdi, r8, r9, r10, r11}) c.push(reg);
	c.mov(r11, rsp);
	c.and_(rsp, -16);
	c.sub(rsp, 528);
	c.mov(ptr[rsp + 512], r11);
	constexpr uint8_t save_fp[] {0x48, 0x0f, 0xae, 0x04, 0x24}; // FXSAVE64 [rsp]
	c.db(save_fp, sizeof(save_fp));
	c.mov(rdi, rbx);
	c.mov(rax, reinterpret_cast<uint64_t>(reinterpret_cast<const void*>(&Made)));
	c.call(rax);
	c.fxrstor64(ptr[rsp]);
	c.mov(rsp, ptr[rsp + 512]);
	for (const auto& reg: {r11, r10, r9, r8, rdi, rsi, rdx, rcx, rax}) c.pop(reg);
	c.popfq();
	c.lea(rsp, ptr[rsp + 128]);
}
} // namespace

void Install(const std::vector<Program*>& programs) {
#if defined(__x86_64__) || defined(_M_X64)
	const Program* const program = programs.empty() ? nullptr : programs.front();
	if (program == nullptr || !Libs::Graphics::DemonsSouls::IsSupportedGame() || program->file_name.filename() != "eboot.bin" ||
	    program->mapped_size > CaveOffset || program->base_vaddr > UINT64_MAX - CaveOffset - PageSize)
		return;
	// (As DemonsSoulsLightAhead::Install: the switch's variable, else whether the weave will run. A start in mode 0 has no hook.)
	const char* const value = std::getenv("KYTY_HIDDEN_AHEAD");
	if (value != nullptr && *value != '\0' ? std::strtoll(value, nullptr, 10) == 0 : !Weave::Predicted()) return;
	const auto end = GuestCode::FindUnique(*program, GuestCode::Pattern(End));
	if (!end || !Known(*program)) {
		std::printf("Demon's Souls sections: the manager is not of a known build; nothing hidden is made ahead of its first use\n");
		return;
	}
	const auto requested = program->base_vaddr + CaveOffset;
	const auto allocated = Libs::LibKernel::Memory::AllocateRuntimeMemory(
	    requested, PageSize, Common::VirtualMemory::Mode::ExecuteReadWrite, "demons_souls_sections", true);
	if (allocated != requested) {
		if (allocated) Libs::LibKernel::Memory::FreeGuestMemory(allocated, PageSize);
		std::printf("Demon's Souls sections: no room for the hook's code; nothing hidden is made ahead of its first use\n");
		return;
	}
	using namespace Xbyak::util;
	const uint64_t site = *end + SiteAt;
	Xbyak::ClearError();
	Xbyak::CodeGenerator c(PageSize, reinterpret_cast<void*>(allocated));
	EmitHostCall(c);
	c.mov(dword[rbx + 0x2c0], 0); // (the replaced store)
	c.jmp(reinterpret_cast<const void*>(site + SiteSize));
	c.ready();
	if (Xbyak::GetError() || !Common::VirtualMemory::FlushInstructionCache(allocated, c.getSize()) ||
	    !Libs::LibKernel::Memory::ProtectGuestMemory(allocated, PageSize, Common::VirtualMemory::Mode::ExecuteRead, nullptr)) {
		Libs::LibKernel::Memory::FreeGuestMemory(allocated, PageSize);
		std::printf("Demon's Souls sections: the hook's code could not be made; nothing hidden is made ahead of its first use\n");
		return;
	}
	// (Before guest threads run; program memory is writable to the host.)
	SectionLists::g_eboot = program->base_vaddr;
	std::array<uint8_t, SiteSize> code {};
	code.fill(0xcc);
	code[0]         = 0xe9;
	const auto jump = static_cast<int32_t>(allocated - (site + 5));
	std::memcpy(code.data() + 1, &jump, sizeof(jump));
	std::memcpy(reinterpret_cast<void*>(site), code.data(), code.size());
	Common::VirtualMemory::FlushInstructionCache(site, code.size());
	std::printf("Demon's Souls sections: the manager of a world's scenery noted as the game makes it (eboot+0x%llx); what it holds "
	            "hidden is made ahead of its first use (KYTY_HIDDEN_AHEAD=0: at it)\n",
	            static_cast<unsigned long long>(site - program->base_vaddr));
#endif
}

} // namespace Loader::DemonsSoulsSections
