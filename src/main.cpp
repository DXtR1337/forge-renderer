#include "renderer.hpp"
#include "video_pipe.hpp"
#include <csignal>
#include <memory>
#include "negative.hpp"
#include "gl.hpp"
#include "image.hpp"
#include "print.hpp"
#include "gltf.hpp"
#include "film.hpp"
#include "glb.hpp"
#include "ink.hpp"
#include "record.hpp"
#include <charconv>
#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>
#include <iomanip>
#include <set>
#include <limits>
#ifdef _WIN32
#include <io.h>
#include <fcntl.h>
#endif

namespace forge {
namespace fs = std::filesystem;
using std::runtime_error;
using std::string;
namespace {
const char* usage = R"(Forge 0.2.0   |   C++ / OpenGL cinematic renderer

  forge agent|mcp [--root DIR] [--max-samples N]
  forge film --example
  forge plan|scout|preview|film MOVIE.json [--draft] [--max-samples N]
  forge info
  forge check [--shaders DIR]
  forge render [--scene keeper|kite|chronometer|meridian|eclipse | --gltf FILE | --obj FILE | --input FILE]
               [options]
  forge render --record SHOT.json [--path ink] [options]
  forge export --input STAGE.png --out motion.glb
  forge export [--scene keeper|kite|chronometer|meridian|eclipse | --gltf FILE | --obj FILE | --input FILE]
               --out FILE [options]

Scene and motion
  --width N --height N    Pixel dimensions (default 960 by 540)
  --spp N                  Paths per pixel, 1..4096 (default 16, film and hybrid: phases, at least 5)
  --shutter N              Temporal phases, odd 1..15, at most spp (default 1)
  --exposure N             Fraction of one frame, 0..1 (default 0.5)
  --frames N --start N     Frame count and first frame index (default 1 and 0)
  --fps N                  Time base of procedural animation (default 24)
  --gltf FILE              Read a .glb or .gltf scene with its animation, also from Blender (docs/gltf.md)
  --camera NAME            Look through this camera of the glTF file (default the first one)
  --clip NAME              Play this animation of the glTF file alone (default all of them together)
  --up y|z                 Input OBJ up axis (default y)
  --input FILE             Read a .forge stream or one Stage PNG with an embedded scene
  --record FILE            Read one shot of a recorded, drawn scene (docs/record.md), 24 frames a second
  --record - --home DIR    Read pieces of such shots from stdin. DIR holds the paintings they share
  --track h|v              Its wide or its upright camera (default h, v for an upright picture)
  --partial                Draw what is known and list what is not, instead of stopping
  --unknown                Draw nothing. List what --record - asks for and Forge does not know
  --lean                   With --record -: prepare fewer frames ahead, in about half the memory
  --orbit DEGREES          Rotate each camera about its focus point, Z up
  --distance RATIO         Multiply the camera distance to its focus point, 0.01..100
  --ev N                   Make the picture brighter by N stops, or darker, -16..16 (not for path ink)
  --effect none|horizon|embers|jet  Volume or lens effect for a scene stream

Rendering
  --path reference|packed|tiles|hybrid    Hybrid uses raster visibility and cached diffuse light
  --path film              Raster motion, exposure-local reuse and the film look below
  --path ink               Outlines and flat tones, drawn like an animated film (docs/ink.md)
  --path hybrid-a          Cached diffuse light and shadow maps
  --path hybrid-b          As above with selective reflections and refraction
  --path hybrid            Selective glossy transport and traced soft shadows
  --path probe             Control with primary and shadow rays and cached diffuse light
  --tile 2|4|8             Primary-ray tile edge, for tiles only (default 4)
  --batch N|auto           Samples per compute dispatch, 1..16 or bounded auto (default 1)
  --upload driver|ring     Dynamic buffers or persistent slots (default driver, ring for film)
  --flush phase            Flush once per phase instead of after every strip
  --builder auto|scalar|avx2 Choose the CPU tree builder (default auto)
  --refit                  Refit the moving BVH within each frame (render only, always on for film)
  --motion-window N        Hybrid only. Refit across frames with guarded keys every N (2..64)
  --pose-ahead             Hybrid only. Prepare the next central pose during post
  --pipe-nv12              Send centred limited BT.709 NV12 via --out - instead of RGBA
  --pipe-p010              The same in ten bits, without an 8-bit stage in between
  --static-hub             Build Meridian's stationary hub once (render only)
  --local-stack            Profile the older per-call BVH stack in packed modes
  --rows N                 Dispatch height, multiple of 8 or 0 for automatic
  --filter guided|off|oidn|cuda|shared   Denoising (shared uses NVIDIA OpenGL/CUDA interop)
  --oidn-lib FILE          Absolute path to a trusted OIDN 2 library
  --sequence               Stratify the first material choice
  --no-detail              Disable optional wet surface and textile detail
  --quick-edges            Skip the slower edge retest (may miss seams)
  --shaders DIR            Override the built-in shader set
  --audit                  Also read back and validate HDR signal on CPU

Film look, for --path film (docs/film-look.md describes each one)
  --look film|classic      The film chain or the plain one of the path tracer (default film)
  --film KEY=N[,KEY=N]     Set single controls, 0 turns one off. Keys and defaults:
                           ao 1, contact 1, air .25, haze .36, anisotropy .45, reach 40,
                           skin 1, cream 1, cat 1, core 1, smear 1, print 1, halation 1,
                           flare 1, grain 1, mist .5, vignette 1, aberration 1
  --strict-reuse           Compare lamps exactly inside an exposure, no flicker tolerance

Drawing, for --path ink (docs/ink.md)
  --ink KEY=N[,KEY=N]      Set single controls. 1 is the default, 0 turns one off. Keys:
                           line, boil, tone, patch, gap, rim, shadow, mist, bloom, grain, vignette
                           and hold (default 2), the number of frames that share one drawing
  --ink-style FILE         Colours, tone edges and stroke weights per material, in JSON

Output
  --out FILE               PNG or raw .rgba, '-' for packed RGBA8 stdout
  --pfm FILE               Scene-linear RGB before denoising and the film curve
  --sums FILE              Raw RGBA32F sums for regression tests
  --negative FILE          Four RGB32F layers per phase in a .fneg file
  --light-a HEX            Lamp group A bitmask, low bit = first lamp (default 31)
  --light-b HEX            Lamp group B bitmask (default complement of A)
  --stats FILE             Per-frame CSV timings
  --stats-json FILE        JSON timings, pose bytes and dispatch counters
  --count-rays             Add shader counters to JSON (diagnostic, affects timing)
  --discard                Render and read back pixels without saving an image
  --force                  Allow overwriting existing output files

The default image is forge.png. A sequence appends -000000 before the extension.
Use --input - to stream binary scene records from stdin. Diagnostics go to stderr.
)";
int integer(const string& s, int lo, int hi, const string& name) {
    int n = 0;
    auto parsed = std::from_chars(s.data(), s.data() + s.size(), n);
    if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size() || n < lo || n > hi)
        throw runtime_error("Expected " + name + " in [" + std::to_string(lo) + ", " + std::to_string(hi) +
                            "]");
    return n;
}
u32 maskBits(const string& s) {
    u32 value = 0;
    auto parsed = std::from_chars(s.data(), s.data() + s.size(), value, 16);
    if (s.empty() || s.size() > 8 || parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size())
        throw runtime_error("Use one to eight hexadecimal digits for a lamp mask");
    return value;
}
struct Command {
    Options o;
    string action, scene = "meridian", filter = "guided", mode = "packed", up = "y", effect;
    fs::path out, input, obj, gltf, pfm, stats, sums, json, negative, inkStyle, record, home;
    string track, clip, camera;
    std::set<string> given;
    float orbit = 0, distance = 1, ev = 0;
    bool discard = false, force = false, sceneFlag = false, staticHub = false, partial = false, lean = false,
         unknown = false;
};
Command parse(const std::vector<string>& args) {
    Command c;
    c.action = args.at(1);
    if (c.action != "render" && c.action != "export" && c.action != "check" && c.action != "info")
        throw runtime_error("Unknown command. Run forge --help");
    auto& o = c.o;
    o.consumeAssets = true;
    auto& seen = c.given;
    for (size_t i = 2; i < args.size(); ++i) {
        string key = args[i];
        if (!seen.insert(key).second)
            throw runtime_error("Duplicate option " + key);
        auto value = [&]() -> const string& {
            if (++i == args.size() || args[i].empty() || args[i].rfind("--", 0) == 0)
                throw runtime_error("Missing value for " + key);
            return args[i];
        };
        auto number = [&](int a, int b) { return integer(value(), a, b, key); };
        if (key == "--shaders" && c.action != "info")
            o.shaders = fs::u8path(value());
        else if (c.action == "info" || c.action == "check")
            throw runtime_error("Unexpected option " + key);
        else if (key == "--scene") {
            c.scene = value();
            c.sceneFlag = true;
        } else if (key == "--obj")
            c.obj = fs::u8path(value());
        else if (key == "--gltf")
            c.gltf = fs::u8path(value());
        else if (key == "--camera")
            c.camera = value();
        else if (key == "--clip")
            c.clip = value();
        else if (key == "--up")
            c.up = value();
        else if (key == "--shutter")
            o.shutter = number(1, 15);
        else if (key == "--frames")
            o.frames = number(1, 1000000);
        else if (key == "--start")
            o.start = number(0, 1000000000);
        else if (key == "--fps")
            o.fps = number(1, 1000);
        else if (key == "--exposure") {
            string s = value();
            std::istringstream input(s);
            if (!(input >> o.exposureTime) || !input.eof() || !std::isfinite(o.exposureTime) ||
                o.exposureTime < 0 || o.exposureTime > 1)
                throw runtime_error("Expected --exposure in [0, 1]");
        } else if (key == "--out")
            c.out = fs::u8path(value());
        else if (key == "--force")
            c.force = true;
        else if (key == "--input")
            c.input = fs::u8path(value());
        else if (key == "--orbit" || key == "--distance" || key == "--ev") {
            std::istringstream token(value());
            float x = 0;
            if (!(token >> x) || !token.eof() || !std::isfinite(x))
                throw runtime_error("Expected a finite camera adjustment");
            if (key == "--orbit") {
                if (std::abs(x) > 3600)
                    throw runtime_error("Expected --orbit between -3600 and 3600");
                c.orbit = x;
            } else if (key == "--ev") {
                if (std::abs(x) > 16)
                    throw runtime_error("Expected --ev between -16 and 16");
                c.ev = x;
            } else {
                if (x < .01f || x > 100)
                    throw runtime_error("Expected --distance between 0.01 and 100");
                c.distance = x;
            }
        } else if (c.action == "export")
            throw runtime_error("Unexpected export option " + key);
        else if (key == "--record")
            c.record = fs::u8path(value());
        else if (key == "--home")
            c.home = fs::u8path(value());
        else if (key == "--track")
            c.track = value();
        else if (key == "--partial")
            c.partial = true;
        else if (key == "--unknown")
            c.unknown = true;
        else if (key == "--lean")
            c.lean = true;
        else if (key == "--width")
            o.width = number(1, 16384);
        else if (key == "--height")
            o.height = number(1, 16384);
        else if (key == "--spp")
            o.spp = number(1, 4096);
        else if (key == "--batch") {
            const string& batch = value();
            o.autoBatch = batch == "auto";
            if (!o.autoBatch)
                o.batch = integer(batch, 1, 16, key);
        } else if (key == "--upload") {
            const string& upload = value();
            if (upload != "driver" && upload != "ring")
                throw runtime_error("Expected --upload driver or ring");
            o.ring = upload == "ring";
        } else if (key == "--builder") {
            const string& builder = value();
            if (builder != "auto" && builder != "scalar" && builder != "avx2")
                throw runtime_error("Expected --builder auto, scalar or avx2");
            o.builder = chooseBuilder(builder == "scalar" ? Builder::Scalar
                                      : builder == "avx2" ? Builder::Avx2
                                                          : Builder::Auto);
        } else if (key == "--flush") {
            if (value() != "phase")
                throw runtime_error("Expected --flush phase");
            o.phaseFlush = true;
        } else if (key == "--rows")
            o.rows = number(0, 16384);
        else if (key == "--tile")
            o.tile = number(2, 8);
        else if (key == "--effect")
            c.effect = value();
        else if (key == "--oidn-lib")
            o.oidn = fs::u8path(value());
        else if (key == "--filter")
            c.filter = value();
        else if (key == "--path")
            c.mode = value();
        else if (key == "--pfm")
            c.pfm = fs::u8path(value());
        else if (key == "--sums")
            c.sums = fs::u8path(value());
        else if (key == "--negative")
            c.negative = fs::u8path(value());
        else if (key == "--light-a")
            o.groupA = maskBits(value());
        else if (key == "--light-b")
            o.groupB = maskBits(value());
        else if (key == "--stats")
            c.stats = fs::u8path(value());
        else if (key == "--stats-json")
            c.json = fs::u8path(value());
        else if (key == "--refit")
            o.refit = true;
        else if (key == "--motion-window") {
            o.motionWindow = number(2, 64);
            o.refit = true;
        } else if (key == "--pose-ahead")
            o.poseAhead = true;
        else if (key == "--pipe-nv12")
            o.nv12 = true;
        else if (key == "--pipe-p010")
            o.p010 = true;
        else if (key == "--static-hub")
            c.staticHub = true;
        else if (key == "--discard")
            c.discard = true;
        else if (key == "--sequence")
            o.sequence = true;
        else if (key == "--quick-edges")
            o.quickEdges = true;
        else if (key == "--no-detail")
            o.detail = false;
        else if (key == "--local-stack")
            o.localStack = true;
        else if (key == "--count-rays")
            o.countRays = true;
        else if (key == "--strict-reuse")
            o.strictReuse = true;
        else if (key == "--look") {
            const string v = value();
            if (v != "film" && v != "classic")
                throw runtime_error("Expected --look film or classic");
            o.classic = v == "classic";
        } else if (key == "--film")
            parseLook(value(), o.look);
        else if (key == "--ink")
            parseInk(value(), o.ink);
        else if (key == "--ink-style")
            c.inkStyle = fs::u8path(value());
        else if (key == "--audit")
            o.audit = true;
        else
            throw runtime_error("Unknown option " + key);
    }
    if (!seen.count("--light-b"))
        o.groupB = ~o.groupA;
    if (c.negative.empty() && (seen.count("--light-a") || seen.count("--light-b")))
        throw runtime_error("Lamp masks require --negative");
    if (o.groupA & o.groupB)
        throw runtime_error("Lamp masks overlap");
    if (c.staticHub && (c.action != "render" || c.scene != "meridian" || !c.input.empty() || !c.obj.empty() ||
                        !c.gltf.empty()))
        throw runtime_error("--static-hub requires rendering the built-in Meridian scene");
    o.profileSteps = !c.json.empty();
    if (o.countRays && c.json.empty())
        throw runtime_error("--count-rays requires --stats-json");
    if (o.refit && c.action != "render")
        throw runtime_error("--refit requires render");
    const bool video = o.nv12 || o.p010;
    if ((o.poseAhead || video) && c.action != "render")
        throw runtime_error("Video options require render");
    if (o.nv12 && o.p010)
        throw runtime_error("Choose --pipe-nv12 or --pipe-p010");
    if (video && (c.out != "-" || !c.negative.empty() || !c.pfm.empty() || !c.sums.empty() || o.audit ||
                  o.width % 4 || o.height % 2))
        throw runtime_error(
            "Piped video requires --out -, width divisible by 4, even height and no extra image outputs");
    if (o.poseAhead && c.input == "-")
        throw runtime_error("--pose-ahead needs an independent file or built-in scene");
    if (c.action == "check" || c.action == "info")
        return c;
    if (int(!c.input.empty()) + int(!c.obj.empty()) + int(!c.gltf.empty()) + int(!c.record.empty()) +
            int(c.sceneFlag) >
        1)
        throw runtime_error("Choose only one scene source");
    if (c.scene != "meridian" && c.scene != "eclipse" && c.scene != "chronometer" && c.scene != "keeper" &&
        c.scene != "kite")
        throw runtime_error("Unknown scene " + c.scene);
    if (c.record.empty()) {
        for (auto key : {"--track", "--partial", "--home", "--lean", "--unknown"})
            if (seen.count(key))
                throw runtime_error(string(key) + " requires --record");
    } else {
        if (seen.count("--fps"))
            throw runtime_error("A recorded shot has 24 frames a second");
        if (c.track.empty())
            c.track = o.height > o.width ? "v" : "h";
        if (c.staticHub)
            throw runtime_error("Choose only one scene source");
        if ((c.record == "-") != !c.home.empty())
            throw runtime_error("--record - and --home belong together");
        if (c.unknown && c.record != "-")
            throw runtime_error("--unknown reads --record -");
        if (c.record == "-" && (o.start != 0 || c.orbit || c.distance != 1))
            throw runtime_error("A stream of records is drawn from its first frame, by its own camera");
    }
    if (c.up != "y" && c.up != "z")
        throw runtime_error("Expected y or z for --up");
    if (c.obj.empty() && seen.count("--up"))
        throw runtime_error("--up requires --obj");
    for (auto key : {"--camera", "--clip"})
        if (c.gltf.empty() && seen.count(key))
            throw runtime_error(string(key) + " requires --gltf");
    if (o.rows % 8 != 0)
        throw runtime_error("--rows must be a multiple of eight");
    if (o.tile != 2 && o.tile != 4 && o.tile != 8)
        throw runtime_error("Choose --tile 2, 4 or 8");
    if (o.width * o.height > 33554432)
        throw runtime_error("Maximum frame size is 33554432 pixels");
    if (c.mode == "film" || c.mode == "hybrid" || c.mode == "hybrid-a" || c.mode == "hybrid-b" ||
        c.mode == "probe") {
        o.path = c.mode == "film"       ? Path::Film
                 : c.mode == "probe"    ? Path::Probe
                 : c.mode == "hybrid-a" ? Path::Mapped
                 : c.mode == "hybrid-b" ? Path::Gloss
                                        : Path::Hybrid;
        if (!seen.count("--spp"))
            o.spp = std::max(5, o.shutter);
        if (!c.negative.empty())
            throw runtime_error("--negative requires path tracing, use --path packed");
    }
    // Shutter streaks follow each triangle from phase to phase. That takes the
    // earlier mesh still in the ring and the same order of triangles in both.
    if (o.path == Path::Film && !seen.count("--upload"))
        o.ring = true;
    if (o.path == Path::Film && c.action == "render")
        o.refit = true;
    for (auto key : {"--look", "--film", "--strict-reuse"})
        if (o.path != Path::Film && seen.count(key))
            throw runtime_error(string(key) + " requires --path film");
    if (c.mode == "ink") {
        o.path = Path::Ink;
        for (auto key : {"--spp",        "--shutter",     "--exposure",   "--filter",   "--sequence",
                         "--no-detail",  "--quick-edges", "--refit",      "--batch",    "--rows",
                         "--upload",     "--builder",     "--flush",      "--effect",   "--pfm",
                         "--sums",       "--audit",       "--count-rays", "--negative", "--motion-window",
                         "--pose-ahead", "--local-stack", "--ev"})
            if (seen.count(key))
                throw runtime_error(string(key) + " has no meaning with --path ink");
        o.spp = 1; // what the reports say
        c.filter = "off";
    } else
        for (auto key : {"--ink", "--ink-style"})
            if (seen.count(key))
                throw runtime_error(string(key) + " requires --path ink");
    if (o.shutter % 2 == 0 || o.shutter > o.spp)
        throw runtime_error("Use an odd shutter count no greater than spp");
    if ((o.motionWindow || o.poseAhead) && !isRaster(o.path))
        throw runtime_error("Motion window and pose prefetch require a hybrid path");
    if (c.mode == "reference")
        o.path = Path::Reference;
    else if (c.mode == "tiles")
        o.path = Path::Tiles;
    else if (c.mode != "packed" && !isRaster(o.path) && o.path != Path::Probe && o.path != Path::Ink)
        throw runtime_error("Unknown path " + c.mode);
    if (o.localStack && o.path == Path::Reference)
        throw runtime_error("The reference path already uses a local stack");
    if (o.path != Path::Tiles && seen.count("--tile"))
        throw runtime_error("--tile requires --path tiles");
    if (c.filter == "off")
        o.denoise = Denoise::Off;
    else if (c.filter == "oidn")
        o.denoise = Denoise::OidnCpu;
    else if (c.filter == "cuda")
        o.denoise = Denoise::OidnCuda;
    else if (c.filter == "shared")
        o.denoise = Denoise::OidnShared;
    else if (c.filter != "guided")
        throw runtime_error("Unknown filter " + c.filter);
    bool oidn = c.filter == "oidn" || c.filter == "cuda" || c.filter == "shared";
    if (oidn && (!o.oidn.is_absolute() || !fs::is_regular_file(o.oidn)))
        throw runtime_error("Provide --oidn-lib with an absolute path to the OIDN 2 library");
    if (!oidn && !o.oidn.empty())
        throw runtime_error("Choose --filter oidn, cuda or shared to use OIDN");
    if (!c.effect.empty() && c.input.empty())
        throw runtime_error("--effect requires --input");
    if (c.scene == "eclipse" || c.effect == "horizon")
        o.effect = Effect::Horizon;
    else if (c.effect == "embers")
        o.effect = Effect::Embers;
    else if (c.effect == "jet")
        o.effect = Effect::Jet;
    else if (!c.effect.empty() && c.effect != "none")
        throw runtime_error("Unknown effect " + c.effect);
    if (c.action == "export") {
        if (c.out.empty())
            throw runtime_error("Set --out scene.forge, scene.glb or -");
    } else {
        if (c.discard && !c.out.empty())
            throw runtime_error("Choose --discard or --out");
        if (!c.discard && c.out.empty())
            c.out = "forge.png";
        if (!c.discard && c.out != "-" && c.out.extension() != ".png" && c.out.extension() != ".rgba")
            throw runtime_error("Use --out file.png, file.rgba or -");
        if (!c.pfm.empty() && c.pfm.extension() != ".pfm")
            throw runtime_error("Expected .pfm extension");
        if (!c.sums.empty() && c.sums.extension() != ".f32")
            throw runtime_error("Expected .f32 extension");
        if (!c.stats.empty() && c.stats.extension() != ".csv")
            throw runtime_error("Expected .csv extension");
        if (!c.negative.empty() && c.negative.extension() != ".fneg")
            throw runtime_error("Expected .fneg extension");
        if (!c.negative.empty() && (o.effect == Effect::Embers || o.effect == Effect::Jet))
            throw runtime_error("--negative does not support jet or embers");
        if (!c.negative.empty() && o.shutter > 9)
            throw runtime_error("--negative takes at most nine shutter phases");
        if (!c.json.empty() && c.json.extension() != ".json")
            throw runtime_error("Expected .json extension");
    }
    return c;
}
void checkDestination(const fs::path& path, const Command& c) {
    if (path == "-" || path.empty())
        return;
    if (fs::exists(path)) {
        if (!fs::is_regular_file(path) || !c.force)
            throw runtime_error("Refusing to overwrite " + path.u8string() +
                                " (use --force for existing files)");
        for (auto& input : {c.obj, c.gltf, c.input, c.o.oidn, c.inkStyle, c.record})
            if (!input.empty() && input != "-" && fs::equivalent(path, input))
                throw runtime_error("Output is also an input");
    }
    if (path.has_parent_path() && !fs::is_directory(path.parent_path()))
        throw runtime_error("Missing directory " + path.parent_path().u8string());
}
template <class F> void save(const fs::path& path, F write) {
    if (path.empty())
        return;
    if (path == "-") {
        write(std::cout);
        std::cout.flush();
        if (!std::cout)
            throw runtime_error("Output stream closed");
        return;
    }
    std::ofstream file(path, std::ios::binary);
    if (!file)
        throw runtime_error("Cannot open " + path.u8string());
    write(file);
    file.close();
    if (!file)
        throw runtime_error("Write failed for " + path.u8string());
}
// The only driver-controlled strings in the report are the device and GL version.
// Keep the document valid even when a driver supplies quotes or non-ASCII bytes.
string jsonText(const string& s) {
    std::ostringstream q;
    q << '"';
    for (unsigned char ch : s) {
        if (ch == '"' || ch == '\\')
            q << '\\' << char(ch);
        else if (ch >= 32 && ch < 127)
            q << char(ch);
        else
            q << "\\u00" << std::hex << std::setfill('0') << std::setw(2) << int(ch);
    }
    q << '"';
    return q.str();
}
class Report {
    std::ofstream out;
    int count = 0;
    bool closed = false;
    VideoPipe::Stats delivered{};
    void finish(bool complete) {
        if (!out.is_open() || closed)
            return;
        out << "\n]";
        if (delivered.frames)
            out << ",\"video_bytes\":" << delivered.bytes << ",\"video_frames\":" << delivered.frames
                << ",\"video_write_ms\":" << delivered.writeMs;
        out << ",\"written\":" << count << ",\"complete\":" << (complete ? "true" : "false") << "}\n";
        closed = true;
        out.close();
    }

