// SPDX-License-Identifier: MIT
#include "film.hpp"
#include "print.hpp"
#include "gltf.hpp"
#include <fstream>
#include <set>

namespace forge::film {
using std::runtime_error;

// Cache lookup only. Each packet also stores the full request and a data CRC.
U64 fingerprint(const void* ptr, size_t n, U64 state) {
    auto bytes = static_cast<const u8*>(ptr);
    for (size_t j = 0; j < n; ++j)
        state = (state ^ bytes[j]) * 1099511628211ull;
    return state;
}
string hex(U64 h) {
    std::ostringstream s;
    s << std::hex << std::setw(16) << std::setfill('0') << h;
    return s.str();
}
U64 fileId(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in)
        throw runtime_error("Cannot open input");
    std::array<char, 65536> b{};
    U64 h = fingerprint(nullptr, 0);
    do {
        in.read(b.data(), b.size());
        h = fingerprint(b.data(), size_t(in.gcount()), h);
    } while (in);
    if (!in.eof() || in.bad())
        throw runtime_error("Could not read the entire input");
    return h;
}

fs::path localAsset(const fs::path& root, const string& value) {
    if (value.empty() || value.find_first_of(":\\") != string::npos || value.find('\0') != string::npos)
        throw runtime_error("Use a relative asset path with forward slashes");
    auto name = fs::u8path(value);
    if (name.has_root_path())
        throw runtime_error("Expected a project-relative asset path");
    for (const auto& part : name)
        if (part == "..")
            throw runtime_error("Assets must stay within the project");
    auto resolved = fs::canonical(root / name);
    auto relative = resolved.lexically_relative(fs::canonical(root));
    if (relative.empty() || *relative.begin() == ".." || !fs::is_regular_file(resolved))
        throw runtime_error("Expected a file inside the project");
    return resolved;
}

