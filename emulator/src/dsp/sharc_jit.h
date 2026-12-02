#pragma once

#include <cstdint>

namespace x32::dsp {

struct SharcCore;

// Builds and loads a cached native .dylib for all reachable instructions in
// `core`, setting `core.jit_run`. Safe to call multiple times; unchanged code
// hashes hit the in-memory and /tmp/x32_jit_cache dylib cache in microseconds.
bool jit_compile(SharcCore& core);

} // namespace x32::dsp
