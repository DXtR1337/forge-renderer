// SPDX-License-Identifier: MIT
#include "interop.hpp"
#include <cstdint>
#include <cstring>
#ifndef _WIN32
#include <dlfcn.h>
#endif

namespace forge {
using std::runtime_error;
struct FilterPlanes::Impl {
    // All entry points are from the installed NVIDIA driver. Load them only
    // for the explicit shared filter, never for a regular GL render.
#ifdef _WIN32
    HMODULE library = nullptr;
#else
    void* library = nullptr;
#endif
    gl::Program transfer;
    gl::Buffer planes;
    int ordinal = -1;
    void* ctx = nullptr;
    void* resource = nullptr;
    bool pushed = false, mapped = false;
#define DRIVER(name, ...) int(APIENTRY * name)(__VA_ARGS__) = nullptr
    DRIVER(cuInit, unsigned);
    DRIVER(cuGLGetDevices_v2, unsigned*, int*, unsigned, unsigned);
    DRIVER(cuDeviceGetCount, int*);
    DRIVER(cuDeviceGet, int*, int);
    DRIVER(cuDevicePrimaryCtxRetain, void**, int);
    DRIVER(cuDevicePrimaryCtxRelease_v2, int);
    DRIVER(cuCtxPushCurrent_v2, void*);
    DRIVER(cuCtxPopCurrent_v2, void**);
    DRIVER(cuGraphicsGLRegisterBuffer, void**, unsigned, unsigned);
    DRIVER(cuGraphicsUnregisterResource, void*);
    DRIVER(cuGraphicsMapResources, unsigned, void**, void*);
    DRIVER(cuGraphicsResourceGetMappedPointer_v2, std::uintptr_t*, size_t*, void*);
    DRIVER(cuGraphicsUnmapResources, unsigned, void**, void*);
    DRIVER(cuGetErrorString, int, const char**);
#undef DRIVER

    template <class T> void symbol(T& dst, const char* name) {
#ifdef _WIN32
        auto p = GetProcAddress(library, name);
#else
        auto p = dlsym(library, name);
#endif
        if (!p)
            throw runtime_error(std::string("CUDA driver is missing ") + name + ". Try --filter cuda");
        static_assert(sizeof(dst) == sizeof(p));
        std::memcpy(&dst, &p, sizeof(p));
    }
    void check(int status, const char* operation) {
        if (status == 0)
            return;
        const char* reason = nullptr;
        cuGetErrorString(status, &reason);
        throw runtime_error(std::string("GL/CUDA ") + operation + " failed (" + std::to_string(status) +
                            "): " + (reason ? reason : "unknown") + ". Try --filter cuda or guided");
    }
    void open(int w, int h, const std::filesystem::path& dir) {
        gl::GLint bindings = 0;
        gl::glGetIntegerv(GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS, &bindings);
        if (bindings < 8 || sizeof(std::uintptr_t) != 8)
            throw runtime_error("Shared filtering requires 64-bit GL and eight storage bindings");
#ifdef _WIN32
        library = LoadLibraryExW(L"nvcuda.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
#else
        library = dlopen("libcuda.so.1", RTLD_LOCAL | RTLD_NOW);
#endif
        if (!library)
            throw runtime_error("NVIDIA driver required by --filter shared. Try --filter guided");
#define LOAD(name) symbol(name, #name)
        LOAD(cuInit);
        LOAD(cuGLGetDevices_v2);
        LOAD(cuDeviceGetCount);
        LOAD(cuDeviceGet);
        LOAD(cuDevicePrimaryCtxRetain);
        LOAD(cuDevicePrimaryCtxRelease_v2);
        LOAD(cuCtxPushCurrent_v2);
        LOAD(cuCtxPopCurrent_v2);
        LOAD(cuGraphicsGLRegisterBuffer);
        LOAD(cuGraphicsUnregisterResource);
        LOAD(cuGraphicsMapResources);
        LOAD(cuGraphicsResourceGetMappedPointer_v2);
        LOAD(cuGraphicsUnmapResources);
        LOAD(cuGetErrorString);
#undef LOAD
        check(cuInit(0), "initialization");
        unsigned count = 0;
        int devices[2]{};
        int status = cuGLGetDevices_v2(&count, devices, 2, 1);
        // Some surfaceless EGL implementations cannot enumerate the current
        // GL context. Only one visible device permits an unambiguous attempt.
        if (status || !count) {
            int n = 0;
            check(cuDeviceGetCount(&n), "device count");
            if (n != 1)
                throw runtime_error("Could not match GL and CUDA devices. Try --filter cuda");
            check(cuDeviceGet(devices, 0), "get device");
        } else if (count != 1)
            throw runtime_error("Shared filtering needs a single GL device");
        ordinal = devices[0];
        check(cuDevicePrimaryCtxRetain(&ctx, ordinal), "retain");
        check(cuCtxPushCurrent_v2(ctx), "push");
        pushed = true;
        transfer.compile(dir, {"shared.glsl"});
        planes.put(7, nullptr, size_t(w) * h * 64u, true);
        gl::check("filter planes");
        check(cuGraphicsGLRegisterBuffer(&resource, planes.id, 0), "register buffer");
    }
    ~Impl() {
        if (mapped)
            cuGraphicsUnmapResources(1, &resource, nullptr);
        if (resource)
            cuGraphicsUnregisterResource(resource);
        void* previous = nullptr;
        if (pushed)
            cuCtxPopCurrent_v2(&previous);
        if (ctx)
            cuDevicePrimaryCtxRelease_v2(ordinal);
#ifdef _WIN32
        if (library)
            FreeLibrary(library);
#else
        if (library)
            dlclose(library);
#endif
    }
};
FilterPlanes::FilterPlanes(int w, int h, const std::filesystem::path& dir) : state(std::make_unique<Impl>()) {
    state->open(w, h, dir);
}
FilterPlanes::~FilterPlanes() = default;
int FilterPlanes::device() const {
    return state->ordinal;
}

void* FilterPlanes::map(const gl::Texture& accum, const gl::Texture& normal, const gl::Texture& albedo,
                        const gl::Texture& out, int spp) {
    auto& d = *state;
    accum.unit(6);
    normal.unit(7);
    albedo.unit(8);
    out.image(0);
    d.transfer.use();
    gl::glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 7, d.planes.id);
    gl::glUniform1i(0, 0);
    gl::glUniform1i(1, spp);
    gl::dispatch(out.w, out.h);
    gl::glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT |
                        GL_BUFFER_UPDATE_BARRIER_BIT); // shader storage + buffer updates
    gl::check("prepare shared filter");
    d.check(d.cuGraphicsMapResources(1, &d.resource, nullptr), "map");
    d.mapped = true;
    std::uintptr_t address = 0;
    size_t size = 0;
    d.check(d.cuGraphicsResourceGetMappedPointer_v2(&address, &size, d.resource), "get address");
    if (!address || size < d.planes.capacity)
        throw runtime_error("Shared buffer smaller than requested filter planes");
    return reinterpret_cast<void*>(address);
}
void FilterPlanes::finish(int w, int h) {
    auto& d = *state;
    d.check(d.cuGraphicsUnmapResources(1, &d.resource, nullptr), "unmap");
    d.mapped = false;
    gl::glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT | GL_BUFFER_UPDATE_BARRIER_BIT);
    d.transfer.use();
    gl::glUniform1i(0, 1);
    gl::dispatch(w, h);
    gl::check("develop shared filter");
}
} // namespace forge
