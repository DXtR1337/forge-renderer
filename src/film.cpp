// SPDX-License-Identifier: MIT
#include "film.hpp"
#include "image.hpp"
#include <chrono>
#include <cstring>
#include <fstream>
#include <iostream>
#include <random>
#include <set>
#include <unordered_set>

namespace forge::film {
using std::runtime_error;
using Clock = std::chrono::steady_clock;
namespace {
constexpr u32 cacheMagic = 0x31414646; // FFA1
struct Record {
    u32 magic, keySize, bytes, crc;
};
struct Staging {
    fs::path dir;
    explicit Staging(const fs::path& parent) {
        std::random_device random;
        for (int attempt = 0; attempt < 10; ++attempt) {
            dir = parent / ("tmp-forge-" + hex((U64(random()) << 32) | random()));
            if (fs::create_directory(dir))
                return;
        }
        throw runtime_error("Could not reserve temporary output");
    }
    ~Staging() {
        std::error_code e;
        for (auto item : {"frames.h264", "frame.part", "strip.png", "film.mp4"})
            fs::remove(dir / item, e);
        fs::remove(dir, e);
    }
};
void save(const fs::path& path, const std::function<void(std::ostream&)>& write) {
    std::ofstream out(path, std::ios::binary);
    if (!out)
        throw runtime_error("Cannot create output file");
    write(out);
    out.close();
    if (!out)
        throw runtime_error("Output write failed. Check free space");
}
bool read(const Frame& f, Bytes* payload) {
    std::error_code e;
    if (!fs::is_regular_file(fs::symlink_status(f.path, e)))
        return false;
    std::ifstream in(f.path, std::ios::binary);
    Record head{};
    if (!in.read(reinterpret_cast<char*>(&head), sizeof(head)) || head.magic != cacheMagic ||
        head.keySize != f.key.size() || head.bytes == 0 || head.bytes > (128u << 20) ||
        fs::file_size(f.path, e) != sizeof(head) + head.keySize + head.bytes)
        return false;
    string key(head.keySize, 0);
    if (!in.read(key.data(), head.keySize) || key != f.key)
        return false;
    if (!payload)
        return true;
    payload->resize(head.bytes);
    return in.read(reinterpret_cast<char*>(payload->data()), head.bytes) &&
           head.crc == ~pngCrc(payload->data(), payload->size(), ~0u);
}
void storeFrame(const Frame& f, const Bytes& payload, const Staging& files) {
    if (payload.empty() || payload.size() > (128u << 20))
        throw runtime_error("Unexpected frame packet size");
    fs::path tmp = files.dir / "frame.part";
    save(tmp, [&](std::ostream& out) {
        Record h{cacheMagic, u32(f.key.size()), u32(payload.size()),
                 ~pngCrc(payload.data(), payload.size(), ~0u)};
        out.write(reinterpret_cast<const char*>(&h), sizeof(h));
        out.write(f.key.data(), std::streamsize(f.key.size()));
        out.write(reinterpret_cast<const char*>(payload.data()), h.bytes);
    });
    // The cache is private to this project. A concurrent writer may already have completed this key.
    std::error_code e;
    if (fs::exists(f.path, e)) {
        Bytes existing;
        if (read(f, &existing)) {
            fs::remove(tmp);
            return;
        }
        if (!fs::is_regular_file(fs::symlink_status(f.path)) || fs::hard_link_count(f.path) != 1)
            throw runtime_error("Unexpected cache object");
        fs::rename(f.path, files.dir / "rejected");
        fs::remove(files.dir / "rejected");
    }
    fs::rename(tmp, f.path);
}
void publish(const fs::path& from, const fs::path& to) {
    // No implicit overwrite of user files, even for simultaneous runs.
    std::error_code e;
    fs::create_hard_link(from, to, e);
    if (e && !fs::copy_file(from, to, fs::copy_options::none))
        throw runtime_error("Could not publish output");
}
fs::path chooseName(fs::path p) {
    if (!fs::exists(p))
        return p;
    for (int k = 2; k <= 9999; ++k) {
        auto q = p.parent_path() / p.stem();
        q += "-" + std::to_string(k);
        q += p.extension();
        if (!fs::exists(q))
            return q;
    }
    throw runtime_error("Choose a new output name");
}

struct Work {
    const Shot* shot;
    std::vector<Frame> frames;
    std::vector<size_t> pending;
};

std::vector<int> choose(const Shot& shot, const Job& job) {
    if (!job.only.empty() && job.only != shot.name)
        return {};
    int first = std::max(job.begin - shot.first, 0);
    int end = std::min(job.end - shot.first, shot.count);
    if (end <= first)
        return {};
    std::vector<int> indices;
    if (job.mode != "preview") {
        for (int k = first; k < end; ++k)
            indices.push_back(k);
    } else {
        // Preserve the start of a short edit even if it falls between regular contact frames.
        std::set<int> picks;
        for (int j = 0; j < 5; ++j)
            picks.insert(first + int(std::round((end - first - 1) * (j / 4.))));
        int tail = 0;
        for (auto& c : {shot.zoom, shot.light, shot.orbit, shot.roll, shot.ev, shot.focus, shot.u, shot.v})
            if (c.from != c.to && c.first - shot.in > first && c.first - shot.in < end)
                tail = std::max(tail, c.first - shot.in);
        if (!shot.reverse && tail && end - first >= 5) {
            picks = {first, (first + tail - 1) / 2, tail - 1, (tail + end - 1) / 2, end - 1};
            for (int k = first; picks.size() < 5 && k < end; ++k)
                picks.insert(k);
        }
        indices.assign(picks.begin(), picks.end());
    }
    return indices;
}

Json ranges(const Work& w) {
    Json result = Json::array();
    size_t i = 0;
    while (i < w.pending.size()) {
        int begin = w.frames[w.pending[i++]].index, end = begin + 1;
        while (i < w.pending.size() && w.frames[w.pending[i]].index == end) {
            ++end;
            ++i;
        }
        Json interval = Json::array();
        interval.list = {begin, end};
        result.list.push_back(std::move(interval));
        if (result.list.size() == 12 && i < w.pending.size()) {
            result.list.emplace_back("...");
            break;
        }
    }
    return result;
}

struct Draw {
    const Shot* shot;
    const Frame* frame;
};

// One context, static tree and material upload per source. A synchronous
// submit advances the shot only after the last shutter sample of a frame.
void renderSource(const Timeline& movie, const std::vector<Draw>& draws, const Job& job,
                  const Staging& files, double& trace, double& post) {
    std::shared_ptr<std::istream> keep;
    size_t at = 0, first = 0;
    auto current = [&]() -> const Shot& { return *draws.at(at).shot; };
    World world = movie.open(current(), keep, current);
    Options o;
    o.width = movie.width;
    o.height = movie.height;
    o.fps = movie.fps;
    o.spp = movie.spp;
    o.shutter = movie.shutter;
    o.exposureTime = movie.exposure;
    o.autoBatch = true;
    o.phaseFlush = true;
    o.audit = false;
    o.consumeAssets = true;
    if (current().src->kind == "eclipse")
        o.effect = Effect::Horizon;
    if (!job.oidn.empty()) {
        o.denoise = Denoise::OidnCuda;
        o.oidn = job.oidn;
    }
    for (const auto& draw : draws)
        o.frameIndices.push_back(draw.shot->tick(draw.frame->index));
    o.frames = int(o.frameIndices.size());
    const bool preview = job.mode == "preview";
    const auto block = files.dir / "frames.h264";
    // Commit at least once per second at 24 fps. Limit temporary video data at 4K.
    const size_t limit = std::clamp<size_t>((64ull << 20) / (movie.width * movie.height), 1, 24);
    std::unique_ptr<Encoder> pipe;
    render(world, o, false, [&](const Result& r) {
        trace += r.rayMs;
        post += r.postMs;
        const auto& f = *draws.at(at).frame;
        if (current().tick(f.index) != r.index)
            throw runtime_error("Frame order changed");
        ++at;
        if (preview) {
            storeFrame(f, r.rgba, files);
            return;
        }
        if (!pipe)
            pipe = std::make_unique<Encoder>(block, movie.width, movie.height, movie.fps);
        pipe->push(r.rgba);
        if (at - first >= limit || at == draws.size()) {
            pipe->close();
            pipe.reset();
            auto slices = packets(block, at - first);
            for (size_t j = first; j < at; ++j)
                storeFrame(*draws[j].frame, slices[j - first], files);
            fs::remove(block);
            first = at;
        }
    });
    if (at != draws.size())
        throw runtime_error("Renderer did not finish its frame list");
}

// Tiny raster digits make individual frames directly addressable in an image tool.
void number(Bytes& dest, int stride, int x, int y, int value) {
    constexpr unsigned glyphs[] = {31599, 11415, 29671, 29647, 23497, 31183, 31215, 29257, 31727, 31695};
    for (char c : std::to_string(value)) {
        for (int j = 0; j < 15; ++j) {
            if (!(glyphs[c - '0'] & (1u << (14 - j))))
                continue;
            for (int yy = 0; yy < 2; ++yy)
                for (int xx = 0; xx < 2; ++xx) {
                    size_t p = size_t(y + 2 * (j / 3) + yy) * stride + x + 2 * (j % 3) + xx;
                    for (int k = 0; k < 3; ++k)
                        dest[p * 4 + k] = 238;
                }
        }
        x += 8;
    }
}
void sheet(const std::vector<Work>& all, const Timeline& t, const fs::path& out, bool alternatives) {
    int w = std::max(t.width, 64), h = t.height, row = h + 18;
    int width = 0, height = row * int(all.size());
    for (auto& work : all)
        width = std::max(width, w * int(work.frames.size()));
    const int columns = all.size() == 4 ? 2 : std::min(int(all.size()),3);
    if (alternatives) {
        width = columns * w;
        height = row * ((int(all.size()) + columns - 1)/columns);
    }
    Bytes dest(size_t(width) * height * 4, 18), data;
    int numberOfRow = 0;
    for (auto& work : all) {
        int x = alternatives ? w * (numberOfRow % columns) : 0;
        int y = row * (alternatives ? numberOfRow / columns : numberOfRow);
        for (auto& f : work.frames) {
            if (!read(f, &data) || data.size() != size_t(t.width) * h * 4)
                throw runtime_error("Cached preview failed verification");
            for (int k = 0; k < h; ++k)
                std::memcpy(dest.data() + ((k + y) * width + x) * 4, data.data() + k * t.width * 4,
                            t.width * 4);
            number(dest, width, x + 5, y + h + 4, alternatives ? numberOfRow + 1 : f.index);
            x += w;
        }
        ++numberOfRow;
    }
    save(out, [&](std::ostream& o) { writePng(o, width, height, dest); });
}
} // namespace

string saveProject(const Json& project, const fs::path& root, const char* name) {
    auto output = chooseName(root / name);
    Staging files(root);
    auto tmp = files.dir / "frame.part";
    save(tmp, [&](std::ostream& out) { out << project.dump() << '\n'; });
    publish(tmp, output);
    return output.filename().u8string();
}

Json execute(const Json& request, Job job) {
    auto before = Clock::now();
    const bool compare = job.mode == "compare", preview = compare || job.mode == "preview";
    const bool plan = job.mode == "plan";
    Timeline t(request, job);
    Json result = Json::object(), changes = Json::object();
    std::vector<int> pairs;
    if (compare) {
        // Look up the exact changes at production shutter times *before* reducing
        // the exposure to thumbnail quality. The top strip is the original.
        Json baseline = Json::object();
        if (request.has("shots"))
            for (auto& field : request.fields)
                if (field.first != "shots")
                    baseline[field.first] = field.second;
        baseline["shots"] = Json::array();
        baseline["shots"].list.push_back(job.prior);
        Timeline previous(baseline, job);
        auto it = std::find_if(t.shots.begin(), t.shots.end(),
                               [&](auto& shot) { return job.only.empty() || shot.name == job.only; });
        if (it == t.shots.end())
            throw runtime_error("Unknown shot for comparison");
        Shot a = previous.shots.front(), b = *it;
        if (a.count != b.count)
            throw runtime_error("Compare equal lengths. Use preview for a change in duration");
        std::vector<int> delta;
        for (int i = 0; i < b.count; ++i)
            if (previous.key(a, i, "") != t.key(b, i, ""))
                delta.push_back(i);
        result["shot"] = b.name;
        result["changed"] = int(delta.size());
        if (delta.empty()) {
            result["ok"] = true;
            result["new"] = result["samples"] = result["frames"] = result["reuse"] = 0;
            return result;
        }
        pairs = {delta.front(), delta[(delta.size()-1)/2], delta.back()};
        pairs.erase(std::unique(pairs.begin(), pairs.end()), pairs.end());
        a.name = "before";
        b.name = "after";
        t.shots = {a,b};
        t.shrink(true);
        job.mode = "preview";
    }
    if (job.alternatives) {
        // Compare like instants in the existing shot's local clock.
        int last = t.shots.front().count - 1;
        for (const auto& shot : t.shots)
            last = std::min(last, shot.count - 1);
        if (job.at > last)
            throw runtime_error("Frame outside one or more alternatives");
        if (job.at < 0)
            job.at = last/2;
        result["frame"] = job.at;
        result["choices"] = int(t.shots.size());
    }
    if (job.end < 0)
        job.end = t.frames;
    if (job.begin < 0 || job.begin >= job.end || job.end > t.frames)
        throw runtime_error("Use a nonempty frame range [begin,end) within the film");
    if (job.mode == "scout") {
        Json report = Json::object(), hints = Json::array();
        int inspected = 0, examined = 0;
        double maxError = -1;
        for (const auto& shot : t.shots) {
            if (!job.only.empty() && job.only != shot.name)
                continue;
            int first = std::max(job.begin - shot.first, 0), end = std::min(job.end - shot.first, shot.count);
            if (first >= end)
                continue;
            if (++examined > 32)
                throw runtime_error("Scout up to 32 shots. Narrow with --only or --range");
            auto q = scout(t, shot, first, end);
            inspected += q.at("views").integer("views", 1, 65);
            if (q.has("error")) {
                maxError = std::max(maxError, q.at("error").real("error", 0, 1.e12));
                q.fields.erase("error");
            }
            if (q.has("frame"))
                hints.list.push_back(std::move(q));
        }
        if (!inspected)
            throw runtime_error("No views selected");
        report["ok"] = true;
        report["views"] = inspected;
        if (maxError >= 0)
            report["aim_px"] = std::ceil(maxError*10000.)/10000.;
        report["foreground"] = std::move(hints);
        return report;
    }
    if (job.cache.empty())
        job.cache = job.root / ".forge-cache";
    const bool haveCache = fs::exists(job.cache);
    if (fs::is_symlink(fs::symlink_status(job.cache)) ||
        (haveCache &&
         (!fs::is_directory(job.cache) || fs::canonical(job.cache).parent_path() != fs::canonical(job.root))))
        throw runtime_error("Expected a local .forge-cache directory");
    if (preview && (job.chunks || job.draft || !job.audio.empty()))
        throw runtime_error("Preview produces a contact sheet. Use film for draft, cache-only or audio");
    if (!job.oidn.empty() && (!job.oidn.is_absolute() || !fs::is_regular_file(job.oidn)))
        throw runtime_error("--cuda requires the full path of the OIDN 2 library");
    if (!job.audio.empty() && !fs::is_regular_file(job.audio))
        throw runtime_error("Missing soundtrack");
    const string profile =
        string(FORGE_REVISION) + (preview ? "|rgba|" : "|avc16|") + std::to_string(t.width) + "x" +
        std::to_string(t.height) + "-" + std::to_string(t.fps) + "-" + std::to_string(t.spp) + "-" +
        std::to_string(t.shutter) + (job.oidn.empty() ? "-guided" : "-cuda-" + hex(fileId(job.oidn)));
    int pending = 0, selected = 0;
    std::vector<Work> work;
    std::unordered_set<string> seen;
    Bytes tmp;
    for (const auto& shot : t.shots) {
        auto indices = job.alternatives ? std::vector<int>{job.at} : compare ? pairs : choose(shot, job);
        if (indices.empty())
            continue;
        if (preview && work.size() >= 12)
            throw runtime_error("Preview up to 12 shots at a time with --only or --range");
        Work row{&shot, {}, {}};
        Json picks = Json::array();
        for (int j : indices) {
            string key = t.key(shot, j, profile);
            auto stem = hex(fingerprint(key.data(), key.size())) + "-" +
                        hex(~pngCrc(reinterpret_cast<const u8*>(key.data()), key.size(), ~0u));
            Frame f{j, std::move(key), job.cache / (stem + ".ffa")};
            // Plan checks the record header and length. Production verifies every payload
            // before reserving work so even a damaged frame counts against the ceiling.
            if (seen.insert(stem).second && (!haveCache || !read(f, plan ? nullptr : &tmp))) {
                row.pending.push_back(row.frames.size());
                ++pending;
            }
            row.frames.push_back(std::move(f));
            ++selected;
            if (preview)
                picks.list.emplace_back(j);
        }
        if (preview)
            changes[shot.name] = std::move(picks);
        else if (!row.pending.empty())
            changes[shot.name] = ranges(row);
        work.push_back(std::move(row));
    }
    if (work.empty())
        throw runtime_error("No matching shots in range");
    U64 samples = U64(pending) * t.width * t.height * t.spp;
    result["ok"] = true;
    result["frames"] = selected;
    result["new"] = pending;
    result["reuse"] = selected - pending;
    result["samples"] = samples;
    if (!job.alternatives)
        result[preview ? "picks" : "ranges"] = std::move(changes);
    result["fps"] = t.fps;
    result["size"] = std::to_string(t.width) + "x" + std::to_string(t.height);
    if (job.bounded && samples > job.budget) {
        result["ok"] = false;
        result["error"] = "over_budget";
        result["limit"] = job.budget;
        return result;
    }
    if (plan)
        return result;
    if (!job.chunks) {
        if (job.output.empty())
            job.output = chooseName(job.root / (preview     ? "preview.png"
                                                : job.draft ? "draft.mp4"
                                                            : "film.mp4"));
        if (job.output.extension() != (preview ? ".png" : ".mp4") || fs::exists(job.output) ||
            fs::is_symlink(fs::symlink_status(job.output)))
            throw runtime_error(preview ? "Choose an unused .png" : "Choose an unused .mp4");
        if (!fs::is_directory(fs::absolute(job.output).parent_path()))
            throw runtime_error("Missing output directory");
    }
    if (!preview && (!job.chunks || pending))
        Encoder::preflight();
    fs::create_directory(job.cache);
    Staging files(job.cache);
    if (job.charge)
        job.charge(samples);
    double trace = 0, post = 0;
    // Two .forge streams may share the same static mesh while supplying
    // different camera and actor poses. Keep the canonical asset path too.
    std::map<std::pair<string,fs::path>,size_t> index;
    std::vector<std::vector<Draw>> batches;
    for (const auto& row : work) {
        if (row.pending.empty())
            continue;
        const auto& src = *row.shot->src;
        auto found = index.emplace(std::make_pair(src.id, src.file), batches.size());
        if (found.second)
            batches.emplace_back();
        auto& pendingFrames = batches[found.first->second];
        for (auto i : row.pending)
            pendingFrames.push_back({row.shot, &row.frames[i]});
    }
    for (const auto& batch : batches)
        renderSource(t, batch, job, files, trace, post);
    if (!job.chunks) {
        fs::path file = files.dir / (preview ? "strip.png" : "film.mp4");
        if (preview)
            sheet(work, t, file, job.alternatives);
        else {
            int start = work.front().shot->first + work.front().frames.front().index;
            Encoder mux(file, 0, 0, t.fps, job.audio, start, selected);
            for (const auto& row : work)
                for (const auto& f : row.frames) {
                    if (!read(f, &tmp))
                        throw runtime_error("Cached frame failed verification");
                    mux.push(tmp);
                }
            mux.close();
        }
        if (fs::file_size(file) < 64)
            throw runtime_error("Output is empty");
        publish(file, job.output);
        result["file"] = job.output.lexically_relative(job.root).u8string();
        if (result["file"].str.empty())
            result["file"] = job.output.u8string();
        result["bytes"] = U64(fs::file_size(job.output));
    }
    result["trace_ms"] = U64(std::round(trace));
    result["post_ms"] = U64(std::round(post));
    result["ms"] = U64(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - before).count());
    return result;
}

