// SPDX-License-Identifier: MIT
#include "print.hpp"
#include "image.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>
#include <memory>
#include <streambuf>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/evp.h>
#endif

namespace forge {
namespace {
using Bytes = std::vector<u8>;
void require(bool ok, const char* message) {
    if (!ok)
        throw std::runtime_error(message);
}
u32 be(const u8* b) {
    return u32(b[0]) << 24 | u32(b[1]) << 16 | u32(b[2]) << 8 | b[3];
}
template <typename T = u32> T word(const u8* b) {
    T value;
    std::memcpy(&value, b, sizeof(T));
    return value;
}
// Integrity of the stored bytes. The digest is part of the untrusted file,
// so it does not authenticate the publisher.
struct Digest {
#ifdef _WIN32
    BCRYPT_ALG_HANDLE algorithm{};
    BCRYPT_HASH_HANDLE state{};
    Digest() {
        require(BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) >= 0,
                "SHA-256 unavailable");
        if (BCryptCreateHash(algorithm, &state, nullptr, 0, nullptr, 0, 0) < 0) {
            BCryptCloseAlgorithmProvider(algorithm, 0);
            throw std::runtime_error("SHA-256 initialization failed");
        }
    }
    ~Digest() {
        BCryptDestroyHash(state);
        BCryptCloseAlgorithmProvider(algorithm, 0);
    }
    void add(u8* data, u32 count) {
        require(BCryptHashData(state, data, count, 0) >= 0, "SHA-256 update failed");
    }
    void finish(u8* out) {
        require(BCryptFinishHash(state, out, 32, 0) >= 0, "SHA-256 calculation failed");
    }
#else
    std::unique_ptr<EVP_MD_CTX, decltype(&EVP_MD_CTX_free)> state{EVP_MD_CTX_new(), EVP_MD_CTX_free};
    Digest() {
        require(state && EVP_DigestInit_ex(state.get(), EVP_sha256(), nullptr) == 1, "SHA-256 unavailable");
    }
    void add(u8* data, u32 count) {
        require(EVP_DigestUpdate(state.get(), data, count) == 1, "SHA-256 update failed");
    }
    void finish(u8* out) {
        unsigned size = 0;
        require(EVP_DigestFinal_ex(state.get(), out, &size) == 1 && size == 32, "SHA-256 calculation failed");
    }
#endif
    Digest(const Digest&) = delete;
    Digest& operator=(const Digest&) = delete;
};
void verifyScene(u8* data, u32 count, const u8* expected) {
    u8 digest[32]{};
    Digest hash;
    hash.add(data, count);
    hash.finish(digest);
    require(std::memcmp(digest, expected, sizeof(digest)) == 0, "Stage SHA-256 mismatch");
}
struct InputView final : std::streambuf {
    explicit InputView(std::string& data) {
        setg(data.data(), data.data(), data.data()+data.size());
    }
};
bool validTag(const u8* tag) {
    for (int i = 0; i < 4; ++i)
        if ((tag[i] | 32) < 'a' || (tag[i] | 32) > 'z')
            return false;
    return !(tag[2] & 32);
}

struct Reader {
    const Bytes& data;
    size_t cursor = 0;
    const u8* take(size_t n) {
        require(n <= data.size() - cursor, "Truncated stage");
        cursor += n;
        return data.data() + cursor - n;
    }
    u32 next() { return word(take(4)); }
};

// Decode lane differences in uint32, preserving every float bit. Read dictionary
// tokens directly, without buffering a second uncompressed copy of a mesh.
std::string decode(const Bytes& data, std::array<u8,32>& digest) {
    Reader in{data};
    require(in.next() == 0x31534746, "Expected FGS1 scene");
    u32 bytes = in.next(), check = in.next(), spans = in.next();
    require(bytes && bytes <= (64u << 20) && bytes % 4 == 0 && spans && spans <= 30, "Invalid stage size");
    const auto* expected = in.take(32);
    std::string raw(bytes, '\0');
    auto* out = reinterpret_cast<u8*>(raw.data());
    u32 p = 0;
    for (u32 s = 0; s < spans; ++s) {
        u32 n = in.next(), lanes = in.next(), back = in.next(), entries = in.next();
        require(n && n <= bytes / 4 - p, "Invalid stage span length");
        require(!back || (n <= back && back <= p), "Invalid stage reference");
        if (!lanes) {
            require(!entries && !back, "Invalid stage literal");
            std::memcpy(out + 4 * p, in.take(4 * n), 4 * n);
        } else {
            require((lanes == 4 || lanes == 8) && n % lanes == 0 && entries <= 65536, "Invalid stage lanes");
            if (!entries) {
                require(back != 0, "Stage copy has no source");
                std::memcpy(out + 4 * p, out + 4 * (p - back), 4 * n);
            } else {
                const auto* table = in.take(entries * 32);
                const u32 blocks = (n + 7) / 8;
                const auto* ids = in.take(blocks * 2);
                for (u32 j = 0; j < blocks; ++j)
                    require(word<std::uint16_t>(ids + 2 * j) < entries, "Unknown stage token");
                auto at = [&](u32 i) {
                    return table + 32u * word<std::uint16_t>(ids + 2u * (i >> 5)) + (i & 31u);
                };
                for (u32 i = n * 4; i < blocks * 32; ++i)
                    require(!*at(i), "Nonzero stage padding");
                const u32 rows = n / lanes;
                u32 sum[8]{};
                // Resolve one dictionary id per plane segment. Finish a short row
                // tile across all lanes while its destination is still in cache.
                for (u32 first = 0; first < rows; first += 128) {
                    const u32 end = std::min(first+128, rows);
                    for (u32 lane = 0; lane < lanes; ++lane) {
                        u32 j = first, acc = sum[lane];
                        while (j < end) {
                            u32 i = j + lane * rows;
                            const u8* columns[4];
                            u32 count = end - j;
                            for (u32 k = 0; k < 4; ++k) {
                                columns[k] = at(i + k*n);
                                count = std::min(count, 32u - ((i + k*n) & 31u));
                            }
                            for (u32 k = 0; k < count; ++k) {
                                u32 folded = columns[0][k] | u32(columns[1][k]) << 8 |
                                             u32(columns[2][k]) << 16 | u32(columns[3][k]) << 24;
                                acc += (folded >> 1) ^ (0u - (folded & 1u));
                                u32 dest = p + (j+k) * lanes + lane;
                                u32 value = acc + (back ? word(out + 4 * (dest - back)) : 0u);
                                std::memcpy(out + 4 * dest, &value, 4);
                            }
                            j += count;
                        }
                        sum[lane] = acc;
                    }
                }
            }
        }
        p += n;
    }
    require(p == bytes / 4 && in.cursor == data.size(), "Incomplete or trailing stage spans");
    require(~pngCrc(out, bytes, ~0u) == check, "Scene CRC mismatch");
    verifyScene(out, bytes, expected);
    std::copy_n(expected, digest.size(), digest.begin());
    return raw;
}
void describe(const Bytes& desc, Exposure& photo, std::array<float, 9>& times, bool& master, bool& compact) {
    const u8* d = desc.data();
    require(desc.size() >= 136 && !std::memcmp(d + 72, "FGENEG1\n", 8), "Expected a Forge exposure");
    compact = word(d) == 0x32504746;
    require(compact || word(d) == 0x31504746, "Unsupported light print");
    u32 flags = word(d + 4), spp = word(d + 88), phases = word(d + 92);
    require(flags == 2 || flags == 3, "This PNG has no embedded Forge scene");
    master = flags == 3;
    require(!compact || (!master && phases >= 5), "Invalid compact grid");
    require(phases && (phases & 1) && phases <= 9 && spp >= phases && spp <= 4096 &&
                desc.size() == 136 + phases * 8 + (master ? 1024 : 0),
            "Invalid exposure grid");
    require(word(d + 80) == u32(photo.width) && word(d + 84) == u32(photo.height) &&
                size_t(photo.width) * photo.height * phases * 12 <= (80u << 20) &&
                word(d + 128) == 3 && word(d + 132) == 4, "Inconsistent exposure dimensions");
    require(word(d + 96) <= 1000000000 && word(d + 100) >= 1 && word(d + 100) <= 1000, "Invalid exposure frame");
    photo.start = int(word(d + 96));
    photo.fps = int(word(d + 100));
    photo.shutter = int(phases);
    photo.groupA = word(d + 104);
    photo.groupB = word(d + 108);
    photo.duration = word<float>(d + 112);
    require(photo.duration >= 0 && photo.duration <= 1 && !(photo.groupA & photo.groupB), "Invalid exposure");
    for (u32 k = 0; k < phases; ++k) {
        u32 count = word(d + 136 + k * 8);
        times[k] = word<float>(d + 140 + k * 8);
        require(count && count <= spp && std::isfinite(times[k]), "Invalid exposure phase");
        spp -= count;
    }
    require(!spp, "Invalid exposure sample total");
}
} // namespace