  public:
    explicit Report(const Command& c) {
        if (c.json.empty())
            return;
        out.open(c.json);
        if (!out)
            throw runtime_error("Cannot open JSON report");
        const auto& o = c.o;
        out << std::fixed << std::setprecision(6) << "{\"format\":1,\"width\":" << o.width
            << ",\"height\":" << o.height << ",\"spp\":" << o.spp << ",\"shutter\":" << o.shutter
            << ",\"start\":" << o.start << ",\"requested\":" << o.frames << ",\"path\":" << jsonText(c.mode)
            << ",\"tile\":" << (o.path == Path::Tiles ? o.tile : 0) << ",\"filter\":" << jsonText(c.filter)
            << ",\"upload\":\"" << (o.ring ? "ring" : "driver") << "\",\"flush\":\""
            << (o.phaseFlush ? "phase" : "default") << "\",\"refit\":" << (o.refit ? "true" : "false")
            << ",\"builder\":" << jsonText(chooseBuilder(o.builder) == Builder::Avx2 ? "avx2" : "scalar")
            << ",\"negative\":" << (o.capture ? "true" : "false")
            << ",\"instrumented\":" << (o.countRays ? "true" : "false")
            << ",\"static_hub\":" << (c.staticHub ? "true" : "false");
        if (o.motionWindow || o.poseAhead || o.nv12 || o.p010)
            out << ",\"motion_window\":" << o.motionWindow
                << ",\"pose_ahead\":" << (o.poseAhead ? "true" : "false")
                << ",\"pipe_nv12\":" << (o.nv12 ? "true" : "false")
                << ",\"pipe_p010\":" << (o.p010 ? "true" : "false");
        out << ",\"frames\":[";
    }
    void pipeSummary(VideoPipe::Stats v) { delivered = v; }
    void frame(const Result& r, double writeMs) {
        if (!out.is_open())
            return;
        out << (count ? ",\n" : "\n") << "{\"frame\":" << r.index << ",\"renderer\":" << jsonText(r.renderer)
            << ",\"driver\":" << jsonText(r.driver) << ",\"batch\":" << r.batch << ",\"rows\":" << r.rows
            << ",\"dispatches\":" << r.launches << ",\"flushes\":" << r.flushes << ",\"refits\":" << r.refits
            << ",\"pose_triangles\":" << r.triangles << ",\"pose_nodes\":" << r.nodes
            << ",\"pose_bytes\":" << r.uploaded << ",\"buffer_bytes\":" << r.reserved
            << ",\"cpu_pose_ms\":" << r.cpuMs << ",\"cpu_build_ms\":" << r.buildMs
            << ",\"upload_ms\":" << r.uploadMs << ",\"waits\":" << r.waits
            << ",\"queue_checks\":" << r.queueChecks << ",\"queue_waits\":" << r.queueWaits
            << ",\"queue_throttle_ms\":" << r.throttleMs << ",\"fence_wait_ms\":" << r.fenceMs
            << ",\"gpu_trace_ms\":" << r.rayMs << ",\"gpu_post_ms\":" << r.postMs
            << ",\"readback_ms\":" << r.readMs << ",\"frame_ms\":" << r.elapsedMs
            << ",\"write_ms\":" << writeMs;
        if (r.downloadMs >= 0.)
            out << ",\"gpu_filter_ms\":" << r.filterMs << ",\"gpu_grade_ms\":" << r.gradeMs
                << ",\"gpu_conversion_ms\":" << r.convertMs << ",\"download_ms\":" << r.downloadMs;
        if (r.rasterPasses || r.pipeWaitMs)
            out << ",\"center_refit\":" << (r.reusing ? "true" : "false")
                << ",\"cost_rebuild\":" << (r.rejected ? "true" : "false")
                << ",\"raster_only\":" << (r.rasterOnly ? "true" : "false") << ",\"cost_ratio\":" << r.ratio
                << ",\"pose_wait_ms\":" << r.prepWaitMs << ",\"sink_wait_ms\":" << r.pipeWaitMs
                << ",\"read_bytes\":" << r.deliveryBytes;
        if (r.usedField)
            out << ",\"raster_passes\":" << r.rasterPasses << ",\"field_bakes\":" << r.bakes
                << ",\"field_paths\":" << r.probePaths << ",\"gpu_field_ms\":" << r.bakeMs;
        if (r.rasterPasses)
            out << ",\"map_faces\":" << r.mapFaces << ",\"gpu_visibility_ms\":" << r.rasterMs
                << ",\"gpu_material_ms\":" << r.surfaceMs << ",\"gpu_maps_ms\":" << r.mapMs
                << ",\"gpu_direct_ms\":" << r.directMs << ",\"gpu_diffuse_ms\":" << r.diffuseMs
                << ",\"gpu_reflection_ms\":" << r.reflectionMs << ",\"gpu_resolve_ms\":" << r.resolveMs
                << ",\"gpu_aperture_ms\":" << r.lensMs << ",\"gpu_air_ms\":" << r.airMs;
        if (r.instrumented) {
            constexpr const char* labels[] = {"primary",      "continuation", "shadow",        "occluded",
                                              "static_walks", "moving_walks", "boxes",         "triangles",
                                              "surfaces",     "lamps",        "weighted_lamps"};
            out << ",\"rays\":{\"peak_stack\":" << r.rays.stackPeak;
            for (size_t i = 0; i < r.rays.totals.size(); ++i)
                out << ",\"" << labels[i] << "\":" << r.rays.totals[i];
            out << '}';
        }
        out << '}';
        ++count;
        out.flush();
        if (!out)
            throw runtime_error("JSON report write failed");
    }
    void close() {
        finish(true);
        if (out.fail())
            throw runtime_error("Could not finalize JSON report");
    }
    ~Report() { finish(false); }
};
int run(const std::vector<string>& args) {
    if (args.size() < 2 || args[1] == "help" || args[1] == "--help" || args[1] == "-h") {
        std::cout << usage;
        return 0;
    }
    if (args[1] == "--version") {
        std::cout << "Forge 0.2.0\n";
        return 0;
    }
    if (args[1] == "mcp" || args[1] == "agent")
        return film::command(args);
    if (args[1] == "scout" || args[1] == "plan" || args[1] == "preview" || args[1] == "film")
        return film::command(args);
    Command c = parse(args);
    auto& o = c.o;
    if (c.action == "info") {
        gl::Context ctx;
        ctx.initialize();
        return 0;
    }
    if (c.action == "check") {
        checkShaders(o.shaders);
        return 0;
    }
#ifdef _WIN32
    if (c.input == "-" || c.record == "-")
        _setmode(_fileno(stdin), _O_BINARY);
    if (c.out == "-")
        _setmode(_fileno(stdout), _O_BINARY);
#endif
    World world;
    const auto ext = c.input.extension().u8string();
    const bool photo = ext.size() == 4 && ext[0] == '.' && (ext[1] | 32) == 'p' && (ext[2] | 32) == 'n' &&
                       (ext[3] | 32) == 'g';
    if (photo) {
        if (o.frames != 1)
            throw runtime_error("A Stage PNG contains one exposure");
        auto shot = readExposure(c.input);
        if (c.given.count("--shutter") && o.shutter != shot.shutter)
            throw runtime_error("Shutter count differs from the embedded scene");
        o.shutter = shot.shutter;
        if ((isRaster(o.path) || o.path == Path::Probe) && !c.given.count("--spp"))
            o.spp = std::max(o.spp, o.shutter);
        if (o.spp < o.shutter)
            throw runtime_error("Need at least one sample for each shutter phase");
        if (!c.given.count("--start"))
            o.start = shot.start;
        if (!c.given.count("--fps"))
            o.fps = shot.fps;
        if (!c.given.count("--exposure"))
            o.exposureTime = shot.duration;
        if (!c.given.count("--width") && !c.given.count("--height")) {
            o.width = shot.width;
            o.height = shot.height;
        }
        if (!c.given.count("--light-a") && !c.given.count("--light-b")) {
            o.groupA = shot.groupA;
            o.groupB = shot.groupB;
        }
        world = std::move(shot.world);
    }
    if (c.action == "export")
        checkDestination(c.out, c);
    else {
        checkDestination(c.stats, c);
        checkDestination(c.json, c);
        for (int j = 0; j < o.frames; j++) {
            for (auto& path : {c.out, c.pfm, c.sums, c.negative})
                checkDestination(framePath(path, o.start + j, o.frames), c);
        }
    }
    std::ifstream input;
    if (!c.record.empty()) {
        RecordOptions r;
        r.drawn = o.path == Path::Ink;
        r.partial = c.partial;
        r.lean = c.lean;
        r.track = c.track;
        r.aspect = float(o.width) / float(o.height);
        r.height = o.height;
        r.start = o.start;
        r.frames = o.frames;
        r.decode = film::decodePicture;
        r.notes = &std::cerr;
        if (c.unknown) {
            listUnknown(std::cin, c.home, r, std::cout);
            return 0;
        }
        world = c.record == "-" ? readRecords(std::cin, c.home, r) : readRecord(c.record, r);
    } else if (!photo && !c.input.empty()) {
        if (c.input != "-") {
            input.open(c.input, std::ios::binary);
            if (!input)
                throw runtime_error("Cannot open scene stream");
        }
        world = readStream(c.input == "-" ? std::cin : input);
    } else if (!c.obj.empty()) {
        input.open(c.obj);
        if (!input)
            throw runtime_error("Cannot open OBJ");
        world = studio(readObj(input, c.up == "y"));
    } else if (!c.gltf.empty()) {
        std::vector<string> notes;
        GltfOptions g;
        g.clip = c.clip;
        g.camera = c.camera;
        g.aspect = float(o.width) / float(o.height);
        g.decode = film::decodePicture;
        g.notes = &notes;
        world = readGltf(c.gltf, g);
        for (const auto& line : notes)
            std::cerr << "Note: " << line << ".\n";
    } else if (!photo)
        world = c.scene == "eclipse"       ? eclipse()
                : c.scene == "chronometer" ? chronometer()
                : c.scene == "keeper"      ? keeper()
                : c.scene == "kite"        ? kite()
                : c.staticHub              ? meridianStaticHub()
                                           : meridian();
    reframe(world, c.orbit, c.distance, c.ev);
    if (!c.inkStyle.empty())
        readInkStyles(c.inkStyle, world);
    o.replay = c.input.empty();
    if (c.action == "export") {
        if (c.out.extension() == ".glb") {
            std::stringstream data(std::ios::binary | std::ios::in | std::ios::out);
            bool original = photo && !c.given.count("--fps") && !c.given.count("--exposure");
            writeGlb(data, world, o, original);
            save(c.out, [&](std::ostream& out) { out << data.rdbuf(); });
            return 0;
        }
        save(c.out, [&](std::ostream& out) {
            writeWorld(out, world);
            for (int j = 0; j < o.frames; ++j)
                for (int sub = 0; sub < o.shutter; ++sub) {
                    Pose p;
                    world.animate(p, shutterTime(sub, o.shutter, o.start + j, o.exposureTime) / o.fps);
                    validateMesh(p.moving, world.materials.size());
                    writePose(out, p);
                }
        });
        return 0;
    }
    NegativeStream negative;
    if (!c.negative.empty()) {
        auto space = fs::space(fs::absolute(c.negative).parent_path());
        auto bytes = NegativeStream::size(o) * std::uint64_t(o.frames);
        if (space.available < bytes)
            throw runtime_error("Insufficient space for negative output");
        std::cerr << "Negative output " << bytes << " bytes\n";
        c.o.capture = [&](int frame, int sub, int layer, const Stage& stage, const std::vector<float>& rgb) {
            negative.push(framePath(c.negative, frame, o.frames), o, frame, sub, layer, stage, rgb);
        };
    }
    Report report(c);
    std::ofstream stats;
    if (!c.stats.empty()) {
        stats.open(c.stats);
        if (!stats)
            throw runtime_error("Cannot open metrics file");
        stats << "frame,width,height,spp,shutter,path,tile,batch,rows,filter,cpu_pose_ms,gpu_trace_ms,gpu_"
                 "post_ms,frame_ms,write_ms,stack\n";
    }
    if (o.spp % o.shutter != 0)
        std::cerr << "Note: shutter phases get unequal sample counts. For equal weights, use a multiple of "
                  << o.shutter << " spp.\n";
    if (o.path == Path::Film && c.filter != "guided" && !o.classic)
        std::cerr << "Note: with --filter " << c.filter << " the film path leaves out light below the skin"
                  << (c.filter == "off" ? ".\n" : " and blurs with the plain lens.\n");
    std::unique_ptr<VideoPipe> pipe;
    if (o.nv12 || o.p010) {
#ifdef SIGPIPE
        std::signal(SIGPIPE, SIG_IGN);
#endif
        std::cin.tie(nullptr);
        std::cerr.tie(nullptr);
        pipe = std::make_unique<VideoPipe>(o.videoBytes());
        o.videoSink = [&](std::vector<u8>& frame) { pipe->put(frame); };
    }
    render(world, o, !c.pfm.empty() || !c.sums.empty() || o.audit, [&](const Result& r) {
        auto t = std::chrono::steady_clock::now();
        if (!pipe)
            save(framePath(c.out, r.index, o.frames), [&](std::ostream& out) {
                if (c.out.extension() == ".png")
                    writePng(out, o.width, o.height, r.rgba);
                else
                    writeRgba(out, r.rgba);
            });
        save(framePath(c.pfm, r.index, o.frames),
             [&](std::ostream& out) { writePfm(out, o.width, o.height, r.accum, o.spp); });
        save(framePath(c.sums, r.index, o.frames), [&](std::ostream& out) { writeFloat(out, r.accum); });
        if (o.capture)
            negative.finish(o);
        double writeMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
        report.frame(r, writeMs);
        if (stats.is_open()) {
            stats << std::fixed << std::setprecision(6) << r.index << ',' << o.width << ',' << o.height << ','
                  << o.spp << ',' << o.shutter << ',' << c.mode << ',' << (o.path == Path::Tiles ? o.tile : 0)
                  << ',' << (o.autoBatch ? r.batch : o.batch) << ',' << o.rows << ',' << c.filter << ','
                  << r.cpuMs << ',' << r.rayMs << ',' << r.postMs << ',' << r.elapsedMs << ',' << writeMs
                  << ',' << (o.localStack || o.path == Path::Reference ? "call" : "invocation") << '\n';
            stats.flush();
            if (!stats)
                throw runtime_error("Metrics write failed");
        }
        std::cerr << std::fixed << std::setprecision(2) << "Frame " << r.index << " | GPU trace " << r.rayMs
                  << " ms | post " << r.postMs << " ms | ready " << r.elapsedMs << " ms | write " << writeMs
                  << " ms\n";
    });
    std::cerr << "Textures and buffers on the GPU: at most " << (gl::taken.most >> 20) << " MiB\n";
    if (pipe) {
        auto delivered = pipe->finish();
        if (delivered.frames != o.frames || delivered.bytes != std::uint64_t(o.frames) * o.videoBytes())
            throw runtime_error("Incomplete video output");
        report.pipeSummary(delivered);
    }
    report.close();
    return 0;
}
} // namespace
} // namespace forge
#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    try {
        std::vector<std::string> args;
        for (int j = 0; j < argc; ++j)
            args.push_back(std::filesystem::path(argv[j]).u8string());
        return forge::run(args);
    } catch (const std::exception& e) {
        std::cerr << "Forge: " << e.what() << '\n';
        return 1;
    }
}
