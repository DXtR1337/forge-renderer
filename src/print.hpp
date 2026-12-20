// SPDX-License-Identifier: MIT
#pragma once
#include "scene.hpp"

namespace forge {
struct Exposure {
    int width = 0, height = 0, shutter = 0, fps = 0, start = 0;
    float duration = 0;
    u32 groupA = 0, groupB = 0;
    // Checked SHA-256 of just the scene. The cover and display grade can change independently.
    std::array<u8,32> sceneDigest{};
    World world;
};
// Read geometry only. Light layers are developed separately in Darkroom.
Exposure readExposure(const std::filesystem::path&);
void reframe(World&, float degrees, float distance);
} // namespace forge
