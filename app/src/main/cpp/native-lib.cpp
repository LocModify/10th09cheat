#include <jni.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <dlfcn.h>
#include <pthread.h>

#include "imgui.h"
#include "backends/imgui_impl_opengl3.h"
#include "backends/imgui_impl_android.h"
#include <shadowhook.h>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "TerrariaMod", __VA_ARGS__)

EGLBoolean (*orig_eglSwapBuffers)(EGLDisplay, EGLSurface) = nullptr;
EGLBoolean (*orig_eglSwapBuffersWithDamageKHR)(EGLDisplay, EGLSurface, EGLint*, EGLint) = nullptr;

static bool imgui_ready = false;
static bool menu_open = true; // Bật sẵn để test
static int current_tab = 0;

// Touch state
static pthread_mutex_t g_input_mutex = PTHREAD_MUTEX_INITIALIZER;
static float g_touch_x = 0.0f, g_touch_y = 0.0f;
static bool  g_touch_down = false;
static bool  g_touch_up_event = false;

static void apply_custom_style() {
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding    = 4.0f;
    style.FrameRounding     = 2.0f;
    style.ScrollbarRounding = 2.0f;
    style.GrabRounding      = 2.0f;
    style.WindowBorderSize  = 1.0f;
    style.FrameBorderSize   = 0.0f;
    style.WindowPadding     = ImVec2(8, 8);
    style.FramePadding      = ImVec2(6, 4);
    style.ItemSpacing       = ImVec2(6, 6);

    ImVec4* colors = style.Colors;
    colors[ImGuiCol_Text]                  = ImVec4(0.95f, 0.96f, 0.98f, 1.00f);
    colors[ImGuiCol_TextDisabled]          = ImVec4(0.50f, 0.50f, 0.50f, 1.00f);
    colors[ImGuiCol_WindowBg]              = ImVec4(0.08f, 0.10f, 0.14f, 0.95f); // Navy đen
    colors[ImGuiCol_ChildBg]               = ImVec4(0.06f, 0.08f, 0.12f, 0.00f);
    colors[ImGuiCol_PopupBg]               = ImVec4(0.10f, 0.12f, 0.16f, 0.98f);
    colors[ImGuiCol_Border]                = ImVec4(0.20f, 0.25f, 0.35f, 0.80f);
    colors[ImGuiCol_FrameBg]               = ImVec4(0.12f, 0.15f, 0.20f, 1.00f);
    colors[ImGuiCol_FrameBgHovered]        = ImVec4(0.18f, 0.22f, 0.30f, 1.00f);
    colors[ImGuiCol_FrameBgActive]         = ImVec4(0.22f, 0.28f, 0.38f, 1.00f);
    colors[ImGuiCol_TitleBg]               = ImVec4(0.10f, 0.12f, 0.18f, 1.00f);
    colors[ImGuiCol_TitleBgActive]         = ImVec4(0.14f, 0.18f, 0.26f, 1.00f);
    colors[ImGuiCol_TitleBgCollapsed]      = ImVec4(0.10f, 0.12f, 0.18f, 1.00f);
    colors[ImGuiCol_MenuBarBg]             = ImVec4(0.10f, 0.12f, 0.18f, 1.00f);
    colors[ImGuiCol_ScrollbarBg]           = ImVec4(0.05f, 0.06f, 0.09f, 0.50f);
    colors[ImGuiCol_ScrollbarGrab]         = ImVec4(0.25f, 0.30f, 0.40f, 1.00f);
    colors[ImGuiCol_CheckMark]             = ImVec4(0.30f, 0.65f, 1.00f, 1.00f); // Xanh dương sáng
    colors[ImGuiCol_SliderGrab]            = ImVec4(0.30f, 0.65f, 1.00f, 1.00f);
    colors[ImGuiCol_SliderGrabActive]      = ImVec4(0.40f, 0.75f, 1.00f, 1.00f);
    colors[ImGuiCol_Button]                = ImVec4(0.15f, 0.20f, 0.28f, 1.00f);
    colors[ImGuiCol_ButtonHovered]         = ImVec4(0.20f, 0.28f, 0.38f, 1.00f);
    colors[ImGuiCol_ButtonActive]          = ImVec4(0.25f, 0.35f, 0.48f, 1.00f);
    colors[ImGuiCol_Header]                = ImVec4(0.18f, 0.24f, 0.34f, 1.00f);
    colors[ImGuiCol_HeaderHovered]         = ImVec4(0.24f, 0.32f, 0.44f, 1.00f);
    colors[ImGuiCol_HeaderActive]          = ImVec4(0.30f, 0.40f, 0.55f, 1.00f);
}

