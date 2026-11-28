#include "ArtGralloc.h"
#include "ArtFramework.h"
#include "../abi/TypedAndroidImport.h"
#include "../abi/AndroidLibraryImports.h"
#include "../loader/AndroidSystemElf.h"
#include "../hle/system/stub-libc.h"
#include "../../../host/graphics/D3D11Buffer.h"
#include "../../../host/graphics/GlSurface.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <EGL/eglext_angle.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <windows.h>
#include <array>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace stone::windows {
namespace {
constexpr int Invalid = -22, Unsupported = -38;

// Android LP64 native base/window/buffer ABI (system/window.h and nativebase.h).
struct NativeBase {
    int32_t magic, version;
    uintptr_t reserved[4];
    uintptr_t incRef, decRef;
};

static_assert(sizeof(NativeBase) == 56);

struct ImageWindow {
    NativeBase base;
    uint32_t flags;
    int32_t minimum, maximum;
    float xdpi, ydpi;
    uintptr_t oem[4];
    uintptr_t interval, oldDequeue, oldLock, oldQueue, query, perform, oldCancel;
    uintptr_t dequeue, queue, cancel;
};

struct ImageBuffer {
    NativeBase base;
    int32_t width, height, stride, format;
    int32_t usage, layers;
    uintptr_t reserved[2];
    const void* handle;
    uint64_t usage64;
};

static_assert(offsetof(ImageBuffer, handle) == 96);

struct Request {
    bool import;
    uint32_t width, height;
    int32_t format;
    uint32_t layers;
    uint64_t usage;
    uint8_t name[24], extras[24]; // Android libc++ objects, never accessed as Windows STL.
};

static_assert(offsetof(Request, usage) == 24);

struct Result {
    int32_t status;
    const void* handle;
    uint32_t stride;
};

static_assert(sizeof(Result) == 24);

struct Handle {
    int32_t version = 12, fds = 0, ints = 2;
    uint32_t magic = 0x53475055, id;
};

struct Buffer {
    uint32_t width, height, format;
    uint64_t usage;
    int32_t dataspace = 0;
    size_t references = 1;
    std::shared_ptr<D3D11Buffer> gpu;
    std::mutex cpuGate;
    std::vector<uint8_t> readback;
    unsigned readers = 0;
};

std::mutex gate;
std::unordered_map<uint32_t, std::shared_ptr<Buffer>> buffers;
std::unordered_set<const void*> imageWindows;
std::atomic_uint32_t nextId{1};

template <class F> F Angle(const char* name, bool egl = true)
{
    auto address = WindowsAngleExport(egl, name);
    if (!address) {
        const auto get = reinterpret_cast<PFNEGLGETPROCADDRESSPROC>(WindowsAngleExport(true, "eglGetProcAddress"));
        address = get ? reinterpret_cast<uintptr_t>(get(name)) : 0;
    }
    return reinterpret_cast<F>(address);
}

std::shared_ptr<Buffer> Find(const void* pointer)
{
    if (!pointer)
        return {};
    const auto* handle = static_cast<const Handle*>(pointer);
    if (handle->version != 12 || handle->fds != 0 || handle->ints != 2 || handle->magic != 0x53475055)
        return {};
    const std::lock_guard lock(gate);
    const auto found = buffers.find(handle->id);
    return found == buffers.end() ? nullptr : found->second;
}

bool Supported(uint32_t width, uint32_t height, int32_t format, uint32_t layers, uint64_t usage)
{
    // In-process RGBA render targets. IMPLEMENTATION_DEFINED uses the same RGBA
    // GPU storage for ImageReader's opaque producer/texture-consumer contract.
    // Protected, cross-process, video, YUV, mipmapped and layered buffers remain unsupported.
    constexpr uint64_t allowed = 0xf | 0x100 | 0x200 | 0x800 | 0x10000;
    const auto read = usage & 0xf;
    return width && height && width <= 8192 && height <= 8192 && uint64_t(width) * height <= 16777216 &&
           (format == 1 || format == 34) && layers == 1 && !(usage & ~allowed) && (usage & 0x300) &&
           (read == 0 || read == 2 || read == 3);
}

std::shared_ptr<D3D11Buffer> CreateGpu(uint32_t width, uint32_t height)
{
    const auto display = WindowsAngleGuestDisplay();
    EGLAttrib device = 0, d3d = 0;
    const auto queryDisplay = Angle<PFNEGLQUERYDISPLAYATTRIBEXTPROC>("eglQueryDisplayAttribEXT");
    const auto queryDevice = Angle<PFNEGLQUERYDEVICEATTRIBEXTPROC>("eglQueryDeviceAttribEXT");
    if (!queryDisplay || !queryDevice || !queryDisplay(display, EGL_DEVICE_EXT, &device) ||
        !queryDevice(reinterpret_cast<EGLDeviceEXT>(device), EGL_D3D11_DEVICE_ANGLE, &d3d))
        throw std::runtime_error("The image gralloc adapter requires ANGLE D3D11");
    auto buffer = D3D11Buffer::Create(reinterpret_cast<ID3D11Device*>(d3d), width, height);
    if (!buffer->HardwareDevice())
        throw std::runtime_error("WARP does not provide physical HWUI hardware rendering");
    return buffer;
}

Result* Allocate(Result* out, void*, const Request* request)
{
    *out = {Unsupported, nullptr, 0};
    if (!request || !request->import ||
        reinterpret_cast<const uintptr_t*>(request->extras)[0] !=
            reinterpret_cast<const uintptr_t*>(request->extras)[1] ||
        !Supported(request->width, request->height, request->format, request->layers, request->usage)) {
        if (request)
            std::fprintf(stderr, "[art-gralloc] Unsupported allocation %ux%u format=%d layers=%u usage=%llx\n",
                         request->width, request->height, request->format, request->layers, request->usage);
        return out;
    }
    try {
        auto state = std::make_shared<Buffer>();
        state->width = request->width;
        state->height = request->height;
        state->format = request->format;
        state->usage = request->usage;
        state->gpu = CreateGpu(state->width, state->height);
        const auto freeHandle = +[](Handle* pointer) {
            AndroidFree(pointer);
        };
        std::unique_ptr<Handle, decltype(freeHandle)> handle(static_cast<Handle*>(AndroidMalloc(sizeof(Handle))),
                                                             freeHandle);
        if (!handle) {
            out->status = -12;
            return out;
        }
        *handle = Handle{};
        handle->id = nextId++;
        {
            const std::lock_guard lock(gate);
            buffers.emplace(handle->id, std::move(state));
        }
        *out = {0, handle.get(), request->width};
        std::fprintf(stderr, "[art-gralloc] D3D11 hardware allocation id=%u %ux%u usage=%llx\n", handle->id,
                     request->width, request->height, request->usage);
        handle.release();
    }
    catch (const std::exception& error) {
        std::fprintf(stderr, "[art-gralloc] Allocation failed: %s\n", error.what());
        out->status = -12;
    }
    return out;
}

int AllocateLegacy(void* self, uint32_t w, uint32_t h, int32_t format, uint32_t layers, uint64_t usage,
                   const void** handle, uint32_t* stride)
{
    if (!handle || !stride)
        return Invalid;
    Request request{};
    request.import = true;
    request.width = w;
    request.height = h;
    request.format = format;
    request.layers = layers;
    request.usage = usage;
    Result result{};
    Allocate(&result, self, &request);
    *handle = result.handle;
    *stride = result.stride;
    return result.status;
}

int Free(void*, const void* pointer)
{
    if (!Find(pointer))
        return Invalid;
    {
        const std::lock_guard lock(gate);
        auto found = buffers.find(static_cast<const Handle*>(pointer)->id);
        if (found != buffers.end() && !--found->second->references)
            buffers.erase(found);
    }
    AndroidFree(const_cast<void*>(pointer));
    return 0;
}

int ImportBuffer(void*, const void* raw, const void** out)
{
    if (!out)
        return Invalid;
    *out = nullptr;
    auto state = Find(raw);
    if (!state)
        return Invalid;
    auto* clone = static_cast<Handle*>(AndroidMalloc(sizeof(Handle)));
    if (!clone)
        return -12;
    *clone = *static_cast<const Handle*>(raw);
    {
        const std::lock_guard lock(gate);
        ++state->references;
    }
    *out = clone;
    return 0;
}

void ConstructMapper(void* pointer)
{
    // GrallocMapper's Itanium ABI virtual slots. Its Android libc++ unique_ptr
    // owns this tiny guest-allocated object, including the deleting destructor.
    static const auto table = [] {
        std::array<uintptr_t, 42> result{};
        const auto bind = [](const char* label, auto function) {
            return ImportAndroidScalars<decltype(function)>(label, reinterpret_cast<uintptr_t>(function));
        };
        result.fill(bind(
            "gralloc unsupported metadata", +[](void*, const void*, void*) {
                return Unsupported;
            }));
        result[0] = bind(
            "gralloc destructor", +[](void*) {
            });
        result[1] = bind(
            "gralloc deleting destructor", +[](void* self) {
                AndroidFree(self);
            });
        result[2] = bind(
            "gralloc loaded", +[](void*) {
                return true;
            });
        result[3] = bind(
            "gralloc dump", +[](void* out, void*, const void*, bool) -> void* {
                std::memset(out, 0, 24);
                return out;
            });
        result[4] = bind("gralloc import", &ImportBuffer);
        result[5] = bind(
            "gralloc free", +[](void* self, const void* handle) {
                Free(self, handle);
            });
        result[6] = bind(
            "gralloc validate", +[](void*, const void* handle, uint32_t w, uint32_t h, int32_t f, uint32_t layers,
                                    uint64_t usage, uint32_t stride) {
                const auto b = Find(handle);
                return b && b->width == w && b->height == h && b->format == static_cast<uint32_t>(f) && layers == 1 &&
                               !(usage & ~b->usage) && stride == w
                           ? 0
                           : Invalid;
            });
        result[7] = bind(
            "gralloc transport size", +[](void*, const void* handle, uint32_t* fds, uint32_t* ints) {
                if (fds)
                    *fds = 0;
                if (ints)
                    *ints = Find(handle) ? 2 : 0;
            });
        result[8] = bind(
            "gralloc CPU read", +[](void*, const void* handle, uint64_t usage, const int32_t* rect, int fence,
                                    void** address, int32_t* pixel, int32_t* stride) {
                if (fence >= 0) {
                    CloseAndroidFd(fence);
                    return Unsupported;
                }
                auto b = Find(handle);
                if (!b || !address || (usage & ~uint64_t(0xf)) || !(usage & 0xf) || !(b->usage & 0xf))
                    return Invalid;
                if (rect && (rect[0] < 0 || rect[1] < 0 || rect[2] < rect[0] || rect[3] < rect[1] ||
                             uint32_t(rect[2]) > b->width || uint32_t(rect[3]) > b->height))
                    return Invalid;
                try {
                    const std::lock_guard lock(b->cpuGate);
                    if (!b->readers)
                        b->readback = b->gpu->ReadRgba();
                    ++b->readers;
                    *address = b->readback.data();
                    if (pixel)
                        *pixel = 4;
                    if (stride)
                        *stride = static_cast<int32_t>(b->width * 4);
                    return 0;
                }
                catch (const std::exception&) {
                    return -12;
                }
            });
        result[10] = bind(
            "gralloc CPU unlock", +[](void*, const void* handle) {
                const auto b = Find(handle);
                if (b) {
                    const std::lock_guard lock(b->cpuGate);
                    if (b->readers)
                        --b->readers;
                }
                return -1; // Completed staging read; no sync_file is required.
            });
        result[9] = bind(
            "gralloc unsupported YCbCr lock", +[](void*, const void*, uint64_t, const void*, int fence, void*) {
                if (fence >= 0)
                    CloseAndroidFd(fence);
                return Unsupported;
            });
        result[11] = bind(
            "gralloc support",
            +[](void*, uint32_t w, uint32_t h, int32_t format, uint32_t layers, uint64_t usage, bool* supported) {
                if (!supported)
                    return Invalid;
                *supported = Supported(w, h, format, layers, usage);
                return 0;
            });
        result[12] = bind(
            "gralloc id", +[](void*, const void* h, uint64_t* out) {
                if (!Find(h) || !out)
                    return Invalid;
                *out = static_cast<const Handle*>(h)->id;
                return 0;
            });
        result[14] = bind(
            "gralloc width", +[](void*, const void* h, uint64_t* out) {
                auto b = Find(h);
                if (!b || !out)
                    return Invalid;
                *out = b->width;
                return 0;
            });
        result[15] = bind(
            "gralloc height", +[](void*, const void* h, uint64_t* out) {
                auto b = Find(h);
                if (!b || !out)
                    return Invalid;
                *out = b->height;
                return 0;
            });
        result[16] = bind(
            "gralloc layers", +[](void*, const void* h, uint64_t* out) {
                if (!Find(h) || !out)
                    return Invalid;
                *out = 1;
                return 0;
            });
        result[17] = bind(
            "gralloc format", +[](void*, const void* h, uint32_t* out) {
                auto b = Find(h);
                if (!b || !out)
                    return Invalid;
                *out = b->format;
                return 0;
            });
        result[20] = bind(
            "gralloc usage", +[](void*, const void* h, uint64_t* out) {
                auto b = Find(h);
                if (!b || !out)
                    return Invalid;
                *out = b->usage;
                return 0;
            });
        result[21] = bind(
            "gralloc allocation size", +[](void*, const void* h, uint64_t* out) {
                auto b = Find(h);
                if (!b || !out)
                    return Invalid;
                *out = uint64_t(b->width) * b->height * 4;
                return 0;
            });
        result[22] = bind(
            "gralloc protected", +[](void*, const void* h, uint64_t* out) {
                if (!Find(h) || !out)
                    return Invalid;
                *out = 0;
                return 0;
            });
        result[30] = bind(
            "gralloc dataspace", +[](void*, const void* h, int32_t* out) {
                auto b = Find(h);
                if (!b || !out)
                    return Invalid;
                const std::lock_guard lock(gate);
                *out = b->dataspace;
                return 0;
            });
        result[31] = bind(
            "gralloc set dataspace", +[](void*, const void* h, int32_t value) {
                auto b = Find(h);
                if (!b)
                    return Invalid;
                const std::lock_guard lock(gate);
                b->dataspace = value;
                return 0;
            });
        return result;
    }();
    auto* mapper = static_cast<uintptr_t*>(AndroidMalloc(sizeof(uintptr_t)));
    if (!mapper)
        throw std::bad_alloc();
    *mapper = reinterpret_cast<uintptr_t>(table.data());
    std::memset(pointer, 0, 16);
    *static_cast<void**>(pointer) = mapper;
    *reinterpret_cast<int32_t*>(static_cast<uint8_t*>(pointer) + 8) = 5;
}
}