float Curve::at(double frame) const {
    // A tail starts halfway between the preceding frame and the first edited one.
    // Even a single-tap shutter then shows a change on the first frame of the tail.
    double edge = first > 0 ? first - .5 : 0.;
    if (frame < edge)
        return float(from);
    if (frame >= end || from == to)
        return float(to);
    double t = (frame - edge) / (end - edge);
    if (ease == Smooth)
        t = t * t * (3 - 2 * t);
    if (ease == In)
        t *= t;
    if (ease == Out)
        t *= 2 - t;
    return float(from + (to - from) * t);
}
namespace {
Curve::Shape easing(const string& s) {
    if (s == "smooth")
        return Curve::Smooth;
    if (s == "linear")
        return Curve::Linear;
    if (s == "in")
        return Curve::In;
    if (s == "out")
        return Curve::Out;
    throw runtime_error("ease must be smooth, linear, in or out");
}

Curve curve(const Json& item, const string& key, double base, double lo, double hi, int n,
            Curve::Shape ease) {
    Curve c{base, base, 0, n - 1, ease};
    if (!item.has(key))
        return c;
    auto& x = item.at(key);
    if (x.type == Json::Number)
        c.from = c.to = x.real(key, lo, hi);
    else if (x.type == Json::List && x.list.size() == 2) {
        c.from = x.list[0].real(key, lo, hi);
        c.to = x.list[1].real(key, lo, hi);
    } else if (x.type == Json::Object) {
        x.only(key, {"from", "to", "last", "ease"});
        if (x.has("from"))
            c.from = x.at("from").real(key + ".from", lo, hi);
        c.to = x.at("to").real(key + ".to", lo, hi);
        if (x.has("ease"))
            c.ease = easing(x.get("ease", ""));
        if (x.has("last")) {
            int k = x.at("last").integer(key + ".last", 1, n);
            c.first = n - k;
        }
    } else
        throw runtime_error(key + " needs a number, [from,to] or {to,last}");
    return c;
}

// A static [x,y], a move between two points, or the same tail syntax
// as a scalar track. The coordinates refer to the displayed frame.
void placement(Shot& s, const Json& item, int duration, Curve::Shape shape) {
    Json split = Json::object();
    if (item.has("at")) {
        if (s.track == -1)
            throw runtime_error("Use at with a tracked subject");
        const auto& at = item.at("at");
        auto xy = [](const Json& value, size_t i) -> const Json& {
            if (value.type != Json::List || value.list.size() != 2)
                throw runtime_error("Use at [x,y] from the top left or a pair of points");
            value.list[i].real("at", 0, 1);
            return value.list[i];
        };
        for (size_t i = 0; i < 2; ++i) {
            auto& field = split[i ? "y" : "x"];
            if (at.type == Json::Object) {
                field = at;
                field["to"] = xy(at.at("to"), i);
                if (at.has("from"))
                    field["from"] = xy(at.at("from"), i);
            } else if (at.type == Json::List && at.list.size() == 2 && at.list[0].type == Json::List) {
                field = Json::array();
                field.list = {xy(at.list[0], i), xy(at.list[1], i)};
            } else
                field = xy(at, i);
        }
    }
    s.u = curve(split, "x", .5, 0, 1, duration, shape);
    s.v = curve(split, "y", .5, 0, 1, duration, shape);
}

string stageId(const Exposure& shot) {
    string id = "stage-";
    for (auto v : shot.sceneDigest) {
        constexpr char digits[] = "0123456789abcdef";
        id += digits[v >> 4];
        id += digits[v & 15];
    }
    return id;
}

bool isModel(const string& value) {
    const auto ext = fs::u8path(value).extension();
    return ext == ".glb" || ext == ".gltf";
}
std::shared_ptr<Source> probe(const string& value, const fs::path& root, const string& clip,
                              const string& camera) {
    auto s = std::make_shared<Source>();
    if (isModel(value)) {
        s->file = localAsset(root, value);
        s->kind = "gltf";
        s->clip = clip;
        s->camera = camera;
        U64 h = fingerprint(nullptr, 0);
        for (const auto& part : gltfFiles(s->file)) {
            const U64 one = fileId(part);
            h = fingerprint(&one, sizeof(one), h);
        }
        s->id = "gltf-" + hex(h) + "|" + Json::quote(clip) + Json::quote(camera);
        GltfOptions o;
        o.clip = clip;
        o.camera = camera;
        o.decode = [](const Bytes&) { // a plan needs no pictures
            Picture p;
            p.width = p.height = 1;
            p.rgba.assign(4, 255);
            return p;
        };
        o.notes = &s->notes;
        GltfInfo info;
        readGltf(s->file, o, &info);
        s->lights = info.lights;
        s->seconds = info.seconds;
        return s;
    }
    if (value == "meridian" || value == "chronometer" || value == "eclipse" || value == "keeper" ||
        value == "kite") {
        s->kind = s->id = value;
        s->lights = value == "kite" ? 2 : 6;
        return s;
    }
    auto ext = fs::u8path(value).extension().u8string();
    if (ext != ".png" && ext != ".obj" && ext != ".forge")
        throw runtime_error(
            "scene must be keeper, kite, meridian, chronometer, eclipse, a glTF file, a Stage PNG, OBJ or "
            ".forge");
    s->file = localAsset(root, value);
    s->kind = ext;
    if (ext == ".forge") {
        std::ifstream in(s->file, std::ios::binary);
        World w = readStream(in);
        validateMesh(w.fixed, w.materials.size());
        U64 h = fingerprint(w.materials.data(), w.materials.size() * sizeof(Material));
        for (auto& bank : w.textures) {
            U64 layers = bank.size();
            h = fingerprint(&layers, sizeof(layers), h);
            for (auto& image : bank)
                h = fingerprint(image.data(), image.size(), h);
        }
        h = fingerprint(w.fixed.vertices.data(), w.fixed.vertices.size() * sizeof(Vertex), h);
        h = fingerprint(w.fixed.faces.data(), w.fixed.faces.size() * sizeof(Face), h);
        s->id = "clip-" + hex(h);
        s->lights = 32;
        Pose p;
        while (in.peek() != std::char_traits<char>::eof()) {
            if (s->offsets.size() >= 216000)
                throw runtime_error("Clip exceeds 216000 poses");
            s->offsets.push_back(in.tellg());
            w.animate(p, 0);
            validateMesh(p.moving, w.materials.size());
            s->lights = std::min(s->lights, int(p.stage.rows[8].xyz.z));
            U64 k = fingerprint(&p.stage, sizeof(Stage));
            k = fingerprint(p.moving.vertices.data(), p.moving.vertices.size() * sizeof(Vertex), k);
            s->poses.push_back(fingerprint(p.moving.faces.data(), p.moving.faces.size() * sizeof(Face), k));
        }
        if (s->poses.empty())
            throw runtime_error("Scene stream needs at least one pose");
    } else {
        if (fs::file_size(s->file) > (ext == ".png" ? (512ull << 20) : (256ull << 20)))
            throw runtime_error("Scene exceeds the film input budget");
        if (ext == ".png") {
            auto shot = readExposure(s->file);
            // Film uses the central pose. Changing the cover or a Darkroom recipe
            // leaves the verified source geometry, camera and materials unchanged.
            s->id = stageId(shot);
            Pose p;
            shot.world.animate(p, 0);
            s->lights = int(p.stage.rows[8].xyz.z);
        } else {
            s->id = ext + "-" + hex(fileId(s->file));
            std::ifstream in(s->file);
            readObj(in);
            s->lights = 3;
        }
    }
    return s;
}
// The same controls as --ink KEY=N, as an object of numbers.
void inkLook(const Json& value, InkLook& look) {
    if (value.type != Json::Object || value.fields.empty())
        throw runtime_error("ink needs controls such as {\"line\":1.4,\"hold\":3}");
    string text;
    for (const auto& [name, number] : value.fields) {
        if (number.type != Json::Number || name.find_first_of("=,") != string::npos)
            throw runtime_error("ink needs numbers, such as {\"line\":1.4,\"hold\":3}");
        text += (text.empty() ? "" : ",") + name + "=" + number.str;
    }
    parseInk(text, look);
}
int clipIndex(const Shot& shot, double sec, int fps) {
    return shot.src->poses.size() == 1
               ? 0
               : int(std::llround(shot.start * fps + std::round(sec * fps) * shot.speed));
}
} // namespace

