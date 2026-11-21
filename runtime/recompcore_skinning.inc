// SPDX-License-Identifier: MIT
// G2ME01 rev 0. Combine bind-pose adjustment and virtual-bone blending into
// one model-space operation. The view-dependent position/normal matrices
// and subsequent vertex submission still consume the finished transforms.
#include <math.h>
#include <string.h>
#ifdef ECHOES_SKIN_PROFILE
#include <stdio.h>
#include <stdlib.h>
static u64 echoes_skin_calls, echoes_skin_completed, echoes_skin_hits, echoes_skin_deadlines;
static void echoes_skin_report(void) {
    fprintf(stderr, "[echoes-skinning] entries=%llu completed=%llu reused=%llu deadlines=%llu\n",
            (unsigned long long)echoes_skin_calls, (unsigned long long)echoes_skin_completed,
            (unsigned long long)echoes_skin_hits, (unsigned long long)echoes_skin_deadlines);
}
#endif

enum {
    ECHOES_JOINT_LIMIT = 100, // Capacity of the reference bind-offset workspace
    ECHOES_SKIN_LIMIT = 512,
    ECHOES_JOINT_BYTES = 60,
    ECHOES_BIND_BYTES = 12,
    ECHOES_BONE_BYTES = 32,
    ECHOES_AFFINE_BYTES = 48,
    ECHOES_SKIN_CACHE_ENTRIES = 32,
};

typedef struct {
    u32 rules, joint_count, bone_count;
    u8 joints[ECHOES_JOINT_LIMIT * ECHOES_JOINT_BYTES];
    u8 bind[ECHOES_JOINT_LIMIT * ECHOES_BIND_BYTES];
    u8 bones[ECHOES_SKIN_LIMIT * ECHOES_BONE_BYTES];
    u8 affine[ECHOES_SKIN_LIMIT * ECHOES_AFFINE_BYTES];
} EchoesSkinCache;

static EchoesSkinCache echoes_skin_cache[ECHOES_SKIN_CACHE_ENTRIES];

static const u8* echoes_skin_span(CPUState* cpu, u32 address, u32 bytes) {
    if ((address & 3u) || !ppc_dispatch_poll_read_stable(cpu, address, bytes))
        return NULL;
    return cpu->ram + (address - GC_RAM_BASE);
}

