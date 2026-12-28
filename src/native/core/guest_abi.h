/* Native engine reconstruction: the guest ABI as seen by a native replacement.
 *
 * A native replacement takes the place of one translated function of ago.exe. It is entered at the function's entry, with
 * the translated CPU state (cpu_t, src/guest/boot/executor/lift_rt.h) exactly as the guest `call` left it: arguments in
 * RCX, RDX, R8, R9 and on the guest stack (Microsoft x64 convention), the return address at [RSP]. GuestCall reads the
 * arguments, writes the result and performs the `ret`, so native code never touches register offsets itself.
 *
 * Guest memory model: the image's data sections sit at their original addresses (fixed base 0x140000000) and every guest
 * pointer is a host pointer (identity mapping, lift_rt.h GADDR). guest_ptr() is the one place a native module turns a
 * guest address into a host pointer, so a future relocated model changes here only.
 *
 * Threading: guest state that a replacement owns stays in its original guest object while translated readers remain.
 * The guest's ordinary loads and stores are plain accesses on x86-64 hosts and acquire/release on AArch64
 * (guest_memory_order.h). A replacement that shares state with another guest thread must use the same model; the
 * subsystems replaced so far are owned by the game's main thread (checked by the registry, see native_registry.h).
 */
#ifndef FGO_NATIVE_GUEST_ABI_H
#define FGO_NATIVE_GUEST_ABI_H

#include <cstdint>
#include <cstring>

struct cpu; /* cpu_t of lift_rt.h: the translated CPU state, register bytes first */

namespace fgo::native {

using GuestAddress = std::uint64_t;
inline constexpr GuestAddress kImageBase = 0x140000000ULL;
constexpr GuestAddress image_address(std::uint32_t rva) { return kImageBase + rva; }

template <class T> inline T *guest_ptr(GuestAddress address) { return reinterpret_cast<T *>(static_cast<std::uintptr_t>(address)); }
inline GuestAddress guest_address(const void *host) { return static_cast<GuestAddress>(reinterpret_cast<std::uintptr_t>(host)); }

/* Offsets of the registers in cpu_t (Ghidra's x86-64 register space, lift_rt.h). */
namespace reg {
inline constexpr unsigned RAX = 0x0, RCX = 0x8, RDX = 0x10, RSP = 0x20, R8 = 0x80, R9 = 0x88, RIP = 0x288, XMM0 = 0x1200;
}

/* Width of a function's declared result: what a differential comparison compares (an x64 callee that returns a bool
   writes AL and leaves the rest of RAX undefined, so only AL is part of the contract). */
enum class Result : std::uint8_t { None, Bool, Int32, Int64 };

class GuestCall {
public:
    explicit GuestCall(cpu *state) : state_(state) {}
    cpu *state() const { return state_; }

    std::uint64_t arg(unsigned index) const {
        static constexpr unsigned kRegs[4] = {reg::RCX, reg::RDX, reg::R8, reg::R9};
        if (index < 4) return reg64(kRegs[index]);
        /* stack arguments: above the return address and the 32-byte home space */
        return *guest_ptr<std::uint64_t>(reg64(reg::RSP) + 8 + 0x20 + 8 * (index - 4));
    }
    /* The caller's return address as an image RVA (at the entry, before finish()): which call site asks. */
    std::uint32_t return_rva() const { return static_cast<std::uint32_t>(*guest_ptr<std::uint64_t>(reg64(reg::RSP)) - kImageBase); }
    std::int32_t arg_i32(unsigned index) const { return static_cast<std::int32_t>(arg(index)); }
    std::uint32_t arg_u32(unsigned index) const { return static_cast<std::uint32_t>(arg(index)); }
    bool arg_bool(unsigned index) const { return static_cast<std::uint8_t>(arg(index)) != 0; }

    /* Results, as the original writes them: a 32-bit result zero-extends into RAX, a bool replaces AL only. */
    void return_i32(std::int32_t value) { reg64(reg::RAX) = static_cast<std::uint32_t>(value); }
    void return_u64(std::uint64_t value) { reg64(reg::RAX) = value; }
    void return_bool(bool value) { reg64(reg::RAX) = (reg64(reg::RAX) & ~0xffULL) | (value ? 1u : 0u); }

    /* The guest `ret`: pop the return address into RIP. Every native replacement ends with it. */
    void finish() {
        std::uint64_t &rsp = reg64(reg::RSP);
        reg64(reg::RIP) = *guest_ptr<std::uint64_t>(rsp);
        rsp += 8;
    }

    /* cpu_t keeps registers as bytes; an aliasing 64-bit view of one register */
    typedef std::uint64_t __attribute__((may_alias)) Reg64;
    Reg64 &reg64(unsigned offset) const { return *reinterpret_cast<Reg64 *>(reinterpret_cast<unsigned char *>(state_) + offset); }

private:
    cpu *state_;
};

} // namespace fgo::native

#endif