static void init_imgui(EGLDisplay dpy, EGLSurface surf) {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    
    // Font mặc định (có thể thay bằng font custom sau)
    io.Fonts->AddFontDefault();
    
    apply_custom_style();

    ImGui_ImplOpenGL3_Init("#version 300 es");
    ImGui_ImplAndroid_Init(nullptr);
    
    imgui_ready = true;
    LOGI("=== IMGUI READY ===");
}

static void render_menu() {
    ImGuiIO& io = ImGui::GetIO();
    
    // Cập nhật touch
    pthread_mutex_lock(&g_input_mutex);
    io.MousePos = ImVec2(g_touch_x, g_touch_y);
    io.MouseDown[0] = g_touch_down;
    if (g_touch_up_event) {
        io.MouseDown[0] = false;
        g_touch_up_event = false;
    }
    pthread_mutex_unlock(&g_input_mutex);

    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplAndroid_NewFrame();
    ImGui::NewFrame();

    // Nút nổi bật/tắt menu
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x - 60, 100), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(50, 50), ImGuiCond_Always);
    ImGui::Begin("toggle", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground);
    if (ImGui::Button("M", ImVec2(50, 50))) {
        menu_open = !menu_open;
    }
    ImGui::End();

    if (menu_open) {
        ImGui::SetNextWindowSize(ImVec2(600, 400), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowPos(ImVec2(50, 50), ImGuiCond_FirstUseEver);
        
        ImGui::Begin("Terraria Mod Menu", &menu_open, ImGuiWindowFlags_NoCollapse);
        
        // Layout: Cột trái là Tab, Cột phải là Content
        ImGui::BeginChild("Tabs", ImVec2(120, 0), true);
        {
            if (ImGui::Button("ESP", ImVec2(-1, 40))) current_tab = 0;
            if (ImGui::Button("Aim", ImVec2(-1, 40))) current_tab = 1;
            if (ImGui::Button("Function", ImVec2(-1, 40))) current_tab = 2;
            if (ImGui::Button("Item", ImVec2(-1, 40))) current_tab = 3;
        }
        ImGui::EndChild();
        
        ImGui::SameLine();
        
        // Cột phải là Nội dung
        ImGui::BeginChild("Content", ImVec2(0, 0), true);
        {
            if (current_tab == 0) {
                ImGui::Text("ESP Settings");
                ImGui::Separator();
                
                static bool esp_enabled = false;
                ImGui::Checkbox("ESP Enabled", &esp_enabled);
                
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.3f, 0.6f, 1.0f, 1.0f), "Heroes");
                
                static bool enemy_heroes = false;
                ImGui::Checkbox("Enemy Heroes", &enemy_heroes);
                
                static bool box = false;
                static bool icon = false;
                static bool hp_arc = false;
                static bool hp_text = false;
                static bool names = false;
                static bool distance = false;
                static bool skill_cd = false;
                static bool ult_hud = false;
                
                ImGui::Checkbox("Box", &box);
                ImGui::SameLine();
                ImGui::Checkbox("Icon", &icon);
                
                ImGui::Checkbox("HP Arc", &hp_arc);
                ImGui::SameLine();
                ImGui::Checkbox("HP Text", &hp_text);
                
                ImGui::Checkbox("Names", &names);
                ImGui::SameLine();
                ImGui::Checkbox("Distance", &distance);
                
                ImGui::Checkbox("Skill CD", &skill_cd);
                ImGui::SameLine();
                ImGui::Checkbox("Ult HUD", &ult_hud);
            }
            else if (current_tab == 1) {
                ImGui::Text("Aim Settings");
                ImGui::Separator();
                static bool aim_enabled = false;
                ImGui::Checkbox("Aim Enabled", &aim_enabled);
            }
            else if (current_tab == 2) {
                ImGui::Text("Function Settings");
                ImGui::Separator();
                ImGui::Text("Coming soon...");
            }
            else if (current_tab == 3) {
                ImGui::Text("Item Settings");
                ImGui::Separator();
                ImGui::Text("Coming soon...");
            }
        }
        ImGui::EndChild();
        
        ImGui::End();
    }

    ImGui::Render();
    
    EGLint width, height;
    // Lấy kích thước màn hình
    // ... (được gọi từ hook swapbuffers)
    
    // glViewport(0, 0, width, height); // sẽ set trong hook
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

