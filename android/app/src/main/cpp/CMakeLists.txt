cmake_minimum_required(VERSION 3.22.1)
project(streampulse LANGUAGES CXX C)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(FetchContent)

# 1. Dear ImGui (Android + OpenGL ES 3.0)
FetchContent_Declare(
    imgui
    GIT_REPOSITORY https://github.com/ocornut/imgui.git
    GIT_TAG        v1.91.5
    GIT_SHALLOW    TRUE
)

# 2. nlohmann/json
FetchContent_Declare(
    nlohmann_json
    GIT_REPOSITORY https://github.com/nlohmann/json.git
    GIT_TAG        v3.11.3
    GIT_SHALLOW    TRUE
)

FetchContent_MakeAvailable(imgui nlohmann_json)

# Android Native App Glue
add_library(native_app_glue STATIC
    ${ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c
)
target_include_directories(native_app_glue PUBLIC
    ${ANDROID_NDK}/sources/android/native_app_glue
)

# Dear ImGui static lib
add_library(imgui_lib STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_demo.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_android.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_opengl3.cpp
)
target_include_directories(imgui_lib PUBLIC
    ${imgui_SOURCE_DIR}
    ${imgui_SOURCE_DIR}/backends
)
target_compile_definitions(imgui_lib PUBLIC
    IMGUI_IMPL_OPENGL_ES3
    IMGUI_USE_WCHAR32
)

# Embed SVG icons from the shared repo assets/icons folder
set(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../..")
file(GLOB ICON_SVG_FILES CONFIGURE_DEPENDS "${REPO_ROOT}/assets/icons/*.svg")
set(EMBEDDED_ICONS_HPP "${CMAKE_CURRENT_BINARY_DIR}/generated/EmbeddedIcons.hpp")
add_custom_command(
    OUTPUT "${EMBEDDED_ICONS_HPP}"
    COMMAND ${CMAKE_COMMAND}
        -DICONS_DIR="${REPO_ROOT}/assets/icons"
        -DOUT_FILE="${EMBEDDED_ICONS_HPP}"
        -P "${REPO_ROOT}/cmake/EmbedIcons.cmake"
    DEPENDS ${ICON_SVG_FILES} "${REPO_ROOT}/cmake/EmbedIcons.cmake"
    COMMENT "Embedding SVG icons into EmbeddedIcons.hpp"
)

add_library(streampulse SHARED
    "${EMBEDDED_ICONS_HPP}"
    main.cpp
    third_party_impl.cpp
    platform/AndroidBridge.cpp
    render/GLTexture.cpp
    media/MediaPlayer.cpp
    library/LibraryManager.cpp
    library/LyricsManager.cpp
    library/PlatformSync.cpp
    ui/IconStore.cpp
    ui/Templates.cpp
    ui/AppUI.cpp
)

target_include_directories(streampulse PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${REPO_ROOT}/third_party
    ${CMAKE_CURRENT_BINARY_DIR}/generated
    ${ANDROID_NDK}/sources/android/native_app_glue
)

target_compile_definitions(streampulse PRIVATE
    STREAMPULSE_ANDROID=1
    MA_ENABLE_AAUDIO
    MA_ENABLE_OPENSL
)

# Export ANativeActivity_onCreate from native_app_glue
set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -u ANativeActivity_onCreate")

target_link_libraries(streampulse PRIVATE
    native_app_glue
    imgui_lib
    nlohmann_json::nlohmann_json
    android
    log
    EGL
    GLESv3
    aaudio
    OpenSLES
    m
    z
)
