#include "denoise.hpp"
#include "gl.hpp"
#include "interop.hpp"
#include <cstring>
#ifndef _WIN32
#include <dlfcn.h>
#endif

namespace forge {
using std::runtime_error;
struct Denoiser::Impl {
#ifdef _WIN32
    HMODULE lib = nullptr, backend = nullptr;
#else
    void* lib = nullptr;
#endif
    std::array<void*, 4> buffers{};
    bool cuda = false;
    std::unique_ptr<FilterPlanes> shared;
    int w, h, spp;
    std::size_t bytes = 0;
    std::array<std::vector<float>, 4> images;
    void *device = nullptr, *filter = nullptr;

// Resolve the stable OIDN 2 C entry points from a library chosen by the caller.
#define API(ret, name, ...) ret (*name)(__VA_ARGS__) = nullptr
    API(void*, oidnNewBuffer, void*, size_t);
    API(void, oidnReadBuffer, void*, size_t, size_t, void*);
    API(void, oidnWriteBuffer, void*, size_t, size_t, const void*);
    API(void, oidnReleaseBuffer, void*);
    API(void, oidnSetFilterImage, void*, const char*, void*, int, size_t, size_t, size_t, size_t, size_t);
    API(void*, oidnNewDevice, int);
    API(void*, oidnNewCUDADevice, const int*, void* const*, int);
    API(void, oidnCommitDevice, void*);
    API(int, oidnGetDeviceError, void*, const char**);
    API(void*, oidnNewFilter, void*, const char*);
    API(void, oidnSetSharedFilterImage, void*, const char*, void*, int, size_t, size_t, size_t, size_t,
        size_t);
    API(void, oidnSetFilterBool, void*, const char*, bool);
    API(void, oidnCommitFilter, void*);
    API(void, oidnExecuteFilter, void*);
    API(void, oidnReleaseFilter, void*);
    API(void, oidnReleaseDevice, void*);
#undef API
    template <class T> void symbol(T& dst, const char* name) {
#ifdef _WIN32
        auto p = GetProcAddress(lib, name);
#else
        auto p = dlsym(lib, name);
#endif
        if (!p)
            throw runtime_error(std::string("Missing OIDN function ") + name);
        static_assert(sizeof(dst) == sizeof(p));
        std::memcpy(&dst, &p, sizeof(p));
    }
    void check() {
        const char* error = nullptr;
        if (oidnGetDeviceError(device, &error) != 0)
            throw runtime_error(error ? error : "OIDN device error");
    }
    void start(const Options& o) {
        if (!o.oidn.is_absolute() || !std::filesystem::is_regular_file(o.oidn))
            throw runtime_error("Use --oidn-lib with an absolute path to the OIDN 2 shared library");
#ifdef _WIN32
        const auto native = o.oidn.lexically_normal().make_preferred();
        constexpr auto search = LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS;
        lib = LoadLibraryExW(native.c_str(), nullptr, search);
#else
        lib = dlopen(o.oidn.c_str(), RTLD_NOW | RTLD_LOCAL);
#endif
        if (!lib)
            throw runtime_error("Cannot load OIDN 2 library or its dependencies");
#define LOAD(name) symbol(name, #name)
        LOAD(oidnNewDevice);
        LOAD(oidnCommitDevice);
        LOAD(oidnGetDeviceError);
        LOAD(oidnNewFilter);
        LOAD(oidnSetSharedFilterImage);
        LOAD(oidnSetFilterBool);
        LOAD(oidnCommitFilter);
        LOAD(oidnExecuteFilter);
        LOAD(oidnReleaseFilter);
        LOAD(oidnReleaseDevice);
        LOAD(oidnNewBuffer);
        LOAD(oidnReadBuffer);
        LOAD(oidnWriteBuffer);
        LOAD(oidnReleaseBuffer);
        LOAD(oidnSetFilterImage);
#undef LOAD
        w = o.width;
        h = o.height;
        spp = o.spp;
        cuda = o.denoise == Denoise::OidnCuda || o.denoise == Denoise::OidnShared;
#ifdef _WIN32
        // OIDN opens the backend lazily. Resolve its sibling dependencies without
        // changing the process-wide DLL search order or requiring a global PATH edit.
        const auto plugin = native.parent_path() /
                            (cuda ? L"OpenImageDenoise_device_cuda.dll" : L"OpenImageDenoise_device_cpu.dll");
        if (std::filesystem::is_regular_file(plugin)) {
            backend = LoadLibraryExW(plugin.c_str(), nullptr, search);
            if (!backend)
                throw runtime_error("Cannot load OIDN device plugin or its dependencies");
        }
#endif
        if (o.denoise == Denoise::OidnShared) {
            shared = std::make_unique<FilterPlanes>(w, h, o.shaders);
            symbol(oidnNewCUDADevice, "oidnNewCUDADevice");
            const int ordinal = shared->device();
            void* stream = nullptr;
            device = oidnNewCUDADevice(&ordinal, &stream, 1);
        } else
            device = oidnNewDevice(cuda ? 3 : 1);
        check();
        if (!device)
            throw runtime_error("Requested OIDN device unavailable");
        oidnCommitDevice(device);
        check();
        filter = oidnNewFilter(device, "RT");
        check();
        if (!filter)
            throw runtime_error("Could not create OIDN RT filter");
        const char* names[] = {"color", "normal", "albedo", "output"};
        bytes = size_t(w) * h * 16;
        for (size_t j = 0; !shared && j < 4; j++) {
            images[j].resize(bytes / sizeof(float));
            if (cuda) {
                buffers[j] = oidnNewBuffer(device, bytes);
                check();
                if (!buffers[j])
                    throw runtime_error("OIDN allocation failed");
                oidnSetFilterImage(filter, names[j], buffers[j], 3, w, h, 0, 16, w * 16);
            } else
                oidnSetSharedFilterImage(filter, names[j], images[j].data(), 3, w, h, 0, 16, w * 16);
        }
        oidnSetFilterBool(filter, "hdr", true);
        oidnSetFilterBool(filter, "cleanAux", true);
        if (!shared)
            oidnCommitFilter(filter);
        check();
    }
    ~Impl() {
        if (filter)
            oidnReleaseFilter(filter);
        for (auto p : buffers)
            if (p)
                oidnReleaseBuffer(p);
        if (device)
            oidnReleaseDevice(device);
#ifdef _WIN32
        if (backend)
            FreeLibrary(backend);
        if (lib)
            FreeLibrary(lib);
#else
        if (lib)
            dlclose(lib);
#endif
    }
};
Denoiser::Denoiser(const Options& o) : state(std::make_unique<Impl>()) {
    state->start(o);
}
Denoiser::~Denoiser() = default;
void Denoiser::apply(const gl::Texture& accum, const gl::Texture& albedo, const gl::Texture& normal,
                     const gl::Texture& out) {
    auto& d = *state;
    if (d.shared) {
        const auto address =
            reinterpret_cast<std::uintptr_t>(d.shared->map(accum, normal, albedo, out, d.spp));
        // CUDA may return a different address at each map. Rebind every plane
        // before executing and wait for completion before handing it back to GL.
        const char* names[] = {"color", "normal", "albedo", "output"};
        for (size_t j = 0; j < 4; ++j)
            d.oidnSetSharedFilterImage(d.filter, names[j], reinterpret_cast<void*>(address + j * d.bytes), 3,
                                       d.w, d.h, 0, 16, d.w * 16);
        d.oidnCommitFilter(d.filter);
        d.check();
        d.oidnExecuteFilter(d.filter);
        d.check();
        d.shared->finish(d.w, d.h);
        return;
    }
    auto& c = d.images[0];
    auto& al = d.images[2];
    auto& result = d.images[3];
    accum.read(c.data(), GL_RGBA, GL_FLOAT);
    normal.read(d.images[1].data(), GL_RGBA, GL_FLOAT);
    albedo.read(al.data(), GL_RGBA, GL_FLOAT);
    for (size_t k = 0; k < c.size(); k += 4) {
        for (size_t j = k; j < k + 3; j++) {
            c[j] = std::max(0.f, c[j] / d.spp);
            al[j] = std::min(1.f, al[j] * al[j]);
        }
    }
    if (d.cuda)
        for (int j = 0; j < 3; j++)
            d.oidnWriteBuffer(d.buffers[j], 0, d.bytes, d.images[j].data());
    d.oidnExecuteFilter(d.filter);
    d.check();
    if (d.cuda) {
        d.oidnReadBuffer(d.buffers[3], 0, d.bytes, result.data());
        d.check();
    }
    for (size_t k = 0; k < c.size(); k += 4) {
        float y = c[k] * .23f + c[k + 1] * .67f + c[k + 2] * .10f;
        float variance = std::max(0.f, c[k + 3] / d.spp - y * y);
        float blend = .0035f + .078f / (1.f + variance / (.003f + .073f * y * y));
        for (size_t j = k; j < k + 3; ++j) {
            if (!std::isfinite(result[j]))
                throw runtime_error("OIDN returned non-finite radiance");
            result[j] = std::max(0.f, result[j] + (c[j] - result[j]) * blend);
        }
        result[k + 3] = 1.f;
    }
    out.unit(9);
    gl::glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, d.w, d.h, GL_RGBA, GL_FLOAT, result.data());
}
} // namespace forge
