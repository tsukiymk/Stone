#include "graphics/D3D11Buffer.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <EGL/eglext_angle.h>
#include <GLES2/gl2.h>
#include <GLES2/gl2ext.h>
#include <d3d11.h>
#include <algorithm>
#include <array>
#include <cstdio>
#include <stdexcept>

namespace {
void Check(bool value, const char* message)
{
    if (!value)
        throw std::runtime_error(message);
}

struct Display {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface surface = EGL_NO_SURFACE;

    ~Display()
    {
        if (display != EGL_NO_DISPLAY) {
            eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            if (context != EGL_NO_CONTEXT)
                eglDestroyContext(display, context);
            if (surface != EGL_NO_SURFACE)
                eglDestroySurface(display, surface);
            eglTerminate(display);
            eglReleaseThread();
        }
    }
};

template <class F> F Proc(const char* name)
{
    const auto result = reinterpret_cast<F>(eglGetProcAddress(name));
    Check(result != nullptr, name);
    return result;
}
}

int main()
try {
    Display egl;
    const EGLint platform[]{EGL_PLATFORM_ANGLE_TYPE_ANGLE, EGL_PLATFORM_ANGLE_TYPE_D3D11_ANGLE,
                            EGL_PLATFORM_ANGLE_DEVICE_TYPE_ANGLE, EGL_PLATFORM_ANGLE_DEVICE_TYPE_HARDWARE_ANGLE,
                            EGL_NONE};
    egl.display = Proc<PFNEGLGETPLATFORMDISPLAYEXTPROC>("eglGetPlatformDisplayEXT")(EGL_PLATFORM_ANGLE_ANGLE,
                                                                                    EGL_DEFAULT_DISPLAY, platform);
    Check(egl.display != EGL_NO_DISPLAY && eglInitialize(egl.display, nullptr, nullptr), "Hardware D3D11 display");
    const EGLint attributes[]{EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_NONE};
    EGLConfig config = nullptr;
    EGLint count = 0;
    Check(eglChooseConfig(egl.display, attributes, &config, 1, &count) && count == 1, "Hardware EGL config");
    const EGLint context[]{EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    const EGLint size[]{EGL_WIDTH, 4, EGL_HEIGHT, 4, EGL_NONE};
    egl.context = eglCreateContext(egl.display, config, EGL_NO_CONTEXT, context);
    egl.surface = eglCreatePbufferSurface(egl.display, config, size);
    Check(egl.context != EGL_NO_CONTEXT && egl.surface != EGL_NO_SURFACE &&
              eglMakeCurrent(egl.display, egl.surface, egl.surface, egl.context),
          "Hardware EGL context");
    EGLAttrib device = 0, d3d = 0;
    Check(Proc<PFNEGLQUERYDISPLAYATTRIBEXTPROC>("eglQueryDisplayAttribEXT")(egl.display, EGL_DEVICE_EXT, &device),
          "ANGLE display device");
    Check(Proc<PFNEGLQUERYDEVICEATTRIBEXTPROC>("eglQueryDeviceAttribEXT")(reinterpret_cast<EGLDeviceEXT>(device),
                                                                          EGL_D3D11_DEVICE_ANGLE, &d3d),
          "ANGLE D3D11 device");
    auto buffer = stone::windows::D3D11Buffer::Create(reinterpret_cast<ID3D11Device*>(d3d), 17, 9);
    Check(buffer->HardwareDevice(), "WARP does not establish hardware rendering");
    const auto create = Proc<PFNEGLCREATEIMAGEKHRPROC>("eglCreateImageKHR");
    const auto destroy = Proc<PFNEGLDESTROYIMAGEKHRPROC>("eglDestroyImageKHR");
    const auto bindImage = Proc<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>("glEGLImageTargetTexture2DOES");
    const EGLint imageAttributes[]{EGL_NONE};
    const auto image = create(egl.display, EGL_NO_CONTEXT, EGL_D3D11_TEXTURE_ANGLE, buffer->Texture(), imageAttributes);
    Check(image != EGL_NO_IMAGE_KHR, "Import native D3D11 texture as EGLImage");
    GLuint texture = 0, framebuffer = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    bindImage(GL_TEXTURE_2D, image);
    glGenFramebuffers(1, &framebuffer);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    Check(glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, "Imported texture framebuffer");
    for (int pass = 0; pass < 8; ++pass) {
        const bool green = pass % 2 == 0;
        glClearColor(green ? 0.0f : 1.0f, green ? 1.0f : 0.0f, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        glFinish();
        const auto pixels = buffer->ReadRgba();
        Check(pixels.size() == 17 * 9 * 4, "Readback dimensions");
        const std::array<uint8_t, 4> expected{static_cast<uint8_t>(green ? 0 : 255),
                                              static_cast<uint8_t>(green ? 255 : 0), 0, 255};
        for (size_t i = 0; i < pixels.size(); i += 4)
            Check(std::equal(expected.begin(), expected.end(), pixels.begin() + i), "GPU texture pixels");
    }
    Check(glGetError() == GL_NO_ERROR, "GPU import GL errors");
    std::vector<uint8_t> upload(17 * 9 * 4);
    for (size_t i = 0; i < upload.size(); ++i)
        upload[i] = static_cast<uint8_t>(i * 37);
    buffer->WriteRgba(upload);
    std::vector<uint8_t> sampled(upload.size());
    glReadPixels(0, 0, 17, 9, GL_RGBA, GL_UNSIGNED_BYTE, sampled.data());
    Check(glGetError() == GL_NO_ERROR && sampled == upload, "CPU upload visible through imported EGLImage");
    bool rejected = false;
    try {
        buffer->WriteRgba(std::span<const uint8_t>(upload).first(upload.size() - 1));
    }
    catch (const std::invalid_argument&) {
        rejected = true;
    }
    Check(rejected && buffer->ReadRgba() == upload, "Rejected upload preserves GPU pixels");
    std::printf("PASS hardware D3D11 native texture -> EGLImage -> GPU draw -> exact RGBA readback: %s\n",
                reinterpret_cast<const char*>(glGetString(GL_RENDERER)));
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &texture);
    Check(destroy(egl.display, image), "Release GPU EGLImage");
    return 0;
}
catch (const std::exception& error) {
    std::fprintf(stderr, "FAIL hardware GPU buffer: %s (EGL %#x)\n", error.what(), eglGetError());
    return 1;
}
