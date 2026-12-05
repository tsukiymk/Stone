#include "ArtNativeBridgeMethods.h"
#include "ArtNativeBridge.h"
#include "ArtJni.h"
#include "abi/Arm64HostJni.h"
#include "loader/AndroidLibraryState.h"
#include <windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>

namespace stone::windows {
namespace {
constexpr size_t MethodBytes = 32, NativeEntryOffset = 16, MaxMethods = 4096;

struct Method {
    alignas(8) std::array<uint8_t, MethodBytes> data, original;
    jclass owner = nullptr;
    std::string name, signature;
    uintptr_t published;
};

struct Registry {
    std::map<jmethodID, std::unique_ptr<Method>> methods;
    std::array<Method*, MaxMethods> spans{};
    std::atomic<size_t> spanCount{0};
};

Registry& Methods()
{
    static auto* registry = new Registry;
    return *registry;
}

std::string Utf8(JNIEnv* env, jstring value)
{
    if (!value)
        throw std::runtime_error("Cannot read reflected native method name");
    const auto* bytes = ArtJni<&JNINativeInterface_::GetStringUTFChars>(env, value, nullptr);
    if (!bytes)
        throw std::runtime_error("Cannot decode reflected native method name");
    std::string text;
    try {
        text = bytes;
    }
    catch (...) {
        ArtJni<&JNINativeInterface_::ReleaseStringUTFChars>(env, value, bytes);
        throw;
    }
    ArtJni<&JNINativeInterface_::ReleaseStringUTFChars>(env, value, bytes);
    return text;
}

std::string Descriptor(JNIEnv* env, jobject type, jmethodID getName)
{
    const auto name =
        static_cast<jstring>(ArtJni<&JNINativeInterface_::CallObjectMethodA>(env, type, getName, nullptr));
    auto text = Utf8(env, name);
    ArtJni<&JNINativeInterface_::DeleteLocalRef>(env, name);
    constexpr std::array names{"void", "boolean", "byte", "char", "short", "int", "long", "float", "double"};
    constexpr char codes[] = "VZBCSIJFD";
    for (size_t i = 0; i < names.size(); ++i)
        if (text == names[i])
            return {codes[i]};
    std::replace(text.begin(), text.end(), '.', '/');
    return text.starts_with('[') ? text : 'L' + text + ';';
}
}

jlong ArtNativeBridgeMethodView(JNIEnv* env, jobject object, jfieldID field, jlong value)
{
    if (!ArtNativeBridgeEnabled() || !value || ArtJni<&JNINativeInterface_::ExceptionCheck>(env))
        return value;
    if (ArtJni<&JNINativeInterface_::PushLocalFrame>(env, 32) != JNI_OK)
        return value;

    struct Frame {
        JNIEnv* env;

        ~Frame()
        {
            ArtJni<&JNINativeInterface_::PopLocalFrame>(env, nullptr);
        }
    } frame{env};

    const auto executable = ArtJni<&JNINativeInterface_::FindClass>(env, "java/lang/reflect/Executable");
    if (!executable)
        return value;
    const auto member = ArtJni<&JNINativeInterface_::GetFieldID>(env, executable, "artMethod", "J");
    if (!member || field != member)
        return value;
    const auto type = ArtJni<&JNINativeInterface_::FindClass>(env, "java/lang/reflect/Method");
    if (!type || !ArtJni<&JNINativeInterface_::IsInstanceOf>(env, object, type))
        return value;
    const auto id = ArtJni<&JNINativeInterface_::FromReflectedMethod>(env, object);
    if (!id || ArtJni<&JNINativeInterface_::ExceptionCheck>(env))
        return value;
    auto& registry = Methods();
    const std::lock_guard lock(android_libraries::Process().mutex);
    if (const auto found = registry.methods.find(id); found != registry.methods.end())
        return reinterpret_cast<jlong>(found->second->data.data());

    // Only accept the 64-bit ART native-method layout when its data entry is
    // one of our published ABI adapters. A readable Windows page alone never
    // grants translated access to the underlying VM allocation.
    const auto address = static_cast<uintptr_t>(value);
    MEMORY_BASIC_INFORMATION region{};
    if (!VirtualQuery(reinterpret_cast<void*>(address), &region, sizeof(region)) || region.State != MEM_COMMIT ||
        (region.Protect & (PAGE_NOACCESS | PAGE_GUARD)) || address < reinterpret_cast<uintptr_t>(region.BaseAddress) ||
        address - reinterpret_cast<uintptr_t>(region.BaseAddress) > region.RegionSize ||
        MethodBytes > region.RegionSize - (address - reinterpret_cast<uintptr_t>(region.BaseAddress)))
        throw std::runtime_error("Reflected ART method metadata is not readable");
    std::array<uint8_t, MethodBytes> bytes;
    std::memcpy(bytes.data(), reinterpret_cast<const void*>(address), bytes.size());
    uintptr_t trampoline;
    std::memcpy(&trampoline, bytes.data() + NativeEntryOffset, sizeof(trampoline));
    const auto target = ArtNativeBridgeOriginalFunction(trampoline);
    if (!target)
        return value;
    if (registry.methods.size() >= MaxMethods)
        throw std::runtime_error("Too many native bridge method views");

    const auto modifiers = ArtJni<&JNINativeInterface_::GetMethodID>(env, type, "getModifiers", "()I");
    const auto flags = ArtJni<&JNINativeInterface_::CallIntMethodA>(env, object, modifiers, nullptr);
    uint32_t nativeFlags;
    std::memcpy(&nativeFlags, bytes.data() + 4, sizeof(nativeFlags));
    if (!(flags & 0x100) || (nativeFlags & 0xffff) != (static_cast<uint32_t>(flags) & 0xffff))
        throw std::runtime_error("Unsupported ART native method metadata layout");
    const auto getOwner =
        ArtJni<&JNINativeInterface_::GetMethodID>(env, type, "getDeclaringClass", "()Ljava/lang/Class;");
    const auto getName = ArtJni<&JNINativeInterface_::GetMethodID>(env, type, "getName", "()Ljava/lang/String;");
    const auto getParameters =
        ArtJni<&JNINativeInterface_::GetMethodID>(env, type, "getParameterTypes", "()[Ljava/lang/Class;");
    const auto getResult = ArtJni<&JNINativeInterface_::GetMethodID>(env, type, "getReturnType", "()Ljava/lang/Class;");
    const auto classType = ArtJni<&JNINativeInterface_::FindClass>(env, "java/lang/Class");
    const auto className = ArtJni<&JNINativeInterface_::GetMethodID>(env, classType, "getName", "()Ljava/lang/String;");
    if (!getOwner || !getName || !getParameters || !getResult || !className)
        throw std::runtime_error("Cannot inspect reflected native method");
    auto method = std::make_unique<Method>();
    method->name =
        Utf8(env, static_cast<jstring>(ArtJni<&JNINativeInterface_::CallObjectMethodA>(env, object, getName, nullptr)));
    method->signature = '(';
    const auto parameters =
        static_cast<jobjectArray>(ArtJni<&JNINativeInterface_::CallObjectMethodA>(env, object, getParameters, nullptr));
    if (!parameters)
        throw std::runtime_error("Cannot inspect native method parameters");
    const auto count = ArtJni<&JNINativeInterface_::GetArrayLength>(env, parameters);
    if (count > 255)
        throw std::runtime_error("Too many reflected native method parameters");
    for (jsize i = 0; i < count; ++i) {
        const auto parameter = ArtJni<&JNINativeInterface_::GetObjectArrayElement>(env, parameters, i);
        method->signature += Descriptor(env, parameter, className);
        ArtJni<&JNINativeInterface_::DeleteLocalRef>(env, parameter);
    }
    method->signature += ')';
    const auto result = ArtJni<&JNINativeInterface_::CallObjectMethodA>(env, object, getResult, nullptr);
    method->signature += Descriptor(env, result, className);
    const auto owner =
        static_cast<jclass>(ArtJni<&JNINativeInterface_::CallObjectMethodA>(env, object, getOwner, nullptr));
    if (!owner || ArtJni<&JNINativeInterface_::ExceptionCheck>(env))
        throw std::runtime_error("Cannot retain reflected native method owner");
    method->owner = static_cast<jclass>(ArtJni<&JNINativeInterface_::NewGlobalRef>(env, owner));
    if (!method->owner)
        throw std::runtime_error("Cannot retain native method class");
    method->data = bytes;
    std::memcpy(method->data.data() + NativeEntryOffset, &target, sizeof(target));
    method->original = method->data;
    method->published = target;
    auto* data = method->data.data();
    const auto retained = method->owner;
    try {
        registry.methods.emplace(id, std::move(method));
    }
    catch (...) {
        ArtJni<&JNINativeInterface_::DeleteGlobalRef>(env, retained);
        throw;
    }
    const auto spanIndex = registry.spanCount.load(std::memory_order_relaxed);
    registry.spans[spanIndex] = registry.methods.find(id)->second.get();
    registry.spanCount.store(spanIndex + 1, std::memory_order_release);
    return reinterpret_cast<jlong>(data);
}

uint8_t* ArtNativeBridgeMethodData(uintptr_t address, size_t bytes, bool /*write*/)
{
    if (!ArtNativeBridgeEnabled())
        return nullptr;
    auto& registry = Methods();
    // Published views live for the VM. Memory lookup must not wait for a
    // registry lock while an ELF initializer owns the recursive loader lock.
    const auto count = registry.spanCount.load(std::memory_order_acquire);
    for (size_t i = 0; i < count; ++i) {
        const auto* method = registry.spans[i];
        const auto base = reinterpret_cast<uintptr_t>(method->data.data());
        if (address >= base && address - base < MethodBytes && bytes <= MethodBytes - (address - base))
            return reinterpret_cast<uint8_t*>(address);
    }
    return nullptr;
}

void CommitArtNativeBridgeMethods(JNIEnv* env)
{
    if (!ArtNativeBridgeEnabled())
        return;
    auto& registry = Methods();
    // Ordinary JNI calls cannot have modified a view before one was published.
    // Avoid waiting behind unrelated ELF loading at every JNI transition.
    if (!registry.spanCount.load(std::memory_order_acquire))
        return;
    const std::lock_guard lock(android_libraries::Process().mutex);
    const auto rollback = [&] {
        for (const auto& [id, method] : registry.methods) {
            method->data = method->original;
            std::memcpy(method->data.data() + NativeEntryOffset, &method->published, sizeof(method->published));
        }
    };
    if (ArtJni<&JNINativeInterface_::ExceptionCheck>(env)) {
        rollback();
        return;
    }
    try {
        for (const auto& [id, method] : registry.methods) {
            auto header = method->data;
            std::memcpy(header.data() + NativeEntryOffset, method->original.data() + NativeEntryOffset,
                        sizeof(uintptr_t));
            if (header != method->original)
                throw std::runtime_error("Native bridge method view only permits JNI entry replacement");
            uintptr_t target;
            std::memcpy(&target, method->data.data() + NativeEntryOffset, sizeof(target));
            if (target == method->published)
                continue;
            if (!IsArm64ElfFunction(target))
                throw std::runtime_error("Native bridge method replacement has no ARM64 executable owner");
        }
        for (const auto& [id, method] : registry.methods) {
            uintptr_t target;
            std::memcpy(&target, method->data.data() + NativeEntryOffset, sizeof(target));
            if (target == method->published)
                continue;
            const JNINativeMethod entry{method->name.data(), method->signature.data(), reinterpret_cast<void*>(target)};
            if (ArtJni<&JNINativeInterface_::RegisterNatives>(env, method->owner, &entry, 1) != JNI_OK)
                throw std::runtime_error("ART rejected native bridge method replacement");
            method->published = target;
        }
    }
    catch (...) {
        rollback();
        throw;
    }
}

}
