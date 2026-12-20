// SPDX-License-Identifier: MIT
#pragma once
#include "json.hpp"
#include "renderer.hpp"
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
    float orbit, zoom, roll, ev, light, focus;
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
};
struct Shot {
    string name;
    int count = 0, first = 0, lamp = -1, track = -1;
    // The edit selects source ticks without rescaling curves or changing noise seeds.
    int in = 0;
    bool reverse = false;
    int tick(int frame) const { return in + (reverse ? count - 1 - frame : frame); }
    double start = 0, speed = 1;
    Curve orbit, zoom, roll, ev, light, focus, u, v;
    V point{};
    std::shared_ptr<Source> src;
    Sample sample(double frame, int fps) const;
};
struct Job {
    fs::path root, output, cache, oidn, audio;
    string mode = "plan";
    string only;
    Json prior;
    U64 budget = 0;
    std::function<void(U64)> charge;
    int begin = 0, end = -1, at = -1;
    bool alternatives = false;
    bool draft = false, chunks = false, bounded = false;
};
struct Timeline {
    int width = 1920, height = 1080, fps = 60, spp = 24, shutter = 3, frames = 0;
    double exposure = .5;
    std::vector<Shot> shots;
    Timeline(const Json&, const Job&);
    void shrink(bool preview);
    World open(const Shot&, std::shared_ptr<std::istream>&,
               std::function<const Shot&()> current = {}) const;
    string key(const Shot&, int frame, const string& profile) const;
};
struct Frame {
    int index;
    string key;
    fs::path path;
};
struct Encoder {
    struct Impl;
    std::unique_ptr<Impl> p;
    Encoder(const fs::path&, int width, int height, int fps, const fs::path& audio = {},
            int start = 0, int frames = 0);
    static void preflight();
    ~Encoder();
    void push(const Bytes&);
    void close();
};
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
