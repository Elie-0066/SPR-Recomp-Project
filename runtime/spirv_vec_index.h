#pragma once
#include <stdint.h>

// A copy of module w (n words) in which every load of one component of a uniform-block vector at a computed component
// index loads the whole vector and selects the component (spirv_vec_index.c). NULL when the module has no such load or
// a layout the rewrite does not know; the caller then keeps the module as it is. *n_loads: loads rewritten.
uint32_t *spirv_vec_index(const uint32_t *w, uint64_t n, uint64_t *out_n, unsigned *n_loads);
