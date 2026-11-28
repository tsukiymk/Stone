add_executable(stone-process-log-tests process-log-tests.cpp "${PROJECT_SOURCE_DIR}/src/windows/host/ProcessLog.cpp")
target_link_libraries(stone-process-log-tests PRIVATE stone-ipc)
target_compile_options(stone-process-log-tests PRIVATE /utf-8)
set_target_properties(stone-process-log-tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${STONE_TEST_ROOT}/host/$<CONFIG>" FOLDER "Tests/Host")
add_test(NAME stone-process-logs COMMAND stone-process-log-tests "${STONE_TEST_ROOT}/process-logs/$<CONFIG>")
set_tests_properties(stone-process-logs PROPERTIES LABELS "host;unit" TIMEOUT 30)

add_executable(stone-shell-icon-tests shell/shell-icon-tests.cpp)
target_include_directories(stone-shell-icon-tests PRIVATE "${PROJECT_SOURCE_DIR}/src/windows/service")
target_compile_features(stone-shell-icon-tests PRIVATE cxx_std_20)
set_target_properties(stone-shell-icon-tests PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${STONE_TEST_ROOT}/subsystem/$<CONFIG>")
add_test(NAME stone-shell-icons COMMAND stone-shell-icon-tests)
set_tests_properties(stone-shell-icons PROPERTIES LABELS "host;shell" TIMEOUT 30)

add_executable(stone-shell-integration-tests shell/shell-integration-tests.cpp)
target_link_libraries(stone-shell-integration-tests PRIVATE stone-shell stone-ipc)
target_compile_options(stone-shell-integration-tests PRIVATE /utf-8)
set_target_properties(stone-shell-integration-tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${STONE_TEST_ROOT}/subsystem/$<CONFIG>")
add_test(NAME stone-shell-launch-registration COMMAND stone-shell-integration-tests --launch-registration "${STONE_TEST_ROOT}/shell-launch/$<CONFIG>")
set_tests_properties(stone-shell-launch-registration PROPERTIES LABELS "host;shell;unit" TIMEOUT 30)
add_test(NAME stone-shell-notification-registration COMMAND stone-shell-integration-tests --notification-registration "${STONE_TEST_ROOT}/shell-notification/$<CONFIG>")
set_tests_properties(stone-shell-notification-registration PROPERTIES LABELS "host;shell;unit" TIMEOUT 30)


find_package(unofficial-angle CONFIG REQUIRED)
add_executable(stone-dxgi-present-tests graphics/dxgi-present-tests.cpp
    "${PROJECT_SOURCE_DIR}/src/windows/host/graphics/DxgiPresenter.cpp"
    "${PROJECT_SOURCE_DIR}/src/windows/host/graphics/D3D11Buffer.cpp")
target_compile_features(stone-dxgi-present-tests PRIVATE cxx_std_20)
target_compile_definitions(stone-dxgi-present-tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX UNICODE _UNICODE)
target_include_directories(stone-dxgi-present-tests PRIVATE "${PROJECT_SOURCE_DIR}/src/windows/host")
target_link_libraries(stone-dxgi-present-tests PRIVATE d3d11 dxgi user32)
set_target_properties(stone-dxgi-present-tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${STONE_TEST_ROOT}/host/$<CONFIG>" FOLDER "Tests/Host")
add_test(NAME stone-dxgi-presentation COMMAND stone-dxgi-present-tests)
set_tests_properties(stone-dxgi-presentation PROPERTIES LABELS "host;graphics;gpu" TIMEOUT 30)

add_executable(stone-gpu-buffer-tests graphics/gpu-buffer-tests.cpp
    "${PROJECT_SOURCE_DIR}/src/windows/host/graphics/D3D11Buffer.cpp")
target_compile_features(stone-gpu-buffer-tests PRIVATE cxx_std_20)
target_compile_definitions(stone-gpu-buffer-tests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_include_directories(stone-gpu-buffer-tests PRIVATE "${PROJECT_SOURCE_DIR}/src/windows/host"
    "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/include")
target_link_libraries(stone-gpu-buffer-tests PRIVATE unofficial::angle::libEGL unofficial::angle::libGLESv2 d3d11 dxgi)
set_target_properties(stone-gpu-buffer-tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${STONE_TEST_ROOT}/host/$<CONFIG>" FOLDER "Tests/Host")
add_custom_command(TARGET stone-gpu-buffer-tests POST_BUILD
    COMMAND "${CMAKE_COMMAND}" --install "${PROJECT_BINARY_DIR}" --config "$<CONFIG>"
        --prefix "$<TARGET_FILE_DIR:stone-gpu-buffer-tests>" --component stone-graphics VERBATIM)
add_test(NAME stone-gpu-buffer-import COMMAND stone-gpu-buffer-tests)
set_tests_properties(stone-gpu-buffer-import PROPERTIES LABELS "host;graphics;gpu" TIMEOUT 30)
add_executable(stone-angle-context-tests graphics/angle-context-tests.cpp)
target_compile_features(stone-angle-context-tests PRIVATE cxx_std_20)
target_include_directories(stone-angle-context-tests PRIVATE "${VCPKG_INSTALLED_DIR}/${VCPKG_TARGET_TRIPLET}/include")
target_link_libraries(stone-angle-context-tests PRIVATE unofficial::angle::libEGL unofficial::angle::libGLESv2)
set_target_properties(stone-angle-context-tests PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${STONE_TEST_ROOT}/host/$<CONFIG>" FOLDER "Tests/Host")
add_custom_command(TARGET stone-angle-context-tests POST_BUILD
    COMMAND "${CMAKE_COMMAND}" --install "${PROJECT_BINARY_DIR}" --config "$<CONFIG>"
        --prefix "$<TARGET_FILE_DIR:stone-angle-context-tests>" --component stone-graphics
    VERBATIM)
add_test(NAME stone-angle-context-switching COMMAND stone-angle-context-tests)
set_tests_properties(stone-angle-context-switching PROPERTIES LABELS "host;graphics;angle" TIMEOUT 30)

stone_test_context()

set_property(TEST stone-shell-icons APPEND PROPERTY LABELS unit)
