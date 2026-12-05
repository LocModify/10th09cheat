#include <jni.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <dlfcn.h>
#include <pthread.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <cstring>
#include <cstdio>
#include <chrono>

#include "imgui.h"
#include "backends/imgui_impl_opengl3.h"
#include <shadowhook.h>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "TerrariaMod", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "TerrariaMod", __VA_ARGS__)

static char g_crash_path[256] = {0};
void native_crash_handler(int sig) {
    int fd = open(g_crash_path, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd != -1) {
        const char* msg = "\n=== NATIVE CRASH ===\nSignal: ";
        write(fd, msg, strlen(msg));
        char sig_str[16];
        sprintf(sig_str, "%d\n", sig);
        write(fd, sig_str, strlen(sig_str));
        close(fd);
    }
    signal(sig, SIG_DFL);
    raise(sig);
}

extern "C" JNIEXPORT void JNICALL
Java_com_terraria_mod_MainActivity_initNativeCrashHandler(JNIEnv* env, jobject, jstring path) {
    const char* c_path = env->GetStringUTFChars(path, 0);
    strncpy(g_crash_path, c_path, sizeof(g_crash_path) - 1);
    env->ReleaseStringUTFChars(path, c_path);

    signal(SIGSEGV, native_crash_handler);
    signal(SIGABRT, native_crash_handler);
    signal(SIGFPE, native_crash_handler);
}

EGLBoolean (*orig_eglSwapBuffers)(EGLDisplay, EGLSurface) = nullptr;

static bool imgui_ready = false;
static bool menu_open = true;
static int current_tab = 0;
static bool is_hooked = false;
static auto last_frame_time = std::chrono::high_resolution_clock::now();

static void init_imgui() {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    
    // Font mặc định (có thể thay bằng font custom sau nếu cần tiếng Việt)
    ImFontConfig font_cfg;
    font_cfg.SizePixels = 22.0f; // Tăng size chữ cho dễ nhìn trên mobile
    io.Fonts->AddFontDefault(&font_cfg);

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding    = 6.0f;
    style.FrameRounding     = 4.0f;
    style.WindowBorderSize  = 1.0f;
    style.FrameBorderSize   = 0.0f;
    style.WindowPadding     = ImVec2(10, 10);
    style.FramePadding      = ImVec2(8, 6);
    style.ItemSpacing       = ImVec2(8, 8);

    ImVec4* colors = style.Colors;
    // Màu nền tối giống ảnh
    colors[ImGuiCol_WindowBg]              = ImVec4(0.06f, 0.07f, 0.09f, 0.95f);
    colors[ImGuiCol_ChildBg]               = ImVec4(0.10f, 0.12f, 0.16f, 1.00f);
    colors[ImGuiCol_Text]                  = ImVec4(0.95f, 0.96f, 0.98f, 1.00f);
    colors[ImGuiCol_Border]                = ImVec4(0.20f, 0.25f, 0.35f, 0.50f);
    colors[ImGuiCol_FrameBg]               = ImVec4(0.12f, 0.15f, 0.20f, 1.00f);
    colors[ImGuiCol_FrameBgHovered]        = ImVec4(0.18f, 0.22f, 0.30f, 1.00f);
    colors[ImGuiCol_CheckMark]             = ImVec4(0.30f, 0.65f, 1.00f, 1.00f);
    colors[ImGuiCol_Button]                = ImVec4(0.12f, 0.15f, 0.20f, 1.00f);
    colors[ImGuiCol_ButtonHovered]         = ImVec4(0.18f, 0.22f, 0.30f, 1.00f);
    colors[ImGuiCol_ButtonActive]          = ImVec4(0.25f, 0.55f, 1.00f, 1.00f);
    colors[ImGuiCol_Header]                = ImVec4(0.20f, 0.25f, 0.35f, 1.00f);
    colors[ImGuiCol_HeaderHovered]         = ImVec4(0.25f, 0.30f, 0.40f, 1.00f);
    colors[ImGuiCol_HeaderActive]          = ImVec4(0.30f, 0.65f, 1.00f, 1.00f);

    ImGui_ImplOpenGL3_Init("#version 300 es");
    imgui_ready = true;
    LOGI("=== IMGUI READY ===");
}

