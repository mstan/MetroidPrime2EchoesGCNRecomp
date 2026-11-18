/* SPDX-License-Identifier: MIT */
#pragma once

static const char* const kGameCubeDashboard[] = {"game", NULL};
static const char* const kGameCubeSettings[] = {"system", NULL};
static const char* const kGameCubeController[] = {"controller_config", NULL};
static const char* const kGameCubeImages[] = {"*.iso", "*.gcm"};

static const SystemProfile kSystemProfileGameCube = {
    "gamecube", "NINTENDO GAMECUBE", "gamecube", "disc image",
    {NULL, 0, NULL, NULL, NULL, 1, 0},
    {SAVE_NONE, 0, NULL},
    {0},
    {1, NULL, 1},
    0,
    kGameCubeDashboard, kGameCubeSettings, kGameCubeController,
    NULL, 0, {kGameCubeImages, 2, "GameCube disc image"},
    NULL, 1, "", NULL,
};
