#include "image.hpp"
#include <iomanip>
#include <sstream>
namespace forge {
namespace {
using Bytes = std::vector<u8>;
void append(Bytes& v, u32 n) {
    for (int shift : {24, 16, 8, 0})
        v.push_back(u8(n >> shift));
}
} // namespace
u32 pngCrc(const u8* b, std::size_t n, u32 c) {
    static const auto table = []() {
        // Each additional table advances one CRC byte past a zero input.
        std::array<std::array<u32, 256>, 8> entries{};
        for (u32 j = 0; j < 256; j++) {
            u32 q = j;
            for (int k = 0; k < 8; ++k)
                q = q & 1 ? (q >> 1) ^ 0xedb88320u : q >> 1;
            entries[0][j] = q;
        }
        for (size_t t = 1; t < entries.size(); ++t)
            for (u32 j = 0; j < 256; ++j) {
                u32 q = entries[t-1][j];
                entries[t][j] = entries[0][q & 255] ^ (q >> 8);
            }
        return entries;
    }();
    // Explicit byte order also covers unaligned chunks and arbitrary initial states.
    while (n >= 8) {
        c = table[7][(c ^ b[0]) & 255] ^ table[6][((c >> 8) ^ b[1]) & 255] ^
            table[5][((c >> 16) ^ b[2]) & 255] ^ table[4][(c >> 24) ^ b[3]] ^
            table[3][b[4]] ^ table[2][b[5]] ^ table[1][b[6]] ^ table[0][b[7]];
        b += 8;
        n -= 8;
    }
    for (std::size_t k = 0; k < n; ++k)
        c = table[0][(c ^ b[k]) & 255u] ^ (c >> 8);
    return c;
}
namespace {
void binary(std::ostream& out, const void* p, std::size_t n) {
    if (n && !out.write(static_cast<const char*>(p), static_cast<std::streamsize>(n)))
        throw std::runtime_error("Image write failed");
}
void big(std::ostream& out, u32 v) {
    u8 b[] = {u8(v >> 24), u8(v >> 16), u8(v >> 8), u8(v)};
    binary(out, b, 4);
}
void chunk(std::ostream& out, const char* tag, const Bytes& data) {
    big(out, u32(data.size()));
    binary(out, tag, 4);
    binary(out, data.data(), data.size());
    auto c = pngCrc(reinterpret_cast<const u8*>(tag), 4, ~0u);
    big(out, ~pngCrc(data.data(), data.size(), c));
}
} // namespace
// Write a standard RGB PNG without an image dependency. One stored DEFLATE block
// per scanline keeps scratch memory proportional to width even for 8K frames.
void writePng(std::ostream& out, int w, int h, const std::vector<u8>& pixels) {
    if (w < 1 || w > 16384 || h < 1 || pixels.size() != std::size_t(w) * h * 4)
        throw std::runtime_error("Invalid PNG dimensions");
    const u8 signature[] = {137, 80, 78, 71, 13, 10, 26, 10};
    binary(out, signature, sizeof(signature));
    Bytes header;
    append(header, u32(w));
    append(header, u32(h));
    header.insert(header.end(), {8, 2, 0, 0, 0});
    chunk(out, "IHDR", header);
    chunk(out, "sRGB", {0});
    u32 a = 1, b = 0;
    const u32 n = 3 * w + 1;
    Bytes row;
    row.reserve(n + 16);
    for (int y = 0; y < h; ++y) {
        row.clear();
        if (y == 0)
            row.insert(row.end(), {0x78, 0x01});
        row.insert(row.end(), {u8(y == h - 1), u8(n), u8(n >> 8), u8(~n), u8((~n) >> 8)});
        row.push_back(0);
        b = (b + a) % 65521;
        auto p = pixels.data() + std::size_t(y) * w * 4;
        for (int x = 0; x < w; x++, p += 4) {
            for (int k = 0; k < 3; ++k) {
                a += p[k];
                b += a;
                row.push_back(p[k]);
            }
            if ((x & 1023) == 1023) {
                a %= 65521;
                b %= 65521;
            }
        }
        a %= 65521;
        b %= 65521;
        if (y == h - 1)
            append(row, (b << 16) | a);
        chunk(out, "IDAT", row);
    }
    chunk(out, "IEND", {});
}
void writePfm(std::ostream& out, int w, int h, const std::vector<float>& pixels, int samples) {
    if (w < 1 || h < 1 || samples < 1 || pixels.size() != std::size_t(w) * h * 4)
        throw std::runtime_error("Invalid PFM dimensions");
    out << "PF\n" << w << ' ' << h << "\n-1.0\n";
    std::vector<float> line(std::size_t(w) * 3);
    for (int y = h - 1; y >= 0; --y) {
        auto p = pixels.data() + std::size_t(y) * w * 4;
        for (int x = 0; x < w; ++x)
            for (int c = 0; c < 3; c++)
                line[3 * x + c] = p[4 * x + c] / samples;
        binary(out, line.data(), line.size() * sizeof(float));
    }
}
void writeRgba(std::ostream& out, const std::vector<u8>& v) {
    binary(out, v.data(), v.size());
}
void writeFloat(std::ostream& out, const std::vector<float>& v) {
    binary(out, v.data(), v.size() * sizeof(float));
}
std::filesystem::path framePath(const std::filesystem::path& out, int index, int frames) {
    if (out.empty() || out == "-" || frames == 1)
        return out;
    std::ostringstream s;
    s << '-' << std::setfill('0') << std::setw(6) << index;
    auto result = out.parent_path() / out.stem();
    result += s.str();
    result += out.extension();
    return result;
}
} // namespace forge
