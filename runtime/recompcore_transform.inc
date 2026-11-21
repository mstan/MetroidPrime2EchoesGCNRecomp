// SPDX-License-Identifier: MIT
// G2ME01 rev 0 uses the same row-major affine transform in the SDK and
// CTransform4f. Their entry conventions and final translation additions differ.
#include <float.h>
#include <math.h>
#include <string.h>

static bool echoes_matrix_float(u32 bits) {
    const u32 magnitude = bits & 0x7fffffffu;
    return !magnitude || (magnitude >= 0x00800000u && magnitude < 0x7f800000u);
}

static bool echoes_multiply_transforms(CPUState* cpu, bool sdk) {
    const unsigned cycles = sdk ? 51 : 53;
    if (cpu->exception || !(cpu->msr & PPC_MSR_FP) || !(cpu->hid2 & PPC_HID2_LSQE) ||
        cpu->gqr[0] || (cpu->fpscr & 0xfbu) || !cpu->ram || g_mem_write_journal) return false;
    const s64 budget = cpu->cycle_budget < cpu->cycle_deadline_budget
        ? cpu->cycle_budget : cpu->cycle_deadline_budget;
    if (budget < cycles || cpu->downcount < (s64)cycles-budget || cpu->downcount > 0) return false;

    const u32 dest = cpu->gpr[sdk ? 5 : 3];
    const u32 left = cpu->gpr[sdk ? 3 : 4], right = cpu->gpr[sdk ? 4 : 5];
    const u32 constant = sdk ? 0x80418de8u : cpu->gpr[2]-15852u;
    if (((dest | left | right | constant) & 3u) ||
        !ppc_dispatch_poll_read_stable(cpu, dest, 48) ||
        !ppc_dispatch_poll_read_stable(cpu, left, 48) ||
        !ppc_dispatch_poll_read_stable(cpu, right, 48) ||
        !ppc_dispatch_poll_read_stable(cpu, constant, sdk ? 8 : 4)) return false;
    const u8* k = cpu->ram + (constant-GC_RAM_BASE);
    if (read_be32(k) || (sdk && read_be32(k+4) != 0x3f800000u)) return false;
    // Both entries support an in-place product. Leave partial overlap, which
    // can expose the original interleaved loads and stores, to the reference.
    if ((left != dest && (left > dest ? left-dest : dest-left) < 48) ||
        (right != dest && (right > dest ? right-dest : dest-right) < 48)) return false;

    float a[12], b[12], result[12];
    const u8 *l = cpu->ram + (left-GC_RAM_BASE), *r = cpu->ram + (right-GC_RAM_BASE);
    for (unsigned i=0; i<12; ++i) {
        const u32 x = read_be32(l+i*4), y = read_be32(r+i*4);
        if (!echoes_matrix_float(x) || !echoes_matrix_float(y)) return false;
        memcpy(a+i, &x, 4);
        memcpy(b+i, &y, 4);
    }
    for (unsigned row=0; row<3; ++row) {
        const float* v = a+4*row;
        for (unsigned col=0; col<4; ++col) {
            const float first = v[0]*b[col];
            const float second = fmaf(v[1], b[col+4], first);
            float dot = fmaf(v[2], b[col+8], second);
            if (!isfinite(dot)) return false;
            if ((cpu->fpscr & 4u) &&
                ((first != 0 && fabsf(first) <= FLT_MIN) ||
                 (second != 0 && fabsf(second) <= FLT_MIN) ||
                 (dot != 0 && fabsf(dot) <= FLT_MIN))) return false;
            if (col==2) dot = sdk ? fmaf(0.0f, v[3], dot) : 0.0f+dot;
            if (col==3) dot += v[3];
            if (!isfinite(dot) || (dot != 0 && fabsf(dot) <= FLT_MIN)) return false;
            result[row*4+col] = dot;
        }
    }
    u8* output = cpu->ram + (dest-GC_RAM_BASE);
    for (unsigned i=0; i<12; ++i) {
        u32 bits;
        memcpy(&bits, result+i, 4);
        write_be32(output+i*4, bits);
    }
    // A 48-byte destination can intersect up to three 32-byte reservation lines.
    clear_matching_reservation(cpu, dest);
    clear_matching_reservation(cpu, dest+32);
    clear_matching_reservation(cpu, dest+47);
    const float last = result[10];
    const unsigned cls = last==0 ? (signbit(last) ? 0x12u : 2u) : (last<0 ? 8u : 4u);
    cpu->fpscr = (cpu->fpscr & ~0x1f000u) | (cls<<12);
    cpu->pc = cpu->lr & ~3u;
    cpu->cycle_observation_suffix = 0;
    cpu->downcount -= cycles;
    return true;
}
