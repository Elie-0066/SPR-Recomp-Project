// Discard with demote semantics (gfx_spirv.c gfx_spirv_final, docs/maxwell.md 3.5).
//
// From TotK Recomp's spirv_demote and demote_note (runtime/vk_pipeline.c, commits
// fc8761823356de15bed7c42d5a0365873796d1b2 and be7ca2c275be7873c279e72b2c2457143ec38a3b, issues #164 and #1365),
// MIT License, Copyright (c) 2026 Valiantsin Dzerakh. Moved into a file of its own; the on/off decision is the
// caller's.
//
// Maxwell's KIL keeps the fragment running as a helper, so the derivatives its 2x2 quad takes afterwards stay defined;
// the translator emits OpKill, which ends the invocation, and what the quad's other fragments then get from an implicit
// derivative (OpImageQueryLod, implicit-LOD samples, dFdx) is undefined. Mesa keeps computing after a discard; AMD's
// Windows compiler does not: TotK's cloud shader, which discards and then takes OpImageQueryLod, lost fog in the pixels
// sharing a quad with a discarded one, a light blocky fringe round every silhouette against clouds.
// Each OpKill whose block is a direct target of a selection header, and which an OpImageQueryLod, an
// OpDPdx..OpFwidthCoarse or an OpFunctionCall (whose callee may take one) follows later in the same function, becomes
// OpDemoteToHelperInvocation plus a branch to that selection's merge block, so the fragment goes on computing and
// writes nothing. Other kills stay OpKill: a demoted fragment runs the rest of the shader, so demoting every kill made
// each alpha-tested draw pay for its discarded pixels. Program order stands for "after": a derivative in the other arm
// of the kill's selection demotes too (harmless), one reached only by a loop's back edge does not.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "spirv_demote.h"

static uint64_t demote_mods, demote_kept;   // modules with an OpKill: some kill demoted, every kill kept (atomics)

// Logs the split of modules with an OpKill at each power of two of their count.
static void demote_note(int demoted) {
    uint64_t d = demoted ? __atomic_add_fetch(&demote_mods, 1, __ATOMIC_RELAXED) : __atomic_load_n(&demote_mods, __ATOMIC_RELAXED);
    uint64_t k = demoted ? __atomic_load_n(&demote_kept, __ATOMIC_RELAXED) : __atomic_add_fetch(&demote_kept, 1, __ATOMIC_RELAXED);
    uint64_t t = d + k;
    if (!(t & (t - 1)))
        rt_log("vk: discard as demote: %llu shaders with a discard demote it, %llu keep it (no derivative after)",
               (unsigned long long)d, (unsigned long long)k);
}

uint32_t *spirv_demote(const uint32_t *w, uint64_t n, uint64_t *out_n) {
    enum { OP_EXTENSION = 10, OP_CAPABILITY = 17, OP_FUNCTION_END = 56, OP_FUNCTION_CALL = 57, OP_IMAGE_QUERY_LOD = 105,
           OP_DPDX = 207, OP_FWIDTH_COARSE = 215, OP_SELECTION_MERGE = 247, OP_LABEL = 248, OP_BRANCH = 249,
           OP_BRANCH_CONDITIONAL = 250, OP_KILL = 252, OP_DEMOTE = 5380, CAP_DEMOTE = 5379 };
    static const char ext_name[36] = "SPV_EXT_demote_to_helper_invocation";   // 35 characters and the terminator: 9 words
    if (n < 5) return NULL;
    // Pass 1: check the words, count the kills, and note each function's last derivative (or call) by function order.
    uint64_t kills = 0, nfn = 0, cap_fn = 8, last = 0;
    uint64_t *fn_deriv = malloc(cap_fn * sizeof *fn_deriv);
    if (!fn_deriv) return NULL;
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, l = w[i] >> 16;
        if (!l || i + l > n || (op == OP_CAPABILITY && l >= 2 && w[i + 1] == CAP_DEMOTE)) {   // malformed, or demotes already
            free(fn_deriv);
            return NULL;
        }
        kills += op == OP_KILL;
        if (op == OP_IMAGE_QUERY_LOD || (op >= OP_DPDX && op <= OP_FWIDTH_COARSE) || op == OP_FUNCTION_CALL) last = i;
        if (op == OP_FUNCTION_END) {
            if (nfn == cap_fn) {
                uint64_t *g = realloc(fn_deriv, 2 * cap_fn * sizeof *fn_deriv);
                if (!g) { free(fn_deriv); return NULL; }
                fn_deriv = g, cap_fn *= 2;
            }
            fn_deriv[nfn++] = last, last = 0;
        }
        i += l;
    }
    if (!kills) { free(fn_deriv); return NULL; }
    uint32_t bound = w[3] < (1u << 22) ? w[3] : (1u << 22);
    uint32_t *merge_of = calloc(bound ? bound : 1, sizeof *merge_of);   // label -> merge block of the selection that branches to it
    uint32_t *o = malloc((n + 12 + 2 * kills) * 4);
    if (!merge_of || !o) { free(merge_of), free(o), free(fn_deriv); return NULL; }
    uint64_t on_w = 5, changed = 0, fn = 0;
    uint32_t cur = 0, pending = 0;
    int declared = 0;
    memcpy(o, w, 5 * 4);
    for (uint64_t i = 5; i < n;) {
        uint32_t op = w[i] & 0xffff, l = w[i] >> 16;
        const uint32_t *a = w + i + 1;
        if (!declared && op != OP_CAPABILITY) {   // capabilities come first, extensions right after them
            o[on_w++] = 2u << 16 | OP_CAPABILITY, o[on_w++] = CAP_DEMOTE;
            o[on_w++] = 10u << 16 | OP_EXTENSION;
            memcpy(o + on_w, ext_name, sizeof ext_name), on_w += 9;
            declared = 1;
        }
        if (op == OP_LABEL && l >= 2) cur = a[0];
        if (op == OP_BRANCH_CONDITIONAL && l >= 4 && pending) {
            // The true and the false block lie directly in the selection; a target that is the merge block itself does not.
            for (int k = 1; k <= 2; k++)
                if (a[k] < bound && a[k] != pending) merge_of[a[k]] = merge_of[a[k]] ? ~0u : pending;   // two headers: leave it
        }
        pending = op == OP_SELECTION_MERGE && l >= 3 ? a[0] : 0;
        uint32_t m = op == OP_KILL && cur < bound && fn < nfn && fn_deriv[fn] > i ? merge_of[cur] : 0;
        if (m && m != ~0u && m != cur) {
            o[on_w++] = 1u << 16 | OP_DEMOTE;
            o[on_w++] = 2u << 16 | OP_BRANCH, o[on_w++] = m;
            changed++;
        } else {
            memcpy(o + on_w, w + i, l * 4), on_w += l;
        }
        fn += op == OP_FUNCTION_END;
        i += l;
    }
    free(merge_of), free(fn_deriv);
    demote_note(changed != 0);
    if (!changed) { free(o); return NULL; }
    *out_n = on_w;
    return o;
}
