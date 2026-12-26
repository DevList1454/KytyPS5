#include "loader/guestLoad.h"

#include "common/assert.h"
#include "common/common.h"

#include <Zydis/Zydis.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstring>

#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
#include <windows.h> // IWYU pragma: keep
#elif !defined(__APPLE__)
#include <ucontext.h>
#endif

namespace Loader {
namespace {

constexpr size_t MaxLength = ZYDIS_MAX_INSTRUCTION_LENGTH;
constexpr uint8_t NoRegister = 0xff;

// The registers of a faulted thread, by number.
#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
struct Registers {
	CONTEXT* context;
	explicit Registers(void* native): context(static_cast<CONTEXT*>(native)) {}
	[[nodiscard]] uint64_t Get(uint8_t number) const { return (&context->Rax)[number]; } // (Rax to R15 lie by number)
	void                   Set(uint8_t number, uint64_t value) const { (&context->Rax)[number] = value; }
	[[nodiscard]] uint64_t Pointer() const { return context->Rip; }
	void                   SetPointer(uint64_t value) const { context->Rip = value; }
	[[nodiscard]] uint32_t Flags() const { return context->EFlags; }
	void                   SetFlags(uint32_t value) const { context->EFlags = value; }
};
static_assert(offsetof(CONTEXT, R15) == offsetof(CONTEXT, Rax) + 15 * sizeof(DWORD64));
static_assert(offsetof(CONTEXT, Rsp) == offsetof(CONTEXT, Rax) + 4 * sizeof(DWORD64));
#define KYTY_GUEST_LOAD_REGISTERS 1
#elif defined(__linux__)
struct Registers {
	static constexpr std::array<int, 16> Index {REG_RAX, REG_RCX, REG_RDX, REG_RBX, REG_RSP, REG_RBP, REG_RSI, REG_RDI,
	                                            REG_R8,  REG_R9,  REG_R10, REG_R11, REG_R12, REG_R13, REG_R14, REG_R15};
	greg_t* registers;
	explicit Registers(void* native): registers(static_cast<ucontext_t*>(native)->uc_mcontext.gregs) {}
	[[nodiscard]] uint64_t Get(uint8_t number) const { return static_cast<uint64_t>(registers[Index[number]]); }
	void                   Set(uint8_t number, uint64_t value) const { registers[Index[number]] = static_cast<greg_t>(value); }
	[[nodiscard]] uint64_t Pointer() const { return static_cast<uint64_t>(registers[REG_RIP]); }
	void                   SetPointer(uint64_t value) const { registers[REG_RIP] = static_cast<greg_t>(value); }
	[[nodiscard]] uint32_t Flags() const { return static_cast<uint32_t>(registers[REG_EFL]); }
	void                   SetFlags(uint32_t value) const {
        registers[REG_EFL] = static_cast<greg_t>((static_cast<uint64_t>(registers[REG_EFL]) & ~uint64_t {0xffffffff}) | value);
	}
};
#define KYTY_GUEST_LOAD_REGISTERS 1
#endif

#if defined(KYTY_GUEST_LOAD_REGISTERS)

// One decoded instruction: what does not change from one execution to the next.
struct Form {
	uint64_t                        pointer = 0;
	std::array<uint8_t, MaxLength>  code {};
	uint8_t                         bytes = 0; // of `code` (less than 15 before a page's end)
	bool                            relative = false; // the address counts from the instruction's end
	uint8_t                         base = NoRegister, index = NoRegister, scale = 0, source = NoRegister;
	int64_t                         displacement = 0;
	uint64_t                        constant     = 0;
	GuestLoad                       load; // (address and other left 0)
};

uint8_t RegisterNumber(ZydisRegister reg) {
	const auto id = ZydisRegisterGetId(ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, reg));
	return id >= 0 && id < 16 ? static_cast<uint8_t>(id) : NoRegister;
}

bool IsHighByte(ZydisRegister reg) {
	return reg == ZYDIS_REGISTER_AH || reg == ZYDIS_REGISTER_CH || reg == ZYDIS_REGISTER_DH || reg == ZYDIS_REGISTER_BH;
}

bool IsGeneral(const ZydisDecodedOperand& operand) {
	return operand.type == ZYDIS_OPERAND_TYPE_REGISTER && !IsHighByte(operand.reg.value) &&
	       RegisterNumber(operand.reg.value) != NoRegister &&
	       ZydisRegisterGetClass(ZydisRegisterGetLargestEnclosing(ZYDIS_MACHINE_MODE_LONG_64, operand.reg.value)) ==
	           ZYDIS_REGCLASS_GPR64;
}

bool Decode(Form& form) {
	static const ZydisDecoder decoder = [] {
		ZydisDecoder value {};
		EXIT_IF(!ZYAN_SUCCESS(ZydisDecoderInit(&value, ZYDIS_MACHINE_MODE_LONG_64, ZYDIS_STACK_WIDTH_64)));
		return value;
	}();
	ZydisDecodedInstruction                                  instruction {};
	std::array<ZydisDecodedOperand, ZYDIS_MAX_OPERAND_COUNT> operands {};
	auto&                                                    load = form.load;
	load.op                                                       = GuestLoad::Op::None;
	if (!ZYAN_SUCCESS(ZydisDecoderDecodeFull(&decoder, form.code.data(), form.bytes, &instruction, operands.data()))) return false;
	if (instruction.operand_count_visible != 2 || instruction.address_width != 64 ||
	    (instruction.attributes & (ZYDIS_ATTRIB_HAS_LOCK | ZYDIS_ATTRIB_HAS_REP | ZYDIS_ATTRIB_HAS_REPE | ZYDIS_ATTRIB_HAS_REPNE)) != 0)
		return false;
	const bool  first  = operands[0].type == ZYDIS_OPERAND_TYPE_MEMORY;
	const auto& memory = operands[first ? 0 : 1];
	const auto& other  = operands[first ? 1 : 0];
	if (memory.type != ZYDIS_OPERAND_TYPE_MEMORY || memory.mem.type != ZYDIS_MEMOP_TYPE_MEM ||
	    (memory.mem.segment != ZYDIS_REGISTER_DS && memory.mem.segment != ZYDIS_REGISTER_SS) ||
	    (memory.actions & ZYDIS_OPERAND_ACTION_MASK_WRITE) != 0)
		return false;
	using Op = GuestLoad::Op;
	switch (instruction.mnemonic) {
		case ZYDIS_MNEMONIC_MOV:
		case ZYDIS_MNEMONIC_MOVZX: load.op = Op::Move; break;
		case ZYDIS_MNEMONIC_MOVSX:
		case ZYDIS_MNEMONIC_MOVSXD: load.op = Op::MoveSigned; break;
		case ZYDIS_MNEMONIC_CMP: load.op = first ? Op::Compare : Op::CompareReverse; break;
		case ZYDIS_MNEMONIC_TEST: load.op = Op::Test; break;
		case ZYDIS_MNEMONIC_ADD: load.op = Op::Add; break;
		case ZYDIS_MNEMONIC_SUB: load.op = Op::Sub; break;
		case ZYDIS_MNEMONIC_AND: load.op = Op::And; break;
		case ZYDIS_MNEMONIC_OR: load.op = Op::Or; break;
		case ZYDIS_MNEMONIC_XOR: load.op = Op::Xor; break;
		default: return false;
	}
	const auto bits = [](uint32_t value) { return value == 8 || value == 16 || value == 32 || value == 64; };
	const auto none = [&load] {
		load.op = Op::None;
		return false;
	};
	if (!bits(memory.size)) return none();
	load.size   = static_cast<uint8_t>(memory.size / 8);
	load.width  = load.size;
	load.length = instruction.length;
	if (other.type == ZYDIS_OPERAND_TYPE_IMMEDIATE) {
		// (A comparison or a test only: a move or an operation has a register here.)
		if (load.op != Op::Compare && load.op != Op::Test) return none();
		form.constant = other.imm.is_signed ? static_cast<uint64_t>(other.imm.value.s) : other.imm.value.u;
	} else {
		if (!IsGeneral(other) || !bits(other.size)) return none();
		load.width  = static_cast<uint8_t>(other.size / 8);
		load.reg    = RegisterNumber(other.reg.value);
		form.source = load.reg;
		const bool extends = load.op == Op::Move || load.op == Op::MoveSigned;
		if (extends ? load.width < load.size : load.width != load.size) return none();
	}
	if (memory.mem.base == ZYDIS_REGISTER_RIP) {
		form.relative = true;
	} else if (memory.mem.base != ZYDIS_REGISTER_NONE && (form.base = RegisterNumber(memory.mem.base)) == NoRegister) {
		return none();
	}
	if (memory.mem.index != ZYDIS_REGISTER_NONE && (form.index = RegisterNumber(memory.mem.index)) == NoRegister) return none();
	form.scale        = memory.mem.scale;
	form.displacement = memory.mem.disp.value;
	return true;
}

constexpr uint64_t Mask(uint8_t bytes) {
	return bytes >= 8 ? UINT64_MAX : (uint64_t {1} << (bytes * 8u)) - 1u;
}

// The status flags of an addition or a subtraction, and of a logical operation (its carry and overflow are 0, its
// auxiliary carry is undefined: 0, as AMD's processors leave it).
constexpr uint32_t Carry = 1u << 0u, Parity = 1u << 2u, Auxiliary = 1u << 4u, Zero = 1u << 6u, Sign = 1u << 7u, Overflow = 1u << 11u;
constexpr uint32_t Status = Carry | Parity | Auxiliary | Zero | Sign | Overflow;

uint32_t ResultFlags(uint64_t result, uint8_t width) {
	return ((std::popcount(result & 0xffu) & 1) == 0 ? Parity : 0u) | (result == 0 ? Zero : 0u) |
	       (((result >> (width * 8u - 1u)) & 1u) != 0 ? Sign : 0u);
}

uint64_t Subtract(uint64_t a, uint64_t b, uint8_t width, uint32_t* flags) {
	const auto result = (a - b) & Mask(width);
	*flags = ResultFlags(result, width) | (a < b ? Carry : 0u) | (((a ^ b ^ result) & 0x10u) != 0 ? Auxiliary : 0u) |
	         ((((a ^ b) & (a ^ result)) >> (width * 8u - 1u) & 1u) != 0 ? Overflow : 0u);
	return result;
}

uint64_t AddUp(uint64_t a, uint64_t b, uint8_t width, uint32_t* flags) {
	const auto result = (a + b) & Mask(width);
	*flags = ResultFlags(result, width) | (result < a ? Carry : 0u) | (((a ^ b ^ result) & 0x10u) != 0 ? Auxiliary : 0u) |
	         (((~(a ^ b) & (a ^ result)) >> (width * 8u - 1u) & 1u) != 0 ? Overflow : 0u);
	return result;
}

#endif

} // namespace

