// SPDX-License-Identifier: MIT
// Measure linear light in the requested rows of a recorded exposure. No GL,
// external processes, temporary images or full negative reads for a small box.
#include "film.hpp"
#include "print.hpp"
#include <algorithm>
#include <cstring>
#include <fstream>

namespace forge::film {
namespace {
using std::runtime_error;
void require(bool ok, const char* message) {
    if (!ok)
        throw runtime_error(message);
}

struct Plate {
    std::ifstream in;
    struct Header {
        char magic[8];
        u32 width, height, spp, count, frame, fps, maskA, maskB;
        float exposure, saturation, gain, bloom;
        u32 colours, layers;
    } h{};
    struct Phase {
        u32 samples;
        float seconds;
    };
    static_assert(sizeof(Header) == 64 && sizeof(Phase) == 8);
    std::array<Phase,9> phases{};
    U64 plane = 0, bytes = 0;

    U64 record(u32 i) const { return sizeof(Header) + i * (sizeof(Phase) + plane * 4); }
    void read(U64 offset, void* dst, size_t n) {
        in.seekg(std::streamoff(offset));
        require(bool(in.read(static_cast<char*>(dst), std::streamsize(n))), "Incomplete negative");
        bytes += n;
    }
    explicit Plate(const fs::path& path) : in(path, std::ios::binary) {
        require(path.extension() == ".fneg", "Expected a .fneg file");
        read(0, &h, sizeof(h));
        require(!std::memcmp(h.magic, "FGENEG1\n", 8) && h.colours == 3 && h.layers == 4,
                "Expected a Forge v1 negative");
        require(h.width && h.height && h.width <= 16384 && h.height <= 16384 &&
                U64(h.width) * h.height <= 33554432, "Invalid plate size");
        require(h.count <= 9 && (h.count & 1) && h.spp >= h.count && h.spp <= 4096 &&
                h.fps && h.fps <= 1000 && !(h.maskA & h.maskB) && h.exposure >= 0 &&
                h.exposure <= 1 && std::abs(h.saturation) <= 1e6f && std::abs(h.gain) <= 1e6f &&
                std::abs(h.bloom) <= 1e6f, "Invalid exposure");
        plane = U64(h.width) * h.height * 12;
        require(fs::file_size(path) == record(h.count) + 8, "Unexpected negative length");
        char trailer[8];
        read(record(h.count), trailer, 8);
        require(!std::memcmp(trailer, "FGENEND\n", 8), "Unfinished exposure");
        u32 left = h.spp;
        for (u32 i = 0; i < h.count; ++i) {
            auto& p = phases[i];
            read(record(i), &p, sizeof(p));
            require(p.samples && p.samples <= left && std::isfinite(p.seconds), "Invalid phase");
            left -= p.samples;
        }
        require(left == 0, "Inconsistent samples");
    }

