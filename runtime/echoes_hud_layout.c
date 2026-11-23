/* SPDX-License-Identifier: MIT */
#include "backend/native_function_abi.h"
#include "backend/native_function_fp.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

/* G2ME01 revision 0. The widget table belongs to the current CGuiFrame.
 * Keep the game's model transforms and widget relationships intact. */
enum {
    GraphicsViewport = 0x803b9fe8,
    DisplayPixelAspect = 0x80418af8,
    GraphicsProjection = 0x80416f28,
    GameState = 0x80418eb8,
    GameMode = 0x19c,
    DeathmatchMode = 0x803b5c40,
    BountyMode = 0x803b5dcc,
    WidgetParent = 0x68,
    WidgetId = 0x74,
    FrameWidgetCount = 0x20,
    FrameWidgetNames = 0x28,
    NameEntrySize = 0x10,
    NameLength = 0x08,
    HudPlayerIndex = 0x04,
    ManagerPlayers = 0x14fc,
    PlayerMorphState = 0x38c,
    PlayerFullyMorphed = 1,
};

static _Thread_local bool hud_morph_ball;

typedef enum HudAnchor {
    HudInactive,
    HudCenter,
    HudRadar,
    HudVisors,
    HudThreat,
    HudAmmo,
    HudBeams,
    HudEnergy,
    HudBallEnergy,
    HudClock,
    HudGridClockModel,
    HudScore1,
    HudScore2,
    HudScore3,
    HudScore4,
} HudAnchor;
static _Thread_local HudAnchor hud_anchor;

extern float dr_native_netplay_render_aspect(const DrNativeCpu*);
extern float dr_native_netplay_intro_aspect(const DrNativeCpu*);
extern float dr_native_netplay_scoreboard_aspect(const DrNativeCpu*, bool*);
extern void dr_native_netplay_scoreboard_split(DrNativeCpu*, float, float);
extern bool dr_native_netplay_view_framing(DrNativeCpu*, float, float, float);

bool dr_native_echoes_hide_single_player(void) {
    const char* value = getenv("ECHOES_HIDE_SINGLE_PLAYER");
    return !value || strcmp(value, "0") != 0;
}

static u32 read(DrNativeCpu* cpu, u8* mem, u32 address, u32 size, u64 work) {
    return dr_native_memory_read(cpu, mem, address, size, true, work);
}

static float number(DrNativeCpu* cpu, u8* mem, u32 address, u64 work) {
    return dr_native_float32(read(cpu, mem, address, 4, work));
}

float dr_native_echoes_netplay_aspect(DrNativeCpu* cpu, u8* mem, u64 work) {
    const float aspect = dr_native_netplay_render_aspect(cpu);
    if (aspect == 0.f)
        return 0.f;
    const u32 state = read(cpu, mem, GameState, 4, work);
    const u32 mode = state ? read(cpu, mem, state + GameMode, 4, work) : 0;
    const u32 type = mode ? read(cpu, mem, mode, 4, work) : 0;
    return type == DeathmatchMode || type == BountyMode ? aspect : 0.f;
}

static float split_aspect(DrNativeCpu* cpu, u8* mem, u64 work) {
    const u32 width = read(cpu, mem, GraphicsViewport + 8, 4, work);
    const u32 height = read(cpu, mem, GraphicsViewport + 12, 4, work);
    return (width == 640 || width == 320) && height == 224 ? (float)width / height : 0.f;
}

float dr_native_echoes_netplay_projection_scale(DrNativeCpu* cpu, u8* mem, u64 work) {
    const float aspect = dr_native_echoes_netplay_aspect(cpu, mem, work);
    if (aspect == 0.f)
        return 1.f;
    const u32 width = read(cpu, mem, GraphicsViewport + 8, 4, work);
    if (width != 640 && width != 320)
        return 1.f;
    if (dr_native_netplay_intro_aspect(cpu) > 0.f)
        return aspect * 360.f / (float)width;
    // The Morph Ball camera letterboxes within the same 224-line scanout tile.
    // Horizontal projection must follow the display scaling of that whole tile.
    const u32 height = read(cpu, mem, GraphicsViewport + 12, 4, work);
    return height <= 224 ? aspect * 224.f / (float)width : 1.f;
}

