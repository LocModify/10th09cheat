#include <jni.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <dlfcn.h>

#include "imgui.h"
#include "backends/imgui_impl_opengl3.h"
#include "dobby.h" // Thư viện hook

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "TerrariaMod", __VA_ARGS__)

// Con trỏ trỏ tới hàm gốc của hệ thống
EGLBoolean (*orig_eglSwapBuffers)(EGLDisplay dpy, EGLSurface surf) = nullptr;
bool imgui_ready = false;
EGLDisplay g_dpy;
EGLSurface g_surf;

// Hàm khởi tạo ImGui khi có Surface đầu tiên
void init_imgui(EGLDisplay dpy, EGLSurface surf) {
    g_dpy = dpy;
    g_surf = surf;
    
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    ImGui::StyleColorsDark();
    
    ImGui_ImplOpenGL3_Init("#version 300 es");
    imgui_ready = true;
    LOGI("=== KHOI TAO IMGUI THANH CONG ===");
}

// Hàm Hook (sẽ chạy thay thế cho eglSwapBuffers của hệ thống)
EGLBoolean my_eglSwapBuffers(EGLDisplay dpy, EGLSurface surf) {
    if (!imgui_ready) {
        init_imgui(dpy, surf);
    }
    
    if (imgui_ready) {
        // Lấy kích thước màn hình hiện tại
        EGLint width, height;
        eglQuerySurface(dpy, surf, EGL_WIDTH, &width);
        eglQuerySurface(dpy, surf, EGL_HEIGHT, &height);
        
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2((float)width, (float)height);
        
        // Giả lập con trỏ chuột ở giữa màn hình (Phần touch sẽ làm sau)
        io.MousePos = ImVec2(width / 2.0f, height / 2.0f);
        
        // Bắt đầu vẽ
        ImGui_ImplOpenGL3_NewFrame();
        ImGui::NewFrame();
        
        // Vẽ Menu
        ImGui::SetNextWindowSize(ImVec2(300, 400), ImGuiCond_FirstUseEver);
        ImGui::Begin("Terraria Mod Menu");
        ImGui::Text("Build: Thanh cong!");
        ImGui::Text("Version: 1.0");
        ImGui::Separator();
        static bool godmode = false;
        ImGui::Checkbox("Godmode (Test)", &godmode);
        ImGui::End();
        
        // Kết thúc vẽ và xuất ra màn hình
        ImGui::Render();
        ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    }
    
    // Gọi lại hàm gốc để game hiển thị frame
    return orig_eglSwapBuffers(dpy, surf);
}

// Hàm này tự động chạy khi thư viện .so được load
__attribute__((constructor))
void on_library_load() {
    LOGI("=== LIB TERRARIA IMGUI DA DUOC NAP ===");
    
    // Tìm hàm eglSwapBuffers trong thư viện libEGL.so của hệ thống
    void* handle = dlopen("libEGL.so", RTLD_NOW);
    if (handle) {
        void* target = dlsym(handle, "eglSwapBuffers");
        if (target) {
            // Cắm Hook: Khi game gọi eglSwapBuffers, nó sẽ nhảy vào my_eglSwapBuffers
            DobbyHook(target, (void*)my_eglSwapBuffers, (void**)&orig_eglSwapBuffers);
            LOGI("=== DA HOOK EGL SWAP BUFFERS ===");
        } else {
            LOGI("Khong tim thay eglSwapBuffers");
        }
    } else {
        LOGI("Khong the mo libEGL.so");
    }
}
