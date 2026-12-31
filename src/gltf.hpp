// SPDX-License-Identifier: MIT
#pragma once
#include "drawing.hpp"
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace forge {
struct GltfOptions {
    std::string clip;          // play this animation alone. Empty: all of them together
    std::string camera;        // by the name of its node or its own. Empty: the first one of the scene
    float aspect = 16.f / 9.f; // of the picture, for a camera that names none and for the default one
    std::function<Picture(const std::vector<u8>&)> decode; // bytes of one picture file to RGBA
    // One line for everything in the file that Forge leaves out or changes.
    std::vector<std::string>* notes = nullptr;
};
struct GltfInfo {
    double seconds = 0; // when the last animation that plays ends
    int lights = 0;
    std::vector<std::string> clips, cameras;
};
// Read a .glb or .gltf file with its animation. Coordinates turn from Y up to the Z up of Forge, so a file
// from Blender lands where it stood. The format, the units and what is left out: docs/gltf.md.
World readGltf(const std::filesystem::path& file, const GltfOptions& options, GltfInfo* info = nullptr);
// The file and everything it refers to, for an identity of its content.
std::vector<std::filesystem::path> gltfFiles(const std::filesystem::path& file);
} // namespace forge