    // One luminance value per independently adjustable component. Sum in
    // double to keep the cumulative plane subtraction stable at high spp.
    double mean(u32 phase, u32 layer, int x, int y, int w, int height) {
        U64 start = record(phase) + sizeof(Phase) + plane * layer + 12 * (U64(y) * h.width + x);
        int group = w == int(h.width) ? std::max(1, 65536 / w) : 1;
        std::vector<float> row(size_t(w) * std::min(group, height) * 3);
        double r = 0, g = 0, b = 0;
        for (int j = 0; j < height; j += group) {
            size_t n = size_t(w) * std::min(height - j, group) * 3;
            read(start + 12 * U64(j) * h.width, row.data(), n * sizeof(float));
            for (size_t i = 0; i < n; i += 3) {
                r += row[i];
                g += row[i+1];
                b += row[i+2];
            }
        }
        double value = (.2126*r + .7152*g + .0722*b) / (double(w)*height);
        require(std::isfinite(value) && value >= 0, "Invalid light in selected region");
        return value;
    }
};

struct Field {
    double base, a, b;
    double delta(double x, double y) const { return a*x + b*y; }
    double stops(double shift) const { return std::log2(1 + shift/base); }
};

Field measure(Plate& p, const Json* box, bool single, u32 index) {
    int x = 0, y = 0, w = int(p.h.width), h = int(p.h.height);
    if (box) {
        require(box->type == Json::List && box->list.size() == 4, "Use box [x,y,width,height]");
        x = box->list[0].integer("x", 0, w - 1);
        y = box->list[1].integer("y", 0, h - 1);
        w = box->list[2].integer("width", 1, w - x);
        h = box->list[3].integer("height", 1, h - y);
    }
    auto read = [&](u32 i, u32 layer) { return p.mean(i, layer, x, y, w, h); };
    u32 samples = single ? p.phases[index].samples : p.h.spp;
    double base = read(index,0);
    if (single && index)
        base -= read(index-1,0);
    require(base >= 0, "Negative phase luminance");
    Field f{base / samples, 0, 0};
    for (u32 i = single ? index : 0; i <= index; ++i) {
        f.a += read(i,1) / samples;
        f.b += read(i,2) / samples;
    }
    return f;
}

// In two lamp gains, every protected mean defines a strip. Clip the legal
// gain rectangle once, then find the smallest move along the target line.
// The neutral point is always feasible. Deltas keep tiny shifts near zero.
struct Move {
    double x, y;
    double cost() const { return x*x + y*y; }
};
Move crossing(Move a, Move b, double da, double db) {
    double t = da / (da - db);
    return {a.x + t*(b.x - a.x), a.y + t*(b.y - a.y)};
}
Move solve(Field subject, double target, const std::vector<Field>& protect,
           double tolerance, double& low, double& high) {
    std::vector<Move> poly{{-1,-1},{15,-1},{15,15},{-1,15}};
    double floor = std::exp2(-tolerance)-1, ceiling = std::exp2(tolerance)-1;
    auto clip = [&](Field f, double sign, double bound) {
        std::vector<Move> out;
        Move prev = poly.back();
        double dp = sign * (f.delta(prev.x,prev.y) - f.base*bound);
        for (auto v : poly) {
            double d = sign * (f.delta(v.x,v.y) - f.base*bound);
            if ((dp > 0) != (d > 0))
                out.push_back(crossing(prev,v,dp,d));
            if (d <= 0)
                out.push_back(v);
            prev = v;
            dp = d;
        }
        require(!out.empty(), "Unstable protected light constraints");
        poly.swap(out);
    };
    for (auto f : protect) {
        clip(f, 1, ceiling);
        clip(f,-1, floor);
    }
    auto delta = [&](Move p) { return subject.delta(p.x,p.y); };
    low = high = 0;
    for (auto p : poly) {
        low = std::min(low,delta(p));
        high = std::max(high,delta(p));
    }
    double goal = std::clamp(target,low,high);
    if (goal == 0)
        return {0,0};
    double amount = goal / (subject.a*subject.a + subject.b*subject.b);
    Move closest{subject.a*amount, subject.b*amount};
    auto safe = [&](Field f) {
        double shift = f.delta(closest.x,closest.y);
        return f.base*floor <= shift && shift <= f.base*ceiling;
    };
    if (closest.x >= -1 && closest.x <= 15 && closest.y >= -1 && closest.y <= 15 &&
        std::all_of(protect.begin(),protect.end(),safe))
        return closest;

    // Otherwise the optimum is where the line meets a polygon edge or vertex.
    Move best{}, prev = poly.back();
    double cost = 1e6, dp = delta(prev) - goal;
    for (auto v : poly) {
        double d = delta(v) - goal;
        if (d == 0 || (dp > 0) != (d > 0)) {
            auto hit = d == 0 ? v : crossing(prev,v,dp,d);
            if (hit.cost() < cost) {
                best = hit;
                cost = hit.cost();
            }
        }
        prev = v;
        dp = d;
    }
    require(cost < 1e6, "Unstable light target");
    return best;
}
Json number(double n) {
    // Limit presentation precision. Keep six significant digits even in shadow.
    std::ostringstream s;
    s.imbue(std::locale::classic());
    s << std::setprecision(6) << n;
    Json result(Json::Number);
    result.str = s.str();
    return result;
}

// A grade can be loaded in Darkroom or developed against the full negative.
// Tables are chronological, while the capture alternates around the centre.
// White controls with a common EV offset represent gains above the UI's 4x limit.
Json recipe(Plate& p, double a, double b, bool single, int step) {
    double peak = std::max({1.,a,b});
    require(peak <= 32., "Darkroom can save gains up to 32");
    int pick = int(p.h.count/2) + step;
    u32 index = u32(2 * std::abs(step) - (step < 0));
    double shutter = double(p.h.spp) / p.phases[index].samples;
    require(shutter * peak <= 1024., "Phase too short for this Darkroom gain");
    int ev = 0;
    while (peak > 4 * (1 << ev))
        ++ev;
    auto values = Json::array(), colors = Json::array();
    auto open = Json::array(), selected = Json::array(), zero = Json::array();
    for (double gain : {a,b,1.,1.}) {
        values.list.emplace_back(gain / (1 << ev));
        colors.list.emplace_back("#ffffff");
        auto rgb = [](double v) {
            Json channels = Json::array();
            channels.list.assign(3, Json(v));
            return channels;
        };
        open.list.push_back(rgb(gain));
        selected.list.push_back(rgb(gain * shutter));
        zero.list.push_back(rgb(0.));
    }
    values.list.emplace_back(ev);
    Json settings = Json::object();
    settings["shape"] = single ? "single" : "open";
    settings["colors"] = std::move(colors);
    settings["values"] = std::move(values);
    settings["look"] = -1;
    settings["pick"] = pick;
    Json result = Json::object();
    result["format"] = "forge-grade/1";
    result["settings"] = std::move(settings);
    result["mask"] = Json();
    result["gain"] = Json::array();
    result["paint"] = Json::array();
    for (int i = 0; i < int(p.h.count); ++i) {
        const auto& row = i == pick ? selected : zero;
        result["gain"].list.push_back(single ? row : open);
        result["paint"].list.push_back(row);
    }
    const U64 length = p.record(p.h.count) + 8;
    result["source"] = sourceId(p.in, length);
    p.bytes += length;
    return result;
}
} // namespace

Json meter(const Json& request, const fs::path& root) {
    request.only("meter", {"file","box","step","a","b","ev","save","protect","tolerance"});
    require(!request.has("protect") || request.has("ev"), "protect requires a target ev");
    require(!request.has("tolerance") || request.has("protect"), "tolerance requires protect");
    require(!request.has("save") || request.at("save").type == Json::Bool, "save must be boolean");
    const bool save = request.has("save") && request.at("save").str == "true";
    Plate p(localAsset(root, request.at("file").text("file")));
    bool single = request.has("step");
    int half = int(p.h.count / 2);
    int step = request.getInt("step", 0, -half, half);
    u32 index = single ? u32(2 * std::abs(step) - (step < 0)) : p.h.count - 1;
    auto subject = measure(p,request.has("box") ? &request.at("box") : nullptr,single,index);
    auto [base,a,b] = subject;
    Json result = Json::object();
    result["ok"] = true;
    result["base"] = number(base);
    double ga = 1., gb = 1.;
    if (request.has("ev")) {
        require(!request.has("a") && !request.has("b"), "Use a target ev or explicit a and b");
        require(base > 0, "Cannot target relative exposure from black");
        double target = base * std::exp2(request.at("ev").real("ev", -16, 16));
        std::vector<Field> protect;
        double tolerance = request.has("tolerance") ? request.at("tolerance").real("tolerance",0,16) : .05;
        if (request.has("protect")) {
            const auto& boxes = request.at("protect");
            require(boxes.type == Json::List && !boxes.list.empty() && boxes.list.size() <= 8,
                    "Use protect with 1 to 8 boxes");
            for (const auto& box : boxes.list) {
                auto field = measure(p,&box,single,index);
                require(field.base > 0, "Protected exposure must be above black");
                protect.push_back(field);
            }
        }
        double low, high;
        auto move = solve(subject,target-base,protect,tolerance,low,high);
        ga = std::clamp(1 + move.x, 0., 16.);
        gb = std::clamp(1 + move.y, 0., 16.);
        result["reachable"] = std::abs(base + subject.delta(ga-1,gb-1) - target) <= 1e-8 * base;
        if (!protect.empty()) {
            auto values = Json::array(), range = Json::array();
            for (auto f : protect) {
                auto shift = f.delta(ga-1,gb-1);
                require(std::abs(f.stops(shift)) <= tolerance + 1e-8, "Unstable protected exposure");
                values.list.push_back(number(f.stops(shift)));
            }
            range.list.push_back(low <= -base ? Json() : number(subject.stops(low)));
            range.list.push_back(number(subject.stops(high)));
            result["range_ev"] = std::move(range);
            result["held_ev"] = std::move(values);
        }
    } else {
        if (request.has("a"))
            ga = request.at("a").real("a",0,128);
        if (request.has("b"))
            gb = request.at("b").real("b",0,128);
    }
    double edited = std::max(0., base + a * (ga-1) + b * (gb-1));
    result["a"] = number(ga);
    result["b"] = number(gb);
    result["y"] = number(edited);
    if (base > 0 && edited > 0)
        result["ev"] = number(std::log2(edited / base));
    if (save && (!result.has("reachable") || result.at("reachable").str == "true"))
        result["file"] = saveProject(recipe(p,ga,gb,single,step),root,"grade.json");
    result["bytes"] = p.bytes;
    return result;
}
} // namespace forge::film
