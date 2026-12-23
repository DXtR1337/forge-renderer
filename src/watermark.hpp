// SPDX-License-Identifier: MIT
#pragma once
#include "film.hpp"
#include "image.hpp"
#include <algorithm>
#include <cmath>
#include <fstream>

namespace forge::film {
// Operator-controlled overlay. Its bytes, placement and compositing version belong
// to the frame identity. The same source can be moved without invalidating the cache.
// Only the small matte is decoded, never the film. Nothing is stored in a project.
class Watermark {
    struct Pixel {
        size_t index;
        unsigned r, g, b, y, keep;
    };
    struct Pair {
        size_t index;
        unsigned cb, cr, keep;
    };
    std::vector<Pixel> rgb;
    std::vector<Pair> uv;
    int iw = 0, ih = 0, w = 0, h = 0, x = 0, y = 0;
    int surfaceWidth = 0, surfaceHeight = 0;
    string id, corner;
    Bytes png;

    static int even(double n) { return 2 * std::max(1, int(n * .5 + .5)); }
    static u32 be(const u8* b) { return u32(b[0]) << 24 | u32(b[1]) << 16 | u32(b[2]) << 8 | b[3]; }
    void inspect() {
        static constexpr u8 signature[] = {137, 80, 78, 71, 13, 10, 26, 10};
        auto invalid = []() { throw std::runtime_error("Expected one bounded, non-animated PNG watermark"); };
        if (png.size() < 45 || !std::equal(signature, signature + 8, png.data()))
            invalid();
        bool data = false;
        for (size_t i = 8; i + 12 <= png.size();) {
            const u8* chunk = png.data() + i;
            size_t n = be(chunk);
            if (n > png.size() - i - 12 || be(chunk + 8 + n) != ~pngCrc(chunk + 4, n + 4, ~0u))
                invalid();
            u32 type = be(chunk + 4);
            if (i == 8) {
                if (type != 0x49484452 || n != 13)
                    invalid();
                const u32 width = be(chunk + 8), height = be(chunk + 12);
                if (!width || !height || width > 4096 || height > 4096 || U64(width) * height > (8u << 20))
                    invalid();
                iw = int(width);
                ih = int(height);
            } else if (type == 0x49484452 || type == 0x6163544c || type == 0x6663544c || type == 0x66644154)
                invalid(); // IHDR twice, acTL, fcTL, fdAT
            if (type == 0x49444154)
                data = true; // IDAT
            i += n + 12;
            if (type == 0x49454e44) {
                if (i != png.size() || n || !data)
                    invalid();
                return;
            }
        }
        invalid();
    }
    // Integer box integration on the source/target common grid. Filter
    // associated colour, so RGB under zero alpha cannot bleed into a hairline.
    void resize(const Bytes& b) {
        struct ChromaSum {
            U64 u = 0, v = 0;
            unsigned a = 0;
        };
        std::vector<ChromaSum> groups(size_t(w) * h / 4);
        for (int j = 0; j < h; ++j)
            for (int i = 0; i < w; ++i) {
                U64 alpha = 0, rr = 0, gg = 0, bb = 0;
                const int top = j * ih, bottom = top + ih, left = i * iw, right = left + iw;
                for (int sy = top / h; sy * h < bottom; ++sy) {
                    int dy = std::min(bottom, (sy + 1) * h) - std::max(top, sy * h);
                    for (int sx = left / w; sx * w < right; ++sx) {
                        int dx = std::min(right, (sx + 1) * w) - std::max(left, sx * w);
                        const auto* s = b.data() + 4 * (sy * iw + sx);
                        U64 weight = U64(dx) * dy * s[3];
                        rr += weight * s[0];
                        gg += weight * s[1];
                        bb += weight * s[2];
                        alpha += weight;
                    }
                }
                unsigned a = unsigned((alpha + iw * ih / 2) / (iw * ih));
                if (!a)
                    continue;
                int r = int((rr + alpha / 2) / alpha), g = int((gg + alpha / 2) / alpha),
                    b0 = int((bb + alpha / 2) / alpha);
                int luma = 16 + ((11966 * r + 40254 * g + 4064 * b0 + 32768) >> 16);
                rgb.push_back(
                    {size_t(j + y) * surfaceWidth + x + i, a * r, a * g, a * b0, a * luma, 255 - a});
                auto& p = groups[size_t(j / 2) * (w / 2) + i / 2];
                // Use the same centre-sited BT.709 matrix as nv12.glsl, weighting
                // each source texel by its alpha before rounding a single time.
                p.u += U64(a) * ((128 << 16) - 6596 * r - 22188 * g + 28784 * b0);
                p.v += U64(a) * ((128 << 16) + 28784 * r - 26145 * g - 2639 * b0);
                p.a += a;
            }
        for (int j = 0; j < h; j += 2)
            for (int i = 0; i < w; i += 2) {
                auto& p = groups[size_t(j / 2) * (w / 2) + i / 2];
                if (p.a)
                    uv.push_back({(size_t(surfaceHeight) + (j + y) / 2) * surfaceWidth + x + i,
                                  unsigned((p.u + 32768) >> 16), unsigned((p.v + 32768) >> 16), 1020 - p.a});
            }
        if (rgb.empty())
            throw std::runtime_error("Invisible watermark at output resolution");
    }