uintptr_t ArtGrallocImport(std::string_view symbol)
{
    if (!ArtHardwareRenderingRequested())
        return 0;
    const auto bind = [&](auto function) {
        return ImportAndroidScalars<decltype(function)>(symbol, reinterpret_cast<uintptr_t>(function));
    };
    // These queues are process-local C++ interfaces. There is no incoming
    // native Binder transaction whose caller could differ from this application.
    if (symbol == "_ZN7android22BufferQueueThreadState13getCallingPidEv")
        return bind(+[] {
            return static_cast<int32_t>(GetCurrentProcessId());
        });
    if (symbol == "_ZN7android22BufferQueueThreadState13getCallingUidEv")
        return bind(&AndroidApplicationUid);
    if (symbol == "_ZN7android19GraphicBufferMapperC1Ev" || symbol == "_ZN7android19GraphicBufferMapperC2Ev")
        return bind(&ConstructMapper);
    if (symbol == "_ZN7android22GraphicBufferAllocatorC1Ev" || symbol == "_ZN7android22GraphicBufferAllocatorC2Ev")
        return bind(+[](void* self) {
            std::memset(self, 0, 16);
        });
    if (symbol == "_ZN7android22GraphicBufferAllocator8allocateERKNS0_17AllocationRequestE")
        return bind(&Allocate);
    if (symbol ==
        "_ZN7android22GraphicBufferAllocator8allocateEjjijmPPK13native_handlePjmNSt3__112basic_stringIcNS6_11char_traitsIcEENS6_9allocatorIcEEEE")
        return bind(+[](void* self, uint32_t w, uint32_t h, int32_t format, uint32_t layers, uint64_t usage,
                        const void** handle, uint32_t* stride, uintptr_t, const void*) {
            return AllocateLegacy(self, w, h, format, layers, usage, handle, stride);
        });
    if (symbol ==
        "_ZN7android22GraphicBufferAllocator8allocateEjjijmPPK13native_handlePjNSt3__112basic_stringIcNS6_11char_traitsIcEENS6_9allocatorIcEEEE")
        return bind(+[](void* self, uint32_t w, uint32_t h, int32_t format, uint32_t layers, uint64_t usage,
                        const void** handle, uint32_t* stride, const void*) {
            return AllocateLegacy(self, w, h, format, layers, usage, handle, stride);
        });
    if (symbol == "_ZNK7android22GraphicBufferAllocator25supportsAdditionalOptionsEv")
        return bind(+[](void*) {
            return false;
        });
    if (symbol == "_ZN7android22GraphicBufferAllocator4freeEPK13native_handle")
        return bind(&Free);
    return 0;
}