std::string sourceId(std::istream& in, std::uint64_t bytes) {
    Digest hash;
    Bytes block(1u << 20);
    in.seekg(0);
    while (bytes) {
        auto n = u32(std::min<std::uint64_t>(bytes, block.size()));
        require(bool(in.read(reinterpret_cast<char*>(block.data()), n)), "Cannot identify negative");
        hash.add(block.data(), n);
        bytes -= n;
    }
    require(in.peek() == std::char_traits<char>::eof() && !in.bad(), "Negative length changed");
    u8 digest[32]{};
    hash.finish(digest);
    std::string hex;
    constexpr char digits[] = "0123456789abcdef";
    for (auto v : digest) {
        hex += digits[v >> 4];
        hex += digits[v & 15];
    }
    return hex;
}

Exposure readExposure(const std::filesystem::path& path) {
    require(std::filesystem::file_size(path) <= (512u << 20), "Oversized light print");
    std::ifstream input(path, std::ios::binary);
    auto read = [&](u8* dst, size_t n) {
        require(!n || bool(input.read(reinterpret_cast<char*>(dst), std::streamsize(n))), "Truncated PNG");
    };
    u8 prefix[8], crc[4];
    read(prefix, 8);
    require(!std::memcmp(prefix, "\211PNG\r\n\032\n", 8), "Expected PNG signature");
    Exposure photo;
    std::array<float, 9> times{};
    std::string raw;
    bool closed = false, firstData = false, grade = false, master = false, end = false;
    bool compact = false;
    size_t cover = 0;
    int group = 0, strips = 0;
    Bytes data;
    for (int index = 0; index < 12288; ++index) {
        read(prefix, 8);
        const u32 n = be(prefix);
        require(validTag(prefix + 4), "Invalid PNG chunk name");
        const std::string tag(reinterpret_cast<char*>(prefix + 4), 4);
        require(n <= (32u << 20), "Oversized PNG chunk");
        data.resize(n);
        read(data.data(), n);
        read(crc, 4);
        require(~pngCrc(data.data(), n, pngCrc(prefix + 4, 4, ~0u)) == be(crc), "PNG CRC mismatch");
        if (!index) {
            require(tag == "IHDR" && n == 13, "Missing PNG header");
            const auto w = be(data.data()), h = be(data.data() + 4);
            require(w && h && w <= 16384 && h <= 16384 && data[8] == 8 && (data[9] == 2 || data[9] == 6) &&
                        !data[10] && !data[11] && !data[12], "Unsupported PNG cover");
            photo.width = int(w);
            photo.height = int(h);
        } else if (tag == "IEND") {
            require(!n && input.peek() == std::istream::traits_type::eof(), "Invalid PNG end");
            end = true;
            break;
        } else if (!photo.shutter) {
            if (tag == "IDAT") {
                cover += n;
                require(!closed && cover <= (32u << 20), "Invalid PNG data order");
                firstData = true;
            } else if (tag == "fgHD") {
                require(cover > 0, "Missing PNG data");
                describe(data, photo, times, master, compact);
            } else {
                require((tag[0] & 32) && tag != "fgSC" && tag != "fgED" && tag != "fgRX" &&
                        tag != "fgPV" && tag != "fgPQ",
                        "Unexpected PNG chunk");
                closed = firstData;
            }
        } else if (group < 4) {
            require(tag == (compact ? "fgPQ" : "fgPV") && n > 1 && data[0] == group, "Missing light layer");
            ++group;
        } else if (raw.empty()) {
            require(tag == "fgSC", "Missing scene");
            raw = decode(data, photo.sceneDigest);
        } else if (tag == "fgED" && !grade && !strips) {
            grade = true;
        } else {
            require(tag == "fgRX" && master && n > 16, "Unexpected light print data");
            ++strips;
        }
    }
    require(end && !raw.empty(), "Expected an editable PNG with a Forge scene");
    require(!master || strips == 4 * photo.shutter * ((photo.height + 63) / 64), "Incomplete Master");
    // Parse all poses before opening an output file. Enforce one exposure, even
    // when the consumer will export just the central pose.
    InputView view(raw);
    std::istream in(&view);
    auto& world = photo.world;
    world = readStream(in);
    validateMesh(world.fixed, world.materials.size());
    auto poses = std::make_shared<std::vector<Pose>>(photo.shutter);
    for (int i = 0; i < photo.shutter; ++i) {
        Pose& pose = (*poses)[i];
        world.animate(pose, 0);
        validateMesh(pose.moving, world.materials.size());
        require(times[i] == pose.stage.rows[8].xyz.x, "Scene time differs from exposure");
    }
    require(in.peek() == std::istream::traits_type::eof(), "Extra data after the last stage pose");
    world.animate = [poses, next = size_t(0)](Pose& pose, double) mutable {
        require(next < poses->size(), "All poses consumed");
        pose = std::move((*poses)[next++]);
    };
    return photo;
}

void reframe(World& world, float degrees, float distance, float ev) {
    if (degrees == 0 && distance == 1 && ev == 0)
        return;
    float angle = degrees * pi / 180.f;
    float c = std::cos(angle), s = std::sin(angle);
    const auto turn = [c, s, distance, light = std::exp2(ev)](Stage& stage) {
        auto& r = stage.rows;
        r[7].xyz.z *= light;
        V focus = r[0].xyz + r[3].xyz * r[1].w;
        for (int i = 1; i <= 3; ++i) {
            const V v = r[i].xyz;
            r[i].xyz = {c * v.x - s * v.y, s * v.x + c * v.y, v.z};
        }
        r[1].w *= distance;
        r[0].xyz = focus - r[3].xyz * r[1].w;
        validateStage(stage);
    };
    world.animate = [source = std::move(world.animate), turn](Pose& pose, double time) {
        source(pose, time);
        turn(pose.stage);
    };
    if (world.stage)
        world.stage = [source = std::move(world.stage), turn](Stage& stage, double time) {
            source(stage, time);
            turn(stage);
        };
}
} // namespace forge
