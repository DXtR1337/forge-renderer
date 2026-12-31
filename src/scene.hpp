#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <istream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace forge {
using u32 = std::uint32_t;
using u8 = std::uint8_t;
constexpr float pi = 3.14159265358979323846f;
constexpr float tau = 2 * pi;
struct V {
    float x = 0, y = 0, z = 0;
    float operator[](int a) const { return a == 0 ? x : a == 1 ? y : z; }
    float& operator[](int a) { return a == 0 ? x : a == 1 ? y : z; }
    V operator+(V v) const { return {x + v.x, y + v.y, z + v.z}; }
    V operator-(V v) const { return {x - v.x, y - v.y, z - v.z}; }
    V operator-() const { return {-x, -y, -z}; }
    V operator*(float v) const { return {x * v, y * v, z * v}; }
    V operator/(float v) const { return {x / v, y / v, z / v}; }
};
inline float dot(V a, V b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
inline float square(V a) {
    return dot(a, a);
}
inline float length(V a) {
    return std::sqrt(square(a));
}
inline V cross(V a, V b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
inline V unit(V a) {
    float n = length(a);
    if (!(n > 1.e-12f))
        throw std::runtime_error("Degenerate direction");
    return a / n;
}
inline V smaller(V a, V b) {
    return {std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z)};
}
inline V larger(V a, V b) {
    return {std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z)};
}
inline V rotate(V p, V axis, float angle) {
    float c = std::cos(angle), s = std::sin(angle);
    return p * c + cross(axis, p) * s + axis * (dot(p, axis) * (1 - c));
}
struct Row {
    V xyz{};
    float w = 0;
};
struct Vertex {
    V p, n;
    float u = 0, v = 0;
};
struct Face {
    u32 a, b, c, m;
};
struct Mesh {
    std::vector<Vertex> vertices;
    std::vector<Face> faces;
};
struct Material {
    Row base{{.7f, .7f, .7f}, 0}, glow{{}, .43f};
    std::array<float, 4> maps{{-1, -1, -1, -1}};
    float kind = 0, cutoff = 0, normalScale = .49f, lightScale = 1;
};
struct Stage {
    std::array<Row, 16 + 4 * 32> rows{};
    void camera(V eye, V target, float focalLength, float aperture, float focalDistance = 0, float roll = 0);
    void environment(V zenith, V horizon, V mist, float density, float exposure, float bloom, V up, V down);
    void light(V point, V tint, float energy, float radius, V right = {}, V up = {});
    void softbox(V point, V aim, V tint, float power, float width, float height);
    // Shapes the last lamp: it shines along `forward` alone. A spot ends at `outer` and is full at `inner`,
    // both cosines. A panel fades with the cosine and sends nothing back.
    void spot(V forward, float inner, float outer);
    void panel(V point, V tint, float energy, V right, V up);
};
struct InkPose; // drawing.hpp
struct Pose {
    Stage stage;
    Mesh moving;
    std::shared_ptr<const InkPose> ink; // only from a recorded drawing
};
// Paint and pen of one material for --path ink. Colours are display values, not light.
struct InkStyle {
    V light{}, shade{}, deep{}, line{};
    float edge = .05f;      // cosine to the key light where light turns into shade
    float deepEdge = -.55f; // and shade into deep shade
    float weight = 1;       // stroke, 0 for scenery without strokes, below 0 for paint on another thing
    float rim = 1;
    float fine = 0;    // holds thin shapes against the smoothing of borders: strings, tips of grass
    bool flat = false; // takes no light at all
    float tint = 0;    // how far `light` takes the colour of the key light

    // The rest comes with a recorded drawing (drawing.hpp). Numbers of materials, maps and tables, or -1.
    int lead = -1;       // material whose light and shade it shares: lips and cheeks are one face
    int lamp = 0;        // in InkPose::lamps
    int map = -1;        // painted by the UV of the mesh, and `over` it by InkPose::marks. Red: 0 for no
    int over = -1;       // change or 1 + n for the material `first` + n, bit 7: a step in depth draws no
    int first = 0;       // stroke here. Green: 0 or tone 1 + 98 * (t + 1.25). Blue: cover of a stroke
    int view = -1;       // first of the paintings from cameras that lie over both, and how many. The first
    int views = 0;       // that saw a place decides
    int pairs = -1;      // table of 64 by 64 stroke weights inside one figure
    int row = 0;         // its row and column in that table
    float tone = -9;     // above -5: this tone, whatever the light does
    float soft = 1;      // blur of its tone
    int body = 0;        // whose patches of tone are measured together, below 512
    int name = 0;        // the same number for the same paint in every frame of a film, 1 to 32767
    float patch = .003f; // smallest patch of a tone, as a share of what shows of its figure
    float gap = 1;       // step in depth that draws a stroke
    float relief = 1;    // times this where the body at rest is between these heights
    float gapLow = -1e9f, gapHigh = 1e9f;
    // Where the face at rest lies in front of `front` its rim follows the head alone, with whatever is less
    // than `head` metres behind it. 0: the rim follows the whole figure. Skin always counts as the head.
    float front = 0, head = 0;
    bool skin = false;
};
struct World {
    std::array<std::vector<std::vector<u8>>, 6> textures;
    std::vector<Material> materials;
    Mesh fixed;
    std::vector<InkStyle> inks; // empty, or one per material
    // Changes from outside, applied to the style above or to the one made from the material.
    std::vector<std::pair<u32, std::function<void(InkStyle&)>>> inkEdits;
    std::function<void(Pose&, double)> animate;
    // The stage of a moment without its mesh, bit for bit as `animate` leaves it. Empty: only the whole pose
    // knows it. It may run while another thread animates.
    std::function<void(Stage&, double)> stage;
    bool drawn = false; // poses bring an InkPose
    u32 material(V color, float metal = 0, float rough = .44f, int type = 0, V emission = {});
    u32 emitter(V color) { return material({}, 0, .35f, 1, color); }
};
static_assert(sizeof(Vertex) == 32 && sizeof(Face) == 16 && sizeof(Material) == 64 && sizeof(Stage) == 2304,
              "Forge uses 32-bit components and tightly packed records");
struct Effect {
    enum Kind { None, Horizon, Embers, Jet };
};
World meridian();
World meridianStaticHub();
World chronometer();
World keeper();
World kite();
World eclipse();
World studio(Mesh model);
Mesh readObj(std::istream& in, bool yUp = true);
World readStream(std::istream& in);
void writeWorld(std::ostream&, const World&);
void writePose(std::ostream&, const Pose&);
void validateMesh(const Mesh&, std::size_t materialCount);
void validateAssets(const World&);
void validateStage(const Stage&);
float lampCone(const Stage&, int lamp, V toLamp); // the rule of lampCone in common.glsl, 1 without a shape
int shutterSamples(int phase, int count, int spp);
double shutterTime(int phase, int count, double frame, double fraction);
} // namespace forge