string readJson(std::istream& in) {
    string b;
    char c;
    while (in.get(c)) {
        if (b.size() >= 1048576)
            throw runtime_error("JSON exceeds 1 MiB");
        b += c;
    }
    if (in.bad())
        throw runtime_error("Cannot read the project");
    return b;
}

namespace {
constexpr char help[] =
    R"(forge plan|scout|preview|film MOVIE.json [--draft] [--only ID] [--range A:B] [--max-samples N] [--out FILE]
  plan      Estimate new work, no GL. Ranges count from zero, end excluded.
  scout     CPU check for near foreground geometry. No rendering.
  preview   Inspect up to five frames per shot in one numbered PNG.
  film      Render missing frames and join the MP4. FFmpeg with libx264 required.
  Use - for stdin. Example of a two-second shot
  {"scene":"meridian","orbit":[0,80],"zoom":[1,1.3],"light":{"to":0.2,"last":12}}
  Or {"fps":60,"size":[1920,1080],"shots":[{"id":"dial","seconds":2},{"scene":"eclipse"}]}
  Shot fields: id scene seconds|frames start speed ease orbit zoom roll focus lamp light ev track at trim reverse
  Tracks: number, [from,to] or {"from":1,"to":2,"last":12,"ease":"in"}
  Quality: --draft, --cuda ABSOLUTE_OIDN_LIBRARY. Film: --cache-only, --audio FILE.
  Optional controls: fps size spp shutter exposure. Use plan with identical render settings.
)";
U64 natural(const string& s, U64 maximum) {
    U64 n = 0;
    if (s.empty())
        throw runtime_error("Expected an unsigned integer");
    for (auto c : s) {
        if (c < '0' || c > '9' || n > (maximum - (c - '0')) / 10)
            throw runtime_error("Expected a non-negative integer within range");
        n = n * 10 + c - '0';
    }
    return n;
}
} // namespace
int command(const std::vector<string>& args) {
    try {
        if (args[1] == "mcp" || args[1] == "agent") {
            if (args.size() == 3 && args[2] == "--schema") {
                std::cout << agentSchema().dump() << '\n';
                return 0;
            }
            Job config;
            config.mode = args[1];
            config.root = fs::current_path();
            config.budget = 2000000;
            for (size_t j = 2; j < args.size(); ++j) {
                if (args[j] == "--help") {
                    std::cout
                        << "forge agent|mcp [--root PROJECT] [--max-samples N] [--audio FILE] [--cuda "
                           "ABSOLUTE_OIDN_LIBRARY]\n"
                           "Use --schema for the JSON contract. Default budget 2000000 primary samples.\n"
                           "agent reads JSON lines, mcp serves one tool forge_film over stdio.\n"
                           R"({"project":{"scene":"meridian","seconds":2}})"
                        << '\n'
                        << R"({"action":"preview","edit":{"light":{"to":0.2,"last":12}}})" << '\n';
                    return 0;
                }
                auto opt = args[j];
                if (++j >= args.size())
                    throw runtime_error("Missing value for " + opt);
                if (opt == "--root")
                    config.root = fs::canonical(fs::u8path(args[j]));
                else if (opt == "--max-samples")
                    config.budget = natural(args[j], UINT64_MAX);
                else if (opt == "--audio")
                    config.audio = fs::u8path(args[j]);
                else if (opt == "--cuda")
                    config.oidn = fs::u8path(args[j]);
                else
                    throw runtime_error("Unknown server option " + opt);
            }
            if (!fs::is_directory(config.root))
                throw runtime_error("Choose a project directory");
            return stdioServer(config);
        }
        if (args.size() == 2 || args[2] == "--help") {
            std::cout << help;
            return 0;
        }
        if (args[2] == "--example") {
            std::cout
                << R"({"scene":"meridian","seconds":2,"orbit":[0,80],"zoom":[1,1.3],"light":{"to":0.2,"last":12}})"
                << '\n';
            return 0;
        }
        Job job;
        job.mode = args[1];
        job.root = fs::current_path();
        string doc;
        if (args[2] == "-")
            doc = readJson(std::cin);
        else if (!args[2].empty() && args[2].front() == '{')
            doc = args[2];
        else {
            auto path = fs::absolute(fs::u8path(args[2]));
            if (!fs::is_regular_file(path))
                throw runtime_error("Missing film JSON. Try forge film --example");
            job.root = path.parent_path();
            std::ifstream input(path, std::ios::binary);
            doc = readJson(input);
        }
        std::set<string> given;
        for (size_t i = 3; i < args.size(); ++i) {
            const string& flag = args[i];
            auto next = [&]() {
                if (++i == args.size() || args[i].empty())
                    throw runtime_error("Missing value for " + flag);
                return args[i];
            };
            if (!given.insert(flag).second)
                throw runtime_error("Duplicate option " + flag);
            if (flag == "--draft")
                job.draft = true;
            else if (flag == "--out")
                job.output = fs::absolute(fs::u8path(next()));
            else if (flag == "--only")
                job.only = next();
            else if (flag == "--audio")
                job.audio = fs::u8path(next());
            else if (flag == "--cuda")
                job.oidn = fs::u8path(next());
            else if (flag == "--cache-only")
                job.chunks = true;
            else if (flag == "--max-samples") {
                job.bounded = true;
                job.budget = natural(next(), UINT64_MAX);
            } else if (flag == "--range") {
                auto token = next();
                auto pos = token.find(':');
                if (pos == string::npos)
                    throw runtime_error("Use --range begin:end");
                job.begin = int(natural(token.substr(0, pos), 216000));
                job.end = int(natural(token.substr(pos + 1), 216000));
            } else
                throw runtime_error("Unknown flag " + flag);
        }
        if (job.chunks && (!job.output.empty() || !job.audio.empty()))
            throw runtime_error("--cache-only excludes --out and --audio");
        auto result = execute(Json::parse(doc), job);
        std::cout << result.dump() << '\n';
        return result.at("ok").str == "true" ? 0 : 2;
    } catch (const std::exception& e) {
        Json out = Json::object();
        out["ok"] = false;
        out["error"] = e.what();
        std::cout << out.dump() << '\n';
        return 1;
    }
}
} // namespace forge::film
