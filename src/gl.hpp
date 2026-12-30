#pragma once
#include "scene.hpp"
#include <cstddef>
#include <initializer_list>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#define APIENTRY
#endif
namespace forge::gl {
using GLint = int;
using GLsizei = int;
using GLuint = unsigned;
using GLenum = unsigned;
using GLboolean = unsigned char;
using GLsync = struct SyncHandle*;
#define GL_MAP_WRITE_BIT 0x0002
#define GL_MAP_PERSISTENT_BIT 0x0040
#define GL_MAP_COHERENT_BIT 0x0080
#define GL_SYNC_GPU_COMMANDS_COMPLETE 0x9117
#define GL_SYNC_FLUSH_COMMANDS_BIT 0x00000001
#define GL_ALREADY_SIGNALED 0x911A
#define GL_TIMEOUT_EXPIRED 0x911B
#define GL_CONDITION_SATISFIED 0x911C
#define GL_WAIT_FAILED 0x911D
#define GL_RENDERER 0x1f01
#define GL_VERSION 0x1f02
#define GL_PACK_ALIGNMENT 0x0d05
#define GL_UNPACK_ALIGNMENT 0x0cf5
#define GL_TEXTURE_2D 0x0de1
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_REPEAT 0x2901
#define GL_LINEAR 0x2601
#define GL_LINEAR_MIPMAP_LINEAR 0x2703
#define GL_RED 0x1903
#define GL_RGB 0x1907
#define GL_RGBA 0x1908
#define GL_UNSIGNED_BYTE 0x1401
#define GL_FLOAT 0x1406
#define GL_TIMESTAMP 0x8E28
#define GL_QUERY_RESULT 0x8866
#define GL_COMPUTE_SHADER 0x91B9
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_FRAMEBUFFER 0x8D40
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_RGBA16_SNORM 0x8F9B
#define GL_RG8 0x822B
#define GL_TEXTURE_2D_MULTISAMPLE 0x9100
#define GL_SAMPLE_SHADING 0x8C36
#define GL_SAMPLE_POSITION 0x8E50
#ifndef GL_ALWAYS
#define GL_ALWAYS 0x0207
#endif
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_DEPTH_COMPONENT32F 0x8CAC
#define GL_DEPTH_TEST 0x0B71
#define GL_GREATER 0x0204
#define GL_GEQUAL 0x0206
#define GL_BLEND 0x0BE2
#define GL_ZERO 0
#define GL_ONE 1
#define GL_ONE_MINUS_SRC_COLOR 0x0301
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_FUNC_ADD 0x8006
#define GL_MAX 0x8008
#define GL_TRIANGLE_STRIP 0x0005
#define GL_LOWER_LEFT 0x8CA1
#define GL_ZERO_TO_ONE 0x935F
#define GL_TRIANGLES 0x0004
#define GL_COLOR 0x1800
#define GL_DEPTH 0x1801
#define GL_FRAMEBUFFER_BARRIER_BIT 0x0400
#define GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS 0x90D6
#define GL_LINK_STATUS 0x8B82
#define GL_COMPILE_STATUS 0x8B81
#define GL_READ_ONLY 0x88B8
#define GL_WRITE_ONLY 0x88B9
#define GL_READ_WRITE 0x88BA
#define GL_TEXTURE0 0x84C0
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_SHADER_STORAGE_BUFFER 0x90D2
#define GL_UNIFORM_BUFFER 0x8A11
#define GL_MAX_UNIFORM_BLOCK_SIZE 0x8A30
#define GL_MAX_COMPUTE_UNIFORM_BLOCKS 0x91BB
#define GL_MAX_IMAGE_UNITS 0x8F38
#define GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS 0x90DD
#define GL_DYNAMIC_DRAW 0x88E8
#define GL_STATIC_DRAW 0x88E4
#define GL_RGBA8 0x8058
#define GL_RGBA16F 0x881A
#ifndef GL_UNPACK_ROW_LENGTH
#define GL_UNPACK_ROW_LENGTH 0x0CF2
#endif
#ifndef GL_R8
#define GL_R8 0x8229
#endif
#ifndef GL_R8UI
#define GL_R8UI 0x8232
#endif
#define GL_RGBA32F 0x8814
#define GL_RGB10_A2 0x8059
#define GL_TEXTURE_2D_ARRAY 0x8C1A
#define GL_BGRA 0x80E1
#define GL_HALF_FLOAT 0x140B
#define GL_ALL_BARRIER_BITS 0xFFFFFFFF
#define GL_SHADER_IMAGE_ACCESS_BARRIER_BIT 0x20
#define GL_TEXTURE_FETCH_BARRIER_BIT 0x8
#define GL_TEXTURE_UPDATE_BARRIER_BIT 0x100
#define GL_BUFFER_UPDATE_BARRIER_BIT 0x0200
#define GL_SHADER_STORAGE_BARRIER_BIT 0x2000
#define GL_COMMAND_BARRIER_BIT 0x0040
#define GL_DISPATCH_INDIRECT_BUFFER 0x90EE

#define GL_MAX_TEXTURE_SIZE 0x0D33
#define GL_MAX_ARRAY_TEXTURE_LAYERS 0x88FF
#define GL_MAX_SHADER_STORAGE_BLOCK_SIZE 0x90DE
#define GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS 0x90DB
#define GL_MAX_COMPUTE_IMAGE_UNIFORMS 0x91BD
#define GL_MAX_COMPUTE_TEXTURE_IMAGE_UNITS 0x91BC
#define GL_MAJOR_VERSION 0x821B
#define GL_MINOR_VERSION 0x821C
#define GL_NEAREST 0x2600
#define GL_R32I 0x8235
#define GL_R32UI 0x8236
#define GL_RGBA32UI 0x8D70
#define GL_RGBA16UI 0x8D76
#define GL_RG32UI 0x823C
#define GL_RG32F 0x8230
#define GL_RG16F 0x822F
#define GL_R16 0x822A
#ifndef GL_UNSIGNED_SHORT
#define GL_UNSIGNED_SHORT 0x1403
#endif
#define GL_R16F 0x822D
#define GL_MAX_FRAGMENT_SHADER_STORAGE_BLOCKS 0x90DA
#define GL_RED_INTEGER 0x8D94
#define GL_RGBA_INTEGER 0x8D99
#define GL_RGBA8UI 0x8D7C
#define GL_R32F 0x822E
#define GL_UNSIGNED_INT 0x1405
#define LEGACY(X)                                                                                            \
    X(void, DrawBuffer, GLenum)                                                                              \
    X(void, ReadBuffer, GLenum)                                                                              \
    X(GLenum, GetError, void)                                                                                \
    X(const unsigned char*, GetString, GLenum)                                                               \
    X(void, PixelStorei, GLenum, GLint) X(void, GenTextures, GLsizei, GLuint*)                               \
        X(void, BindTexture, GLenum, GLuint) X(void, TexParameteri, GLenum, GLenum, GLint)                   \
            X(void, GetTexImage, GLenum, GLint, GLenum, GLenum, void*)                                       \
                X(void, TexSubImage2D, GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum,        \
                  const void*) X(void, Flush, void) X(void, Finish, void)
#define FN_LIST(X)                                                                                           \
    X(void, DispatchComputeIndirect, ptrdiff_t)                                                              \
    X(void, GenVertexArrays, GLsizei, GLuint*)                                                               \
    X(void, BindVertexArray, GLuint)                                                                         \
    X(void, DeleteVertexArrays, GLsizei, const GLuint*)                                                      \
    X(void, CopyImageSubData, GLuint, GLenum, GLint, GLint, GLint, GLint, GLuint, GLenum, GLint, GLint,        \
      GLint, GLint, GLsizei, GLsizei, GLsizei)                                                              \
    X(void, GenFramebuffers, GLsizei, GLuint*)                                                               \
    X(void, BindFramebuffer, GLenum, GLuint)                                                                 \
    X(void, FramebufferTexture2D, GLenum, GLenum, GLenum, GLuint, GLint)                                     \
    X(void, FramebufferTextureLayer, GLenum, GLenum, GLuint, GLint, GLint)                                    \
    X(GLenum, CheckFramebufferStatus, GLenum)                                                                \
    X(void, DeleteFramebuffers, GLsizei, const GLuint*)                                                      \
    X(void, DrawBuffers, GLsizei, const GLenum*)                                                             \
    X(void, TexStorage2DMultisample, GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLboolean)                   \
    X(void, MinSampleShading, float)                                                                         \
    X(void, GetMultisamplefv, GLenum, GLuint, float*)                                                        \
    X(void, Viewport, GLint, GLint, GLsizei, GLsizei)                                                        \
    X(void, ClearBufferfv, GLenum, GLint, const float*)                                                      \
    X(void, ClipControl, GLenum, GLenum)                                                                     \
    X(void, Enable, GLenum)                                                                                  \
    X(void, Disable, GLenum)                                                                                 \
    X(void, DepthFunc, GLenum)                                                                               \
    X(void, DrawArrays, GLenum, GLint, GLsizei)                                                              \
    X(void, DrawArraysInstanced, GLenum, GLint, GLsizei, GLsizei)                                            \
    X(void, MultiDrawArrays, GLenum, const GLint*, const GLsizei*, GLsizei)                                 \
    X(void, Uniform4f, GLint, float, float, float, float)                                                    \
    X(void, Uniform2f, GLint, float, float)                                                                  \
    X(void, Uniform3f, GLint, float, float, float)                                                           \
    X(void, BlendFunc, GLenum, GLenum)                                                                       \
    X(void, BlendEquation, GLenum)                                                                           \
    X(void, DepthMask, GLboolean)                                                                            \
    X(void, ColorMask, GLboolean, GLboolean, GLboolean, GLboolean)                                           \
    X(void, Uniform1f, GLint, float)                                                                         \
    X(void, Uniform2i, GLint, GLint, GLint)                                                                  \
    X(void, GetBufferSubData, GLenum, ptrdiff_t, ptrdiff_t, void*)                                           \
    X(void, GetTextureSubImage, GLuint, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum,        \
      GLenum, GLsizei, void*)                                                                                \
    X(void, BufferStorage, GLenum, ptrdiff_t, const void*, unsigned)                                         \
    X(void*, MapBufferRange, GLenum, ptrdiff_t, ptrdiff_t, unsigned)                                         \
    X(GLsync, FenceSync, GLenum, unsigned)                                                                   \
    X(GLenum, ClientWaitSync, GLsync, unsigned, std::uint64_t)                                               \
    X(void, DeleteSync, GLsync)                                                                              \
    X(void, GenQueries, GLsizei, GLuint*)                                                                    \
    X(void, DeleteQueries, GLsizei, const GLuint*)                                                           \
    X(void, QueryCounter, GLuint, GLenum) X(void, GetQueryObjectui64v, GLuint, GLenum, unsigned long long*)  \
        X(GLuint, CreateShader, GLenum) X(GLuint, CreateProgram, void)                                       \
            X(void, ShaderSource, GLuint, GLsizei, const char* const*,                                       \
              const GLint*) X(void, CompileShader, GLuint) X(void, GetShaderiv, GLuint, GLenum, GLint*)      \
                X(void, GetShaderInfoLog, GLuint, GLsizei, GLsizei*,                                         \
                  char*) X(void, AttachShader, GLuint, GLuint) X(void, LinkProgram, GLuint)                  \
                    X(void, GetProgramiv, GLuint, GLenum, GLint*) X(void, GetProgramInfoLog, GLuint,         \
                                                                    GLsizei, GLsizei*, char*)                \
                        X(void, DeleteShader, GLuint) X(void, UseProgram, GLuint)                            \
                            X(void, GenBuffers, GLsizei, GLuint*) X(void, BindBuffer, GLenum, GLuint)        \
                                X(void, BufferData, GLenum, ptrdiff_t, const void*,                          \
                                  GLenum) X(void, BufferSubData, GLenum, ptrdiff_t, ptrdiff_t,               \
                                            const void*) X(void, BindBufferBase, GLenum, GLuint,             \
                                                           GLuint) X(void, DispatchCompute, GLuint, GLuint,  \
                                                                     GLuint) X(void, MemoryBarrier, GLuint)  \
                                    X(void, BindImageTexture, GLuint, GLuint, GLint, GLboolean,              \
                                      GLint, GLenum, GLenum) X(void, ActiveTexture, GLenum)                  \
                                        X(void, TexStorage2D, GLenum, GLsizei, GLenum, GLsizei, GLsizei)     \
                                            X(void, TexStorage3D, GLenum, GLsizei, GLenum, GLsizei, GLsizei, \
                                              GLsizei) X(void, TexSubImage3D, GLenum, GLint, GLint, GLint,   \
                                                         GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum,   \
                                                         const void*) X(void, GenerateMipmap, GLenum)        \
                                                X(GLint, GetUniformLocation, GLuint,                         \
                                                  const char*) X(void, Uniform1i, GLint, GLint)              \
                                                    X(void, GetIntegerv, GLenum,                             \
                                                      GLint*) X(void, GetInteger64v, GLenum, std::int64_t*)  \
                                                        X(void, DeleteTextures, GLsizei, const GLuint*)      \
                                                            X(void, DeleteBuffers, GLsizei, const GLuint*)   \
                                                                X(void, DeleteProgram, GLuint)               \
                                                                    X(void, ClearTexImage, GLuint, GLint,    \
                                                                      GLenum, GLenum, const void*)
#define DECL(R, N, ...)                                                                                      \
    using N##Type = R(APIENTRY*)(__VA_ARGS__);                                                               \
    inline N##Type gl##N = nullptr;
LEGACY(DECL)
FN_LIST(DECL)
#undef DECL

struct Unique {
    Unique() = default;
    Unique(const Unique&) = delete;
    Unique& operator=(const Unique&) = delete;
};
class Context : Unique {
#ifdef _WIN32
    HWND window = nullptr;
    HDC dc = nullptr;
    HGLRC handle = nullptr;
#else
    void* display = nullptr;
    void* handle = nullptr;
#endif
    void open();

