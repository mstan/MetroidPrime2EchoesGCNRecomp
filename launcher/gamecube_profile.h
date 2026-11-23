/* SPDX-License-Identifier: MIT */
#pragma once

/* Indices match gamecube_input::Control in the native GameCube runtime. */
static const ButtonDef kGameCubeButtons[] = {
    {"Control Stick Left", 0}, {"Control Stick Right", 1},
    {"Control Stick Up", 2}, {"Control Stick Down", 3},
    {"C Stick Left", 4}, {"C Stick Right", 5}, {"C Stick Up", 6}, {"C Stick Down", 7},
    {"L Analog", 8}, {"R Analog", 9}, {"L Click", 10}, {"R Click", 11},
    {"A", 12}, {"B", 13}, {"X", 14}, {"Y", 15}, {"Z", 16}, {"Start", 17},
    {"D-pad Left", 18}, {"D-pad Right", 19}, {"D-pad Up", 20}, {"D-pad Down", 21},
};
static const char* const kGameCubeSettings[] = {"system", NULL};
static const char* const kGameCubeDashboard[] = {"game", "controller", "save", NULL};
static const char* const kGameCubeImages[] = {"*.iso", "*.gcm"};

static const SystemProfile kSystemProfileGameCube = {
    "gamecube", "NINTENDO GAMECUBE", "gamecube", "disc image",
    {kGameCubeButtons, sizeof(kGameCubeButtons) / sizeof(kGameCubeButtons[0]),
     NULL, NULL, NULL, 4, 0},
    {SAVE_MEMCARD, 2, NULL},
    {0},
    {1, NULL, 1},
    0,
    kGameCubeDashboard, kGameCubeSettings, kPanelsControllerCommon,
    NULL, 0, {kGameCubeImages, 2, "GameCube disc image"},
    NULL, 1, "", NULL,
};