bool DecodeGuestLoad(const void* native_context, GuestLoad* load) {
#if defined(KYTY_GUEST_LOAD_REGISTERS)
	const Registers registers(const_cast<void*>(native_context));
	const auto      pointer = registers.Pointer();
	const auto*     code    = reinterpret_cast<const uint8_t*>(pointer);
	// (Never past the instruction's own page: what follows it may be no memory. An instruction that crosses is no load.)
	const auto bytes = static_cast<uint8_t>(std::min<uint64_t>(MaxLength, 0x1000u - (pointer & 0xfffu)));
	thread_local std::array<Form, 64> forms {};
	auto& form = forms[(pointer ^ (pointer >> 6u)) & 63u];
	if (form.pointer != pointer || form.bytes != bytes || std::memcmp(form.code.data(), code, bytes) != 0) {
		form         = {};
		form.pointer = pointer;
		form.bytes   = bytes;
		std::memcpy(form.code.data(), code, bytes);
		(void)Decode(form);
	}
	if (form.load.op == GuestLoad::Op::None) return false;
	*load         = form.load;
	load->address = static_cast<uint64_t>(form.displacement) + (form.relative ? pointer + load->length : 0u) +
	                (form.base != NoRegister ? registers.Get(form.base) : 0u) +
	                (form.index != NoRegister ? registers.Get(form.index) * form.scale : 0u);
	load->other = (form.source != NoRegister ? registers.Get(form.source) : form.constant) & Mask(load->width);
	return true;
#else
	(void)native_context, (void)load;
	return false;
#endif
}