float dr_native_echoes_world_projection_half_angle(DrNativeCpu* cpu, u8* mem, u64 work) {
    // SetupViewForDraw has just installed the world projection. It uses the
    // filtered viewport height, which can shrink during the Morph Ball camera.
    // Keep terrain visible through the larger of that projection and the
    // game's existing culling margin.
    if (!read(cpu, mem, GraphicsProjection, 1, work))
        return 0.f;
    const float near = number(cpu, mem, GraphicsProjection + 20, work);
    const float left = number(cpu, mem, GraphicsProjection + 4, work);
    const float right = number(cpu, mem, GraphicsProjection + 8, work);
    if (near <= 0.f || !isfinite(near) || !isfinite(left) || !isfinite(right))
        return 0.f;
    return atan2f(fmaxf(fabsf(left), fabsf(right)), near);
}

static float extra_viewport_margin(DrNativeCpu* cpu, u8* mem, u64 work) {
    if (split_aspect(cpu, mem, work) == 0.f)
        return 0;
    const float aspect = number(cpu, mem, DisplayPixelAspect, work);
    return isfinite(aspect) && aspect > 1.f ? 1.f - 1.f / aspect : 0.f;
}

static HudAnchor widget_anchor(const char* name, bool scoreboard, bool grid) {
    const char* part = strchr(name, '_');
    if (!part)
        return HudInactive;
    ++part;
    if (scoreboard) {
        if (!strncmp(part, "time", 4)) {
            if (grid && !strncmp(name, "model_", 6))
                return HudGridClockModel;
            return HudClock;
        }
        if (!strncmp(part, "score", 5) && part[5] >= '1' && part[5] <= '4' && !part[6])
            return (HudAnchor)(HudScore1 + part[5] - '1');
        return HudInactive;
    }
    if (!strncmp(part, "energy", 6))
        return hud_morph_ball ? HudBallEnergy : HudEnergy;
    if (!strncmp(part, "threat", 6))
        return HudThreat;
    if (!strcmp(part, "radar"))
        return HudRadar;
    if (!strncmp(part, "visormenu", 9))
        return HudVisors;
    if (!strncmp(part, "beammenu", 8))
        return HudBeams;
    if (!strncmp(part, "missile", 7) ||
        !strcmp(part, "ammo") || !strcmp(part, "automapper") ||
        !strncmp(part, "lightammo", 9) || !strncmp(part, "darkammo", 8))
        return HudAmmo;
    return HudInactive;
}

static float left_group_shift(float margin) {
    // The space to the left of the radar and visor cluster belongs to the
    // threat gauge. Move the whole cluster by the same amount.
    return -fmaxf(0.f, margin - .10f);
}

u32 dr_native_echoes_hud_widget_anchor(DrNativeCpu* cpu, u8* mem, u32 frame, u32 widget, u64 work,
                                      bool scoreboard) {
    if (!scoreboard && extra_viewport_margin(cpu, mem, work) == 0.f &&
        dr_native_echoes_netplay_aspect(cpu,mem,work) == 0.f)
        return HudInactive;
    bool grid = false;
    if (scoreboard)
        dr_native_netplay_scoreboard_aspect(cpu, &grid);
    const u32 count = read(cpu, mem, frame + FrameWidgetCount, 4, work);
    const u32 names = read(cpu, mem, frame + FrameWidgetNames, 4, work);
    for (unsigned parents = 0; widget && parents < 12; ++parents) {
        const u32 id = read(cpu, mem, widget + WidgetId, 2, work);
        if (id < count) {
            const u32 entry = names + id * NameEntrySize;
            const u32 length = read(cpu, mem, entry + NameLength, 4, work);
            char name[48];
            if (length && length < sizeof(name)) {
                const u32 text = read(cpu, mem, entry, 4, work);
                for (u32 i = 0; i < length; ++i)
                    name[i] = (char)read(cpu, mem, text + i, 1, work);
                name[length] = '\0';
                const HudAnchor anchor = widget_anchor(name, scoreboard, grid);
                if (anchor != HudInactive)
                    return anchor;
            }
        }
        widget = read(cpu, mem, widget + WidgetParent, 4, work);
    }
    return scoreboard ? HudInactive : HudCenter;
}