bool InitializeArtGralloc()
{
    char sdk[92]{};
    if (AndroidProperty("ro.build.version.sdk", sdk) <= 0 || std::strcmp(sdk, "37") != 0) {
        std::fputs("[art-gralloc] Hardware rendering currently requires the API 37 x64 libui ABI\n", stderr);
        return false;
    }
    const auto mapperSlot = static_cast<void**>(
        ArtImageLibraryData("libui.so", "_ZN7android9SingletonINS_19GraphicBufferMapperEE9sInstanceE", sizeof(void*)));
    const auto allocatorSlot = static_cast<void**>(ArtImageLibraryData(
        "libui.so", "_ZN7android9SingletonINS_22GraphicBufferAllocatorEE9sInstanceE", sizeof(void*)));
    if (!mapperSlot || !allocatorSlot || *mapperSlot || *allocatorSlot)
        return false;
    try {
        CreateGpu(1, 1); // Validate the physical backend before publishing allocation support.
    }
    catch (const std::exception& error) {
        std::fprintf(stderr, "[art-gralloc] Hardware initialization failed: %s\n", error.what());
        return false;
    }
    // Singleton initialization occurs during framework bootstrap, before native
    // producer/consumer threads start. Local direct constructor calls in libui
    // bypass ELF interposition, so publish the adapted singleton objects here.
    auto* mapper = AndroidMalloc(16);
    auto* allocator = AndroidMalloc(16);
    if (!mapper || !allocator) {
        AndroidFree(mapper);
        AndroidFree(allocator);
        return false;
    }
    try {
        ConstructMapper(mapper);
    }
    catch (const std::exception&) {
        AndroidFree(mapper);
        AndroidFree(allocator);
        return false;
    }
    std::memset(allocator, 0, 16);
    *static_cast<void**>(allocator) = mapper;
    *mapperSlot = mapper;
    *allocatorSlot = allocator;
    std::fputs("[art-gralloc] Initialized image libui with Windows D3D11 storage\n", stderr);
    return true;
}

