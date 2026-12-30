// SPDX-License-Identifier: MIT
#include "inkbody.hpp"

namespace forge {
using namespace gl;
namespace {
void place(int slot, V v, float w) {
    glUniform4f(slot, v.x, v.y, v.z, w);
}
// A tile of brush strokes that run mostly along one axis. The paint of a body gets a trace of it.
std::vector<float> bristles() {
    constexpr int side = 512;
    const auto numbers = pressure(4, size_t(3) * side * side);
    std::vector<float> out(size_t(side) * side);
    size_t from = 0;
    for (const auto& [along, across, share] :
         {std::array{26.f, 2.2f, .55f}, {9.f, 1.2f, .30f}, {3.f, 3.f, .15f}}) {
        std::vector<float> a(numbers.begin() + std::ptrdiff_t(from),
                             numbers.begin() + std::ptrdiff_t(from + out.size())),
            b(a.size());
        from += out.size();
        for (int way = 0; way < 2; ++way) {
            const float sigma = way ? across : along;
            const int r = int(std::ceil(4 * sigma));
            std::vector<float> bell;
            float all = 0;
            for (int i = -r; i <= r; ++i) {
                bell.push_back(std::exp(-.5f * float(i * i) / (sigma * sigma)));
                all += bell.back();
            }
            for (int y = 0; y < side; ++y)
                for (int x = 0; x < side; ++x) {
                    float sum = 0;
                    for (int i = -r; i <= r; ++i)
                        sum += bell[size_t(i + r)] * (way ? a[size_t(((y + i) & (side - 1)) * side + x)]
                                                          : a[size_t(y * side + ((x + i) & (side - 1)))]);
                    b[size_t(y * side + x)] = sum / all;
                }
            a.swap(b);
        }
        double mean = 0, square = 0;
        for (float v : a) {
            mean += v;
            square += double(v) * v;
        }
        mean /= double(a.size());
        const float spread = float(std::sqrt(square / double(a.size()) - mean * mean));
        for (size_t i = 0; i < out.size(); ++i)
            out[i] += share * a[i] / spread;
    }
    for (float& v : out)
        v = std::clamp(v / 2.2f, -1.f, 1.f);
    return out;
}
} // namespace

void SetBodies::compile(const std::filesystem::path& d) {
    // Where the driver puts its four samples, and which of them stands in which quarter of the pixel.
    Texture probe;
    probe.makeSampled(15, 8, 8, GL_RGBA8);
    unsigned frame = 0;
    glGenFramebuffers(1, &frame);
    glBindFramebuffer(GL_FRAMEBUFFER, frame);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D_MULTISAMPLE, probe.id, 0);
    float at[4][2]{};
    int order[4]{-1, -1, -1, -1};
    for (unsigned i = 0; i < 4; ++i) {
        glGetMultisamplefv(GL_SAMPLE_POSITION, i, at[i]);
        order[(at[i][0] >= .5f) + 2 * (at[i][1] >= .5f)] = int(i);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &frame);
    std::string spots, turn;
    for (int i = 0; i < 4; ++i) {
        const int k = order[i] < 0 ? i : order[i]; // two in one quarter: each sample still counts once
        spots += (i ? ", vec2(" : "vec2(") + std::to_string(at[k][0]) + ", " + std::to_string(at[k][1]) + ")";
        turn += (i ? ", " : "") + std::to_string(k);
    }
    const std::string samples = "#define SPOTS " + spots + "\n#define ORDER " + turn + "\n";
    body.compile(d, {"ink.glsl", "ink_frame.glsl", "ink_body.glsl"}, "#define BODY 1\n", true);
    auto pass = [&](Program& p, const char* name) {
        p.compile(d, {"ink_frame.glsl", "ink_body.glsl"}, samples + "#define " + name + " 1\n");
    };
    pass(edge, "EDGE");
    pass(spread, "NEAREST");
    pass(front, "FRONT");
    pass(shade, "SHADE");
    light.compile(d, {"ink_frame.glsl", "ink_body.glsl"}, samples, true);
}
// Four samples to a pixel. Films without bodies never pay for them.
void SetBodies::make() {
    auto& [depth, paint, shape, pen, marks, strokes, cards, lamps, shades, target, w, h, traced] = *m;
    const int w2 = 2 * w, h2 = 2 * h;
    depth.makeSampled(15, w, h, GL_DEPTH_COMPONENT32F);
    paint.makeSampled(15, w, h, GL_RGBA8);
    shape.makeSampled(15, w, h, GL_RGBA16_SNORM);
    pen.makeSampled(15, w, h, GL_RG8);
    marks.make(15, w2, h2, GL_RGBA8);
    strokes.make(15, w2, h2, GL_RGBA8);
    cards.make(15, w, h, GL_DEPTH_COMPONENT32F);
    if (!noise.id) {
        noise.make(15, 512, 512, GL_R32F);
        const auto numbers = bristles();
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 512, 512, GL_RED, GL_FLOAT, numbers.data());
    }
    glGenFramebuffers(1, &target);
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    const Texture* colors[]{&paint, &shape, &pen};
    GLenum names[3];
    for (unsigned i = 0; i < 3; ++i) {
        names[i] = GL_COLOR_ATTACHMENT0 + i;
        glFramebufferTexture2D(GL_FRAMEBUFFER, names[i], colors[i]->target, colors[i]->id, 0);
    }
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, depth.target, depth.id, 0);
    glDrawBuffers(3, names);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE)
        throw std::runtime_error("The framebuffer of the bodies of a set is incomplete");
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    check("bodies of a set");
}
const SetBodies::Kept& SetBodies::triangles(const InkShapePtr& p) {
    Kept& k = kept[p.get()];
    k.used = drawn;
    if (!k.triangles) {
        k.shape = p;
        k.triangles = std::make_unique<Buffer>();
        k.triangles->upload(10, p->triangles);
    }
    return k;
}
void SetBodies::begin(int map, const InkRoom& room, bool bodies) {
    m = maps + map;
    auto& [depth, paint, shape, pen, marks, strokes, cards, lamps, shades, target, w, h, traced] = *m;
    if (bodies && !target)
        make();
    if (!cards.id)
        cards.make(15, w, h, GL_DEPTH_COMPONENT32F);
    lamps.upload(11, room.lamps, true);
    shades.upload(12, room.shades, true);
    traced = false;
}
void SetBodies::next() {
    // Shapes that nobody has drawn for two seconds leave.
    ++drawn;
    for (auto i = kept.begin(); i != kept.end();)
        i = drawn - i->second.used > 48 ? kept.erase(i) : std::next(i);
}
void SetBodies::trace(const InkBodies& bodies, const Stage& stage, std::array<float, 2> shift,
                      const Texture& far_) {
    auto& [depth, paint, shape, pen, marks, strokes, cards, lamps, shades, target, w, h, traced] = *m;
    const V eye = stage.rows[0].xyz, ahead = stage.rows[3].xyz;
    auto ready = [] {
        glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT |
                        GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
    };
    ready();
    const float zero[4]{};
    const float across = 18.f / stage.rows[0].w,
                down = across * float(h) / float(w); // tangents of the half angles
    glBindFramebuffer(GL_FRAMEBUFFER, target);
    glViewport(0, 0, w, h);
    for (int i = 0; i < 3; ++i)
        glClearBufferfv(GL_COLOR, i, zero);
    glClearBufferfv(GL_DEPTH, 0, zero);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_GREATER);
    glDisable(GL_BLEND);
    glEnable(GL_SAMPLE_SHADING);
    glMinSampleShading(1);
    body.use();
    traced = true;
    far_.unit(0);
    for (const auto& b : bodies.list) {
        // Outside of the frame: all corners of the box beyond one side of it.
        int out[5]{};
        for (int i = 0; i < 8; ++i) {
            const V &low = b.shape->low, &high = b.shape->high;
            const V q{i & 1 ? high.x : low.x, i & 2 ? high.y : low.y, i & 4 ? high.z : low.z};
            const V d = V{dot(b.rows[0].xyz, q) + b.rows[0].w, dot(b.rows[1].xyz, q) + b.rows[1].w,
                          dot(b.rows[2].xyz, q) + b.rows[2].w} -
                        eye;
            const float z = dot(d, ahead), x = dot(d, stage.rows[1].xyz) + z * down * 2 * shift[0],
                        y = dot(d, stage.rows[2].xyz) + z * down * 2 * shift[1];
            out[0] += z < .02f;
            out[1] += x > z * across * 1.02f;
            out[2] += -x > z * across * 1.02f;
            out[3] += y > z * down * 1.02f;
            out[4] += -y > z * down * 1.02f;
        }
        if (std::find(std::begin(out), std::end(out), 8) != std::end(out))
            continue;
        const auto& k = triangles(b.shape);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 10, k.triangles->id);
        for (int i = 0; i < 3; ++i)
            place(i, b.rows[size_t(i)].xyz, b.rows[size_t(i)].w);
        place(3, b.tint, 0);
        glDrawArrays(GL_TRIANGLES, 0, GLsizei(3 * (b.shape->triangles.size() / 14)));
    }
    glDisable(GL_SAMPLE_SHADING);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    ready();
    depth.unit(0);
    shape.unit(1);
    pen.unit(2);
    edge.use();
    glUniform1f(0, bodies.line);
    marks.image(0);
    dispatch(2 * w, 2 * h);
    spread.use();
    marks.unit(3);
    strokes.image(0);
    dispatch(2 * w, 2 * h);
}
void SetBodies::draw(const InkRoom& room, const InkBodies* bodies, unsigned frame, const Texture& color,
                     const Texture& far_, const Texture& spare, const float* level) {
    auto& [depth, paint, shape, pen, marks, strokes, cards, lamps, shades, target, w, h, traced] = *m;
    auto ready = [] {
        glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT |
                        GL_SHADER_IMAGE_ACCESS_BARRIER_BIT);
    };
    const Buffer &lamps_ = lamps, &shades_ = shades;
    auto tell = [&] {
        place(0, room.ambient, float(room.lamps.size()));
        const auto& q = room.walls;
        place(1, {q[0], q[2], q[4]}, room.walled ? 1.f : 0.f);
        place(2, {q[1], q[3], q[5]}, room.shoulder);
        place(3, bodies ? bodies->pen : V{}, bodies ? 1.f : 0.f);
        place(4, room.mist, room.mistReach);
        glUniform4f(5, room.shineFrom, room.shineAbove, room.mistFrom, room.lit ? 1.f : 0.f);
        place(6, bodies ? bodies->mist : V{}, bodies ? bodies->mistReach : 0);
        glUniform4f(7, bodies ? bodies->mistFrom : 0, bodies ? bodies->grain : 0, bodies ? bodies->ghost : 0,
                    0);
        glUniform2f(8, level ? *level : 0, level ? 1.f : 0.f);
        place(9, {room.open[0], room.open[1], room.open[2]}, room.alley ? 1.f : 0.f);
        glUniform3f(10, room.street.x, room.street.y, room.street.z);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 11, lamps_.id);
        glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 12, shades_.id);
    };
    if (bodies) {
        shade.use();
        tell();
        depth.unit(0);
        shape.unit(1);
        pen.unit(2);
        strokes.unit(3);
        paint.unit(4);
        noise.unit(7);
        marks.image(0);
        dispatch(w, h);
    }
    // The picture is read while it is written, so it is read from a copy.
    glCopyImageSubData(color.id, GL_TEXTURE_2D, 0, 0, 0, 0, spare.id, GL_TEXTURE_2D, 0, 0, 0, 0, w, h, 1);
    glCopyImageSubData(far_.id, GL_TEXTURE_2D, 0, 0, 0, 0, cards.id, GL_TEXTURE_2D, 0, 0, 0, 0, w, h, 1);
    ready();
    glBindFramebuffer(GL_FRAMEBUFFER, frame);
    glViewport(0, 0, w, h);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_ALWAYS);
    glDisable(GL_BLEND);
    light.use();
    tell();
    if (bodies) {
        depth.unit(0);
        marks.unit(3);
    }
    spare.unit(5);
    cards.unit(6);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glDepthFunc(GL_GREATER);
    glDisable(GL_DEPTH_TEST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    ready();
    check("light of a set");
}
void SetBodies::before(int kind, const Texture& picture, const Texture& behind, const Texture& far_,
                       const Texture& seen, const Texture& figures) {
    // Only the picture itself has figures.
    m = maps;
    auto& [depth, paint, shape, pen, marks, strokes, cards, lamps, shades, target, w, h, traced] = *m;
    front.use();
    glUniform1i(0, kind == 0 && !traced ? 2 : kind);
    if (traced)
        depth.unit(0);
    seen.unit(3);
    figures.unit(4);
    behind.unit(5);
    far_.unit(6);
    picture.image(0, GL_READ_WRITE);
    dispatch(w, h);
}
} // namespace forge