u32 dr_native_echoes_hud_radar_anchor(void) {
    return HudRadar;
}

bool dr_native_echoes_hud_set_morph_ball(bool active) {
    const bool previous = hud_morph_ball;
    hud_morph_ball = active;
    return previous;
}

bool dr_native_echoes_hud_enter_frame(DrNativeCpu* cpu, u8* mem, u32 hud, u32 manager, u64 work) {
    const u32 index = read(cpu, mem, hud + HudPlayerIndex, 4, work);
    const u32 player = index < 4 ? read(cpu, mem, manager + ManagerPlayers + index * 4, 4, work) : 0;
    return dr_native_echoes_hud_set_morph_ball(
        player && read(cpu, mem, player + PlayerMorphState, 4, work) == PlayerFullyMorphed);
}

u32 dr_native_echoes_hud_set_anchor(u32 anchor) {
    const HudAnchor previous = hud_anchor;
    hud_anchor = (HudAnchor)anchor;
    return previous;
}

static const float grid_clock_shift = .306f;

u32 dr_native_echoes_hud_draw_anchor(DrNativeCpu* cpu, u32 anchor) {
    const u32 previous = dr_native_echoes_hud_set_anchor(anchor);
    if (anchor == HudGridClockModel || previous == HudGridClockModel) {
        // FRME_Scoreboard4 places the closing edge on the far side of its
        // score grid. Separate it in the gap and move it back to the clock.
        dr_native_netplay_scoreboard_split(cpu, .10f + grid_clock_shift,
                                           anchor == HudGridClockModel ? -132.f / 320.f : 0.f);
    }
    return previous;
}

bool dr_native_echoes_begin_view_cannon(DrNativeCpu* cpu, u8* mem, u64 work) {
    return dr_native_echoes_netplay_aspect(cpu, mem, work) > 0.f &&
        dr_native_netplay_view_framing(cpu, .85f, .72f, -1.f);
}

static float local_shift(float margin) {
    switch (hud_anchor) {
    case HudRadar:
    case HudVisors:
        return left_group_shift(margin);
    case HudAmmo:
    case HudBeams:
        return fmaxf(0.f, margin - .04f);
    case HudThreat:
        return -.40f * margin;
    case HudBallEnergy:
        return -.60f * margin;
    default:
        return 0.f;
    }
}

static void transform_row(DrNativeFloat* first, DrNativeFloat* second,
                          DrNativeFloat z01, DrNativeFloat z23,
                          float scale, float offset, bool perspective) {
    for (unsigned i = 0; i < 2; ++i) {
        first->lane[i] = scale * first->lane[i] - (perspective ? offset * z01.lane[i] : 0.f);
        second->lane[i] = scale * second->lane[i] - (perspective ? offset * z23.lane[i] : 0.f);
    }
    if (!perspective)
        second->lane[1] += offset;
}