  public:
    Watermark(const Job& job, int width, int height) : surfaceWidth(width), surfaceHeight(height) {
        if (job.watermark.empty()) {
            if (!job.corner.empty())
                throw std::runtime_error("--corner requires --watermark");
            return;
        }
        if ((width & 1) || (height & 1) || width < 16 || height < 16 || width > 32768 || height > 32768)
            throw std::runtime_error("Watermark needs an even movie size");
        if (!fs::is_regular_file(job.watermark))
            throw std::runtime_error("Missing watermark PNG");
        auto bytes = fs::file_size(job.watermark);
        if (bytes < 45 || bytes > (8u << 20))
            throw std::runtime_error("Expected a PNG up to 8 MiB");
        png.resize(size_t(bytes));
        std::ifstream input(job.watermark, std::ios::binary);
        if (!input.read(reinterpret_cast<char*>(png.data()), std::streamsize(png.size())) ||
            input.peek() != std::char_traits<char>::eof())
            throw std::runtime_error("Cannot read watermark");
        inspect();
        bool portrait = height > width;
        corner = job.corner.empty() ? (portrait ? "tl" : "tr") : job.corner;
        if (corner != "tl" && corner != "tr" && corner != "bl" && corner != "br")
            throw std::runtime_error("Choose --corner tl, tr, bl or br");
        double k = std::min(width * (portrait ? .142 : .08) / iw, height * (portrait ? .09 : .12) / ih);
        w = even(iw * k);
        h = even(ih * k);
        int mx = even(width * (portrait ? .045 : .01875));
        int my = even(height * (portrait ? (corner[0] == 'b' ? .18 : .09) : .025));
        x = corner[1] == 'l' ? mx : width - w - mx;
        y = corner[0] == 't' ? my : height - h - my;
        const u32 crc = ~pngCrc(png.data(), png.size(), ~0u);
        id = hex(fingerprint(png.data(), png.size())) + "-" + hex(crc);
    }
    bool enabled() const { return !png.empty(); }
    string key() const {
        return !enabled() ? string()
                          : "|overlay709v1-" + id + "-" + corner + "-" + std::to_string(x) + "-" +
                                std::to_string(y) + "-" + std::to_string(w) + "-" + std::to_string(h);
    }
    Json info() const {
        Json r = Json::object();
        r["id"] = id;
        r["corner"] = corner;
        r["x"] = x;
        r["y"] = y;
        r["width"] = w;
        r["height"] = h;
        return r;
    }
    void prepare(const fs::path& output) {
        if (!enabled())
            return;
        if (!rgb.empty())
            throw std::runtime_error("Watermark already prepared");
        Encoder::decodeMark(png, output);
        Bytes temp(size_t(iw) * ih * 4);
        std::ifstream in(output, std::ios::binary);
        if (!in.read(reinterpret_cast<char*>(temp.data()), std::streamsize(temp.size())) ||
            in.peek() != std::char_traits<char>::eof())
            throw std::runtime_error("Bad watermark decode");
        resize(temp);
    }
    void apply(Bytes& b, bool video) const {
        if (!enabled())
            return;
        if (rgb.empty() || b.size() != size_t(surfaceWidth) * surfaceHeight * (video ? 3 : 8) / 2)
            throw std::runtime_error("Watermark buffer mismatch");
        if (video) {
            for (const auto& p : rgb)
                b[p.index] = u8((p.keep * b[p.index] + p.y + 127) / 255);
            for (const auto& p : uv) {
                b[p.index] = u8((p.keep * b[p.index] + p.cb + 510) / 1020);
                b[p.index + 1] = u8((p.keep * b[p.index + 1] + p.cr + 510) / 1020);
            }
        } else {
            for (const auto& p : rgb) {
                auto* d = b.data() + 4 * p.index;
                d[0] = u8((p.keep * d[0] + p.r + 127) / 255);
                d[1] = u8((p.keep * d[1] + p.g + 127) / 255);
                d[2] = u8((p.keep * d[2] + p.b + 127) / 255);
            }
        }
    }
};
} // namespace forge::film
