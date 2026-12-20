#pragma once
#include "renderer.hpp"
#include <memory>
namespace forge {
namespace gl {
struct Texture;
}
class Denoiser {
    struct Impl;
    std::unique_ptr<Impl> state;

  public:
    explicit Denoiser(const Options&);
    ~Denoiser();
    void apply(const gl::Texture& accum, const gl::Texture& albedo, const gl::Texture& normal,
               const gl::Texture& out);
};
} // namespace forge
