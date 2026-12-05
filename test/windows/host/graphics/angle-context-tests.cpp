#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <EGL/eglext_angle.h>
#include <GLES2/gl2.h>

#include <array>
#include <atomic>
#include <cstdio>
#include <semaphore>
#include <stdexcept>
#include <thread>

namespace {
void Check(bool value, const char* message)
{
    if (!value)
        throw std::runtime_error(message);
}

struct Display {
    EGLDisplay handle = EGL_NO_DISPLAY;
    std::array<EGLContext, 2> contexts{EGL_NO_CONTEXT, EGL_NO_CONTEXT};
    std::array<EGLSurface, 2> surfaces{EGL_NO_SURFACE, EGL_NO_SURFACE};

    ~Display()
    {
        if (handle == EGL_NO_DISPLAY)
            return;
        eglMakeCurrent(handle, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        for (const auto context : contexts)
            if (context != EGL_NO_CONTEXT)
                eglDestroyContext(handle, context);
        for (const auto surface : surfaces)
            if (surface != EGL_NO_SURFACE)
                eglDestroySurface(handle, surface);
        eglTerminate(handle);
        eglReleaseThread();
    }
};

GLuint Shader(GLenum type, const char* source)
{
    const auto shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint compiled = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    Check(compiled == GL_TRUE, "Cannot compile context-switch test shader");
    return shader;
}
}

int main()
try {
    Display display;
    const auto platform =
        reinterpret_cast<PFNEGLGETPLATFORMDISPLAYEXTPROC>(eglGetProcAddress("eglGetPlatformDisplayEXT"));
    Check(platform != nullptr, "ANGLE platform display is unavailable");
    const EGLint backend[]{EGL_PLATFORM_ANGLE_TYPE_ANGLE, EGL_PLATFORM_ANGLE_TYPE_D3D11_ANGLE,
                           EGL_PLATFORM_ANGLE_DEVICE_TYPE_ANGLE, EGL_PLATFORM_ANGLE_DEVICE_TYPE_D3D_WARP_ANGLE,
                           EGL_NONE};
    display.handle = platform(EGL_PLATFORM_ANGLE_ANGLE, EGL_DEFAULT_DISPLAY, backend);
    Check(display.handle != EGL_NO_DISPLAY && eglInitialize(display.handle, nullptr, nullptr),
          "Cannot start D3D11 WARP");
    Check(eglBindAPI(EGL_OPENGL_ES_API), "Cannot bind GLES");
    const EGLint attributes[]{EGL_SURFACE_TYPE,
                              EGL_PBUFFER_BIT,
                              EGL_RENDERABLE_TYPE,
                              EGL_OPENGL_ES2_BIT,
                              EGL_RED_SIZE,
                              8,
                              EGL_GREEN_SIZE,
                              8,
                              EGL_BLUE_SIZE,
                              8,
                              EGL_ALPHA_SIZE,
                              8,
                              EGL_NONE};
    EGLConfig config = nullptr;
    EGLint count = 0;
    Check(eglChooseConfig(display.handle, attributes, &config, 1, &count) && count == 1,
          "Cannot choose pbuffer config");
    const EGLint contextAttributes[]{EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE};
    const EGLint size[]{EGL_WIDTH, 4, EGL_HEIGHT, 4, EGL_NONE};
    for (size_t i = 0; i < display.contexts.size(); ++i) {
        display.contexts[i] = eglCreateContext(display.handle, config, EGL_NO_CONTEXT, contextAttributes);
        display.surfaces[i] = eglCreatePbufferSurface(display.handle, config, size);
        Check(display.contexts[i] != EGL_NO_CONTEXT && display.surfaces[i] != EGL_NO_SURFACE,
              "Cannot create test contexts");
    }
    Check(eglMakeCurrent(display.handle, display.surfaces[0], display.surfaces[0], display.contexts[0]),
          "Cannot bind context A");
    const auto vertex =
        Shader(GL_VERTEX_SHADER, "attribute vec2 position; void main(){gl_Position=vec4(position,0.,1.);}");
    const auto fragment =
        Shader(GL_FRAGMENT_SHADER, "precision mediump float; uniform vec4 color; void main(){gl_FragColor=color;}");
    const auto program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glBindAttribLocation(program, 0, "position");
    glLinkProgram(program);
    GLint linked = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    Check(linked == GL_TRUE, "Cannot link test program");
    glUseProgram(program);
    const auto color = glGetUniformLocation(program, "color");
    Check(color >= 0, "Cannot locate test color uniform");
    glUniform4f(color, 1, 0, 0, 1);
    const GLfloat triangle[]{-1, -1, 3, -1, -1, 3};
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, triangle);
    glEnableVertexAttribArray(0);
    glViewport(0, 0, 4, 4);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    Check(glGetError() == GL_NO_ERROR, "Initial draw failed");