Timeline::Timeline(const Json& input, const Job& job) {
    if (input.type != Json::Object)
        throw runtime_error("Expected a shot object or {shots:[...]}");
    std::vector<Json> single;
    const auto* rows = &single;
    string defaultPath = "packed";
    auto verifyPath = [](const string& path) {
        if (path != "packed" && path != "hybrid" && path != "film" && path != "ink")
            throw runtime_error("Use path packed, hybrid, film or ink");
    };
    // What drawn shots start from. A shot changes only the controls it names.
    InkLook look;
    string palette;
    if (input.has("shots")) {
        input.only("film",
                   {"fps", "size", "spp", "shutter", "exposure", "path", "ink", "ink_style", "shots"});
        defaultPath = input.get("path", defaultPath);
        verifyPath(defaultPath);
        if (input.has("ink"))
            inkLook(input.at("ink"), look);
        palette = input.get("ink_style", "");
        explicitSpp = input.has("spp");
        const auto& a = input.at("shots");
        if (a.type != Json::List)
            throw runtime_error("shots must be an array");
        rows = &a.list;
        fps = input.getInt("fps", fps, 1, 120);
        spp = input.getInt("spp", spp, 1, 4096);
        shutter = input.getInt("shutter", spp >= 3 ? 3 : 1, 1, 15);
        if (shutter > spp || !(shutter & 1))
            throw runtime_error("shutter must be odd and no greater than spp");
        if (input.has("exposure"))
            exposure = input.at("exposure").real("exposure", 0, 1);
        if (input.has("size")) {
            auto& dims = input.at("size");
            if (dims.type != Json::List || dims.list.size() != 2)
                throw runtime_error("size must be [width,height]");
            width = dims.list[0].integer("width", 32, 8192);
            height = dims.list[1].integer("height", 32, 8192);
            if ((width | height) & 1 || width * height > 33554432)
                throw runtime_error("Use even dimensions up to 33554432 pixels");
        }
    } else
        single.push_back(input);
    if (rows->empty() || rows->size() > 1024)
        throw runtime_error("Provide 1 to 1024 shots");
    const float pickAspect = float(height) / float(width);
    if (job.mode == "preview" || job.draft)
        shrink(job.mode == "preview", job.nvenc ? 4 : 2); // the hardware encoder takes steps of four
    std::set<string> names;
    std::map<string, std::shared_ptr<Source>> sources;
    for (const auto& item : *rows) {
        Shot s;
        const string row = "shots[" + std::to_string(shots.size()) + "]";
        try {
            item.only(row,
                      {"id",   "scene",   "seconds", "frames", "start",     "speed", "ease",  "orbit", "zoom",
                       "roll", "light",   "lamp",    "ev",     "focus",     "fstop", "track", "macro", "at",
                       "trim", "reverse", "path",    "ink",    "ink_style", "clip",  "camera"});
            string path = item.get("path", defaultPath);
            verifyPath(path);
            s.fastFilm = path == "film";
            s.hybrid = path == "hybrid" || s.fastFilm;
            s.drawn = path == "ink";
            if (s.drawn) {
                s.ink = look;
                if (item.has("ink"))
                    inkLook(item.at("ink"), s.ink);
                if (const auto file = item.get("ink_style", palette); !file.empty()) {
                    s.palette = localAsset(job.root, file);
                    s.paletteId = hex(fileId(s.palette));
                }
                for (auto key : {"ev", "fstop"})
                    if (item.has(key))
                        throw runtime_error(string(key) + " has no meaning with path ink");
            } else if (item.has("ink") || item.has("ink_style"))
                throw runtime_error("ink and ink_style require path ink");
            s.name = item.get("id", std::to_string(shots.size() + 1));
            if (s.name.empty() || s.name.size() > 64 || !names.insert(s.name).second)
                throw runtime_error("Give each shot a unique id of 1 to 64 bytes");
            if (item.has("seconds") && item.has("frames"))
                throw runtime_error("Choose seconds or frames");
            const string value = item.get("scene", "meridian");
            const string clip = item.get("clip", ""), camera = item.get("camera", "");
            if (!isModel(value) && (item.has("clip") || item.has("camera")))
                throw runtime_error("clip and camera choose from a glTF file");
            const auto source = [&] {
                auto& known = sources[value + '\n' + clip + '\n' + camera];
                if (!known) {
                    known = probe(value, job.root, clip, camera);
                    for (const auto& line : known->notes)
                        if (std::find(notes.begin(), notes.end(), value + ": " + line) == notes.end())
                            notes.push_back(value + ": " + line);
                }
                return known;
            };
            if (item.has("start"))
                s.start = item.at("start").real("start", 0, 86400);
            if (item.has("speed"))
                s.speed = item.at("speed").real("speed", -100, 100);
            // A glTF file knows how long it is.
            int whole = 2 * fps;
            if (isModel(value) && !item.has("seconds") && !item.has("frames") && s.speed > 0)
                if (const double left = (source()->seconds - s.start) * fps / s.speed; left > .5)
                    whole = int(std::min(std::llround(left) + 1ll, 216000ll));
            s.count = item.has("seconds")
                          ? int(std::llround(item.at("seconds").real("seconds", 0, 3600) * fps))
                          : item.getInt("frames", whole, 1, 216000);
            const int duration = s.count;
            if (s.count < 1 || s.count > 216000)
                throw runtime_error("Use 1 to 216000 frames per source");
            if (item.has("trim")) {
                auto& trim = item.at("trim");
                if (trim.type != Json::List || trim.list.size() != 2)
                    throw runtime_error("Use trim [begin,end] in source frames");
                s.in = trim.list[0].integer("trim begin", 0, duration - 1);
                int end = trim.list[1].integer("trim end", s.in + 1, duration);
                s.count = end - s.in;
            }
            if (item.has("reverse")) {
                if (item.at("reverse").type != Json::Bool)
                    throw runtime_error("reverse must be boolean");
                s.reverse = item.at("reverse").str == "true";
            }
            if (frames + s.count > 216000 && !job.alternatives)
                throw runtime_error("Expected at least one frame per shot, at most 216000 in total");
            s.first = frames;
            frames += s.count;
            if (s.drawn && value == "eclipse")
                throw runtime_error(
                    "path ink cannot draw eclipse. Its black hole is a screen effect of the tracer");
            s.src = source();
            if (!s.src->poses.empty()) {
                for (int j : {s.tick(0), s.tick(s.count - 1), s.drawing(s.in)}) {
                    int p = clipIndex(s, j / double(fps), fps);
                    if (p < 0 || p >= int(s.src->poses.size()))
                        throw runtime_error("Shot extends beyond the .forge poses");
                }
            }
            if (item.has("lamp")) {
                if (!item.has("light") || !s.src->lights)
                    throw runtime_error("lamp selects a light track in a lit scene");
                s.lamp = item.at("lamp").integer("lamp", 0, s.src->lights - 1);
            }
            if (item.has("macro")) {
                if (item.has("track"))
                    throw runtime_error("Use macro or track, not both");
                pick(s, item.at("macro"), duration, pickAspect);
            }
            if (item.has("track")) {
                auto& target = item.at("track");
                if (target.type == Json::Text && target.str == "core" &&
                    (value == "meridian" || value == "chronometer"))
                    s.track = 4;
                else if (target.type == Json::Text && target.str == "core" && value == "eclipse")
                    s.track = -2;
                else if (target.type == Json::Text && target.str == "beacon" && value == "eclipse")
                    s.track = 5;
                else if (target.type == Json::Number && s.src->lights)
                    s.track = target.integer("track", 0, s.src->lights - 1);
                else if (target.type == Json::List && target.list.size() == 3) {
                    s.track = -3;
                    for (int j = 0; j < 3; ++j)
                        s.point[j] = float(target.list[j].real("track", -1.e7, 1.e7));
                } else
                    throw runtime_error("Use track core, Eclipse beacon, a light index or a 3D point");
            }
            auto shape = easing(item.get("ease", "smooth"));
            placement(s, item, duration, shape);
            s.orbit = curve(item, "orbit", 0., -3600., 3600., duration, shape);
            s.zoom = curve(item, "zoom", 1., .05, 32., duration, shape);
            s.roll = curve(item, "roll", 0., -3600., 3600., duration, shape);
            s.ev = curve(item, "ev", 0., -16., 16., duration, shape);
            s.light = curve(item, "light", 1., 0., 128., duration, shape);
            s.focus = curve(item, "focus", 1., .05, 32., duration, shape);
            // Zero means preserve the authored aperture. An explicit f-number
            // sets the physical pupil *after* applying any macro magnification.
            if (item.has("fstop"))
                s.fstop = curve(item, "fstop", 2.8, .25, 128., duration, shape);
            shots.push_back(s);
        } catch (const std::exception& e) {
            throw runtime_error(row + " " + e.what());
        }
    }
}

