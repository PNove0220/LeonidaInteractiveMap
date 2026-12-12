cmake_minimum_required(VERSION 3.20)
project(LeonidaInteractiveMap LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

# ==============================================================================
# Edition 1: Native Game Map Direct Overlay (LeonidaNativeMap.asi)
# ==============================================================================
add_library(LeonidaNativeMap SHARED
    native-overlay/src/dllmain.cpp
    native-overlay/src/vicehook_dyn.cpp
    native-overlay/src/native_map_cam.cpp
    native-overlay/src/config.cpp
    native-overlay/src/map_data.cpp
    native-overlay/src/tile_manager.cpp
    native-overlay/src/input_controller.cpp
    native-overlay/src/ui_renderer.cpp
    native-overlay/src/overlay_window.cpp
)
set_target_properties(LeonidaNativeMap PROPERTIES
    PREFIX ""
    OUTPUT_NAME "LeonidaNativeMap"
    SUFFIX ".asi"
)
target_compile_definitions(LeonidaNativeMap PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
)
if (MSVC)
    target_compile_options(LeonidaNativeMap PRIVATE
        /utf-8 /W4 /wd4100 /wd4244 /wd4267 /wd4996 /EHsc
        $<$<CONFIG:Release>:/O2 /GL /MT>
    )
    target_link_options(LeonidaNativeMap PRIVATE
        $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF>
    )
endif()
target_link_libraries(LeonidaNativeMap PRIVATE
    user32 gdi32 d3d11 dxgi d2d1 dwrite dcomp windowscodecs ole32
)

add_executable(leonida_native_verify
    native-overlay/tests/test_verify.cpp
    native-overlay/src/vicehook_dyn.cpp
    native-overlay/src/native_map_cam.cpp
    native-overlay/src/config.cpp
    native-overlay/src/map_data.cpp
    native-overlay/src/tile_manager.cpp
    native-overlay/src/ui_renderer.cpp
)
target_compile_definitions(leonida_native_verify PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    LEONIDA_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets"
)
if (MSVC)
    target_compile_options(leonida_native_verify PRIVATE /utf-8 /W4 /wd4100 /wd4244 /wd4267 /wd4996 /EHsc)
endif()
target_link_libraries(leonida_native_verify PRIVATE
    user32 gdi32 d3d11 dxgi d2d1 dwrite windowscodecs ole32
)

# ==============================================================================
# Edition 2: Standalone Interactive Map & Minimap (LeonidaMap.asi)
# ==============================================================================
add_library(LeonidaMap SHARED
    standalone-map/src/dllmain.cpp
    standalone-map/src/vicehook_dyn.cpp
    standalone-map/src/config.cpp
    standalone-map/src/map_data.cpp
    standalone-map/src/tile_manager.cpp
    standalone-map/src/input_controller.cpp
    standalone-map/src/ui_renderer.cpp
    standalone-map/src/overlay_window.cpp
)
set_target_properties(LeonidaMap PROPERTIES
    PREFIX ""
    OUTPUT_NAME "LeonidaMap"
    SUFFIX ".asi"
)
target_compile_definitions(LeonidaMap PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
)
if (MSVC)
    target_compile_options(LeonidaMap PRIVATE
        /utf-8 /W4 /wd4100 /wd4244 /wd4267 /wd4996 /EHsc
        $<$<CONFIG:Release>:/O2 /GL /MT>
    )
    target_link_options(LeonidaMap PRIVATE
        $<$<CONFIG:Release>:/LTCG /OPT:REF /OPT:ICF>
    )
endif()
target_link_libraries(LeonidaMap PRIVATE
    user32 gdi32 d3d11 dxgi d2d1 dwrite dcomp windowscodecs winhttp xinput ole32
)

add_executable(leonida_verify
    standalone-map/tests/test_verify.cpp
    standalone-map/src/vicehook_dyn.cpp
    standalone-map/src/config.cpp
    standalone-map/src/map_data.cpp
    standalone-map/src/tile_manager.cpp
    standalone-map/src/ui_renderer.cpp
)
target_compile_definitions(leonida_verify PRIVATE
    UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _CRT_SECURE_NO_WARNINGS
    LEONIDA_ASSETS_DIR="${CMAKE_SOURCE_DIR}/assets"
)
if (MSVC)
    target_compile_options(leonida_verify PRIVATE /utf-8 /W4 /wd4100 /wd4244 /wd4267 /wd4996 /EHsc)
endif()
target_link_libraries(leonida_verify PRIVATE
    user32 gdi32 d3d11 dxgi d2d1 dwrite windowscodecs winhttp xinput ole32
)
