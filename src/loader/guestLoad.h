#ifndef KYTY_LOADER_GUEST_LOAD_H_
#define KYTY_LOADER_GUEST_LOAD_H_
// KYTY_SHARED_PAGE_READS (src/local/shared-page-reads.h): a guest instruction that faulted on a read of guest memory,
// decoded when it is a plain load, and finished with a value in place of the access.
#include <cstdint>

namespace Loader {

// What the instruction does with the bytes it reads. The integer forms only: a move (plain, zero- or sign-extended), a
// comparison or a test against a register or a constant, an add, sub, and, or, xor into a register. Everything else
// (vector registers, high byte registers, a locked or repeated access, FS or GS, a write) is no load here.
struct GuestLoad {
	enum class Op : uint8_t { None, Move, MoveSigned, Compare, CompareReverse, Test, Add, Sub, And, Or, Xor };

	uint64_t address = 0; // the first byte read
	uint64_t other   = 0; // the register's or the constant's value (Compare: memory less it; CompareReverse: it less memory)
	uint8_t  size    = 0; // bytes read: 1, 2, 4 or 8
	uint8_t  width   = 0; // bytes of the destination register, or of the operation
	uint8_t  reg     = 0; // the destination register's number (0 RAX, 1 RCX, 2 RDX, 3 RBX, 4 RSP ... 15 R15)
	uint8_t  length  = 0; // the instruction's bytes
	Op       op      = Op::None;
};

// The instruction at the context's instruction pointer; false when it is no load as above. `native_context`: the faulted
// thread's registers (Windows: CONTEXT; Linux: ucontext_t). Reads the instruction's bytes, nothing else. The decoding is
// kept by thread and address, checked against the instruction's bytes at each use.
[[nodiscard]] bool DecodeGuestLoad(const void* native_context, GuestLoad* load);

// The instruction done with `value` (its low `size` bytes): the register, the flags, the instruction pointer past it.
void FinishGuestLoad(void* native_context, const GuestLoad& load, uint64_t value);

} // namespace Loader

#endif // KYTY_LOADER_GUEST_LOAD_H_