void Timeline::shrink(bool preview, int step) {
    int longest = preview ? 320 : 512;
    double scale = std::min(1., longest / double(std::max(width, height)));
    width = std::max(step, step * int(std::round(width * scale / step)));
    height = std::max(2, 2 * int(std::round(height * scale / 2)));
    spp = std::min(spp, preview ? 3 : 6);
    shutter = std::min(shutter, spp >= 3 && !preview ? 3 : 1);
}

Sample Shot::sample(double frame, int fps) const {
    float power = light.at(frame);
    return {start + frame * speed / fps,
            orbit.at(frame),
            zoom.at(frame),
            roll.at(frame),
            ev.at(frame),
            power,
            focus.at(frame),
            fstop.at(frame),
            power == 1.f ? -1 : lamp,
            track,
            point,
            u.at(frame),
            v.at(frame)};
}
V Sample::subject(const Stage& stage) const {
    auto& r = stage.rows;
    if (track == -3 || track == -4)
        return point;
    if (track == -2)
        return r[13].xyz;
    if (track < 0 || track >= int(r[8].xyz.z))
        throw runtime_error("Missing tracking target in this pose");
    return r[16 + track * 4].xyz;
}
void Sample::apply(Stage& stage, float heightOverWidth) const {
    auto& r = stage.rows;
    if (orbit != 0 || zoom != 1) {
        V target = r[0].xyz + r[3].xyz * r[1].w;
        for (int j = 1; j <= 3; ++j)
            r[j].xyz = rotate(r[j].xyz, {0, 0, 1}, orbit * pi / 180.f);
        r[1].w /= zoom;
        r[0].xyz = target - r[3].xyz * r[1].w;
    }
    if (track != -1) {
        auto aim = subject(stage);
        auto forward = unit(aim - r[0].xyz);
        // Keep the source camera roll while tracking in world space, even at a pole.
        V right = cross(forward, r[2].xyz);
        if (square(right) < 1e-8f)
            right = r[1].xyz - forward * dot(r[1].xyz, forward);
        r[1].xyz = unit(right);
        r[2].xyz = unit(cross(r[1].xyz, forward));
        r[3].xyz = forward;
        r[1].w = length(aim - r[0].xyz);
    }
    if (roll != 0)
        for (int j = 1; j <= 2; ++j)
            r[j].xyz = rotate(r[j].xyz, r[3].xyz, roll * pi / 180.f);
    // After roll, rotate the requested sensor ray onto the subject. Scaling
    // the forward vector by focal length avoids huge slopes on wide lenses.
    // The thin lens needs the axial depth, not the slant range.
    if (u != .5f || v != .5f) {
        V forward = r[3].xyz;
        V offset = r[1].xyz * (36.f * (u - .5f)) + r[2].xyz * (36.f * (.5f - v) * heightOverWidth);
        float radius = length(offset);
        if (radius > 1.e-10f) {
            V axis = unit(cross(offset, forward));
            float angle = std::atan2(radius, r[0].w);
            for (int j = 1; j <= 3; ++j)
                r[j].xyz = rotate(r[j].xyz, axis, angle);
            r[1].w = dot(subject(stage) - r[0].xyz, r[3].xyz);
        }
    }
    r[1].w *= focus;
    if (fstop > 0)
        r[2].w = r[0].w * .0005f / fstop;
    r[7].xyz.z *= std::exp2(ev);
    for (int j = 0; j < int(r[8].xyz.z); ++j)
        if (lamp == -1 || lamp == j)
            r[17 + 4 * j].w *= light;
    validateStage(stage);
}

