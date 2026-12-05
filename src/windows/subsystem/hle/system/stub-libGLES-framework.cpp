// Supplemental Android framework imports, typed against the checked-in Khronos headers.
#include "abi/TypedAndroidImport.h"
#include "../../../host/graphics/GlSurface.h"
#include <windows.h>
#include <EGL/egl.h>
#include <atomic>
#include <cstdio>
#define GL_GLEXT_PROTOTYPES 1
#define GL_GLES_PROTOTYPES 1
#include <GLES/gl.h>
#include <GLES/glext.h>
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>
#include <GLES2/gl2ext_angle.h>

namespace stone::windows {
namespace {
int TraceDrawMode()
{
    static const int mode = [] {
        wchar_t value[2]{};
        if (GetEnvironmentVariableW(L"STONE_TRACE_GL_DRAWS", value, 2) != 1)
            return 0;
        return value[0] == L'1' ? 1 : value[0] == L'2' ? 2 : 0;
    }();
    return mode;
}

thread_local EGLContext requestedContext = EGL_NO_CONTEXT;
thread_local GLint requestedProgram = -1;

void GL_APIENTRY ObserveUseProgram(GLuint program)
{
    static const auto use = reinterpret_cast<PFNGLUSEPROGRAMPROC>(WindowsAngleExport(false, "glUseProgram"));
    static const auto current =
        reinterpret_cast<PFNEGLGETCURRENTCONTEXTPROC>(WindowsAngleExport(true, "eglGetCurrentContext"));
    requestedContext = current();
    requestedProgram = static_cast<GLint>(program);
    std::fprintf(stderr, "[android-gl-use] tid=%lu context=%p requested-program=%u\n", GetCurrentThreadId(),
                 requestedContext, program);
    use(program);
}

template <class F, int Tag> struct DrawObservation;

template <int Tag, class... Args> struct DrawObservation<void(GL_APIENTRY*)(Args...), Tag> {
    using Function = void(GL_APIENTRY*)(Args...);
    inline static std::atomic<Function> targetFunction{nullptr};
    inline static std::atomic<const char*> command{nullptr};
    inline static std::atomic<unsigned> samples{0};

    static void GL_APIENTRY Call(Args... args)
    {
        static const auto query = reinterpret_cast<PFNGLGETINTEGERVPROC>(WindowsAngleExport(false, "glGetIntegerv"));
        static const auto current =
            reinterpret_cast<PFNEGLGETCURRENTCONTEXTPROC>(WindowsAngleExport(true, "eglGetCurrentContext"));
        GLint program = -1;
        const auto context = current();
        if (TraceDrawMode() == 1)
            query(GL_CURRENT_PROGRAM, &program);
        else if (context == requestedContext)
            program = requestedProgram;
        if (samples.fetch_add(1, std::memory_order_relaxed) < 64 || program == 0)
            std::fprintf(stderr, "[android-gl-draw] tid=%lu context=%p %s %s=%d\n", GetCurrentThreadId(), context,
                         command.load(std::memory_order_relaxed),
                         TraceDrawMode() == 1 ? "program" : "requested-program", program);
        targetFunction.load(std::memory_order_relaxed)(args...);
    }
};

void GL_APIENTRY ObserveLinkProgram(GLuint program)
{
    static const auto link = reinterpret_cast<PFNGLLINKPROGRAMPROC>(WindowsAngleExport(false, "glLinkProgram"));
    static const auto query = reinterpret_cast<PFNGLGETPROGRAMIVPROC>(WindowsAngleExport(false, "glGetProgramiv"));
    static const auto info =
        reinterpret_cast<PFNGLGETPROGRAMINFOLOGPROC>(WindowsAngleExport(false, "glGetProgramInfoLog"));
    link(program);
    if (TraceDrawMode() == 2) {
        std::fprintf(stderr, "[android-gl-link] tid=%lu requested-program=%u\n", GetCurrentThreadId(), program);
        return;
    }
    GLint status = 0;
    query(program, GL_LINK_STATUS, &status);
    char message[1024]{};
    if (!status)
        info(program, sizeof(message), nullptr, message);
    std::fprintf(stderr, "[android-gl-link] tid=%lu program=%u linked=%d %s\n", GetCurrentThreadId(), program, status,
                 message);
}

template <class F, int Tag> struct Readback;

template <int Tag, class... Args> struct Readback<void(GL_APIENTRY*)(Args...), Tag> {
    using Function = void(GL_APIENTRY*)(Args...);
    inline static std::atomic<Function> targetFunction{nullptr};

    static void GL_APIENTRY Call(Args... args)
    {
        RecordWindowsGlReadback();
        targetFunction.load(std::memory_order_relaxed)(args...);
    }
};
}

uintptr_t AndroidGlDiagnosticImport(std::string_view name, uintptr_t address, bool hostAbi)
{
    if (!TraceDrawMode())
        return 0;
    if (name == "glUseProgram") {
        const auto target = reinterpret_cast<uintptr_t>(&ObserveUseProgram);
        return hostAbi ? target : ImportAndroidScalars<decltype(&glUseProgram)>(name, target);
    }
    if (name == "glLinkProgram") {
        const auto target = reinterpret_cast<uintptr_t>(&ObserveLinkProgram);
        return hostAbi ? target : ImportAndroidScalars<decltype(&glLinkProgram)>(name, target);
    }
#define GL_DRAW(function)                                                                                              \
    if (name == #function) {                                                                                           \
        using Wrapped = DrawObservation<decltype(&function), __LINE__>;                                                \
        Wrapped::targetFunction.store(reinterpret_cast<decltype(&function)>(address), std::memory_order_relaxed);      \
        Wrapped::command.store(#function, std::memory_order_relaxed);                                                  \
        const auto target = reinterpret_cast<uintptr_t>(&Wrapped::Call);                                               \
        return hostAbi ? target : ImportAndroidScalars<decltype(&function)>(name, target);                             \
    }
    GL_DRAW(glDrawArrays)
    GL_DRAW(glDrawElements)
    GL_DRAW(glDrawArraysInstanced)
    GL_DRAW(glDrawElementsInstanced)
    GL_DRAW(glDrawRangeElements)
#undef GL_DRAW
    return 0;
}

uintptr_t AndroidGlReadImport(std::string_view name, uintptr_t address, bool hostAbi)
{
#define GL_READ(function)                                                                                              \
    if (name == #function) {                                                                                           \
        using Wrapped = Readback<decltype(&function), __LINE__>;                                                       \
        Wrapped::targetFunction.store(reinterpret_cast<decltype(&function)>(address), std::memory_order_relaxed);      \
        const auto target = reinterpret_cast<uintptr_t>(&Wrapped::Call);                                               \
        return hostAbi ? target : ImportAndroidScalars<decltype(&function)>(name, target);                             \
    }
    GL_READ(glReadPixels)
    GL_READ(glReadnPixels)
    GL_READ(glReadnPixelsEXT)
    GL_READ(glReadnPixelsKHR)
    GL_READ(glReadPixelsRobustANGLE)
    GL_READ(glReadnPixelsRobustANGLE)
#undef GL_READ
    return 0;
}

uintptr_t AndroidFrameworkGlImport(std::string_view name, uintptr_t address)
{
#define GL_BIND(function)                                                                                              \
    if (name == #function)                                                                                             \
        return ImportAndroidScalars<decltype(&function)>(name, address);
    GL_BIND(glActiveShaderProgram)
    GL_BIND(glAlphaFuncx)
    GL_BIND(glAlphaFuncxOES)
    GL_BIND(glBindFramebufferOES)
    GL_BIND(glBindImageTexture)
    GL_BIND(glBindProgramPipeline)
    GL_BIND(glBindRenderbufferOES)
    GL_BIND(glBindVertexBuffer)
    GL_BIND(glBlendBarrier)
    GL_BIND(glBlendEquationi)
    GL_BIND(glBlendEquationiEXT)
    GL_BIND(glBlendEquationOES)
    GL_BIND(glBlendEquationSeparatei)
    GL_BIND(glBlendEquationSeparateiEXT)
    GL_BIND(glBlendEquationSeparateOES)
    GL_BIND(glBlendFunci)
    GL_BIND(glBlendFunciEXT)
    GL_BIND(glBlendFuncSeparatei)
    GL_BIND(glBlendFuncSeparateiEXT)
    GL_BIND(glBlendFuncSeparateOES)
    GL_BIND(glCheckFramebufferStatusOES)
    GL_BIND(glClearColorx)
    GL_BIND(glClearColorxOES)
    GL_BIND(glClearDepthfOES)
    GL_BIND(glClearDepthx)
    GL_BIND(glClearDepthxOES)
    GL_BIND(glClientActiveTexture)
    GL_BIND(glClipPlanef)
    GL_BIND(glClipPlanefOES)
    GL_BIND(glClipPlanex)
    GL_BIND(glClipPlanexOES)
    GL_BIND(glColor4f)
    GL_BIND(glColor4ub)
    GL_BIND(glColor4x)
    GL_BIND(glColor4xOES)
    GL_BIND(glColorMaski)
    GL_BIND(glColorMaskiEXT)
    GL_BIND(glColorPointer)
    GL_BIND(glCopyImageSubData)
    GL_BIND(glCopyImageSubDataEXT)
    GL_BIND(glCreateShaderProgramv)
    GL_BIND(glCurrentPaletteMatrixOES)
    GL_BIND(glDebugMessageControl)
    GL_BIND(glDebugMessageInsert)
    GL_BIND(glDeleteFramebuffersOES)
    GL_BIND(glDeleteProgramPipelines)
    GL_BIND(glDeleteRenderbuffersOES)
    GL_BIND(glDepthRangefOES)
    GL_BIND(glDepthRangex)
    GL_BIND(glDepthRangexOES)
    GL_BIND(glDisableClientState)
    GL_BIND(glDisablei)
    GL_BIND(glDisableiEXT)
    GL_BIND(glDispatchComputeIndirect)
    GL_BIND(glDrawElementsBaseVertex)
    GL_BIND(glDrawElementsInstancedBaseVertex)
    GL_BIND(glDrawRangeElementsBaseVertex)
    GL_BIND(glDrawTexfOES)
    GL_BIND(glDrawTexfvOES)
    GL_BIND(glDrawTexiOES)
    GL_BIND(glDrawTexivOES)
    GL_BIND(glDrawTexsOES)
    GL_BIND(glDrawTexsvOES)
    GL_BIND(glDrawTexxOES)
    GL_BIND(glDrawTexxvOES)
    GL_BIND(glEnableClientState)
    GL_BIND(glEnablei)
    GL_BIND(glEnableiEXT)
    GL_BIND(glFogf)
    GL_BIND(glFogfv)
    GL_BIND(glFogx)
    GL_BIND(glFogxOES)
    GL_BIND(glFogxv)
    GL_BIND(glFogxvOES)
    GL_BIND(glFramebufferParameteri)
    GL_BIND(glFramebufferRenderbufferOES)
    GL_BIND(glFramebufferTexture)
    GL_BIND(glFramebufferTexture2DOES)
    GL_BIND(glFramebufferTextureEXT)
    GL_BIND(glFrustumf)
    GL_BIND(glFrustumfOES)
    GL_BIND(glFrustumx)
    GL_BIND(glFrustumxOES)
    GL_BIND(glGenerateMipmapOES)
    GL_BIND(glGenFramebuffersOES)
    GL_BIND(glGenProgramPipelines)
    GL_BIND(glGenRenderbuffersOES)
    GL_BIND(glGetBooleani_v)
    GL_BIND(glGetClipPlanef)
    GL_BIND(glGetClipPlanefOES)
    GL_BIND(glGetClipPlanex)
    GL_BIND(glGetClipPlanexOES)
    GL_BIND(glGetFixedv)
    GL_BIND(glGetFixedvOES)
    GL_BIND(glGetFramebufferAttachmentParameterivOES)
    GL_BIND(glGetFramebufferParameteriv)
    GL_BIND(glGetGraphicsResetStatus)
    GL_BIND(glGetLightfv)
    GL_BIND(glGetLightxv)
    GL_BIND(glGetLightxvOES)
    GL_BIND(glGetMaterialfv)
    GL_BIND(glGetMaterialxv)
    GL_BIND(glGetMaterialxvOES)
    GL_BIND(glGetnUniformfv)
    GL_BIND(glGetnUniformiv)
    GL_BIND(glGetnUniformuiv)
    GL_BIND(glGetProgramInterfaceiv)
    GL_BIND(glGetProgramPipelineInfoLog)
    GL_BIND(glGetProgramPipelineiv)
    GL_BIND(glGetProgramResourceIndex)
    GL_BIND(glGetProgramResourceiv)
    GL_BIND(glGetProgramResourceLocation)
    GL_BIND(glGetRenderbufferParameterivOES)
    GL_BIND(glGetSamplerParameterIiv)
    GL_BIND(glGetSamplerParameterIivEXT)
    GL_BIND(glGetSamplerParameterIuiv)
    GL_BIND(glGetSamplerParameterIuivEXT)
    GL_BIND(glGetTexEnvfv)
    GL_BIND(glGetTexEnviv)
    GL_BIND(glGetTexEnvxv)
    GL_BIND(glGetTexEnvxvOES)
    GL_BIND(glGetTexGenfvOES)
    GL_BIND(glGetTexGenivOES)
    GL_BIND(glGetTexGenxvOES)
    GL_BIND(glGetTexParameterIiv)
    GL_BIND(glGetTexParameterIivEXT)
    GL_BIND(glGetTexParameterIuiv)
    GL_BIND(glGetTexParameterIuivEXT)
    GL_BIND(glGetTexParameterxv)
    GL_BIND(glGetTexParameterxvOES)
    GL_BIND(glIsEnabledi)
    GL_BIND(glIsEnablediEXT)
    GL_BIND(glIsFramebufferOES)
    GL_BIND(glIsProgramPipeline)
    GL_BIND(glIsRenderbufferOES)
    GL_BIND(glLightf)
    GL_BIND(glLightfv)
    GL_BIND(glLightModelf)
    GL_BIND(glLightModelfv)
    GL_BIND(glLightModelx)
    GL_BIND(glLightModelxOES)
    GL_BIND(glLightModelxv)
    GL_BIND(glLightModelxvOES)
    GL_BIND(glLightx)
    GL_BIND(glLightxOES)
    GL_BIND(glLightxv)
    GL_BIND(glLightxvOES)
    GL_BIND(glLineWidthx)
    GL_BIND(glLineWidthxOES)
    GL_BIND(glLoadIdentity)
    GL_BIND(glLoadMatrixf)
    GL_BIND(glLoadMatrixx)
    GL_BIND(glLoadMatrixxOES)
    GL_BIND(glLoadPaletteFromModelViewMatrixOES)
    GL_BIND(glLogicOp)
    GL_BIND(glMaterialf)
    GL_BIND(glMaterialfv)
    GL_BIND(glMaterialx)
    GL_BIND(glMaterialxOES)
    GL_BIND(glMaterialxv)
    GL_BIND(glMaterialxvOES)
    GL_BIND(glMatrixIndexPointerOES)
    GL_BIND(glMatrixMode)
    GL_BIND(glMinSampleShading)
    GL_BIND(glMinSampleShadingOES)
    GL_BIND(glMultiTexCoord4f)
    GL_BIND(glMultiTexCoord4x)
    GL_BIND(glMultiTexCoord4xOES)
    GL_BIND(glMultMatrixf)
    GL_BIND(glMultMatrixx)
    GL_BIND(glMultMatrixxOES)
    GL_BIND(glNormal3f)
    GL_BIND(glNormal3x)
    GL_BIND(glNormal3xOES)
    GL_BIND(glNormalPointer)
    GL_BIND(glOrthof)
    GL_BIND(glOrthofOES)
    GL_BIND(glOrthox)
    GL_BIND(glOrthoxOES)
    GL_BIND(glPatchParameteri)
    GL_BIND(glPatchParameteriEXT)
    GL_BIND(glPointParameterf)
    GL_BIND(glPointParameterfv)
    GL_BIND(glPointParameterx)
    GL_BIND(glPointParameterxOES)
    GL_BIND(glPointParameterxv)
    GL_BIND(glPointParameterxvOES)
    GL_BIND(glPointSize)
    GL_BIND(glPointSizePointerOES)
    GL_BIND(glPointSizex)
    GL_BIND(glPointSizexOES)
    GL_BIND(glPolygonOffsetx)
    GL_BIND(glPolygonOffsetxOES)
    GL_BIND(glPopDebugGroup)
    GL_BIND(glPopMatrix)
    GL_BIND(glPrimitiveBoundingBox)
    GL_BIND(glPrimitiveBoundingBoxEXT)
    GL_BIND(glProgramUniform1f)
    GL_BIND(glProgramUniform1fv)
    GL_BIND(glProgramUniform1i)
    GL_BIND(glProgramUniform1iv)
    GL_BIND(glProgramUniform1ui)
    GL_BIND(glProgramUniform1uiv)
    GL_BIND(glProgramUniform2f)
    GL_BIND(glProgramUniform2fv)
    GL_BIND(glProgramUniform2i)
    GL_BIND(glProgramUniform2iv)
    GL_BIND(glProgramUniform2ui)
    GL_BIND(glProgramUniform2uiv)
    GL_BIND(glProgramUniform3f)
    GL_BIND(glProgramUniform3fv)
    GL_BIND(glProgramUniform3i)
    GL_BIND(glProgramUniform3iv)
    GL_BIND(glProgramUniform3ui)
    GL_BIND(glProgramUniform3uiv)
    GL_BIND(glProgramUniform4f)
    GL_BIND(glProgramUniform4fv)
    GL_BIND(glProgramUniform4i)
    GL_BIND(glProgramUniform4iv)
    GL_BIND(glProgramUniform4ui)
    GL_BIND(glProgramUniform4uiv)
    GL_BIND(glProgramUniformMatrix2fv)
    GL_BIND(glProgramUniformMatrix2x3fv)
    GL_BIND(glProgramUniformMatrix2x4fv)
    GL_BIND(glProgramUniformMatrix3fv)
    GL_BIND(glProgramUniformMatrix3x2fv)
    GL_BIND(glProgramUniformMatrix3x4fv)
    GL_BIND(glProgramUniformMatrix4fv)
    GL_BIND(glProgramUniformMatrix4x2fv)
    GL_BIND(glProgramUniformMatrix4x3fv)
    GL_BIND(glPushDebugGroup)
    GL_BIND(glPushMatrix)
    GL_BIND(glQueryMatrixxOES)
    GL_BIND(glReadnPixels)
    GL_BIND(glRenderbufferStorageOES)
    GL_BIND(glRotatef)
    GL_BIND(glRotatex)
    GL_BIND(glRotatexOES)
    GL_BIND(glSampleCoveragex)
    GL_BIND(glSampleCoveragexOES)
    GL_BIND(glSamplerParameterIiv)
    GL_BIND(glSamplerParameterIivEXT)
    GL_BIND(glSamplerParameterIuiv)
    GL_BIND(glSamplerParameterIuivEXT)
    GL_BIND(glScalef)
    GL_BIND(glScalex)
    GL_BIND(glScalexOES)
    GL_BIND(glShadeModel)
    GL_BIND(glTexBufferEXT)
    GL_BIND(glTexBufferRangeEXT)
    GL_BIND(glTexCoordPointer)
    GL_BIND(glTexEnvf)
    GL_BIND(glTexEnvfv)
    GL_BIND(glTexEnvi)
    GL_BIND(glTexEnviv)
    GL_BIND(glTexEnvx)
    GL_BIND(glTexEnvxOES)
    GL_BIND(glTexEnvxv)
    GL_BIND(glTexEnvxvOES)
    GL_BIND(glTexGenfOES)
    GL_BIND(glTexGenfvOES)
    GL_BIND(glTexGeniOES)
    GL_BIND(glTexGenivOES)
    GL_BIND(glTexGenxOES)
    GL_BIND(glTexGenxvOES)
    GL_BIND(glTexParameterIiv)
    GL_BIND(glTexParameterIivEXT)
    GL_BIND(glTexParameterIuiv)
    GL_BIND(glTexParameterIuivEXT)
    GL_BIND(glTexParameterx)
    GL_BIND(glTexParameterxOES)
    GL_BIND(glTexParameterxv)
    GL_BIND(glTexParameterxvOES)
    GL_BIND(glTexStorage3DMultisample)
    GL_BIND(glTexStorage3DMultisampleOES)
    GL_BIND(glTranslatef)
    GL_BIND(glTranslatex)
    GL_BIND(glTranslatexOES)
    GL_BIND(glUseProgramStages)
    GL_BIND(glValidateProgramPipeline)
    GL_BIND(glVertexAttribBinding)
    GL_BIND(glVertexAttribFormat)
    GL_BIND(glVertexAttribIFormat)
    GL_BIND(glVertexBindingDivisor)
    GL_BIND(glVertexPointer)
    GL_BIND(glWeightPointerOES)

    GL_BIND(glBeginPixelLocalStorageANGLE)
    GL_BIND(glBlendEquationiOES)
    GL_BIND(glBlendEquationSeparateiOES)
    GL_BIND(glBlendFunciOES)
    GL_BIND(glBlendFuncSeparateiOES)
    GL_BIND(glColorMaskiOES)
    GL_BIND(glCompressedTexImage2DRobustANGLE)
    GL_BIND(glCompressedTexImage3DRobustANGLE)
    GL_BIND(glCompressedTexSubImage2DRobustANGLE)
    GL_BIND(glCompressedTexSubImage3DRobustANGLE)
    GL_BIND(glCopySubTextureCHROMIUM)
    GL_BIND(glCopyTextureCHROMIUM)
    GL_BIND(glDisableExtensionANGLE)
    GL_BIND(glDisableiOES)
    GL_BIND(glEnableiOES)
    GL_BIND(glEndPixelLocalStorageANGLE)
    GL_BIND(glFramebufferMemorylessPixelLocalStorageANGLE)
    GL_BIND(glFramebufferPixelLocalClearValuefvANGLE)
    GL_BIND(glFramebufferPixelLocalClearValueivANGLE)
    GL_BIND(glFramebufferPixelLocalClearValueuivANGLE)
    GL_BIND(glFramebufferPixelLocalStorageInterruptANGLE)
    GL_BIND(glFramebufferPixelLocalStorageRestoreANGLE)
    GL_BIND(glFramebufferTexture2DMultisampleEXT)
    GL_BIND(glFramebufferTextureMultiviewOVR)
    GL_BIND(glFramebufferTexturePixelLocalStorageANGLE)
    GL_BIND(glGetActiveUniformBlockivRobustANGLE)
    GL_BIND(glGetBooleani_vRobustANGLE)
    GL_BIND(glGetBooleanvRobustANGLE)
    GL_BIND(glGetBufferParameteri64vRobustANGLE)
    GL_BIND(glGetBufferParameterivRobustANGLE)
    GL_BIND(glGetBufferPointervRobustANGLE)
    GL_BIND(glGetFenceivNV)
    GL_BIND(glGetFloatvRobustANGLE)
    GL_BIND(glGetFragDataIndexEXT)
    GL_BIND(glGetFramebufferAttachmentParameterivRobustANGLE)
    GL_BIND(glGetFramebufferParameterivRobustANGLE)
    GL_BIND(glGetFramebufferPixelLocalStorageParameterfvANGLE)
    GL_BIND(glGetFramebufferPixelLocalStorageParameterfvRobustANGLE)
    GL_BIND(glGetFramebufferPixelLocalStorageParameterivANGLE)
    GL_BIND(glGetFramebufferPixelLocalStorageParameterivRobustANGLE)
    GL_BIND(glGetInteger64i_vRobustANGLE)
    GL_BIND(glGetInteger64vRobustANGLE)
    GL_BIND(glGetIntegeri_vRobustANGLE)
    GL_BIND(glGetIntegervRobustANGLE)
    GL_BIND(glGetInternalformativRobustANGLE)
    GL_BIND(glGetMultisamplefvRobustANGLE)
    GL_BIND(glGetnUniformfvRobustANGLE)
    GL_BIND(glGetnUniformivRobustANGLE)
    GL_BIND(glGetnUniformuivRobustANGLE)
    GL_BIND(glGetPointervRobustANGLERobustANGLE)
    GL_BIND(glGetProgramInterfaceivRobustANGLE)
    GL_BIND(glGetProgramivRobustANGLE)
    GL_BIND(glGetQueryivRobustANGLE)
    GL_BIND(glGetQueryObjecti64vRobustANGLE)
    GL_BIND(glGetQueryObjectivRobustANGLE)
    GL_BIND(glGetQueryObjectui64vRobustANGLE)
    GL_BIND(glGetQueryObjectuivRobustANGLE)
    GL_BIND(glGetRenderbufferParameterivRobustANGLE)
    GL_BIND(glGetSamplerParameterfvRobustANGLE)
    GL_BIND(glGetSamplerParameterIivRobustANGLE)
    GL_BIND(glGetSamplerParameterIuivRobustANGLE)
    GL_BIND(glGetSamplerParameterivRobustANGLE)
    GL_BIND(glGetShaderivRobustANGLE)
    GL_BIND(glGetTexLevelParameterfvANGLE)
    GL_BIND(glGetTexLevelParameterfvRobustANGLE)
    GL_BIND(glGetTexLevelParameterivANGLE)
    GL_BIND(glGetTexLevelParameterivRobustANGLE)
    GL_BIND(glGetTexParameterfvRobustANGLE)
    GL_BIND(glGetTexParameterIivRobustANGLE)
    GL_BIND(glGetTexParameterIuivRobustANGLE)
    GL_BIND(glGetTexParameterivRobustANGLE)
    GL_BIND(glGetTranslatedShaderSourceANGLE)
    GL_BIND(glGetUniformfvRobustANGLE)
    GL_BIND(glGetUniformivRobustANGLE)
    GL_BIND(glGetUniformuivRobustANGLE)
    GL_BIND(glGetVertexAttribfvRobustANGLE)
    GL_BIND(glGetVertexAttribIivRobustANGLE)
    GL_BIND(glGetVertexAttribIuivRobustANGLE)
    GL_BIND(glGetVertexAttribivRobustANGLE)
    GL_BIND(glGetVertexAttribPointervRobustANGLE)
    GL_BIND(glIsEnablediOES)
    GL_BIND(glMaxShaderCompilerThreadsKHR)
    GL_BIND(glPixelLocalStorageBarrierANGLE)
    GL_BIND(glPolygonModeANGLE)
    GL_BIND(glPolygonOffsetClampEXT)
    GL_BIND(glProvokingVertexANGLE)
    GL_BIND(glReadnPixelsRobustANGLE)
    GL_BIND(glReadPixelsRobustANGLE)
    GL_BIND(glRenderbufferStorageMultisampleEXT)
    GL_BIND(glSamplerParameterfvRobustANGLE)
    GL_BIND(glSamplerParameterIivRobustANGLE)
    GL_BIND(glSamplerParameterIuivRobustANGLE)
    GL_BIND(glSamplerParameterivRobustANGLE)
    GL_BIND(glTexImage2DRobustANGLE)
    GL_BIND(glTexImage3DRobustANGLE)
    GL_BIND(glTexParameterfvRobustANGLE)
    GL_BIND(glTexParameterIivRobustANGLE)
    GL_BIND(glTexParameterIuivRobustANGLE)
    GL_BIND(glTexParameterivRobustANGLE)
    GL_BIND(glTexSubImage2DRobustANGLE)
    GL_BIND(glTexSubImage3DRobustANGLE)
#undef GL_BIND
    return 0;
}
}
