# The optional backend is pinned independently of the image's ART and the native
# block cache. FetchContent's source override also permits an offline checkout.
include(FetchContent)

function(stone_add_dynarmic)
    if(NOT STONE_DYNARMIC)
        target_compile_definitions(stone-host PRIVATE STONE_HAVE_DYNARMIC=0)
        return()
    endif()
    if(NOT TARGET Zydis::Zydis)
        add_library(Zydis::Zydis ALIAS Zydis)
    endif()
    set(DYNARMIC_FRONTENDS A64 CACHE STRING "Dynarmic frontends" FORCE)
    set(DYNARMIC_TESTS OFF CACHE BOOL "Dynarmic upstream tests" FORCE)
    set(DYNARMIC_USE_LLVM OFF CACHE BOOL "Dynarmic disassembler" FORCE)
    set(DYNARMIC_WARNINGS_AS_ERRORS OFF CACHE BOOL "Dynarmic warnings" FORCE)
    set(DYNARMIC_USE_BUNDLED_EXTERNALS ON CACHE BOOL "Pinned Dynarmic dependencies" FORCE)
    set(DYNARMIC_ENABLE_NO_EXECUTE_SUPPORT ON CACHE BOOL "Dynarmic executable publication" FORCE)
    set(BUILD_SHARED_LIBS OFF)
    if(MSVC)
        # Keep the upstream PCH and its translation units consistent. These
        # function-local flags affect only the fetched backend and dependencies.
        string(REGEX REPLACE "[-/](Od|Ob0|RTC[1csu]+)" "" CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG}")
        string(APPEND CMAKE_CXX_FLAGS_DEBUG " /O2 /Ob2")
    endif()
    FetchContent_Declare(stone_dynarmic
        GIT_REPOSITORY https://github.com/azahar-emu/dynarmic.git
        GIT_TAG a46601580d5512d324104f985b5f0209dc980ddc
        GIT_SUBMODULES externals/fmt externals/mcl externals/robin-map externals/xbyak
        GIT_SUBMODULES_RECURSE FALSE)
    FetchContent_MakeAvailable(stone_dynarmic)
    include("${CMAKE_CURRENT_FUNCTION_LIST_DIR}/PatchDynarmic.cmake")
    target_link_libraries(stone-host PRIVATE dynarmic)
    target_compile_definitions(stone-host PRIVATE STONE_HAVE_DYNARMIC=1)
    install(FILES "${stone_dynarmic_SOURCE_DIR}/LICENSE.txt"
        DESTINATION licenses/dynarmic COMPONENT stone-graphics)
    foreach(dependency fmt mcl robin-map xbyak)
        if(dependency STREQUAL "xbyak")
            set(notice COPYRIGHT)
        else()
            set(notice LICENSE)
        endif()
        install(FILES "${stone_dynarmic_SOURCE_DIR}/externals/${dependency}/${notice}"
            DESTINATION "licenses/dynarmic/${dependency}" COMPONENT stone-graphics)
    endforeach()
    install(FILES "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/share/boost-headers/copyright"
        DESTINATION licenses/dynarmic/boost COMPONENT stone-graphics)
endfunction()

stone_add_dynarmic()