void FinishGuestLoad(void* native_context, const GuestLoad& load, uint64_t value) {
#if defined(KYTY_GUEST_LOAD_REGISTERS)
	const Registers registers(native_context);
	value &= Mask(load.size);
	const auto put = [&](uint64_t result) {
		// (A 32-bit result clears the register's upper half; an 8- or 16-bit one leaves the rest.)
		registers.Set(load.reg, load.width >= 4 ? result & Mask(load.width)
		                                        : (registers.Get(load.reg) & ~Mask(load.width)) | (result & Mask(load.width)));
	};
	uint32_t   flags = 0;
	const auto logic = [&](uint64_t result) {
		flags = ResultFlags(result, load.width);
		return result;
	};
	using Op         = GuestLoad::Op;
	bool sets_flags  = true;
	switch (load.op) {
		case Op::Move:
			put(value);
			sets_flags = false;
			break;
		case Op::MoveSigned: {
			const uint64_t sign = uint64_t {1} << (load.size * 8u - 1u);
			put((value ^ sign) - sign);
			sets_flags = false;
			break;
		}
		case Op::Compare: (void)Subtract(value, load.other, load.width, &flags); break;
		case Op::CompareReverse: (void)Subtract(load.other, value, load.width, &flags); break;
		case Op::Test: (void)logic(value & load.other); break;
		case Op::Add: put(AddUp(load.other, value, load.width, &flags)); break;
		case Op::Sub: put(Subtract(load.other, value, load.width, &flags)); break;
		case Op::And: put(logic(value & load.other)); break;
		case Op::Or: put(logic(value | load.other)); break;
		case Op::Xor: put(logic(value ^ load.other)); break;
		case Op::None: return;
	}
	if (sets_flags) registers.SetFlags((registers.Flags() & ~Status) | flags);
	registers.SetPointer(registers.Pointer() + load.length);
#else
	(void)native_context, (void)load, (void)value;
#endif
}

} // namespace Loader
