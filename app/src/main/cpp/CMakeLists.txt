cmake_minimum_required(VERSION 3.22.1)
project("terraria_imgui")

find_package(shadowhook REQUIRED CONFIG)

add_library(${PROJECT_NAME} SHARED
    native-lib.cpp
    jni_game_shim.cpp
    imgui/imgui.cpp
    imgui/imgui_draw.cpp
    imgui/imgui_tables.cpp
    imgui/imgui_widgets.cpp
    imgui/backends/imgui_impl_opengl3.cpp
    # Đã xoá imgui_impl_android.cpp
)

# Bắt buộc phải có dòng này để ImGui dùng OpenGL ES 3.0
target_compile_definitions(${PROJECT_NAME} PRIVATE IMGUI_IMPL_OPENGL_ES3)

target_include_directories(${PROJECT_NAME} PRIVATE
    ${CMAKE_SOURCE_DIR}/imgui
    ${CMAKE_SOURCE_DIR}/imgui/backends)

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
    shadowhook::shadowhook)