static EGLBoolean hook_eglSwapBuffers(EGLDisplay dpy, EGLSurface surf) {
    if (!imgui_ready) init_imgui(dpy, surf);
    
    if (imgui_ready) {
        EGLint width = 0, height = 0;
        eglQuerySurface(dpy, surf, EGL_WIDTH,  &width);
        eglQuerySurface(dpy, surf, EGL_HEIGHT, &height);
        if (width > 0 && height > 0) {
            ImGuiIO& io = ImGui::GetIO();
            io.DisplaySize = ImVec2((float)width, (float)height);
            glViewport(0, 0, width, height);
            render_menu();
        }
    }
    return orig_eglSwapBuffers(dpy, surf);
}

static EGLBoolean hook_eglSwapBuffersWithDamageKHR(EGLDisplay dpy, EGLSurface surf, EGLint* rects, EGLint n_rects) {
    if (!imgui_ready) init_imgui(dpy, surf);
    
    if (imgui_ready) {
        EGLint width = 0, height = 0;
        eglQuerySurface(dpy, surf, EGL_WIDTH,  &width);
        eglQuerySurface(dpy, surf, EGL_HEIGHT, &height);
        if (width > 0 && height > 0) {
            ImGuiIO& io = ImGui::GetIO();
            io.DisplaySize = ImVec2((float)width, (float)height);
            glViewport(0, 0, width, height);
            render_menu();
        }
    }
    return orig_eglSwapBuffersWithDamageKHR(dpy, surf, rects, n_rects);
}

extern "C" JNIEXPORT void JNICALL
Java_com_terraria_mod_MainActivity_nativeOnTouch(JNIEnv*, jobject, jint action, jfloat x, jfloat y) {
    pthread_mutex_lock(&g_input_mutex);
    g_touch_x = x;
    g_touch_y = y;
    if (action == 0) g_touch_down = true;
    else if (action == 1 || action == 3) g_touch_up_event = true;
    pthread_mutex_unlock(&g_input_mutex);
}

__attribute__((constructor))
static void on_library_load() {
    LOGI("=== LIB LOADED ===");
    void* stub1 = shadowhook_hook_sym_name("libEGL.so", "eglSwapBuffers", (void*)hook_eglSwapBuffers, (void**)&orig_eglSwapBuffers);
    if (stub1) LOGI("=== HOOK 1 OK ===");
    
    void* stub2 = shadowhook_hook_sym_name("libEGL.so", "eglSwapBuffersWithDamageKHR", (void*)hook_eglSwapBuffersWithDamageKHR, (void**)&orig_eglSwapBuffersWithDamageKHR);
    if (stub2) LOGI("=== HOOK 2 OK ===");
}