// A new playback order or a renamed shot leaves the local sampling clock intact.
// Include evaluated controls at *every* shutter tap, including sub-frame changes.
string Timeline::key(const Shot& shot, int frame, const string& profile) const {
    string b = profile +
               (shot.hybrid ? (shot.fastFilm ? "|film-" : "|hybrid-") + std::to_string(samples(shot)) : "") +
               "|" + shot.src->id + "|";
    auto add = [&](const auto& v) { b.append(reinterpret_cast<const char*>(&v), sizeof(v)); };
    frame = shot.tick(frame);
    if (shot.drawn) {
        b += "ink-" + shot.paletteId + "|";
        add(shot.ink);
        const int held = shot.drawing(frame);
        if (shot.src->poses.empty())
            add(shot.sample(held, fps).time);
        else
            add(shot.src->poses.at(clipIndex(shot, held / double(fps), fps)));
    }
    if (shot.track == -4) {
        add(shot.pin.magnification);
        add(shot.pin.moving);
        if (shot.pin.moving) {
            add(shot.pin.index);
            add(shot.pin.face);
            add(shot.pin.u);
            add(shot.pin.v);
        } else
            add(shot.point);
    }
    add(frame);
    if (!shot.src->poses.empty())
        add(shot.src->poses.at(clipIndex(shot, frame / double(fps), fps)));
    const int taps = shot.drawn ? 1 : shutter; // a drawing has no motion blur
    for (int j = 0; j < taps; ++j) {
        auto s = shot.sample(shutterTime(j, taps, frame, exposure), fps);
        if (shot.src->kind != ".forge" && shot.src->kind != ".png")
            add(s.time);
        add(s.orbit);
        add(s.zoom);
        add(s.roll);
        add(s.ev);
        add(s.light);
        add(s.focus);
        add(s.fstop);
        add(s.lamp);
        add(s.track);
        if (s.track != -1) {
            add(s.u);
            add(s.v);
            if (s.track == -3)
                add(s.point);
        }
    }
    return b;
}

