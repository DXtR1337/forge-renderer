#pragma once
#include "scene.hpp"
namespace forge {
u32 pngCrc(const u8*, std::size_t n, u32 initial);
void writePng(std::ostream&, int width, int height, const std::vector<u8>& rgba);
void writePfm(std::ostream&, int width, int height, const std::vector<float>& accum, int samples);
void writeRgba(std::ostream&, const std::vector<u8>& rgba);
void writeFloat(std::ostream&, const std::vector<float>& accum);
std::filesystem::path framePath(const std::filesystem::path&, int index, int frames);
} // namespace forge
