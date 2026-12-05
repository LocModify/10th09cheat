cmake_minimum_required(VERSION 3.22.1)
project("terraria_imgui")

# Kéo ShadowHook từ source
include(FetchContent)
FetchContent_Declare(
    shadowhook
    GIT_REPOSITORY https://github.com/bytedance/android-inline-hook.git
    GIT_TAG main
)

# Ép ShadowHook build dưới dạng static lib để dễ nhúng
set(SHADOWHOOK_BUILD_STATIC ON CACHE BOOL "" FORCE)
set(SHADOWHOOK_BUILD_SHARED OFF CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(shadowhook)

add_library(${PROJECT_NAME} SHARED
    native-lib.cpp
    imgui/imgui.cpp
    imgui/imgui_draw.cpp
    imgui/imgui_tables.cpp
    imgui/imgui_widgets.cpp
    imgui/backends/imgui_impl_opengl3.cpp
    imgui/backends/imgui_impl_android.cpp)

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_SOURCE_DIR}/imgui
    ${CMAKE_SOURCE_DIR}/imgui/backends
    ${shadowhook_SOURCE_DIR}/shadowhook/src/main/cpp/include)

find_library(log-lib log)
find_library(android-lib android)
find_library(gles-lib GLESv3)
find_library(egl-lib EGL)
find_library(dl-lib dl)

target_link_libraries(${PROJECT_NAME}
    ${log-lib}
    ${android-lib}
    ${gles-lib}
    ${egl-lib}
    ${dl-lib}
    shadowhook_static)  # 👈 Đổi từ "shadowhook" thành "shadowhook_static"
