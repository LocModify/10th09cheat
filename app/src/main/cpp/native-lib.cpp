#include <jni.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <dlfcn.h>

#include "imgui.h"
#include "backends/imgui_impl_opengl3.h"
#include "shadowhook.h" // Dùng ShadowHook

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "TerrariaMod", __VA_ARGS__)

EGLBoolean (*orig_eglSwapBuffers)(EGLDisplay dpy, EGLSurface surf) = nullptr;
bool imgui_ready = false;

void init_imgui(EGLDisplay dpy, EGLSurface surf) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    ImGui::StyleColorsDark();
    
    ImGui_ImplOpenGL3_Init("#version 300 es");
    imgui_ready = true;
    LOGI("=== KHOI TAO IMGUI THANH CONG ===");
}

EGLBoolean my_eglSwapBuffers(EGLDisplay dpy, EGLSurface surf) {
    if (!imgui_ready) {
        init_imgui(dpy, surf);
    }
    
    if (imgui_ready) {
        EGLint width, height;
        eglQuerySurface(dpy, surf, EGL_WIDTH, &width);
        eglQuerySurface(dpy, surf, EGL_HEIGHT, &height);
        
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2((float)width, (float)height);
        io.MousePos = ImVec2(width / 2.0f, height / 2.0f);
        
        ImGui_ImplOpenGL3_NewFrame();
        ImGui::NewFrame();
        
        ImGui::SetNextWindowSize(ImVec2(300, 400), ImGuiCond_FirstUseEver);
        ImGui::Begin("Terraria Mod Menu");
        ImGui::Text("Build: Thanh cong!");
        ImGui::Text("Version: 1.0");
        ImGui::Separator();
        static bool godmode = false;
        ImGui::Checkbox("Godmode (Test)", &godmode);
        ImGui::End();
        
        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    }
    
    return orig_eglSwapBuffers(dpy, surf);
}

__attribute__((constructor))
void on_library_load() {
    LOGI("=== LIB TERRARIA IMGUI DA DUOC NAP ===");
    
    // Cắm Hook bằng ShadowHook
    void* stub = shadowhook_hook_sym_name("libEGL.so", "eglSwapBuffers", (void*)my_eglSwapBuffers, (void**)&orig_eglSwapBuffers);
    
    if (stub) {
        LOGI("=== DA HOOK EGL SWAP BUFFERS THANH CONG ===");
    } else {
        LOGI("=== HOOK THAT BAI: %s ===", shadowhook_get_errno());
    }
}
