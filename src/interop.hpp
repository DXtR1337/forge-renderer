// SPDX-License-Identifier: MIT
#pragma once
#include "gl.hpp"
#include <memory>

namespace forge {
// GPU storage shared only while the user-selected CUDA filter owns it.
// No native driver handles or CUDA headers enter the public API.
class FilterPlanes final {
    struct Impl;
    std::unique_ptr<Impl> state;

  public:
    FilterPlanes(int width, int height, const std::filesystem::path& shaderDir);
    ~FilterPlanes();
    int device() const;
    void* map(const gl::Texture& accum, const gl::Texture& normal, const gl::Texture& albedo,
              const gl::Texture& out, int spp);
    void finish(int width, int height);
};
} // namespace forge
