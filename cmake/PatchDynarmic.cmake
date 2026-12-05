# The pinned Windows backend publishes its prelude RX before installing the
# fastmem exception callback, whose selector is stored in that same allocation.
# Keep the callback publication inside the upstream W^X write interval.
set(stone_dynarmic_emitter "${stone_dynarmic_SOURCE_DIR}/src/dynarmic/backend/x64/a64_emit_x64.cpp")
file(READ "${stone_dynarmic_emitter}" stone_dynarmic_original)
string(REPLACE "\r\n" "\n" stone_dynarmic_text "${stone_dynarmic_original}")
set(stone_dynarmic_before [=[    code.PreludeComplete();
    ClearFastDispatchTable();

    exception_handler.SetFastmemCallback([this](u64 rip_) {
        return FastmemCallback(rip_);
    });]=])
set(stone_dynarmic_after [=[    code.PreludeComplete();
    ClearFastDispatchTable();

    code.EnableWriting();
    exception_handler.SetFastmemCallback([this](u64 rip_) {
        return FastmemCallback(rip_);
    });
    code.DisableWriting();]=])
string(FIND "${stone_dynarmic_text}" "${stone_dynarmic_before}" stone_dynarmic_patch_at)
if(NOT stone_dynarmic_patch_at EQUAL -1)
    string(REPLACE "${stone_dynarmic_before}" "${stone_dynarmic_after}" stone_dynarmic_text "${stone_dynarmic_text}")
    if(stone_dynarmic_original MATCHES "\r\n")
        string(REPLACE "\n" "\r\n" stone_dynarmic_text "${stone_dynarmic_text}")
    endif()
    file(WRITE "${stone_dynarmic_emitter}" "${stone_dynarmic_text}")
else()
    string(FIND "${stone_dynarmic_text}" "${stone_dynarmic_after}" stone_dynarmic_patch_at)
    if(stone_dynarmic_patch_at EQUAL -1)
        message(FATAL_ERROR "The Dynarmic source does not match the reviewed Windows W^X adaptation.")
    endif()
endif()
