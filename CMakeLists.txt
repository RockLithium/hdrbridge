cmake_minimum_required(VERSION 3.25)
set(VCPKG_OVERLAY_PORTS "${CMAKE_CURRENT_LIST_DIR}/ports-overlay" CACHE STRING "HDR Bridge vcpkg overlay ports")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" HDRBRIDGE_VERSION LIMIT_COUNT 1)
project(hdrbridge VERSION ${HDRBRIDGE_VERSION} LANGUAGES CXX)
include(CTest)
include(cmake/ui_translations.cmake)

configure_file(cmake/hdrbridge_version.h.in generated/hdrbridge_version.h @ONLY)
function(hdrbridge_version_resource target description)
  set(name hdrbridge)
  configure_file(desktop/version.rc.in "generated/${target}_version.rc" @ONLY)
endfunction()
hdrbridge_version_resource(hdrbridge "HDR Bridge")
hdrbridge_version_resource(hdrbridge-cli "HDR Bridge CLI")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

find_package(libheif CONFIG REQUIRED)
find_package(libavif CONFIG REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(PNG REQUIRED)
find_package(expat CONFIG REQUIRED)
find_package(JPEG REQUIRED)
find_package(TIFF REQUIRED)
find_package(lcms2 CONFIG REQUIRED)
find_path(JXL_INCLUDE_DIR jxl/encode.h REQUIRED)
find_library(JXL_LIBRARY NAMES jxl REQUIRED)
find_library(JXL_CMS_LIBRARY NAMES jxl_cms REQUIRED)
find_library(JXL_THREADS_LIBRARY NAMES jxl_threads REQUIRED)

set(UHDR_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(UHDR_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(UHDR_BUILD_BENCHMARK OFF CACHE BOOL "" FORCE)
set(UHDR_BUILD_FUZZERS OFF CACHE BOOL "" FORCE)
set(UHDR_BUILD_DEPS OFF CACHE BOOL "" FORCE)
set(UHDR_ENABLE_HEIF OFF CACHE BOOL "" FORCE)
set(UHDR_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(UHDR_ENABLE_GLES OFF CACHE BOOL "" FORCE)
set(UHDR_ENABLE_INTRINSICS ON CACHE BOOL "" FORCE)
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(BUILD_FOR_WINUI ON CACHE BOOL "" FORCE)
include("${CMAKE_CURRENT_SOURCE_DIR}/cmake/PatchUltraHdr.cmake")
if(EXISTS "${CMAKE_SOURCE_DIR}/.tools/libultrahdr/CMakeLists.txt")
  set(HDRBRIDGE_UHDR_ROOT "${CMAKE_SOURCE_DIR}/.tools/libultrahdr")
  hdrbridge_patch_ultrahdr("${CMAKE_SOURCE_DIR}/.tools/libultrahdr")
  add_subdirectory(.tools/libultrahdr EXCLUDE_FROM_ALL)
else()
  include(FetchContent)
  FetchContent_Declare(libultrahdr
    GIT_REPOSITORY https://github.com/google/libultrahdr.git
    GIT_TAG b2aacb366e1542cfc29605cb0d8a0ebd06bb07f8
    GIT_SHALLOW TRUE
    PATCH_COMMAND "${CMAKE_COMMAND}" "-DHDRBRIDGE_UHDR_SOURCE=<SOURCE_DIR>" -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/PatchUltraHdr.cmake")
  FetchContent_MakeAvailable(libultrahdr)
  hdrbridge_patch_ultrahdr("${libultrahdr_SOURCE_DIR}")
  set(HDRBRIDGE_UHDR_ROOT "${libultrahdr_SOURCE_DIR}")
endif()

add_library(hdrbridge_core STATIC)
include(cmake/HdrBridgeCoreSources.cmake)
hdrbridge_add_core_sources(hdrbridge_core)
target_include_directories(hdrbridge_core PUBLIC core/include PRIVATE "${JXL_INCLUDE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_include_directories(hdrbridge_core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/stb" "${CMAKE_CURRENT_SOURCE_DIR}/third_party/nanosvg" "${HDRBRIDGE_UHDR_ROOT}/lib/include")
target_compile_definitions(hdrbridge_core PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
target_compile_options(hdrbridge_core PRIVATE /W4 /permissive- /utf-8)
target_link_libraries(hdrbridge_core PUBLIC
  heif
  avif
  "${JXL_LIBRARY}"
  "${JXL_CMS_LIBRARY}"
  "${JXL_THREADS_LIBRARY}"
  uhdr-static
  nlohmann_json::nlohmann_json
  PNG::PNG
  expat::expat
  JPEG::JPEG
  TIFF::TIFF
  lcms2::lcms2
  windowscodecs ole32 propsys shell32 shlwapi
)

option(HDRBRIDGE_CLI_DIAGNOSTICS "Enable internal CLI benchmarks and diagnostic encodings" OFF)
add_library(hdrbridge-console SHARED core/src/cli.cpp)
add_executable(hdrbridge-cli core/src/cli_entry.cpp
  "${CMAKE_CURRENT_BINARY_DIR}/generated/hdrbridge-cli_version.rc")
set_target_properties(hdrbridge-cli PROPERTIES OUTPUT_NAME hdrbridge
  RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin/$<CONFIG>/bin"
  MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
add_dependencies(hdrbridge-cli hdrbridge-console)
if(HDRBRIDGE_CLI_DIAGNOSTICS)
  target_compile_definitions(hdrbridge-console PRIVATE HDRBRIDGE_CLI_DIAGNOSTICS)
endif()
target_compile_options(hdrbridge-cli PRIVATE /W4 /permissive- /utf-8)
target_compile_options(hdrbridge-console PRIVATE /W4 /permissive- /utf-8)
target_compile_definitions(hdrbridge-console PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN HDRBRIDGE_VERSION="${HDRBRIDGE_VERSION}")
target_link_libraries(hdrbridge-console PRIVATE hdrbridge_core)

find_package(Qt6 6.10 REQUIRED COMPONENTS Quick QuickControls2 GuiPrivate ShaderTools)
# Compile the same QML, translations and shaders once for the app and UI test.
add_library(hdrbridge-desktop OBJECT desktop/src/app_update.cpp desktop/src/output_naming.cpp)
target_include_directories(hdrbridge-desktop PUBLIC desktop/quick core/src desktop/src "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_definitions(hdrbridge-desktop PUBLIC NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
target_compile_options(hdrbridge-desktop PUBLIC /utf-8 PRIVATE /W4 /permissive-)
target_link_libraries(hdrbridge-desktop PUBLIC hdrbridge_core winhttp bcrypt shell32 ole32 oleaut32 rstrtmgr
  advapi32 nlohmann_json::nlohmann_json d3d11 d3dcompiler Qt6::Quick Qt6::QuickControls2 Qt6::GuiPrivate)
qt_add_shaders(hdrbridge-desktop "display" PREFIX "/" BASE desktop/quick NOGLSL NOMSL FILES
  desktop/quick/display.frag desktop/quick/srgb.frag)
qt_add_resources(hdrbridge-desktop "frame_samples" PREFIX "/frame" BASE assets/frame-preview
  FILES assets/frame-preview/cards.jpg assets/frame-preview/blur.png)
qt_add_resources(hdrbridge-desktop "desktop_fonts" PREFIX "/" BASE desktop/assets
  FILES desktop/assets/Ubuntu-R.ttf desktop/assets/Ubuntu-B.ttf desktop/assets/hdrbridge.ico)
qt_add_resources(hdrbridge-desktop "messages" PREFIX "/i18n" BASE localization
  FILES localization/shared.json localization/windows.json localization/quick.json)
qt_add_resources(hdrbridge-desktop "desktop_ui" PREFIX "/" BASE desktop/quick
  FILES desktop/quick/mipmap.hlsl desktop/quick/scope.hlsl desktop/quick/ui/Main.qml desktop/quick/ui/HdrImage.qml
        desktop/quick/ui/Glyph.qml desktop/quick/ui/PhotoChoice.qml desktop/quick/ui/QuickSettings.qml
        desktop/quick/ui/SrgbImage.qml desktop/quick/ui/DisplayLayer.qml
        desktop/quick/ui/PhotoPage.qml desktop/quick/ui/Viewer.qml desktop/quick/ui/PhotoZoom.qml)

set(desktop_headers desktop/quick/workspace.h desktop/quick/updates.h desktop/quick/images.h)
qt_add_executable(hdrbridge WIN32 desktop/quick/main.cpp ${desktop_headers}
  desktop/app.rc "${CMAKE_CURRENT_BINARY_DIR}/generated/hdrbridge_version.rc")
set_target_properties(hdrbridge PROPERTIES AUTOMOC ON)
target_compile_options(hdrbridge PRIVATE /W4 /permissive-)
target_link_options(hdrbridge PRIVATE /MANIFEST:NO)
target_link_libraries(hdrbridge PRIVATE hdrbridge-desktop)
add_custom_command(TARGET hdrbridge POST_BUILD
  COMMAND "$<TARGET_FILE_DIR:Qt6::qmake>/windeployqt.exe"
    $<IF:$<CONFIG:Debug>,--debug,--release> --no-compiler-runtime --no-translations --no-opengl-sw
    --no-system-d3d-compiler --no-system-dxc-compiler
    --qmldir "${CMAKE_SOURCE_DIR}/desktop/quick/ui" "$<TARGET_FILE:hdrbridge>"
  VERBATIM)
add_custom_target(hdrbridge-frame-assets
  COMMAND ${CMAKE_COMMAND} -E copy_directory
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts" "$<TARGET_FILE_DIR:hdrbridge-console>/assets/fonts"
  COMMAND ${CMAKE_COMMAND} -E copy_directory
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/frame-logos" "$<TARGET_FILE_DIR:hdrbridge-console>/assets/frame-logos")

add_dependencies(hdrbridge hdrbridge-frame-assets)
add_dependencies(hdrbridge-cli hdrbridge-frame-assets)
install(TARGETS hdrbridge hdrbridge-console RUNTIME DESTINATION . LIBRARY DESTINATION .)
install(TARGETS hdrbridge-cli RUNTIME DESTINATION bin)
install(CODE "
  set(runtime_dir \"$<TARGET_FILE_DIR:hdrbridge>\")
  include(\"${CMAKE_CURRENT_SOURCE_DIR}/cmake/WindowsRuntime.cmake\")
")
install(FILES docs/CLI.md DESTINATION .)
install(DIRECTORY assets/fonts assets/frame-logos DESTINATION assets)

if(BUILD_TESTING)
  find_package(Qt6 REQUIRED COMPONENTS Test)
  add_executable(quick-workspace-tests tests/quick-workspace.cpp ${desktop_headers})
  set_target_properties(quick-workspace-tests PROPERTIES AUTOMOC ON)
  target_compile_definitions(quick-workspace-tests PRIVATE TEST_UI
    TEST_IMAGE="${CMAKE_CURRENT_SOURCE_DIR}/assets/branding/hdrbridge-logo.png")
  target_link_libraries(quick-workspace-tests PRIVATE hdrbridge-desktop Qt6::Test)
  add_dependencies(quick-workspace-tests hdrbridge)
  add_test(NAME quick-workspace COMMAND ${CMAKE_COMMAND} -E env
    "PATH=$<TARGET_FILE_DIR:Qt6::qmake>;$ENV{PATH}" "QT_QUICK_BACKEND=software"
    "QT_QPA_PLATFORM_PLUGIN_PATH=$<TARGET_FILE_DIR:Qt6::qmake>/../plugins/platforms"
    "QT_QPA_PLATFORM=offscreen" "QT_QPA_FONTDIR=${CMAKE_CURRENT_SOURCE_DIR}/desktop/assets"
    "$<TARGET_FILE:quick-workspace-tests>")
  set_tests_properties(quick-workspace PROPERTIES TIMEOUT 35)
  add_test(NAME cli-roundtrip COMMAND ${CMAKE_COMMAND}
    "-DCLI=$<TARGET_FILE:hdrbridge-cli>" "-DINPUT=${CMAKE_CURRENT_SOURCE_DIR}/assets/branding/hdrbridge-logo.png"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/cli.cmake")
  function(hdrbridge_test name test_name)
    set(target hdrbridge-${name}-tests)
    add_executable(${target} tests/${name}-tests.cpp ${ARGN})
    target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    add_test(NAME ${test_name} COMMAND ${target})
  endfunction()

  hdrbridge_test(frame-caption photo-frame-camera-captions)
  target_include_directories(hdrbridge-frame-caption-tests PRIVATE core/src)
  target_link_libraries(hdrbridge-frame-caption-tests PRIVATE hdrbridge_core)

  hdrbridge_test(frame-math photo-frame-math-and-exif)
  target_include_directories(hdrbridge-frame-math-tests PRIVATE core/src)
  target_link_libraries(hdrbridge-frame-math-tests PRIVATE hdrbridge_core)

  hdrbridge_test(frame-integration photo-frame-hdr-roundtrips)
  target_include_directories(hdrbridge-frame-integration-tests PRIVATE core/src)
  target_compile_definitions(hdrbridge-frame-integration-tests PRIVATE HDRBRIDGE_FRAME_FONT="${CMAKE_CURRENT_SOURCE_DIR}/assets/fonts/Roboto-Bold.ttf")
  target_link_libraries(hdrbridge-frame-integration-tests PRIVATE hdrbridge_core PNG::PNG)

  hdrbridge_test(orientation orientation-1-3-6-8 core/src/image/orientation.cpp)
  target_include_directories(hdrbridge-orientation-tests PRIVATE core/src core/include)
  target_compile_definitions(hdrbridge-orientation-tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(hdrbridge-orientation-tests PRIVATE avif)

  hdrbridge_test(output-naming output-naming desktop/src/output_naming.cpp)
  target_include_directories(hdrbridge-output-naming-tests PRIVATE desktop/src)

  hdrbridge_test(slider-steps slider-steps)
  target_include_directories(hdrbridge-slider-steps-tests PRIVATE desktop/src)
  target_compile_definitions(hdrbridge-slider-steps-tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)

  hdrbridge_test(quick-files quick-file-operations)
  target_include_directories(hdrbridge-quick-files-tests PRIVATE desktop/quick)
  target_compile_definitions(hdrbridge-quick-files-tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
  target_link_libraries(hdrbridge-quick-files-tests PRIVATE Qt6::Core shell32 ole32)
  set_tests_properties(quick-file-operations PROPERTIES
    ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

  hdrbridge_test(capture-info details-camera-metadata)
  target_include_directories(hdrbridge-capture-info-tests PRIVATE core/src)
  target_link_libraries(hdrbridge-capture-info-tests PRIVATE hdrbridge_core PNG::PNG)

  hdrbridge_test(hdr-transfer pq-hlg-numeric core/src/color/hdr_transfer.cpp core/src/color/pq.cpp)
  target_include_directories(hdrbridge-hdr-transfer-tests PRIVATE core/src)

  hdrbridge_test(luminance-mapping luminance-mapping)
  target_include_directories(hdrbridge-luminance-mapping-tests PRIVATE core/src)
  target_link_libraries(hdrbridge-luminance-mapping-tests PRIVATE hdrbridge_core)

  hdrbridge_test(raster-input raster-input-signals-and-alpha)
  target_link_libraries(hdrbridge-raster-input-tests PRIVATE hdrbridge_core)

  hdrbridge_test(cache canonical-input-cache)
  target_link_libraries(hdrbridge-cache-tests PRIVATE hdrbridge_core)

  hdrbridge_test(update update-metadata-and-integrity desktop/src/app_update.cpp)
  target_compile_definitions(hdrbridge-update-tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE)
  target_link_libraries(hdrbridge-update-tests PRIVATE nlohmann_json::nlohmann_json winhttp bcrypt shell32 ole32 oleaut32)

  hdrbridge_test(uhdr-limits uhdr-dimension-and-size-safety)
  target_include_directories(hdrbridge-uhdr-limits-tests PRIVATE
    core/src "${HDRBRIDGE_UHDR_ROOT}" "${HDRBRIDGE_UHDR_ROOT}/lib/include")
  target_compile_definitions(hdrbridge-uhdr-limits-tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(hdrbridge-uhdr-limits-tests PRIVATE uhdr-static JPEG::JPEG)

  hdrbridge_test(output-transaction output-transaction core/src/infrastructure/output_transaction.cpp)
  target_include_directories(hdrbridge-output-transaction-tests PRIVATE core/src)
  target_compile_definitions(hdrbridge-output-transaction-tests PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)

  hdrbridge_test(format-roundtrip format-roundtrips)
  target_include_directories(hdrbridge-format-roundtrip-tests PRIVATE core/src)
  target_link_libraries(hdrbridge-format-roundtrip-tests PRIVATE hdrbridge_core JPEG::JPEG OpenEXR::OpenEXR)

  hdrbridge_test(uhdr-exif uhdr-exif-metadata core/src/metadata/exif_payload.cpp)
  target_include_directories(hdrbridge-uhdr-exif-tests PRIVATE core/src)

  hdrbridge_test(gainmap-heif-hagc gainmap-heif-and-hagc)
  target_include_directories(hdrbridge-gainmap-heif-hagc-tests PRIVATE core/src "${JXL_INCLUDE_DIR}")
  target_link_libraries(hdrbridge-gainmap-heif-hagc-tests PRIVATE hdrbridge_core avif)

  hdrbridge_test(preview-tiles preview-mipmap-and-tiles)
  target_include_directories(hdrbridge-preview-tiles-tests PRIVATE core/include)

  hdrbridge_test(hsp-input panasonic-hsp-input)
  target_include_directories(hdrbridge-hsp-input-tests PRIVATE core/src)
  target_link_libraries(hdrbridge-hsp-input-tests PRIVATE hdrbridge_core)
endif()
