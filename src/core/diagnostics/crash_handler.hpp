#pragma once

#include <cstddef>

namespace CrashHandler
{
void Initialize();

// Writers run inside the crash handler, so they must only read atomics and
// format a short line: no allocation, no logging, no locks that a crashed
// thread could already hold.
using StateSnapshotFn = void (*)(char* Buffer, size_t Size);
void SetStateSnapshot(StateSnapshotFn Fn);
} // namespace CrashHandler
