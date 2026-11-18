// SPDX-License-Identifier: MIT
#pragma once

#include "imgui.h"
#include <algorithm>
#include <array>
#include <cmath>

inline void draw_gamecube_background(ImDrawList* draw, ImVec2 origin, ImVec2 size, double time) {
    const ImVec2 corner(origin.x + size.x, origin.y + size.y);
    draw->AddRectFilledMultiColor(origin, corner, IM_COL32(13, 10, 29, 255),
        IM_COL32(33, 21, 66, 255), IM_COL32(19, 13, 42, 255), IM_COL32(9, 7, 20, 255));

    const float scale = std::min(size.x, size.y);
    const float center_x = origin.x + size.x * .63f;
    const float center_y = origin.y + size.y * .47f + scale * .025f * std::sin(time * .8);
    for (int ring = 1; ring <= 16; ++ring) {
        const float radius = scale * (.08f + ring * .019f);
        draw->AddCircleFilled(ImVec2(center_x, center_y), radius, IM_COL32(89, 64, 168, 4), 64);
    }

    struct Point { float x, y, z; };
    struct Face { std::array<int, 4> vertices; ImU32 color; float depth = 0; };
    constexpr std::array<Point, 8> corners{{
        {-1,-1,-1}, {1,-1,-1}, {1,1,-1}, {-1,1,-1},
        {-1,-1,1}, {1,-1,1}, {1,1,1}, {-1,1,1},
    }};
    std::array<Face, 6> faces{{
        {{0,1,2,3}, IM_COL32(101, 71, 174, 204)},
        {{5,4,7,6}, IM_COL32(73, 50, 135, 204)},
        {{4,0,3,7}, IM_COL32(67, 45, 123, 204)},
        {{1,5,6,2}, IM_COL32(85, 58, 156, 204)},
        {{4,5,1,0}, IM_COL32(115, 89, 194, 204)},
        {{3,2,6,7}, IM_COL32(47, 34, 93, 204)},
    }};

    const float yaw = static_cast<float>(time * .32 + .56);
    const float pitch = .34f + .07f * std::sin(time * .45);
    const float cy = std::cos(yaw), sy = std::sin(yaw);
    const float cp = std::cos(pitch), sp = std::sin(pitch);
    std::array<ImVec2, 8> projected;
    std::array<float, 8> depth;
    for (size_t i = 0; i < corners.size(); ++i) {
        const auto [x, y, z] = corners[i];
        const float rx = x * cy + z * sy;
        const float rz = z * cy - x * sy;
        depth[i] = y * sp + rz * cp;
        const float zoom = scale * .19f / (1.0f + depth[i] * .15f);
        projected[i] = {center_x + rx * zoom, center_y + (y * cp - rz * sp) * zoom};
    }

    for (auto& face : faces)
        for (int vertex : face.vertices)
            face.depth += depth[vertex];
    std::sort(faces.begin(), faces.end(), [](const Face& a, const Face& b) { return a.depth > b.depth; });

    for (const auto& face : faces) {
        ImVec2 screen[4];
        for (size_t i = 0; i < 4; ++i)
            screen[i] = projected[face.vertices[i]];
        const float cross = (screen[1].x - screen[0].x) * (screen[2].y - screen[0].y) -
                            (screen[1].y - screen[0].y) * (screen[2].x - screen[0].x);
        if (cross <= 0)
            continue;
        draw->AddConvexPolyFilled(screen, 4, face.color);
        draw->AddPolyline(screen, 4, IM_COL32(184, 160, 252, 138), 1.3f, ImDrawFlags_Closed);
    }
}