  public:
    Context() = default;
    void initialize();
    ~Context();
    std::string renderer, version;
    int maxTexture = 0, maxLayers = 0, computeImages = 0;
};
void check(const std::string& stage);
struct Program : Unique {
    GLuint id = 0;
    void compile(const std::filesystem::path& dir, std::initializer_list<const char*> names,
                 const std::string& defines = "", bool graphics = false);
    void use() const { glUseProgram(id); }
    ~Program() {
        if (id)
            glDeleteProgram(id);
    }
};
struct Buffer : Unique {
    GLuint id = 0;
    size_t capacity = 0;
    void put(int slot, const void* data, size_t n, bool orphan = false, GLenum target = GL_SHADER_STORAGE_BUFFER);
    template <class T> void upload(int slot, const std::vector<T>& data, bool orphan = false) {
        put(slot, data.data(), data.size() * sizeof(T), orphan);
    }
    ~Buffer() {
        if (id)
            glDeleteBuffers(1, &id);
        release(capacity);
    }
    static void release(size_t bytes);
};
// Own one coherently mapped buffer. Its slot fence must retire before publish().
struct MappedBuffer : Unique {
    GLuint id = 0;
    size_t capacity = 0;
    void* address = nullptr;
    void publish(int slot, const void* data, size_t n, GLenum target = GL_SHADER_STORAGE_BUFFER);
    template <class T> void upload(int slot, const std::vector<T>& data) {
        publish(slot, data.data(), data.size() * sizeof(T));
    }
    ~MappedBuffer() {
        if (id)
            glDeleteBuffers(1, &id);
    }
};
struct Fence : Unique {
    GLsync handle = nullptr;
    void signal();
    bool acquire();
    ~Fence() {
        if (handle)
            glDeleteSync(handle);
    }
};
// What textures and buffers of this process take on the GPU now, and what they took at most.
struct Taken {
    size_t now = 0, most = 0;
    void change(size_t from, size_t to) {
        now += to - from;
        most = std::max(most, now);
    }
};
extern Taken taken;
struct Texture : Unique {
    GLuint id = 0;
    int w = 0, h = 0;
    GLenum format = GL_RGBA8, target = GL_TEXTURE_2D;
    size_t bytes = 0;
    void unit(int i) const {
        glActiveTexture(GL_TEXTURE0 + i);
        glBindTexture(target, id);
    }
    void make(int i, int w, int h, GLenum format, int layers = 0, bool mipmaps = false);
    void makeSampled(int i, int w, int h, GLenum format); // four samples to a pixel
    void image(int slot, GLenum access = GL_WRITE_ONLY) const {
        glBindImageTexture(slot, id, 0, target == GL_TEXTURE_2D_ARRAY, 0, access, format);
    }
    void read(void* pixels, GLenum fmt = GL_RGBA, GLenum type = GL_UNSIGNED_BYTE) const {
        unit(15);
        glGetTexImage(target, 0, fmt, type, pixels);
    }
    void drop();
    ~Texture() { drop(); }
};
inline void dispatch(int w, int h) {
    glDispatchCompute((w + 7) / 8, (h + 7) / 8, 1);
    glMemoryBarrier(GL_SHADER_IMAGE_ACCESS_BARRIER_BIT | GL_TEXTURE_FETCH_BARRIER_BIT |
                    GL_TEXTURE_UPDATE_BARRIER_BIT);
}
} // namespace forge::gl