static float echoes_skin_float(const u8* source) {
    u32 bits = read_be32(source);
    float value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

static void echoes_skin_store_float(u8* dest, float value) {
    u32 bits;
    memcpy(&bits, &value, sizeof bits);
    write_be32(dest, bits);
}

static bool echoes_skin_overlap(u32 a, u32 a_bytes, u32 b, u32 b_bytes) {
    return (u64)a < (u64)b + b_bytes && (u64)b < (u64)a + a_bytes;
}

static bool echoes_build_model_skin(CPUState* cpu) {
#ifdef ECHOES_SKIN_PROFILE
    if (!echoes_skin_calls++)
        atexit(echoes_skin_report);
#endif
    if (cpu->exception || !(cpu->msr & PPC_MSR_FP) || !(cpu->hid2 & PPC_HID2_LSQE) ||
        cpu->gqr[0] || (cpu->fpscr & 0xfbu) || !cpu->ram || g_mem_write_journal ||
        cpu->downcount > 0)
        return false;

    const u32 rules = cpu->gpr[3], pose = cpu->gpr[4], layout = cpu->gpr[5], output = cpu->gpr[6];
    const u8* rule_header = echoes_skin_span(cpu, rules, 16);
    const u8* pose_header = echoes_skin_span(cpu, pose, 16);
    const u8* layout_header = echoes_skin_span(cpu, layout, 0x4c);
    if (!rule_header || !pose_header || !layout_header)
        return false;

    const u32 joint_count = read_be32(pose_header + 4);
    const u32 bone_count = read_be32(rule_header + 4);
    if (!joint_count || joint_count > ECHOES_JOINT_LIMIT ||
        !bone_count || bone_count > ECHOES_SKIN_LIMIT)
        return false;

    const u32 joint_address = read_be32(pose_header + 12);
    const u32 bind_address = read_be32(layout_header + 0x48);
    const u32 bone_address = read_be32(rule_header + 12);
    const u32 joint_bytes = joint_count * ECHOES_JOINT_BYTES;
    const u32 bind_bytes = joint_count * ECHOES_BIND_BYTES;
    const u32 bone_bytes = bone_count * ECHOES_BONE_BYTES;
    const u32 output_bytes = bone_count * ECHOES_AFFINE_BYTES;
    const u8* joints = echoes_skin_span(cpu, joint_address, joint_bytes);
    const u8* bind = echoes_skin_span(cpu, bind_address, bind_bytes);
    const u8* bones = echoes_skin_span(cpu, bone_address, bone_bytes);
    const u8* destination = echoes_skin_span(cpu, output, output_bytes);
    if (!joints || !bind || !bones || !destination ||
        echoes_skin_overlap(output, output_bytes, joint_address, joint_bytes) ||
        echoes_skin_overlap(output, output_bytes, bind_address, bind_bytes) ||
        echoes_skin_overlap(output, output_bytes, bone_address, bone_bytes) ||
        echoes_skin_overlap(output, output_bytes, rules, 16) ||
        echoes_skin_overlap(output, output_bytes, pose, 16))
        return false;

    // Charge the operation to the current dispatch. The original path handles
    // calls whose work crosses an intervening device deadline.
    s64 cycles = 50 + 47 * joint_count;
    static const unsigned influence_cost[] = {88, 109, 153, 296};
    for (u32 b = 0; b < bone_count; ++b) {
        const u8* bone = bones + b * ECHOES_BONE_BYTES;
        const u32 influences = read_be32(bone);
        if (!influences || influences > 3)
            return false;
        for (u32 k = 0; k < influences; ++k)
            if (bone[4 + k * 8] >= joint_count)
                return false;
        cycles += influence_cost[influences];
    }
    const s64 budget = cpu->cycle_budget < cpu->cycle_deadline_budget
        ? cpu->cycle_budget : cpu->cycle_deadline_budget;
    if (budget < cycles || cpu->downcount < cycles - budget) {
#ifdef ECHOES_SKIN_PROFILE
        ++echoes_skin_deadlines;
#endif
        return false;
    }

    const u32 index = ((joint_address >> 5) ^ (joint_address >> 13) ^ (rules >> 4))
        % ECHOES_SKIN_CACHE_ENTRIES;
    EchoesSkinCache* cache = &echoes_skin_cache[index];
    // Compare the actual inputs, including bindings. Pose updates, blending,
    // recycled allocations and reloaded assets all take the rebuild path.
    if (cache->rules != rules || cache->joint_count != joint_count ||
        cache->bone_count != bone_count ||
        memcmp(cache->joints, joints, joint_bytes) ||
        memcmp(cache->bind, bind, bind_bytes) ||
        memcmp(cache->bones, bones, bone_bytes)) {
        float joint_affine[ECHOES_JOINT_LIMIT][12];
        for (u32 j = 0; j < joint_count; ++j) {
            const u8* joint = joints + j * ECHOES_JOINT_BYTES;
            const u8* offset = bind + j * ECHOES_BIND_BYTES;
            const float x = echoes_skin_float(offset);
            const float y = echoes_skin_float(offset + 4);
            const float z = echoes_skin_float(offset + 8);
            for (u32 row = 0; row < 3; ++row) {
                float* dst = joint_affine[j] + row * 4;
                dst[0] = echoes_skin_float(joint + row * 12);
                dst[1] = echoes_skin_float(joint + row * 12 + 4);
                dst[2] = echoes_skin_float(joint + row * 12 + 8);
                const float projected = fmaf(z, dst[2], fmaf(x, dst[0], y * dst[1]));
                dst[3] = echoes_skin_float(joint + 36 + row * 4) - projected;
                if (!isfinite(dst[3]))
                    return false;
            }
        }

        // All inputs are now validated. Invalidate the entry until every
        // output has been written, including on nonfinite blend fallback.
        cache->joint_count = 0;
        for (u32 b = 0; b < bone_count; ++b) {
            const u8* bone = bones + b * ECHOES_BONE_BYTES;
            const u32 count = read_be32(bone);
            const float* first = joint_affine[bone[4]];
            u8* affine = cache->affine + b * ECHOES_AFFINE_BYTES;
            if (count == 1) {
                for (u32 i = 0; i < 12; ++i)
                    echoes_skin_store_float(affine + i * 4, first[i]);
                continue;
            }
            const float* second = joint_affine[bone[12]];
            const float w1 = echoes_skin_float(bone + 8);
            const float w2 = echoes_skin_float(bone + 16);
            const float* third = count == 3 ? joint_affine[bone[20]] : NULL;
            const float w3 = third ? echoes_skin_float(bone + 24) : 0.0f;
            for (u32 i = 0; i < 12; ++i) {
                float value = fmaf(w1, first[i], w2 * second[i]);
                if (third) {
                    if ((i & 3u) == 3)
                        value = (w1 * first[i] + w2 * second[i]) + w3 * third[i];
                    else
                        value = fmaf(w3, third[i], value);
                }
                if (!isfinite(value))
                    return false;
                echoes_skin_store_float(affine + i * 4, value);
            }
        }
        memcpy(cache->joints, joints, joint_bytes);
        memcpy(cache->bind, bind, bind_bytes);
        memcpy(cache->bones, bones, bone_bytes);
        cache->rules = rules;
        cache->joint_count = joint_count;
        cache->bone_count = bone_count;
    }
#ifdef ECHOES_SKIN_PROFILE
    else {
        ++echoes_skin_hits;
    }
    ++echoes_skin_completed;
#endif

    memcpy(cpu->ram + (output - GC_RAM_BASE), cache->affine, output_bytes);
    if (cpu->reserve_valid &&
        echoes_skin_overlap(output, output_bytes, cpu->reserve_addr & ~0x4000001fu, 32))
        cpu->reserve_valid = false;
    cpu->pc = cpu->lr & ~3u;
    cpu->cycle_observation_suffix = 0;
    cpu->downcount -= cycles;
    return true;
}
