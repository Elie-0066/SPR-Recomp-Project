#pragma once
#include <stdint.h>

// A copy of module w (n words) whose discards that a derivative follows become OpDemoteToHelperInvocation
// (spirv_demote.c). NULL when nothing changes: no such discard, a malformed module, or one that demotes already. The
// caller turns it on only where the device enables shaderDemoteToHelperInvocation.
uint32_t *spirv_demote(const uint32_t *w, uint64_t n, uint64_t *out_n);