    Check(eglMakeCurrent(display.handle, display.surfaces[1], display.surfaces[1], display.contexts[1]),
          "Cannot initialize context B");
    const auto otherVertex =
        Shader(GL_VERTEX_SHADER, "attribute vec2 position; void main(){gl_Position=vec4(position,0.,1.);}");
    const auto otherFragment =
        Shader(GL_FRAGMENT_SHADER, "precision mediump float; void main(){gl_FragColor=vec4(0.,0.,1.,1.);}");
    const auto otherProgram = glCreateProgram();
    glAttachShader(otherProgram, otherVertex);
    glAttachShader(otherProgram, otherFragment);
    glBindAttribLocation(otherProgram, 0, "position");
    glLinkProgram(otherProgram);
    glGetProgramiv(otherProgram, GL_LINK_STATUS, &linked);
    Check(linked == GL_TRUE, "Cannot link context B program");
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, triangle);
    glEnableVertexAttribArray(0);
    glViewport(0, 0, 4, 4);
    Check(eglMakeCurrent(display.handle, display.surfaces[0], display.surfaces[0], display.contexts[0]),
          "Cannot restore context A");

    std::binary_semaphore request(0), switched(0), drawn(0);
    std::atomic_bool valid = true;
    constexpr int Passes = 32;
    std::jthread other([&] {
        for (int pass = 0; pass < Passes; ++pass) {
            request.acquire();
            if (!eglMakeCurrent(display.handle, display.surfaces[1], display.surfaces[1], display.contexts[1]) ||
                glGetError() != GL_NO_ERROR)
                valid = false;
            glUseProgram(otherProgram);
            glDrawArrays(GL_TRIANGLES, 0, 3);
            std::array<GLubyte, 4> pixel{};
            glReadPixels(1, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel.data());
            if (glGetError() != GL_NO_ERROR || pixel != std::array<GLubyte, 4>{0, 0, 255, 255})
                valid = false;
            glUseProgram(0);
            switched.release();
            drawn.acquire();
            if (!eglMakeCurrent(display.handle, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT))
                valid = false;
        }
        eglReleaseThread();
    });
    for (int pass = 0; pass < Passes; ++pass) {
        const bool green = pass % 2 == 0;
        glUniform4f(color, green ? 0.0f : 1.0f, green ? 1.0f : 0.0f, 0, 1);
        request.release();
        switched.acquire();
        // Context A remains current on this thread while B becomes current on
        // another. D3D11's shared state cache must return to A before drawing.
        // Draw must be the first GLES operation after B drew with its own
        // program and then unbound it; a query must not mask restoration bugs.
        glDrawArrays(GL_TRIANGLES, 0, 3);
        std::array<GLubyte, 4> pixel{};
        glReadPixels(1, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel.data());
        const std::array<GLubyte, 4> expected{static_cast<GLubyte>(green ? 0 : 255),
                                              static_cast<GLubyte>(green ? 255 : 0), 0, 255};
        if (glGetError() != GL_NO_ERROR || pixel != expected)
            valid = false;
        drawn.release();
    }
    other.join();
    Check(eglMakeCurrent(display.handle, display.surfaces[1], display.surfaces[1], display.contexts[1]),
          "Cannot clean up context B");
    glDeleteProgram(otherProgram);
    glDeleteShader(otherVertex);
    glDeleteShader(otherFragment);
    Check(eglMakeCurrent(display.handle, display.surfaces[0], display.surfaces[0], display.contexts[0]),
          "Cannot clean up context A");
    glDeleteProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    Check(valid, "Cross-thread EGL context switching lost framebuffer state or pixels");
    std::puts("PASS D3D11 WARP: 32 cross-thread context switches retain framebuffer state and exact draw pixels");
    return 0;
}
catch (const std::exception& error) {
    std::fprintf(stderr, "FAIL ANGLE context switching: %s\n", error.what());
    return 1;
}
