#include "gl.hpp"
#include "shaders.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <cstring>

#ifndef _WIN32
extern "C" {
void* eglGetProcAddress(const char*);
void* eglGetDisplay(void*);
unsigned eglInitialize(void*, int*, int*);
unsigned eglTerminate(void*);
unsigned eglBindAPI(unsigned);
unsigned eglChooseConfig(void*, const int*, void**, int, int*);
void* eglCreateContext(void*, void*, void*, const int*);
unsigned eglDestroyContext(void*, void*);
unsigned eglMakeCurrent(void*, void*, void*, void*);
}
#endif

namespace forge::gl {
using std::runtime_error;
using std::string;
namespace fs = std::filesystem;
namespace {
std::int64_t blockLimit = 0;
// Function pointers returned by WGL are context dependent. The OpenGL 1.1
// exports come from the already-loaded system OpenGL library instead.
template <class T> T load(const char* name) {
#ifdef _WIN32
    auto p = wglGetProcAddress(name);
    auto address = reinterpret_cast<std::uintptr_t>(p);
    if (address <= 3 || address == ~std::uintptr_t{0})
        p = GetProcAddress(GetModuleHandleW(L"opengl32.dll"), name);
#else
    auto p = eglGetProcAddress(name);
#endif
    if (!p)
        throw runtime_error(string("Missing OpenGL function ") + name);
    T result{};
    static_assert(sizeof(p) == sizeof(result));
    std::memcpy(&result, &p, sizeof(result));
    return result;
}
int limit(GLenum key) {
    int v = 0;
    glGetIntegerv(key, &v);
    return v;
}
} // namespace
void Context::open() {
#ifdef _WIN32
    window = CreateWindowW(L"STATIC", L"Forge", WS_POPUP, 0, 0, 8, 8, nullptr, nullptr,
                           GetModuleHandleW(nullptr), nullptr);
    if (!window || !(dc = GetDC(window)))
        throw runtime_error("WGL requires an interactive desktop");
    PIXELFORMATDESCRIPTOR desc{};
    desc.nSize = sizeof(desc);
    desc.nVersion = 1;
    desc.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    desc.iPixelType = PFD_TYPE_RGBA;
    desc.cColorBits = 32;
    int pf = ChoosePixelFormat(dc, &desc);
    if (!pf || !SetPixelFormat(dc, pf, &desc))
        throw runtime_error("No WGL pixel format");
    handle = wglCreateContext(dc);
    if (!handle || !wglMakeCurrent(dc, handle))
        throw runtime_error("Failed to start WGL");
    using CreateContext = HGLRC(WINAPI*)(HDC, HGLRC, const int*);
    const auto create = load<CreateContext>("wglCreateContextAttribsARB");
    const int attributes[] = {0x2091, 4, 0x2092, 5, 0x9126, 1, 0};
    HGLRC modern = create(dc, nullptr, attributes);
    if (!modern)
        throw runtime_error("Could not create an OpenGL 4.5 core context. Check the graphics driver.");
    wglMakeCurrent(nullptr, nullptr);
    wglDeleteContext(handle);
    handle = modern;
    if (!wglMakeCurrent(dc, handle))
        throw runtime_error("Could not bind the core context");
#else
    using Devices = unsigned (*)(int, void**, int*);
    using Platform = void* (*)(unsigned, void*, const int*);
    auto list = reinterpret_cast<Devices>(eglGetProcAddress("eglQueryDevicesEXT"));
    auto platform = reinterpret_cast<Platform>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
    int n = 0;
    void* device[16]{};
    if (list && platform && !list(16, device, &n))
        n = 0;
    // Device enumeration works without a window system. Fall back to the
    // surfaceless Mesa platform and the user's default EGL display.
    for (int i = 0; i < n + 2; ++i) {
        void* d = nullptr;
        if (i < n)
            d = platform(0x313f, device[i], nullptr);
        else if (i == n && platform)
            d = platform(0x31dd, nullptr, nullptr);
        else if (i > n)
            d = eglGetDisplay(nullptr);
        if (!d || !eglInitialize(d, nullptr, nullptr))
            continue;
        const int attrs[] = {0x3033, 1, 0x3040, 8, 0x3024, 8, 0x3023, 8, 0x3022, 8, 0x3038};
        int count = 0;
        void* config = nullptr;
        if (!eglBindAPI(0x30a2) || !eglChooseConfig(d, attrs, &config, 1, &count) || count < 1) {
            eglTerminate(d);
            continue;
        }
        const int versionInfo[] = {0x3098, 4, 0x30fb, 5, 0x30fd, 1, 0x3038};
        void* ctx = eglCreateContext(d, config, nullptr, versionInfo);
        if (!ctx || !eglMakeCurrent(d, nullptr, nullptr, ctx)) {
            if (ctx)
                eglDestroyContext(d, ctx);
            eglTerminate(d);
            continue;
        }
        display = d;
        handle = ctx;
        return;
    }
    throw runtime_error("No surfaceless OpenGL 4.5 EGL device. Check the installed EGL driver.");
#endif
}
Context::~Context() {
#ifdef _WIN32
    if (handle) {
        wglMakeCurrent(nullptr, nullptr);
        wglDeleteContext(handle);
    }
    if (dc)
        ReleaseDC(window, dc);
    if (window)
        DestroyWindow(window);
#else
    if (display) {
        eglMakeCurrent(display, nullptr, nullptr, nullptr);
        if (handle)
            eglDestroyContext(display, handle);
        eglTerminate(display);
    }
#endif
}
void Context::initialize() {
    open();
#define GET(R, N, ...) gl##N = load<N##Type>("gl" #N);
    LEGACY(GET)
    FN_LIST(GET)
#undef GET
    renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    std::cerr << "Forge | " << renderer << " | OpenGL " << version << "\n";
    if (10 * limit(GL_MAJOR_VERSION) + limit(GL_MINOR_VERSION) < 45)
        throw runtime_error("OpenGL 4.5 core required");
    const int images = limit(GL_MAX_IMAGE_UNITS), inCompute = limit(GL_MAX_COMPUTE_IMAGE_UNIFORMS);
    const int bindings = limit(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS);
    const int blocks = limit(GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS);
    const int uniformBytes = limit(GL_MAX_UNIFORM_BLOCK_SIZE);
    computeImages = std::min(images, inCompute);
    std::cerr << "Image units " << images << " (compute " << inCompute << ") | SSBO bindings " << bindings
              << " (compute " << blocks << ") | compute UBOs " << limit(GL_MAX_COMPUTE_UNIFORM_BLOCKS)
              << " | max UBO " << uniformBytes << " bytes\n";
    if (std::min(bindings, blocks) < 7 || computeImages < 5 || limit(GL_MAX_COMPUTE_TEXTURE_IMAGE_UNITS) < 16 ||
        limit(GL_MAX_COMPUTE_UNIFORM_BLOCKS) < 1 || uniformBytes < int(sizeof(Stage)))
        throw runtime_error("Insufficient compute shader bindings");
    maxTexture = limit(GL_MAX_TEXTURE_SIZE);
    maxLayers = limit(GL_MAX_ARRAY_TEXTURE_LAYERS);
    glGetInteger64v(GL_MAX_SHADER_STORAGE_BLOCK_SIZE, &blockLimit);
    std::cerr << "SSBO limit " << (blockLimit >> 20) << " MiB | texture edge " << maxTexture << " | layers "
              << maxLayers << "\n";
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    check("context setup");
}
void check(const string& stage) {
    GLenum e = glGetError();
    if (e) {
        std::ostringstream s;
        s << stage << " failed (GL 0x" << std::hex << e << ")";
        throw runtime_error(s.str());
    }
}
void Program::compile(const fs::path& dir, std::initializer_list<const char*> names, const string& defines,
                      bool graphics) {
    string source;
    std::ostringstream listing;
    int ix = 0;
    for (auto name : names) {
        auto path = dir / name;
        string text;
        if (dir.empty())
            text = embedded(name);
        else {
            std::ifstream in(path, std::ios::binary);
            if (!in)
                throw runtime_error("Cannot read " + path.string());
            text.assign(std::istreambuf_iterator<char>(in), {});
        }
        if (text.rfind("\xef\xbb\xbf", 0) == 0)
            text.erase(0, 3);
        listing << ++ix << " = " << path.string() << "\n";
        source += "#line 1 " + std::to_string(ix) + "\n" + text + "\n";
    }
    id = glCreateProgram();
    char log[16384]{};
    int ok = 0;
    auto attach = [&](GLenum type) {
        string header = "#version 450 core\n" + defines + "\n";
        if (type == GL_VERTEX_SHADER)
            header += "#define VERTEX_PASS 1\n";
        const char* data[] = {header.c_str(),source.c_str()};
        GLuint shader = glCreateShader(type);
        glShaderSource(shader, 2, data, nullptr);
        glCompileShader(shader);
        glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
        log[0] = 0;
        glGetShaderInfoLog(shader, sizeof(log), nullptr, log);
        if (!ok) {
            glDeleteShader(shader);
            throw runtime_error("Shader compilation failed\n" + listing.str() + header + log);
        }
        if (log[0])
            std::cerr << listing.str() << log << "\n";
        glAttachShader(id, shader);
        glDeleteShader(shader);
    };
    if (graphics) {
        attach(GL_VERTEX_SHADER);
        attach(GL_FRAGMENT_SHADER);
    } else
        attach(GL_COMPUTE_SHADER);
    glLinkProgram(id);
    glGetProgramiv(id, GL_LINK_STATUS, &ok);
    if (!ok) {
        glGetProgramInfoLog(id, sizeof(log), nullptr, log);
        throw runtime_error("Shader link failed\n" + listing.str() + defines + log);
    }
    check("compile");
}
Taken taken;
void Buffer::release(size_t bytes) {
    taken.change(bytes, 0);
}
void Buffer::put(int slot, const void* data, size_t n, bool orphan, GLenum target) {
    if (n > static_cast<size_t>(blockLimit))
        throw runtime_error("Storage buffer exceeds GL_MAX_SHADER_STORAGE_BLOCK_SIZE (binding " +
                            std::to_string(slot) + ")");
    if (!id)
        glGenBuffers(1, &id);
    glBindBuffer(target, id);
    if (!capacity || orphan || n > capacity) {
        taken.change(capacity, std::max(n, size_t(4)));
        capacity = std::max(n, size_t(4));
        glBufferData(target, static_cast<ptrdiff_t>(capacity), n ? data : nullptr,
                     orphan ? GL_DYNAMIC_DRAW : GL_STATIC_DRAW);
    } else if (n)
        glBufferSubData(target, 0, static_cast<ptrdiff_t>(n), data);
    glBindBufferBase(target, slot, id);
}
void MappedBuffer::publish(int slot, const void* data, size_t n, GLenum target) {
    if (n > static_cast<size_t>(blockLimit))
        throw runtime_error("Ring buffer exceeds GL_MAX_SHADER_STORAGE_BLOCK_SIZE");
    if (!id || n > capacity) {
        if (id)
            glDeleteBuffers(1, &id);
        id = 0;
        capacity = std::max(n, size_t(16));
        glGenBuffers(1, &id);
        glBindBuffer(target, id);
        constexpr unsigned flags = GL_MAP_WRITE_BIT | GL_MAP_PERSISTENT_BIT | GL_MAP_COHERENT_BIT;
        glBufferStorage(target, static_cast<ptrdiff_t>(capacity), nullptr, flags);
        check("persistent storage");
        address = glMapBufferRange(target, 0, static_cast<ptrdiff_t>(capacity), flags);
        if (!address)
            throw runtime_error("Persistent mapping failed");
    }
    if (n)
        std::memcpy(address, data, n);
    glBindBufferBase(target, slot, id);
}
void Fence::signal() {
    if (handle)
        throw runtime_error("The previous GPU fence is still in use");
    handle = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (!handle)
        throw runtime_error("Could not create a GPU fence");
}
bool Fence::acquire() {
    if (!handle)
        return false;
    GLenum state = glClientWaitSync(handle, 0, 0);
    const bool waited = state == GL_TIMEOUT_EXPIRED;
    // Flush our own context when blocking. A lost device must not hang the client forever.
    for (int attempt = 0; state == GL_TIMEOUT_EXPIRED && attempt < 120; ++attempt)
        state = glClientWaitSync(handle, attempt == 0 ? GL_SYNC_FLUSH_COMMANDS_BIT : 0, 500000000ull);
    if (state != GL_ALREADY_SIGNALED && state != GL_CONDITION_SATISFIED)
        throw runtime_error(state == GL_WAIT_FAILED ? "GPU fence failed" : "GPU fence timed out");
    glDeleteSync(handle);
    handle = nullptr;
    return waited;
}
static size_t texel(GLenum fmt) {
    size_t size = 4;
    for (GLenum f : {GL_RGBA16F, GL_RGBA16UI, GL_RG32UI, GL_RG32F, GL_RGBA16_SNORM})
        size = f == fmt ? 8 : size;
    for (GLenum f : {GL_RGBA32F, GL_RGBA32UI})
        size = f == fmt ? 16 : size;
    for (GLenum f : {GL_R16F, GL_RG8, GL_R16})
        size = f == fmt ? 2 : size;
    for (GLenum f : {GL_R8, GL_R8UI})
        size = f == fmt ? 1 : size;
    return size;
}
void Texture::makeSampled(int i, int width, int height, GLenum fmt) {
    drop();
    w = width;
    h = height;
    format = fmt;
    target = GL_TEXTURE_2D_MULTISAMPLE;
    glGenTextures(1, &id);
    unit(i);
    glTexStorage2DMultisample(target, 4, format, w, h, 1);
    check("texture with samples");
    bytes = 4 * texel(fmt) * size_t(w) * size_t(h);
    taken.change(0, bytes);
}
void Texture::drop() {
    if (id)
        glDeleteTextures(1, &id);
    id = 0;
    taken.change(bytes, 0);
    bytes = 0;
}
void Texture::make(int i, int width, int height, GLenum fmt, int layers, bool mipmaps) {
    drop();
    w = width;
    h = height;
    format = fmt;
    int levels = mipmaps ? 1 + int(std::log2(std::max(w, h))) : 1;
    target = layers ? GL_TEXTURE_2D_ARRAY : GL_TEXTURE_2D;
    glGenTextures(1, &id);
    unit(i);
    bool integer = fmt == GL_R32I || fmt == GL_R8UI || fmt == GL_R32UI || fmt == GL_RGBA32UI || fmt == GL_RGBA16UI || fmt == GL_RG32UI ||
                   fmt == GL_RGBA8UI;
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, integer ? GL_NEAREST : GL_LINEAR);
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER,
                    integer       ? GL_NEAREST
                    : levels == 1 ? GL_LINEAR
                                  : GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(target, GL_TEXTURE_WRAP_S, layers ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(target, GL_TEXTURE_WRAP_T, layers ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    if (layers)
        glTexStorage3D(target, levels, format, w, h, layers);
    else
        glTexStorage2D(target, levels, format, w, h);
    check("texture allocation");
    bytes = texel(fmt) * size_t(w) * size_t(h) * size_t(std::max(layers, 1));
    if (levels > 1)
        bytes += bytes / 3;
    taken.change(0, bytes);
}
} // namespace forge::gl
