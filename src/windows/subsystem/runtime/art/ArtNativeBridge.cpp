#include "ArtNativeBridge.h"
#include "ArtJni.h"
#include "ArtNativeBridgeMethods.h"
#include "loader/AndroidLibraryState.h"
#include "abi/TypedAndroidImport.h"

#include <atomic>
#include <cstdarg>
#include <map>

namespace stone::windows {
using namespace android_libraries;

namespace {
std::atomic<bool> enabled{false};
std::atomic<unsigned> installedHooks{0};
std::atomic<bool> healthy{true};
JNINativeInterface_ environmentTable{};
JNIInvokeInterface_ vmTable{};

struct Environment {
    JNIEnv value{&environmentTable};
    JNIEnv* original = nullptr;
};

thread_local Environment environment;

struct Vm {
    JavaVM value{&vmTable};
    JavaVM* original = nullptr;
} vm;

void Remember(jmethodID method, const char* signature)
{
    if (method && signature) {
        const std::lock_guard lock(Process().signaturesMutex);
        Process().signatures.try_emplace(method, signature);
    }
}

template <auto Member, class R, class... A> auto Forward(R (JNICALL* JNINativeInterface_::*)(JNIEnv*, A...))
{
    return +[](JNIEnv* env, A... args) -> R {
        return ArtJni<Member>(ArtNativeBridgeOriginal(env), args...);
    };
}

std::vector<jvalue> Values(jmethodID method, va_list input)
{
    std::string signature;
    {
        const std::lock_guard lock(Process().signaturesMutex);
        const auto found = Process().signatures.find(method);
        if (found == Process().signatures.end())
            throw std::runtime_error("Native bridge has no signature for JNI varargs method");
        signature = found->second;
    }
    std::vector<jvalue> values;
    size_t offset = 1;
    while (offset < signature.size() && signature[offset] != ')') {
        jvalue value{};
        switch (ReadArm64JniType(signature, offset, false)) {
        case 'L':
            value.l = va_arg(input, jobject);
            break;
        case 'Z':
            value.z = static_cast<jboolean>(va_arg(input, int));
            break;
        case 'B':
            value.b = static_cast<jbyte>(va_arg(input, int));
            break;
        case 'C':
            value.c = static_cast<jchar>(va_arg(input, int));
            break;
        case 'S':
            value.s = static_cast<jshort>(va_arg(input, int));
            break;
        case 'I':
            value.i = va_arg(input, jint);
            break;
        case 'J':
            value.j = va_arg(input, jlong);
            break;
        case 'F':
            value.f = static_cast<jfloat>(va_arg(input, double));
            break;
        case 'D':
            value.d = va_arg(input, double);
            break;
        }
        values.push_back(value);
    }
    return values;
}

jint Attach(void** output, void* args, bool daemon)
{
    if (!output || !vm.original)
        return JNI_EINVAL;
    void* raw = nullptr;
    using Function = jint (*)(JavaVM*, void**, void*);
    const auto entry =
        daemon ? vm.original->functions->AttachCurrentThreadAsDaemon : vm.original->functions->AttachCurrentThread;
    const auto target =
        reinterpret_cast<Function>(MakeNativeAndroidThunk(reinterpret_cast<uintptr_t>(entry), "(LLL)I"));
    const auto result = target(vm.original, &raw, args);
    *output = result == JNI_OK ? ArtNativeBridgeEnvironment(static_cast<JNIEnv*>(raw)) : nullptr;
    return result;
}

void BindBridgeTables()
{
#define ENTRY(Member) environmentTable.Member = Forward<&JNINativeInterface_::Member>(&JNINativeInterface_::Member)
    ENTRY(GetVersion);
    ENTRY(DefineClass);
    ENTRY(FindClass);
    ENTRY(FromReflectedMethod);
    ENTRY(FromReflectedField);
    ENTRY(ToReflectedMethod);
    ENTRY(GetSuperclass);
    ENTRY(IsAssignableFrom);
    ENTRY(ToReflectedField);
    ENTRY(Throw);
    ENTRY(ThrowNew);
    ENTRY(ExceptionOccurred);
    ENTRY(ExceptionDescribe);
    ENTRY(ExceptionClear);
    ENTRY(FatalError);
    ENTRY(PushLocalFrame);
    ENTRY(PopLocalFrame);
    ENTRY(NewGlobalRef);
    ENTRY(DeleteGlobalRef);
    ENTRY(DeleteLocalRef);
    ENTRY(IsSameObject);
    ENTRY(NewLocalRef);
    ENTRY(EnsureLocalCapacity);
    ENTRY(AllocObject);
    ENTRY(NewObjectA);
    ENTRY(GetObjectClass);
    ENTRY(IsInstanceOf);
    ENTRY(GetFieldID);
    ENTRY(GetStaticFieldID);
    ENTRY(NewString);
    ENTRY(GetStringLength);
    ENTRY(GetStringChars);
    ENTRY(ReleaseStringChars);
    ENTRY(NewStringUTF);
    ENTRY(GetStringUTFLength);
    ENTRY(GetStringUTFChars);
    ENTRY(ReleaseStringUTFChars);
    ENTRY(GetArrayLength);
    ENTRY(NewObjectArray);
    ENTRY(GetObjectArrayElement);
    ENTRY(SetObjectArrayElement);
    ENTRY(RegisterNatives);
    ENTRY(UnregisterNatives);
    ENTRY(MonitorEnter);
    ENTRY(MonitorExit);
    ENTRY(GetStringRegion);
    ENTRY(GetStringUTFRegion);
    ENTRY(GetPrimitiveArrayCritical);
    ENTRY(ReleasePrimitiveArrayCritical);
    ENTRY(GetStringCritical);
    ENTRY(ReleaseStringCritical);
    ENTRY(NewWeakGlobalRef);
    ENTRY(DeleteWeakGlobalRef);
    ENTRY(ExceptionCheck);
    ENTRY(NewDirectByteBuffer);
    ENTRY(GetDirectBufferAddress);
    ENTRY(GetDirectBufferCapacity);
    ENTRY(GetObjectRefType);
#define FIELDS(Type)                                                                                                   \
    ENTRY(Get##Type##Field);                                                                                           \
    ENTRY(Set##Type##Field);                                                                                           \
    ENTRY(GetStatic##Type##Field);                                                                                     \
    ENTRY(SetStatic##Type##Field)
    FIELDS(Object);
    FIELDS(Boolean);
    FIELDS(Byte);
    FIELDS(Char);
    FIELDS(Short);
    FIELDS(Int);
    FIELDS(Long);
    FIELDS(Float);
    FIELDS(Double);
#undef FIELDS
    environmentTable.GetLongField = +[](JNIEnv* env, jobject object, jfieldID field) -> jlong {
        const auto value = ArtJni<&JNINativeInterface_::GetLongField>(env, object, field);
        return ArtNativeBridgeMethodView(env, object, field, value);
    };
#define ARRAYS(Type)                                                                                                   \
    ENTRY(New##Type##Array);                                                                                           \
    ENTRY(Get##Type##ArrayElements);                                                                                   \
    ENTRY(Release##Type##ArrayElements);                                                                               \
    ENTRY(Get##Type##ArrayRegion);                                                                                     \
    ENTRY(Set##Type##ArrayRegion)
    ARRAYS(Boolean);
    ARRAYS(Byte);
    ARRAYS(Char);
    ARRAYS(Short);
    ARRAYS(Int);
    ARRAYS(Long);
    ARRAYS(Float);
    ARRAYS(Double);
#undef ARRAYS
#define METHODS(Type, Result)                                                                                          \
    ENTRY(Call##Type##MethodA);                                                                                        \
    ENTRY(CallStatic##Type##MethodA);                                                                                  \
    ENTRY(CallNonvirtual##Type##MethodA);                                                                              \
    environmentTable.Call##Type##MethodV =                                                                             \
        +[](JNIEnv* env, jobject object, jmethodID method, va_list args) -> Result {                                   \
        const auto values = Values(method, args);                                                                      \
        return ArtJni<&JNINativeInterface_::Call##Type##MethodA>(env, object, method, values.data());                  \
    };                                                                                                                 \
    environmentTable.CallStatic##Type##MethodV =                                                                       \
        +[](JNIEnv* env, jclass type, jmethodID method, va_list args) -> Result {                                      \
        const auto values = Values(method, args);                                                                      \
        return ArtJni<&JNINativeInterface_::CallStatic##Type##MethodA>(env, type, method, values.data());              \
    };                                                                                                                 \
    environmentTable.CallNonvirtual##Type##MethodV =                                                                   \
        +[](JNIEnv* env, jobject object, jclass type, jmethodID method, va_list args) -> Result {                      \
        const auto values = Values(method, args);                                                                      \
        return ArtJni<&JNINativeInterface_::CallNonvirtual##Type##MethodA>(env, object, type, method, values.data());  \
    };
    METHODS(Object, jobject);
    METHODS(Boolean, jboolean);
    METHODS(Byte, jbyte);
    METHODS(Char, jchar);
    METHODS(Short, jshort);
    METHODS(Int, jint);
    METHODS(Long, jlong);
    METHODS(Float, jfloat);
    METHODS(Double, jdouble);
    METHODS(Void, void);
#undef METHODS
#undef ENTRY
    environmentTable.NewObjectV = +[](JNIEnv* env, jclass type, jmethodID method, va_list args) -> jobject {
        const auto values = Values(method, args);
        return ArtJni<&JNINativeInterface_::NewObjectA>(env, type, method, values.data());
    };
    environmentTable.GetMethodID = +[](JNIEnv* env, jclass type, const char* name, const char* signature) {
        const auto method = ArtJni<&JNINativeInterface_::GetMethodID>(env, type, name, signature);
        Remember(method, signature);
        return method;
    };
    environmentTable.GetStaticMethodID = +[](JNIEnv* env, jclass type, const char* name, const char* signature) {
        const auto method = ArtJni<&JNINativeInterface_::GetStaticMethodID>(env, type, name, signature);
        Remember(method, signature);
        return method;
    };
    environmentTable.GetJavaVM = +[](JNIEnv*, JavaVM** output) -> jint {
        if (!output)
            return JNI_EINVAL;
        *output = &vm.value;
        return JNI_OK;
    };
    vmTable.DestroyJavaVM = +[](JavaVM*) -> jint {
        return JNI_ERR;
    };
    vmTable.AttachCurrentThread = +[](JavaVM*, void** output, void* args) {
        return Attach(output, args, false);
    };
    vmTable.AttachCurrentThreadAsDaemon = +[](JavaVM*, void** output, void* args) {
        return Attach(output, args, true);
    };
    vmTable.DetachCurrentThread = +[](JavaVM*) -> jint {
        using Function = jint (*)(JavaVM*);
        const auto target = reinterpret_cast<Function>(
            MakeNativeAndroidThunk(reinterpret_cast<uintptr_t>(vm.original->functions->DetachCurrentThread), "(L)I"));
        const auto result = target(vm.original);
        if (result == JNI_OK)
            environment.original = nullptr;
        return result;
    };
    vmTable.GetEnv = +[](JavaVM*, void** output, jint version) -> jint {
        if (!output)
            return JNI_EINVAL;
        void* raw = nullptr;
        using Function = jint (*)(JavaVM*, void**, jint);
        const auto target = reinterpret_cast<Function>(
            MakeNativeAndroidThunk(reinterpret_cast<uintptr_t>(vm.original->functions->GetEnv), "(LLI)I"));
        const auto result = target(vm.original, &raw, version);
        *output = result == JNI_OK ? ArtNativeBridgeEnvironment(static_cast<JNIEnv*>(raw)) : nullptr;
        return result;
    };
}

struct Entry {
    const ElfImage* image;
    LibraryNamespace* scope;
    uintptr_t address;
    std::vector<char> parameters;
    char result;
    bool lifecycle = false, critical = false;
    uintptr_t trampoline = 0;
};

auto& Entries()
{
    // Published ABI thunks can remain reachable through native TLS cleanup.
    static auto* entries = new std::map<std::string, Entry>;
    return *entries;
}

uint64_t Invoke(const AndroidScalarArguments& source, uintptr_t address)
{
    const auto& entry = *reinterpret_cast<const Entry*>(address);
    const ScopedNamespace context(*entry.scope);
    if (entry.lifecycle) {
        try {
            return RunArm64Lifecycle(*entry.image, entry.address, true);
        }
        catch (const std::exception& error) {
            std::fprintf(stderr, "[native-bridge] JNI lifecycle failed: %s\n", error.what());
            SetDlError(error.what());
            if (entry.result == 'V')
                healthy.store(false);
            return static_cast<uint32_t>(JNI_ERR);
        }
    }
    auto* env = entry.critical ? nullptr : ArtNativeBridgeEnvironment(reinterpret_cast<JNIEnv*>(source.integers[0]));
    try {
        std::vector<Arm64Argument> arguments;
        size_t integer = entry.critical ? 0 : 2, floating = 0, stack = 0;
        for (const auto type : entry.parameters) {
            const bool fp = type == 'F' || type == 'D';
            const auto bits =
                fp ? (floating < source.floats.size() ? source.floats[floating++] : source.stack[stack++])
                   : (integer < source.integers.size() ? source.integers[integer++] : source.stack[stack++]);
            arguments.push_back({type, bits});
        }
        const auto jni = Arm64JniBridge();
        if (entry.critical)
            return RunArm64Function(*entry.image, entry.address, entry.result, Arm64ImportAt, AndroidProperty, nullptr,
                                    arguments);
        const auto result = RunArm64Native(*entry.image, entry.address, entry.result, Arm64ImportAt, AndroidProperty,
                                           jni, env, reinterpret_cast<jobject>(source.integers[1]), arguments);
        CommitArtNativeBridgeMethods(env);
        return result;
    }
    catch (const std::exception& error) {
        if (!env)
            throw;
        char diagnostics[2]{};
        if (GetEnvironmentVariableA("STONE_ART_DIAGNOSTICS", diagnostics, sizeof(diagnostics)) == 1 &&
            diagnostics[0] == '1')
            std::fprintf(stderr, "[native-bridge] translated JNI call failed: %s\n", error.what());
        ThrowLinkError(env, error.what());
        return 0;
    }
}

void* Trampoline(uintptr_t address, const char* name, const char* shorty, unsigned kind)
{
    const std::lock_guard lock(Process().mutex);
    const auto* image = FindArm64Code(address);
    if (!image || image->Architecture() != ElfImage::Machine::Arm64 || !address || address % 4)
        throw std::runtime_error("Native bridge target is outside loaded ARM64 code");
    auto* scope = NamespaceForCode(address);
    if (!scope || !scope->nativeBridge)
        throw std::runtime_error("Native bridge target has no translated application namespace");
    const bool onLoad = name && std::string_view(name) == "JNI_OnLoad";
    const bool onUnload = name && std::string_view(name) == "JNI_OnUnload";
    const bool lifecycle = onLoad || onUnload;
    const bool critical = kind == 2;
    if (kind != 1 && !critical)
        throw std::runtime_error("Unsupported native bridge JNI call type");
    const std::string signature = shorty ? std::string(shorty, strnlen(shorty, 257)) : std::string{};
    if ((!lifecycle && signature.empty()) || signature.size() > 256 ||
        (!signature.empty() && (std::string_view("VZBCSIJFDL").find(signature[0]) == std::string_view::npos ||
                                (critical && signature[0] == 'L'))))
        throw std::runtime_error("Invalid native bridge JNI shorty");
    const auto key = std::to_string(address) + ':' + signature + ':' + std::to_string(kind) +
                     (onLoad     ? ":onload"
                      : onUnload ? ":onunload"
                                 : "");
    auto [found, inserted] = Entries().try_emplace(key, Entry{image,
                                                              scope,
                                                              address,
                                                              {},
                                                              onLoad     ? 'I'
                                                              : onUnload ? 'V'
                                                                         : signature[0],
                                                              lifecycle,
                                                              critical});
    auto& entry = found->second;
    if (inserted) {
        for (size_t i = 1; i < signature.size(); ++i) {
            if (std::string_view("ZBCSIJFDL").find(signature[i]) == std::string_view::npos ||
                (critical && signature[i] == 'L')) {
                Entries().erase(found);
                throw std::runtime_error("Invalid native bridge JNI parameter");
            }
            entry.parameters.push_back(signature[i]);
        }
    }
    auto parameters = entry.parameters;
    if (!critical)
        parameters.insert(parameters.begin(), {'L', 'L'});
    for (auto& type : parameters) {
        if (type == 'Z')
            type = 'B';
        else if (type == 'C')
            type = 'S';
    }
    auto result = entry.result;
    if (result == 'Z')
        result = 'B';
    else if (result == 'C')
        result = 'S';
    entry.trampoline = ImportAndroidScalars("native-bridge:" + key, reinterpret_cast<uintptr_t>(&entry), Invoke,
                                            {parameters, result, !lifecycle && !critical});
    return reinterpret_cast<void*>(entry.trampoline);
}

void* CheckedTrampoline(uintptr_t address, const char* name, const char* shorty, unsigned kind)
{
    try {
        return Trampoline(address, name, shorty, kind);
    }
    catch (const std::exception& error) {
        SetDlError(error.what());
        return nullptr;
    }
}
}

void ConfigureArtNativeBridge(bool value)
{
    if (vm.original)
        throw std::runtime_error("Native bridge configuration requires a fresh ART process");
    enabled.store(value);
}

bool ArtNativeBridgeEnabled()
{
    return enabled.load();
}

uintptr_t ArtNativeBridgeOriginalFunction(uintptr_t trampoline)
{
    const std::lock_guard lock(Process().mutex);
    for (const auto& [key, entry] : Entries())
        if (!entry.lifecycle && entry.trampoline == trampoline)
            return entry.address;
    return 0;
}

bool ArtNativeBridgeHealthy()
{
    return healthy.load();
}

void ValidateArtNativeBridgeImage()
{
    if (enabled.load() && installedHooks.load() != 7)
        throw std::runtime_error("Selected ART image lacks the required native-bridge JNI entry points");
}

void InitializeArtNativeBridge(JavaVM* original)
{
    if (!enabled.load() || !original || vm.original)
        throw std::runtime_error("Invalid native bridge VM initialization");
    ValidateArtNativeBridgeImage();
    BindBridgeTables();
    vm.original = original;
    std::fputs("[native-bridge] x64 image ART with translated ARM64 application libraries enabled\n", stderr);
}

JavaVM* ArtNativeBridgeVm()
{
    return vm.original ? &vm.value : nullptr;
}

JNIEnv* ArtNativeBridgeEnvironment(JNIEnv* original)
{
    if (!vm.original || !original)
        throw std::runtime_error("Native bridge requires a current ART JNI environment");
    environment.original = ArtNativeBridgeOriginal(original);
    return &environment.value;
}

JNIEnv* ArtNativeBridgeOriginal(JNIEnv* value)
{
    return enabled.load() && value && value->functions == &environmentTable
               ? reinterpret_cast<Environment*>(value)->original
               : value;
}

JavaVM* ArtNativeBridgeOriginal(JavaVM* value)
{
    return value == &vm.value ? vm.original : value;
}

void BindArtNativeBridgeClassLoader(JNIEnv* env, jobject loader)
{
    if (enabled.load() && Process().application.nativeBridge) {
        auto& scope = Process().application;
        if (scope.loader)
            throw std::runtime_error("Native bridge application loader is already bound");
        scope.loader = ArtJni<&JNINativeInterface_::NewGlobalRef>(env, loader);
        if (!scope.loader)
            throw std::runtime_error("Cannot retain native bridge application class loader");
        const auto type = ArtJni<&JNINativeInterface_::FindClass>(env, "java/lang/ClassLoader");
        if (!type)
            throw std::runtime_error("Cannot resolve native bridge ClassLoader class");
        Process().loadClass =
            ArtJni<&JNINativeInterface_::GetMethodID>(env, type, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
        ArtJni<&JNINativeInterface_::DeleteLocalRef>(env, type);
        if (!Process().loadClass)
            throw std::runtime_error("Cannot resolve native bridge ClassLoader.loadClass");
        Remember(Process().loadClass, "(Ljava/lang/String;)Ljava/lang/Class;");
    }
}

bool IsArtNativeBridgeLibrary(void* handle)
{
    const std::lock_guard lock(Process().mutex);
    if (!enabled.load())
        return false;
    for (const auto& [name, library] : Process().application.images)
        if (library.get() == handle && library->openHandles &&
            library->image.Architecture() == ElfImage::Machine::Arm64)
            return true;
    return false;
}

void* OpenArtNativeBridgeLibrary(const char* path, int flags)
{
    const ScopedNamespace context(Process().application);
    return DlOpen(path, flags);
}

bool CloseArtNativeBridgeLibrary(void* handle)
{
    const ScopedNamespace context(Process().application);
    return DlClose(handle) == 0;
}

void* ArtNativeBridgeTrampoline(void* handle, const char* name, const char* shorty, unsigned kind)
{
    if (!IsArtNativeBridgeLibrary(handle) || !name) {
        SetDlError("Invalid native bridge library handle");
        return nullptr;
    }
    const ScopedNamespace context(Process().application);
    const auto address = reinterpret_cast<uintptr_t>(DlSym(handle, name));
    if (!address)
        return nullptr;
    return CheckedTrampoline(address, name, shorty, kind);
}

uintptr_t ArtNativeBridgeImport(std::string_view symbol)
{
    if (!enabled.load())
        return 0;
    if (symbol == "NativeBridgeGetTrampoline2") {
        installedHooks.fetch_or(1);
        return Import(
            symbol, +[](void* handle, const char* name, const char* shorty, uint32_t, unsigned kind) {
                return ArtNativeBridgeTrampoline(handle, name, shorty, kind);
            });
    }
    if (symbol == "NativeBridgeGetTrampolineForFunctionPointer") {
        installedHooks.fetch_or(2);
        return Import(
            symbol, +[](const void* target, const char* shorty, uint32_t, unsigned kind) {
                return CheckedTrampoline(reinterpret_cast<uintptr_t>(target), nullptr, shorty, kind);
            });
    }
    if (symbol == "NativeBridgeIsNativeBridgeFunctionPointer") {
        installedHooks.fetch_or(4);
        return Import(
            symbol, +[](const void* target) {
                return IsArm64ElfFunction(reinterpret_cast<uintptr_t>(target));
            });
    }
    return 0;
}
}