World Timeline::open(const Shot& initial, std::shared_ptr<std::istream>& keep,
                     std::function<const Shot&()> current, Stage* original) const {
    const auto& src = *initial.src;
    World w;
    if (src.kind == "meridian")
        w = meridian();
    else if (src.kind == "chronometer")
        w = chronometer();
    else if (src.kind == "eclipse")
        w = eclipse();
    else if (src.kind == "keeper")
        w = keeper();
    else if (src.kind == "kite")
        w = kite();
    else if (src.kind == ".obj") {
        std::ifstream in(src.file);
        w = studio(readObj(in));
    } else if (src.kind == "gltf") {
        GltfOptions o;
        o.clip = src.clip;
        o.camera = src.camera;
        o.aspect = float(width) / float(height);
        o.decode = decodePicture;
        w = readGltf(src.file, o);
    } else if (src.kind == ".png") {
        auto stage = readExposure(src.file);
        if (stageId(stage) != src.id)
            throw runtime_error("Scene changed after planning");
        w = std::move(stage.world);
        auto frozen = std::make_shared<Pose>();
        w.animate(*frozen, 0);
        w.animate = [frozen](Pose& p, double) { p = *frozen; };
        w.stage = [frozen](Stage& s, double) { s = frozen->stage; };
    } else {
        keep = std::make_shared<std::ifstream>(src.file, std::ios::binary);
        w = readStream(*keep);
    }
    const float aspect = float(height) / float(width);
    // The mesh of the drawing on screen under the camera of this very tick.
    if (initial.drawn) {
        const auto still = std::move(w.stage);
        w.stage = nullptr;
        const auto pose = [this, &initial, keep, source = std::move(w.animate)](Pose& p, int tick) {
            if (keep) {
                keep->clear();
                keep->seekg(initial.src->offsets.at(clipIndex(initial, tick / double(fps), fps)));
                if (!*keep)
                    throw runtime_error("Cannot seek to pose");
            }
            source(p, initial.sample(tick, fps).time);
        };
        w.animate = [this, &initial, aspect, still, pose](Pose& p, double sec) {
            const int tick = int(std::round(sec * fps)), held = initial.drawing(tick);
            pose(p, held);
            const Stage drawing = p.stage;
            const auto sample = initial.sample(tick, fps);
            if (held != tick) {
                Pose now;
                if (still)
                    still(now.stage, sample.time);
                else
                    pose(now, tick);
                p.stage = now.stage;
            }
            initial.aim(sample, p.stage, drawing, p.moving, aspect);
        };
        // A camera on a moving surface needs the mesh in every frame.
        if (still && !(initial.track == -4 && initial.pin.moving))
            w.stage = [this, &initial, aspect, still](Stage& s, double sec) {
                const int tick = int(std::round(sec * fps));
                const auto sample = initial.sample(tick, fps);
                Stage drawing;
                still(drawing, initial.sample(initial.drawing(tick), fps).time);
                still(s, sample.time);
                initial.aim(sample, s, drawing, {}, aspect);
            };
        return w;
    }
    w.stage = nullptr; // the other paths ask for whole poses
    w.animate = [this, &initial, keep, original, aspect, current = std::move(current),
                 source = std::move(w.animate)](Pose& pose, double sec) {
        const auto& shot = current ? current() : initial;
        double f = sec * fps;
        // Match the exact representation used for invalidation, even for
        // fractional taps whose seconds do not round-trip through division.
        int index = int(std::round(f));
        double relative = index;
        for (int j = 1; j < shutter; ++j) {
            double pos = shutterTime(j, shutter, index, exposure);
            if (std::abs(pos - f) < std::abs(relative - f))
                relative = pos;
        }
        auto sample = shot.sample(relative, fps);
        if (keep) {
            auto offset = shot.src->offsets.at(clipIndex(shot, sec, fps));
            keep->clear();
            keep->seekg(offset);
            if (!*keep)
                throw runtime_error("Cannot seek to pose");
        }
        source(pose, sample.time);
        if (original)
            *original = pose.stage;
        shot.aim(sample, pose.stage, pose.stage, pose.moving, aspect);
    };
    return w;
}
} // namespace forge::film
