// Demon's Souls loads a level's baked light probes in files of five streams (.cgpd). The factory that makes a file's
// object (01.007.000 eboot+0xb91080) allocates the object (0x130 bytes), copies each stream out of the file in memory into
// an allocation of its own, and only then stores the object for its caller, at one of two places (eboot+0xb9147c and
// +0xb91571). Both are hooked: the object's address and its streams' addresses and sizes are posted to the GPU thread
// (LightAhead::g_posted, src/local/light-ahead.h), which makes their buffers on the graphics card ahead of their first use.
// The game's thread reads its own finished object, appends to a list and goes on.
#include "loader/demonsSoulsLightAhead.h"

#include "common/abi.h"
#include "common/virtualMemory.h"
#include "graphics/host_gpu/renderer/demonsSouls.h"
#include "kernel/memory.h"
#include "loader/guestCode.h"
#include "loader/runtimeLinker.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "light-ahead.h"
#include "weave.h"

#ifndef XBYAK_NO_EXCEPTION
#define XBYAK_NO_EXCEPTION
#endif
#include <xbyak/xbyak.h>

namespace Loader::DemonsSoulsLightAhead {
namespace {
constexpr uint64_t PageSize = 0x4000, CaveOffset = 0x8000000 + 18 * PageSize;

// 01.007.000 eboot+0xb91104: mov edi, 0x130; call new; mov rdi, rax; mov r14, rax; call the base's constructor; lea r13,
// [r14 + 0x68] (the first record); lea rax, [rip + d] (the vtable); mov rdi, r13; mov [r14], rax; mov [r14 + 0x60], ebx;
// mov [r14 + 0x64], r12d; call the record's constructor; lea rdi, [r14 + 0x90] (the second record).
constexpr const char* Factory = "bf 30 01 00 00 e8 ?? ?? ?? ?? 48 89 c7 49 89 c6 e8 ?? ?? ?? ?? 4d 8d 6e 68 48 8d 05 ?? ?? ?? ?? "
                                "4c 89 ef 49 89 06 41 89 5e 60 45 89 66 64 e8 ?? ?? ?? ?? 49 8d be 90 00 00 00";
constexpr uint64_t VtableAt = 28; // (the displacement; from the next instruction, + 4)
// The two stores, from the pattern's start: mov [rax], r14 (the object, for the caller); cmp byte [rbp - 0x4d], 0. A jump
// on that compare follows; nothing jumps into these bytes.
constexpr std::array<uint64_t, 2> Sites {0x378, 0x46d};
constexpr std::array<uint8_t, 7>  Store {0x4c, 0x89, 0x30, 0x80, 0x7d, 0xb3, 0x00};
constexpr uint64_t                MaxStream = uint64_t {256} << 20u;

uint64_t g_vtable = 0;

// The finished object, on the game's thread about to store it. A stream counts when it has memory of its own, which its
// descriptor names.
void KYTY_SYSV_ABI Finished(const uint8_t* object) {
	LightAhead::File file {.object = reinterpret_cast<uint64_t>(object)};
	std::memcpy(&file.vtable, object, sizeof(file.vtable));
	if (file.vtable != g_vtable) return;
	bool any = false;
	for (size_t i = 0; i < LightAhead::Streams; ++i) {
		const uint8_t* const record = object + LightAhead::Records + i * LightAhead::RecordSize;
		uint64_t             descriptor = 0, address = 0;
		uint32_t             flags = 0, size = 0;
		std::memcpy(&descriptor, record, sizeof(descriptor));
		std::memcpy(&address, record + LightAhead::AddressAt, sizeof(address));
		std::memcpy(&flags, record + LightAhead::FlagsAt, sizeof(flags));
		std::memcpy(&size, record + LightAhead::SizeAt, sizeof(size));
		if (address == 0 || size == 0 || size > MaxStream || (flags & LightAhead::NotOwned) != 0 ||
		    (descriptor & 0xffffffffffffull) != address)
			continue;
		file.streams[i] = {.address = address, .size = size};
		any             = true;
	}
	if (any) LightAhead::g_posted.Post(file);
}

// fn(r14) with every register, the flags and the guest's red zone kept.
void EmitHostCall(Xbyak::CodeGenerator& c, const void* fn) {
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
	c.mov(rdi, r14);
	c.mov(rax, reinterpret_cast<uint64_t>(fn));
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
	// (The weave's start gates may not have run yet, and the switch follows them: its variable, else whether the weave will
	// run. A start in mode 0 has no hook.)
	const char* const value = std::getenv("KYTY_LIGHT_AHEAD");
	if (value != nullptr && *value != '\0' ? std::strtoll(value, nullptr, 10) == 0 : !Weave::Predicted()) return;
	const auto factory = GuestCode::FindUnique(*program, GuestCode::Pattern(Factory));
	bool       known   = factory.has_value();
	for (const auto site: Sites)
		known = known && *factory + site + Store.size() <= program->base_vaddr + program->mapped_size &&
		        std::memcmp(reinterpret_cast<const void*>(*factory + site), Store.data(), Store.size()) == 0;
	if (!known) {
		std::printf("Demon's Souls lighting: the files' factory is not of a known build; no buffer is made ahead of its first use\n");
		return;
	}
	int32_t displacement = 0;
	std::memcpy(&displacement, reinterpret_cast<const void*>(*factory + VtableAt), sizeof(displacement));
	g_vtable             = *factory + VtableAt + sizeof(displacement) + static_cast<int64_t>(displacement);
	const auto requested = program->base_vaddr + CaveOffset;
	const auto allocated = Libs::LibKernel::Memory::AllocateRuntimeMemory(
	    requested, PageSize, Common::VirtualMemory::Mode::ExecuteReadWrite, "demons_souls_light_ahead", true);
	if (allocated != requested) {
		if (allocated) Libs::LibKernel::Memory::FreeGuestMemory(allocated, PageSize);
		std::printf("Demon's Souls lighting: no room for the hook's code; no buffer is made ahead of its first use\n");
		return;
	}
	using namespace Xbyak::util;
	Xbyak::ClearError();
	Xbyak::CodeGenerator                c(PageSize, reinterpret_cast<void*>(allocated));
	std::array<uint64_t, Sites.size()> stubs {};
	for (size_t i = 0; i < Sites.size(); ++i) {
		c.align(16);
		stubs[i] = allocated + c.getSize();
		EmitHostCall(c, reinterpret_cast<const void*>(&Finished));
		c.db(Store.data(), Store.size()); // (the replaced instructions, the compare last: its flags stand)
		c.jmp(reinterpret_cast<const void*>(*factory + Sites[i] + Store.size()));
	}
	c.ready();
	if (Xbyak::GetError() || !Common::VirtualMemory::FlushInstructionCache(allocated, c.getSize()) ||
	    !Libs::LibKernel::Memory::ProtectGuestMemory(allocated, PageSize, Common::VirtualMemory::Mode::ExecuteRead, nullptr)) {
		Libs::LibKernel::Memory::FreeGuestMemory(allocated, PageSize);
		std::printf("Demon's Souls lighting: the hook's code could not be made; no buffer is made ahead of its first use\n");
		return;
	}
	// (Before guest threads run; program memory is writable to the host.)
	for (size_t i = 0; i < Sites.size(); ++i) {
		const uint64_t                    site = *factory + Sites[i];
		std::array<uint8_t, Store.size()> code {};
		code.fill(0xcc);
		code[0]         = 0xe9;
		const auto jump = static_cast<int32_t>(stubs[i] - (site + 5));
		std::memcpy(code.data() + 1, &jump, sizeof(jump));
		std::memcpy(reinterpret_cast<void*>(site), code.data(), code.size());
		Common::VirtualMemory::FlushInstructionCache(site, code.size());
	}
	std::printf("Demon's Souls lighting: each baked lighting file noted as the game finishes it (eboot+0x%llx, +0x%llx), its "
	            "buffers made ahead of its first use (KYTY_LIGHT_AHEAD=0: at it)\n",
	            static_cast<unsigned long long>(*factory + Sites[0] - program->base_vaddr),
	            static_cast<unsigned long long>(*factory + Sites[1] - program->base_vaddr));
#endif
}

} // namespace Loader::DemonsSoulsLightAhead
