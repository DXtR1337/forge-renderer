// SPDX-License-Identifier: MIT
#pragma once
#include "renderer.hpp"
#include <fstream>
#include <limits>

namespace forge {
// Stream one RGB plane at a time. A long shutter costs disk space, not nine copies in VRAM.
// Only a successful image submission appends the trailer. Readers must reject partial captures.
class NegativeStream {
    std::ofstream out;
    int next = 0;
    template <class T> void scalar(T x) {
        static_assert(sizeof(T) == 4, "Four-byte negative fields required");
        out.write(reinterpret_cast<const char*>(&x), sizeof(x));
    }

  public:
    static std::uint64_t size(const Options& o) {
        return 64 + (8 + std::uint64_t(o.width) * o.height * 48) * o.shutter + 8;
    }

    void push(const std::filesystem::path& path, const Options& o, int frame, int phase, int layer,
              const Stage& stage, const std::vector<float>& rgb) {
        static_assert(std::numeric_limits<float>::is_iec559, "IEEE float required");
        if (phase * 4 + layer != next || rgb.size() != size_t(o.width) * o.height * 3)
            throw std::runtime_error("Negative plane order or size mismatch");
        if (!next) {
            const u32 one = 1;
            if (*reinterpret_cast<const unsigned char*>(&one) != 1)
                throw std::runtime_error("Negative v1 requires a little-endian host");
            out.open(path, std::ios::binary);
            if (!out)
                throw std::runtime_error("Cannot open negative output");
            out.write("FGENEG1\n", 8);
            for (int field : {o.width, o.height, o.spp, o.shutter, frame, o.fps})
                scalar(u32(field));
            scalar(o.groupA);
            scalar(o.groupB);
            scalar(float(o.exposureTime));
            scalar(stage.rows[7].xyz.y);
            scalar(stage.rows[7].xyz.z);
            scalar(stage.rows[7].w);
            scalar(u32(3));
            scalar(u32(4));
        }
        if (layer == 0) {
            scalar(u32(shutterSamples(phase, o.shutter, o.spp)));
            scalar(stage.rows[8].xyz.x);
        }
        for (float v : rgb)
            if (!std::isfinite(v))
                throw std::runtime_error("Non-finite light in negative");
        out.write(reinterpret_cast<const char*>(rgb.data()), std::streamsize(rgb.size() * sizeof(float)));
        if (!out)
            throw std::runtime_error("Cannot write negative plane");
        ++next;
    }

    void finish(const Options& o) {
        if (next != o.shutter * 4)
            throw std::runtime_error("Missing negative plane");
        out.write("FGENEND\n", 8);
        if (!out || out.tellp() != std::streampos(size(o)))
            throw std::runtime_error("Incomplete negative");
        out.close();
        if (!out)
            throw std::runtime_error("Negative close failed");
        next = 0;
    }
};
} // namespace forge
