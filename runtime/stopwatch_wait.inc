// SPDX-License-Identifier: MIT
#include "memory/memory.h"

static u64 stopwatch_returns;
static u64 stopwatch_batches;
static u64 stopwatch_core_cycles;

static void report_stopwatch_wait(void) {
    fprintf(stderr, "[echoes-stopwatch-wait] returns=%llu batches=%llu core-cycles=%llu\n",
            (unsigned long long)stopwatch_returns, (unsigned long long)stopwatch_batches,
            (unsigned long long)stopwatch_core_cycles);
}

static bool stopwatch_code_matches(CPUState* cpu, u32 address, u32 size, u64 hash) {
    u32 available;
    const u8* code = gcn_mem_resolve(cpu, address, &available);
    return code && available >= size && gcn_aot_fnv1a64(code, size) == hash;
}

static bool gcn_title_native_hook(CPUState* cpu, u32 address) {
    const u32 wait_loop = 0x8028C24Cu;
    const u32 read_time = 0x80376148u;
    if (address != wait_loop + 4u || cpu->exception)
        return false;
    if (!stopwatch_returns++)
        atexit(report_stopwatch_wait);

    // The dispatcher resumes here after OSGetTime. The loop branches on the
    // signed low-word difference from that sample.
    const u32 target = cpu->gpr[30];
    const u32 difference = (u32)cpu->timebase - target;
    const u32 sample_difference = cpu->gpr[4] - target;
    if (!(sample_difference & 0x80000000u) || !(difference & 0x80000000u))
        return false;

    // Stop before the target and let the original routine finish. Bound the
    // slice as in the native IPL wait and stop at an imminent DEC event.
    const u32 remaining = 0u - difference;
    u32 ticks = remaining > 512u ? 512u : remaining - 1u;
    const u32 decrementer = cpu->spr[22];
    if (decrementer < ticks)
        ticks = decrementer + 1u;
    const u32 stack = cpu->gpr[1];
    if (ticks < 8u || (stack & 3u) || !gcn_mem_in_mem1(stack, 24u) ||
        !stopwatch_code_matches(cpu, wait_loop, 40u, 0x565888E70E7D2136ull) ||
        !stopwatch_code_matches(cpu, read_time, 24u, 0x91E6B5DC6F78B19Bull))
        return false;

    // Leave the prior iteration's spills and the next OSGetTime result.
    // The dispatcher charges these cycles to TB, DEC and devices.
    const u64 sampled = cpu->timebase + ticks - 1u;
    const u64 previous = sampled - 1u;
    const u32 low = (u32)sampled;
    const u32 high = (u32)(sampled >> 32);
    const u32 subtraction = (u32)previous - target;
    mem_write32_cia(cpu, stack + 20u, (u32)previous, wait_loop + 4u);
    mem_write32_cia(cpu, stack + 16u, (u32)(previous >> 32), wait_loop + 8u);
    mem_write32_cia(cpu, stack + 8u, subtraction, wait_loop + 24u);
    cpu->gpr[0] = subtraction;
    cpu->gpr[3] = high;
    cpu->gpr[4] = low;
    cpu->gpr[5] = high;
    cpu->lr = address;
    cpu->xer = (cpu->xer & ~0x20000000u) | ((u32)previous >= target ? 0x20000000u : 0u);
    cpu->cr = (cpu->cr & 0x0FFFFFFFu) | ((2u | (cpu->xer >> 31)) << 28);
    cpu->cycles += (u64)ticks * 12u;
    stopwatch_core_cycles += (u64)ticks * 12u;
    stopwatch_batches++;
    return true;
}