static EGLBoolean hook_eglSwapBuffers(EGLDisplay dpy, EGLSurface surf) {
    if (!orig_eglSwapBuffers) return EGL_FALSE;

    if (!imgui_ready) init_imgui();
    
    if (imgui_ready && surf != EGL_NO_SURFACE) {
        EGLint width = 0, height = 0;
        eglQuerySurface(dpy, surf, EGL_WIDTH,  &width);
        eglQuerySurface(dpy, surf, EGL_HEIGHT, &height);
        if (width > 0 && height > 0) {
            ImGuiIO& io = ImGui::GetIO();
            io.DisplaySize = ImVec2((float)width, (float)height);

            // TÍNH DELTA TIME ĐỂ FIX LỖI BẤM KHÔNG ĂN
            auto current_time = std::chrono::high_resolution_clock::now();
            io.DeltaTime = std::chrono::duration<float>(current_time - last_frame_time).count();
            last_frame_time = current_time;

            glViewport(0, 0, width, height);

            ImGui_ImplOpenGL3_NewFrame();
            ImGui::NewFrame();

            if (menu_open) {
                // Cửa sổ chính (không có thanh tiêu đề mặc định để custom)
                ImGui::SetNextWindowSize(ImVec2(500, 380), ImGuiCond_FirstUseEver);
                ImGui::SetNextWindowPos(ImVec2(50, 100), ImGuiCond_FirstUseEver);
                
                ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(4, 4));
                ImGui::Begin("##MainMenu", &menu_open, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoScrollbar);
                ImGui::PopStyleVar();

                // Thanh tiêu đề custom
                ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.12f, 0.15f, 0.22f, 1.0f));
                ImGui::BeginChild("Header", ImVec2(0, 30), false, ImGuiWindowFlags_NoScrollbar);
                ImGui::SetCursorPosX(10);
                ImGui::SetCursorPosY(5);
                ImGui::Text("ESP"); // Đổi tên theo Tab nếu muốn
                ImGui::SameLine(ImGui::GetWindowWidth() - 35);
                if (ImGui::Button("X", ImVec2(25, 20))) menu_open = false;
                ImGui::EndChild();
                ImGui::PopStyleColor();

                // Phần thân (2 cột)
                ImGui::BeginChild("LeftTabs", ImVec2(110, 0), true);
                {
                    if (ImGui::Button("ESP", ImVec2(-1, 45))) current_tab = 0;
                    if (ImGui::Button("Aim", ImVec2(-1, 45))) current_tab = 1;
                    if (ImGui::Button("Function", ImVec2(-1, 45))) current_tab = 2;
                    if (ImGui::Button("Item", ImVec2(-1, 45))) current_tab = 3;
                }
                ImGui::EndChild();

                ImGui::SameLine();

                ImGui::BeginChild("RightContent", ImVec2(0, 0), true);
                {
                    if (current_tab == 0) {
                        ImGui::TextColored(ImVec4(0.3f, 0.65f, 1.0f, 1.0f), "ESP Settings");
                        ImGui::Separator();
                        ImGui::Spacing();
                        
                        static bool esp_enabled = false;
                        ImGui::Checkbox("ESP Enabled", &esp_enabled);
                        
                        ImGui::Spacing();
                        ImGui::TextColored(ImVec4(0.7f, 0.7f, 0.7f, 1.0f), "Heroes");
                        static bool enemy_heroes = false;
                        ImGui::Checkbox("Enemy Heroes", &enemy_heroes);
                        
                        static bool box = false, icon = false;
                        ImGui::Checkbox("Box", &box); ImGui::SameLine(150);
                        ImGui::Checkbox("Icon", &icon);
                        
                        static bool hp_arc = false, hp_text = false;
                        ImGui::Checkbox("HP Arc", &hp_arc); ImGui::SameLine(150);
                        ImGui::Checkbox("HP Text", &hp_text);
                        
                        static bool names = false, distance = false;
                        ImGui::Checkbox("Names", &names); ImGui::SameLine(150);
                        ImGui::Checkbox("Distance", &distance);
                        
                        static bool skill_cd = false, ult_hud = false;
                        ImGui::Checkbox("Skill CD", &skill_cd); ImGui::SameLine(150);
                        ImGui::Checkbox("Ult HUD", &ult_hud);

                    } else if (current_tab == 1) {
                        ImGui::Text("Aim Settings");
                        ImGui::Separator();
                        static bool aim_enabled = false;
                        ImGui::Checkbox("Aim Enabled", &aim_enabled);
                    } else {
                        ImGui::Text("Coming soon...");
                    }
                }
                ImGui::EndChild();
                ImGui::End();
            }

            ImGui::Render();
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        }
    }
    return orig_eglSwapBuffers(dpy, surf);
}

extern "C" JNIEXPORT void JNICALL
Java_com_terraria_mod_MainActivity_startHook(JNIEnv*, jobject) {
    if (is_hooked) return;
    LOGI("=== BAT DAU KHOI TAO SHADOWHOOK ===");
    
    int init_res = shadowhook_init(SHADOWHOOK_MODE_UNIQUE, false);
    if (init_res != 0) {
        LOGE("Loi khoi tao ShadowHook: %d", init_res);
        return;
    }

    shadowhook_hook_sym_name("libEGL.so", "eglSwapBuffers", (void*)hook_eglSwapBuffers, (void**)&orig_eglSwapBuffers);

    is_hooked = true;
    LOGI("=== DA CAI HOOK XONG ===");
}

extern "C" JNIEXPORT void JNICALL
Java_com_terraria_mod_MainActivity_nativeOnTouch(JNIEnv*, jobject, jint action, jfloat x, jfloat y) {
    if (!imgui_ready) return;
    ImGuiIO& io = ImGui::GetIO();
    
    io.AddMousePosEvent(x, y);
    if (action == 0) {
        io.AddMouseButtonEvent(0, true); 
    } else if (action == 1 || action == 3) {
        io.AddMouseButtonEvent(0, false); 
    }
}