std::shared_ptr<D3D11Buffer> ArtGrallocTexture(const void* nativeBuffer)
{
    const auto* b = static_cast<const ImageBuffer*>(nativeBuffer);
    if (!b || b->base.magic != 0x5f626672)
        return {};
    const auto storage = Find(b->handle);
    return storage ? storage->gpu : nullptr;
}

void TrackArtImageWindow(void* window)
{
    const std::lock_guard lock(gate);
    imageWindows.insert(window);
}

void ForgetArtImageWindow(void* window)
{
    const std::lock_guard lock(gate);
    imageWindows.erase(window);
}

bool IsArtImageWindow(const void* window)
{
    const std::lock_guard lock(gate);
    return imageWindows.contains(window);
}

void RetainArtImageWindow(void* window)
{
    auto* w = static_cast<ImageWindow*>(window);
    reinterpret_cast<void (*)(void*)>(MakeNativeAndroidThunk(w->base.incRef, "(L)V"))(w);
}

void ReleaseArtImageWindow(void* window)
{
    auto* w = static_cast<ImageWindow*>(window);
    reinterpret_cast<void (*)(void*)>(MakeNativeAndroidThunk(w->base.decRef, "(L)V"))(w);
}

int ArtImageWindowDimension(void* window, bool width)
{
    int value = 0;
    const auto* w = static_cast<ImageWindow*>(window);
    const auto result = reinterpret_cast<int (*)(void*, int, int*)>(MakeNativeAndroidThunk(w->query, "(LIL)I"))(
        window, width ? 0 : 1, &value);
    return result ? result : value;
}

