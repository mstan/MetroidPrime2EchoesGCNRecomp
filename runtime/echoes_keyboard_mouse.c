/* SPDX-License-Identifier: MIT */
#include "backend/native_function_abi.h"
#include "backend/native_function_fp.h"
#include "gcnllr/native_gx.h"
#include <math.h>

extern bool gcn_native_keyboard_mouse(DrNativeCpu*, u32 port, u32 consume,
                                       GcnllrKeyboardMouseInput* output);

/* G2ME01 revision 0. Use the player index, so both local split-screen cameras
 * keep their own controls. The GameCube pad still owns the ordinary actions. */
enum {
    PlayerPort = 0x13b8,
    PlayerTransform = 0x24,
    PlayerTransformDirty = 0x150,
    PlayerMorphState = 0x38c,
    PlayerLookYaw = 0x5fc,
    PlayerLookYawTarget = 0x600,
    PlayerLookPitch = 0x604,
    PlayerLookPitchTarget = 0x608
};

static bool mouse_input(DrNativeCpu* cpu, u8* mem, u32 player, u64 work,
                        uint32_t consume, GcnllrKeyboardMouseInput* input) {
    const u32 port = dr_native_memory_read(cpu, mem, player + PlayerPort, 4, true, work);
    const u32 morph = dr_native_memory_read(cpu, mem, player + PlayerMorphState, 4, true, work);
    consume |= morph ? GCNLLR_MOUSE_MORPH_BALL : GCNLLR_MOUSE_COMBAT;
    return port < 4 && gcn_native_keyboard_mouse(cpu, port, consume, input);
}

static float read_float(DrNativeCpu* cpu, u8* mem, u32 address, u64 work) {
    return dr_native_float32(dr_native_memory_read(cpu, mem, address, 4, true, work));
}

static void write_float(DrNativeCpu* cpu, u8* mem, u32 address, float value, u64 work) {
    dr_native_memory_write(cpu, mem, address, 4, dr_native_float32_bits(value), true, work);
}

static bool first_person_mouse(DrNativeCpu* cpu, u8* mem, u32 player, u64 work,
                               u32 consume, GcnllrKeyboardMouseInput* input) {
    return mouse_input(cpu, mem, player, work, consume, input) && !input->lock_on &&
        dr_native_memory_read(cpu, mem, player + PlayerMorphState, 4, true, work) == 0;
}

bool dr_native_echoes_mouse_camera(DrNativeCpu* cpu, u8* mem, u32 player, u64 work) {
    GcnllrKeyboardMouseInput input;
    return first_person_mouse(cpu, mem, player, work, GCNLLR_MOUSE_NO_ACTIVATE, &input);
}

void dr_native_echoes_mouse_camera_bob(DrNativeCpu* cpu, u8* mem, u32 transform, u64 work) {
    // Keep the eye movement without rotating the direction set by the mouse.
    for (u32 row = 0; row < 3; ++row) {
        for (u32 col = 0; col < 3; ++col)
            write_float(cpu, mem, transform + (row * 4 + col) * sizeof(float), row == col ? 1.f : 0.f, work);
    }
}

bool dr_native_echoes_mouse_aim(DrNativeCpu* cpu, u8* mem, u32 player, u64 work) {
    GcnllrKeyboardMouseInput input;
    if (!first_person_mouse(cpu, mem, player, work, GCNLLR_MOUSE_TAKE_AIM, &input))
        return false;

    if (input.yaw != 0) {
        const float cosine = cosf(input.yaw), sine = sinf(input.yaw);
        for (u32 col = 0; col < 3; ++col) {
            const u32 x = player + PlayerTransform + col * sizeof(float);
            const u32 y = x + 4 * sizeof(float);
            const float a = read_float(cpu, mem, x, work), b = read_float(cpu, mem, y, work);
            write_float(cpu, mem, x, cosine * a - sine * b, work);
            write_float(cpu, mem, y, sine * a + cosine * b, work);
        }
        const u32 dirty = player + PlayerTransformDirty;
        const u32 flags = dr_native_memory_read(cpu, mem, dirty, 1, true, work);
        dr_native_memory_write(cpu, mem, dirty, 1, flags | 0x1e, true, work);
    }
    const float pitch = fminf(fmaxf(read_float(cpu, mem, player + PlayerLookPitch, work)
                                    + input.pitch, -1.4f), 1.4f);
    write_float(cpu, mem, player + PlayerLookYaw, 0, work);
    write_float(cpu, mem, player + PlayerLookYawTarget, 0, work);
    write_float(cpu, mem, player + PlayerLookPitch, pitch, work);
    write_float(cpu, mem, player + PlayerLookPitchTarget, pitch, work);
    return true;
}

bool dr_native_echoes_mouse_strafe(DrNativeCpu* cpu, u8* mem, u32 player, u64 work) {
    GcnllrKeyboardMouseInput input;
    if (!mouse_input(cpu, mem, player, work, 0, &input) ||
        dr_native_memory_read(cpu, mem, player + PlayerMorphState, 4, true, work) != 0)
        return false;
    cpu->fpr[1].lane[1] = cpu->fpr[1].lane[0] = input.strafe;
    return true;
}

bool dr_native_echoes_mouse_turn(DrNativeCpu* cpu, u8* mem, u32 player, u64 work) {
    GcnllrKeyboardMouseInput input;
    if (!mouse_input(cpu, mem, player, work, 0, &input) ||
        dr_native_memory_read(cpu, mem, player + PlayerMorphState, 4, true, work) != 0)
        return false;
    cpu->fpr[1].lane[1] = cpu->fpr[1].lane[0] = 0;
    return true;
}

int dr_native_echoes_mouse_visor_cycle(DrNativeCpu* cpu, u8* mem, u32 player, u64 work) {
    GcnllrKeyboardMouseInput input;
    return mouse_input(cpu, mem, player, work, GCNLLR_MOUSE_TAKE_VISOR, &input)
        ? input.visor_step : 0;
}
