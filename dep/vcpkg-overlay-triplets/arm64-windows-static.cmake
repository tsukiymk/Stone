set(VCPKG_TARGET_ARCHITECTURE arm64)
# Match Stone's static CRT. General-purpose libraries provide Debug and Release
# builds; the dynamically loaded ANGLE runtime uses its Release DLLs in both.
set(VCPKG_CRT_LINKAGE static)
set(VCPKG_LIBRARY_LINKAGE static)
if(PORT STREQUAL "angle")
    set(VCPKG_LIBRARY_LINKAGE dynamic)
    set(VCPKG_BUILD_TYPE release)
    # D3D11 shares backend state across contexts. Serialize calls and restore
    # dirty state when another thread's context was used most recently.
    string(APPEND VCPKG_CXX_FLAGS " /DANGLE_ENABLE_SHARE_CONTEXT_LOCK=1 /DANGLE_FORCE_CONTEXT_CHECK_EVERY_CALL=1")
    string(APPEND VCPKG_C_FLAGS " /DANGLE_ENABLE_SHARE_CONTEXT_LOCK=1 /DANGLE_FORCE_CONTEXT_CHECK_EVERY_CALL=1")
    # Avoid long virtualenv app-data image paths in Windows workspaces.
    set(ENV{VIRTUALENV_SEEDER} pip)
endif()
