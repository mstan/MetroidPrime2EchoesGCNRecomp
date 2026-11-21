// SPDX-License-Identifier: MIT
// G2ME01 rev 0 CAABox::InsidePlane and CFrustumPlanes::BoxInFrustumPlanes.
// Both are read-only EABI predicates. The box holds minima then maxima.
#include <float.h>
#include <math.h>
#include <string.h>

static float echoes_coordinate(const u8* p, bool* ordinary) {
    u32 bits = read_be32(p);
    u32 magnitude = bits & 0x7fffffffu;
    if (magnitude && (magnitude < 0x00800000u || magnitude >= 0x7f800000u))
        *ordinary = false;
    float value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static bool echoes_test_planes(CPUState* cpu, bool frustum) {
    // NI selects flush-to-zero on the guest. Near underflow, let the native
    // PowerPC body handle the guest mode's rounding and exception details.
    if (cpu->exception || !(cpu->msr & PPC_MSR_FP) || (cpu->fpscr & 0xfbu) ||
        !cpu->ram || cpu->downcount > 0 || g_mem_write_journal)
        return false;
    const s64 budget = cpu->cycle_budget < cpu->cycle_deadline_budget
        ? cpu->cycle_budget : cpu->cycle_deadline_budget;
    if (budget <= 0) return false;
    const u32 box = cpu->gpr[frustum ? 4 : 3];
    u32 planes = cpu->gpr[frustum ? 3 : 4];
    if ((box | planes) & 3u) return false;
    u32 count = 1;
    if (frustum) {
        if (!ppc_dispatch_poll_read_stable(cpu, planes, 4)) return false;
        const s32 size = (s32)read_be32(cpu->ram + (planes - GC_RAM_BASE));
        count = size > 0 ? (u32)size : 0;
        planes += 4;
    }
    const s64 overhead = frustum ? 24 : 0;
    const s64 per_plane = frustum ? 32 : 23;
    if (overhead + per_plane * count > budget + cpu->downcount) return false;
    if (count && (count > cpu->ram_size / 16u ||
                  !ppc_dispatch_poll_read_stable(cpu, box, 24) ||
                  !ppc_dispatch_poll_read_stable(cpu, planes, count * 16u)))
        return false;
    bool inside = true;
    u32 tested = 0;
    if (count) {
        float bounds[6];
        bool ordinary = true;
        for (unsigned i = 0; i < 6; ++i)
            bounds[i] = echoes_coordinate(cpu->ram + (box - GC_RAM_BASE) + 4u*i, &ordinary);
        const u8* plane = cpu->ram + (planes - GC_RAM_BASE);
        while (tested < count) {
            const float x = echoes_coordinate(plane, &ordinary), y = echoes_coordinate(plane + 4, &ordinary);
            const float z = echoes_coordinate(plane + 8, &ordinary), distance = echoes_coordinate(plane + 12, &ordinary);
            if (!ordinary) return false;
            // Echoes rounds Y's product first, then performs two single-precision
            // fused multiply-adds. Equality rejects a box touching this plane.
            const float py = y * bounds[y >= 0 ? 1 : 4];
            const float pxy = fmaf(x, bounds[x >= 0 ? 0 : 3], py);
            const float dot = fmaf(z, bounds[z >= 0 ? 2 : 5], pxy);
            ++tested;
            if (!isfinite(dot) || !isfinite(distance)) return false;
            if ((cpu->fpscr & 4u) && ((py != 0 && fabsf(py) <= FLT_MIN) ||
                                      (pxy != 0 && fabsf(pxy) <= FLT_MIN) ||
                                      (dot != 0 && fabsf(dot) <= FLT_MIN))) return false;
            if (dot >= distance) { inside = false; break; }
            plane += 16;
        }
    }
    cpu->gpr[3] = inside;
    cpu->pc = cpu->lr & ~3u;
    cpu->cycle_observation_suffix = 0;
    cpu->downcount -= overhead + per_plane * tested;
    return true;
}