bool ConnectArtImageWindow(void* window, bool connect)
{
    auto* w = static_cast<ImageWindow*>(window);
    const auto perform = reinterpret_cast<int (*)(void*, int, uint64_t)>(MakeNativeAndroidThunk(w->perform, "(LIJ)I"));
    if (!connect)
        return perform(window, 14, 1) == 0;
    if (perform(window, 13, 1) != 0)
        return false;
    if (perform(window, 30, 0x300) == 0)
        return true;
    perform(window, 14, 1);
    return false;
}

bool PresentArtImageWindow(void* display, void* window, int width, int height)
{
    auto* w = static_cast<ImageWindow*>(window);
    void* nativeBuffer = nullptr;
    int fence = -1;
    const auto dequeue = reinterpret_cast<int (*)(void*, void**, int*)>(MakeNativeAndroidThunk(w->dequeue, "(LLL)I"));
    const auto queue = reinterpret_cast<int (*)(void*, void*, int)>(MakeNativeAndroidThunk(w->queue, "(LLI)I"));
    const auto cancel = reinterpret_cast<int (*)(void*, void*, int)>(MakeNativeAndroidThunk(w->cancel, "(LLI)I"));
    const int result = dequeue(window, &nativeBuffer, &fence);
    if (result != 0) {
        std::fprintf(stderr, "[art-gralloc] dequeue failed %d\n", result);
        return false;
    }
    auto buffer = ArtGrallocTexture(nativeBuffer);
    const auto* description = static_cast<const ImageBuffer*>(nativeBuffer);
    if (!buffer || fence >= 0 || description->width != width || description->height != height) {
        cancel(window, nativeBuffer, fence);
        return false;
    }
    const auto create = Angle<PFNEGLCREATEIMAGEKHRPROC>("eglCreateImageKHR");
    const auto destroy = Angle<PFNEGLDESTROYIMAGEKHRPROC>("eglDestroyImageKHR");
    const EGLint attributes[]{EGL_NONE};
    const auto image = create(display, EGL_NO_CONTEXT, EGL_D3D11_TEXTURE_ANGLE, buffer->Texture(), attributes);
    if (image == EGL_NO_IMAGE_KHR) {
        cancel(window, nativeBuffer, -1);
        return false;
    }
    const auto get = Angle<decltype(&glGetIntegerv)>("glGetIntegerv", false);
    const auto genTexture = Angle<decltype(&glGenTextures)>("glGenTextures", false);
    const auto bindTexture = Angle<decltype(&glBindTexture)>("glBindTexture", false);
    const auto genFbo = Angle<decltype(&glGenFramebuffers)>("glGenFramebuffers", false);
    const auto bindFbo = Angle<decltype(&glBindFramebuffer)>("glBindFramebuffer", false);
    const auto imageTarget = Angle<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>("glEGLImageTargetTexture2DOES", false);
    const auto attach = Angle<decltype(&glFramebufferTexture2D)>("glFramebufferTexture2D", false);
    const auto blit = Angle<decltype(&glBlitFramebuffer)>("glBlitFramebuffer", false);
    const auto finish = Angle<decltype(&glFinish)>("glFinish", false);
    const auto status = Angle<decltype(&glCheckFramebufferStatus)>("glCheckFramebufferStatus", false);
    const auto deleteFbo = Angle<decltype(&glDeleteFramebuffers)>("glDeleteFramebuffers", false);
    const auto deleteTexture = Angle<decltype(&glDeleteTextures)>("glDeleteTextures", false);
    const auto enabled = Angle<decltype(&glIsEnabled)>("glIsEnabled", false);
    const auto disable = Angle<decltype(&glDisable)>("glDisable", false);
    const auto enable = Angle<decltype(&glEnable)>("glEnable", false);
    GLint oldTexture = 0, oldDraw = 0, oldRead = 0;
    get(GL_TEXTURE_BINDING_2D, &oldTexture);
    get(GL_DRAW_FRAMEBUFFER_BINDING, &oldDraw);
    get(GL_READ_FRAMEBUFFER_BINDING, &oldRead);
    GLuint texture = 0, framebuffer = 0;
    genTexture(1, &texture);
    bindTexture(GL_TEXTURE_2D, texture);
    imageTarget(GL_TEXTURE_2D, image);
    genFbo(1, &framebuffer);
    bindFbo(GL_DRAW_FRAMEBUFFER, framebuffer);
    attach(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    const bool complete = status(GL_DRAW_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    const bool scissor = enabled(GL_SCISSOR_TEST) == GL_TRUE;
    if (complete) {
        disable(GL_SCISSOR_TEST);
        bindFbo(GL_READ_FRAMEBUFFER, 0);
        // Android native-buffer textures and the ANGLE pbuffer use opposite
        // vertical origins. Convert here on the GPU before handing the image to
        // a native-buffer texture consumer (including Flutter external images).
        blit(0, 0, width, height, 0, height, width, 0, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        finish(); // Synchronous producer: queue receives no Android sync_file fence.
    }
    if (scissor)
        enable(GL_SCISSOR_TEST);
    bindFbo(GL_DRAW_FRAMEBUFFER, oldDraw);
    bindFbo(GL_READ_FRAMEBUFFER, oldRead);
    bindTexture(GL_TEXTURE_2D, oldTexture);
    deleteFbo(1, &framebuffer);
    deleteTexture(1, &texture);
    destroy(display, image);
    if (!complete) {
        cancel(window, nativeBuffer, -1);
        return false;
    }
    if (queue(window, nativeBuffer, -1) != 0)
        return false;
    static std::atomic_uint frames{0};
    if (++frames <= 4)
        std::fprintf(stderr, "[art-gralloc] HWUI GPU frame %ux%u -> image BufferQueue: %s\n", width, height,
                     Angle<decltype(&glGetString)>("glGetString", false)(GL_RENDERER));
    return true;
}
}