void dr_native_echoes_hud_position(DrNativeCpu* cpu, u8* mem, u64 work,
                                  DrNativeFloat* x01, DrNativeFloat* x23,
                                  DrNativeFloat* y01, DrNativeFloat* y23,
                                  DrNativeFloat z01, DrNativeFloat z23) {
    if (hud_anchor == HudInactive)
        return;
    float sx = 1.f, sy = 1.f, dx = 0.f, dy = 0.f;
    const bool score = hud_anchor >= HudScore1 && hud_anchor <= HudScore4;
    const bool scoreboard = hud_anchor == HudClock || hud_anchor == HudGridClockModel || score;
    bool grid = false;
    const float peer_aspect = scoreboard ? dr_native_netplay_scoreboard_aspect(cpu, &grid)
                                         : dr_native_echoes_netplay_aspect(cpu,mem,work);
    const float raster_aspect = !scoreboard && peer_aspect > 0.f ? split_aspect(cpu,mem,work) : 0.f;
    if (scoreboard) {
        if (peer_aspect <= 0.f)
            return;
        // The 640x448 scoreboard puts the timer and score stacks on either
        // side of center. Apply the group offset before composing each view.
        // The destination positions use the displayed viewport, at every aspect.
        const float overlay_scale = .72f * (640.f / 448.f) / peer_aspect;
        if (score) {
            const unsigned player = hud_anchor - HudScore1;
            const float side = player < 2 ? -1.f : 1.f;
            // The stock grid lists 1/2 across the top and 3/4 across the
            // bottom. Place each pair in its own column beside the timer.
            const int column = player % 2;
            const float source_x = grid ? (2 * column - 1) * (24.f / 320.f) : .454f;
            dx = side * .34f / overlay_scale - source_x;
            if (grid)
                dy = ((int)(player / 2) - column) * (20.f / 224.f);
        } else {
            dx = grid ? grid_clock_shift : .454f;
        }
    } else if (raster_aspect > 0.f) {
        // The native 640x448 picture was displayed at 4:3. Recover the
        // authored HUD proportions before fitting the independent output.
        const float authored_aspect = raster_aspect * (14.f / 15.f);
        sy = fminf(.67f, .90f * peer_aspect / authored_aspect);
        sx = sy * authored_aspect / peer_aspect;
        if (hud_anchor == HudVisors || hud_anchor == HudRadar || hud_anchor == HudBallEnergy)
            dx = -.96f * (1.f - sx);
        else if (hud_anchor == HudThreat)
            dx = -(1.f - sx);
        else if (hud_anchor == HudAmmo || hud_anchor == HudBeams)
            dx = .96f * (1.f - sx);

        if (hud_anchor == HudEnergy || hud_anchor == HudAmmo ||
            hud_anchor == HudRadar || hud_anchor == HudBallEnergy)
            dy = .87f * (1.f - sy);
        else if (hud_anchor == HudVisors || hud_anchor == HudBeams)
            dy = -.87f * (1.f - sy);
    } else {
        dx = local_shift(extra_viewport_margin(cpu, mem, work));
        if (dx == 0.f)
            return;
    }
    const float left = number(cpu, mem, GraphicsProjection + 4, work);
    const float right = number(cpu, mem, GraphicsProjection + 8, work);
    const float half_width = (right - left) * .5f;
    if (half_width <= 0.f || !isfinite(half_width))
        return;
    const bool perspective = read(cpu, mem, GraphicsProjection, 1, work) != 0;
    const float near_plane = perspective ? number(cpu, mem, GraphicsProjection + 20, work) : 1.f;
    if (near_plane <= 0.f || !isfinite(near_plane))
        return;

    // Scale around the projected viewport center, including off-axis cameras.
    const float center_x = (right + left) * .5f;
    const float offset_x = ((1.f - sx) * center_x + half_width * dx) / near_plane;
    transform_row(x01, x23, z01, z23, sx, offset_x, perspective);
    if (sy != 1.f || dy != 0.f) {
        const float top = number(cpu, mem, GraphicsProjection + 12, work);
        const float bottom = number(cpu, mem, GraphicsProjection + 16, work);
        const float half_height = (top - bottom) * .5f;
        if (isfinite(half_height)) {
            const float center_y = (top + bottom) * .5f;
            const float offset_y = ((1.f - sy) * center_y + half_height * dy) / near_plane;
            transform_row(y01, y23, z01, z23, sy, offset_y, perspective);
        }
    }
}
