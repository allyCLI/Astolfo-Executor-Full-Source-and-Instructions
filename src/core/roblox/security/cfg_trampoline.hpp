#pragma once

#include <cstdint>

namespace astolfo::cfg
{
// Returns a callable address that passes Hyperion's CFG page check and jumps
// to `target`. Targets on pages whose CFG bitmap bit is already set (engine
// code, system DLLs) are returned unchanged. Module targets get a 12-byte
// `mov rax, target; jmp rax` trampoline carved from a code cave inside an
// already CFG-valid system DLL page, so Hyperion's bitmap is never modified.
uintptr_t Wrap(uintptr_t target);

template <typename Fn>
inline Fn WrapFn(Fn fn)
{
    return reinterpret_cast<Fn>(Wrap(reinterpret_cast<uintptr_t>(fn)));
}
} // namespace astolfo::cfg
