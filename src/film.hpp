// SPDX-License-Identifier: MIT
#pragma once
#include "json.hpp"
#include "renderer.hpp"
#include "drawing.hpp"
#include <memory>

namespace forge::film {
namespace fs = std::filesystem;
using std::string;
using Bytes = std::vector<u8>;
using U64 = std::uint64_t;
struct Curve {
    enum Shape { Smooth, Linear, In, Out };
    double from = 0, to = 0;
    int first = 0, end = 0;
    Shape ease = Smooth;
    float at(double frame) const;
};
struct Sample {
    double time;
    float orbit, zoom, roll, ev, light, focus, fstop;
    int lamp, track;
    V point;
    float u, v;
    V subject(const Stage&) const;
    void apply(Stage&, float heightOverWidth) const;
};
struct Source {
    fs::path file;
    string id, kind;
    int lights = 0;
    std::vector<std::streamoff> offsets;
    std::vector<U64> poses;
    // Only for a glTF file. Another animation or camera of it is another source.
    string clip, camera;
    double seconds = 0;
    std::vector<string> notes;
};
struct Shot {
    string name;
    int count = 0, first = 0, lamp = -1, track = -1;
    // The edit selects source ticks without rescaling curves or changing noise seeds.
    int in = 0;
    bool reverse = false, hybrid = false, fastFilm = false, drawn = false;
    // Only for path ink. The palette is the file of --ink-style.
    InkLook ink;
    fs::path palette;
    string paletteId;
    int tick(int frame) const { return in + (reverse ? count - 1 - frame : frame); }
    // The source tick whose mesh is on screen. A drawing of the cast is held for a few of them.
    int drawing(int tick) const { return drawn ? tick - tick % int(ink.hold) : tick; }
    double start = 0, speed = 1;
    Curve orbit, zoom, roll, ev, light, focus, fstop, u, v;
    V point{};
    std::shared_ptr<Source> src;
    struct {
        size_t index = 0;
        Face face{};
        float u = 0, v = 0, magnification = 1;
        bool moving = false;
    } pin;
    V detail(const Mesh&) const;
    bool hidden(const World&, const Pose&) const;
    // The stage of the drawing on screen says where a tracked lamp is, and the mesh where a picked surface is.
    void aim(Sample, Stage&, const Stage& drawing, const Mesh& moving, float aspect) const;
    Sample sample(double frame, int fps) const;
};
struct Job {
    fs::path root, output, cache, oidn, audio;
    fs::path watermark;
    string corner;
    string mode = "plan";
    string only;
    Json prior;
    U64 budget = 0;
    std::function<void(U64)> charge;
    string* inlineSheet = nullptr; // MCP only, valid during this synchronous call.
    int begin = 0, end = -1, at = -1;
    bool alternatives = false;
    bool shared = false, nvenc = false;
    bool draft = false, chunks = false, bounded = false;
};
struct Timeline {
    int width = 1920, height = 1080, fps = 60, spp = 24, shutter = 3, frames = 0;
    double exposure = .5;
    bool explicitSpp = false;
    std::vector<Shot> shots;
    std::vector<string> notes; // what the scenes hold and Forge leaves out
    int samples(const Shot& shot) const {
        if (shot.drawn)
            return 4; // of the map and of the paint, whatever the project says about paths
        if (!shot.hybrid || explicitSpp)
            return spp;
        if (shot.fastFilm)
            return shutter;
        // Match whole shutter cycles, even after shrinking a comparison.
        return std::min(spp, shutter * ((5 + shutter - 1) / shutter));
    }
    Timeline(const Json&, const Job&);
    void shrink(bool preview, int step = 2);
    void pick(Shot&, const Json&, int duration, float aspect) const;
    World open(const Shot&, std::shared_ptr<std::istream>&, std::function<const Shot&()> current = {},
               Stage* original = nullptr) const;
    string key(const Shot&, int frame, const string& profile) const;
};
struct Frame {
    int index;
    string key;
    fs::path path;
};
Picture decodePicture(const Bytes& file);
struct Encoder {
    struct Impl;
    std::unique_ptr<Impl> p;
    Encoder(const fs::path&, int width, int height, int fps, const fs::path& audio = {}, int start = 0,
            int frames = 0, bool nvenc = false);
    static void decodeMark(const Bytes& png, const fs::path& rgba);
    static void preflight();
    ~Encoder();
    void push(const Bytes&);
    void close();

  private:
    Encoder();
    friend Picture decodePicture(const Bytes&);
};
// One picture of any format FFmpeg reads, as RGBA in display values.
Picture decodePicture(const Bytes& file);
std::vector<Bytes> packets(const fs::path&, size_t count);
string hex(U64 h);
U64 fingerprint(const void*, size_t, U64 state = 14695981039346656037ull);
U64 fileId(const fs::path&);
fs::path localAsset(const fs::path&, const string&);
string readJson(std::istream&);
Json scout(const Timeline&, const Shot&, int first, int end);
string saveProject(const Json&, const fs::path&, const char* name = "movie.json");
Json agentSchema();
Json meter(const Json&, const fs::path&);
Json execute(const Json&, Job);
int stdioServer(const Job&);
int command(const std::vector<string>&);
} // namespace forge::film
