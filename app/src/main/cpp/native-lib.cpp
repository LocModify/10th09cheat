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
#include <vector>

#include "imgui.h"
#include "backends/imgui_impl_opengl3.h"
#include <shadowhook.h>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "TerrariaMod", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "TerrariaMod", __VA_ARGS__)

static char g_crash_path[256] = {0};
static std::vector<unsigned char> g_font_data;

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
Java_com_andreo_terraria_MainActivity_initNativeCrashHandler(JNIEnv* env, jobject, jstring path) {
    const char* c_path = env->GetStringUTFChars(path, 0);
    strncpy(g_crash_path, c_path, sizeof(g_crash_path) - 1);
    env->ReleaseStringUTFChars(path, c_path);
    signal(SIGSEGV, native_crash_handler);
    signal(SIGABRT, native_crash_handler);
    signal(SIGFPE, native_crash_handler);
}

extern "C" JNIEXPORT void JNICALL
Java_com_andreo_terraria_MainActivity_loadFontFromAssets(JNIEnv* env, jobject, jbyteArray fontData) {
    jsize length = env->GetArrayLength(fontData);
    jbyte* bytes = env->GetByteArrayElements(fontData, nullptr);
    g_font_data.assign((unsigned char*)bytes, (unsigned char*)bytes + length);
    env->ReleaseByteArrayElements(fontData, bytes, JNI_ABORT);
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

    ImFontConfig font_config;
    font_config.OversampleH = 2;
    font_config.OversampleV = 2;
    font_config.PixelSnapH = true;
    font_config.FontDataOwnedByAtlas = false; 

    if (!g_font_data.empty()) {
        // Tăng size lên 32.0f để chữ đậm và to hơn
        io.Fonts->AddFontFromMemoryTTF(g_font_data.data(), g_font_data.size(), 32.0f, &font_config);
    } else {
        io.Fonts->AddFontDefault();
    }
    
    io.FontGlobalScale = 1.0f; 

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding    = 6.0f;   // Bo góc cả cửa sổ
    style.ChildRounding     = 4.0f;   // Bo góc các khung con (Tab, Content)
    style.FrameRounding     = 4.0f;   // Bo góc nút bấm, checkbox
    style.ScrollbarRounding = 6.0f;   // Bo góc thanh cuộn
    style.GrabRounding      = 4.0f;   // Bo góc thanh kéo
    
    style.WindowBorderSize  = 1.0f;
    style.FrameBorderSize   = 1.0f; 
    style.WindowPadding     = ImVec2(0, 0);
    style.FramePadding      = ImVec2(10, 8); // Tăng padding để các ô thoáng hơn
    style.ItemSpacing       = ImVec2(10, 12); // Giãn dòng rộng hơn chút

    ImVec4* colors = style.Colors;
    
    // NỀN ĐEN THẲM
    colors[ImGuiCol_WindowBg]              = ImVec4(0.04f, 0.05f, 0.06f, 1.00f);
    colors[ImGuiCol_ChildBg]               = ImVec4(0.06f, 0.07f, 0.09f, 1.00f);
    colors[ImGuiCol_Text]                  = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
    colors[ImGuiCol_Border]                = ImVec4(0.15f, 0.20f, 0.28f, 1.00f); 
    
    // MÀU CHECKBOX & VIỀN XANH
    colors[ImGuiCol_FrameBg]               = ImVec4(0.10f, 0.13f, 0.18f, 1.00f);
    colors[ImGuiCol_FrameBgHovered]        = ImVec4(0.15f, 0.20f, 0.28f, 1.00f);
    colors[ImGuiCol_FrameBgActive]         = ImVec4(0.20f, 0.50f, 0.90f, 1.00f); // Nền xanh khi active
    colors[ImGuiCol_CheckMark]             = ImVec4(0.25f, 0.60f, 1.00f, 1.00f); // Dấu tích xanh sáng
    
    // MÀU NÚT BẤM (TAB)
    colors[ImGuiCol_Button]                = ImVec4(0.10f, 0.13f, 0.18f, 1.00f);
    colors[ImGuiCol_ButtonHovered]         = ImVec4(0.15f, 0.20f, 0.28f, 1.00f);
    colors[ImGuiCol_ButtonActive]          = ImVec4(0.20f, 0.50f, 0.90f, 1.00f);
    
    // MÀU TIÊU ĐỀ (XANH NAVY)
    colors[ImGuiCol_TitleBg]               = ImVec4(0.12f, 0.25f, 0.45f, 1.00f);
    colors[ImGuiCol_TitleBgActive]         = ImVec4(0.15f, 0.30f, 0.55f, 1.00f);
    
    // MÀU ĐƯỜNG KẺ
    colors[ImGuiCol_Separator]             = ImVec4(0.20f, 0.25f, 0.35f, 1.00f);
    
    // MÀU THANH CUỘN
    colors[ImGuiCol_ScrollbarBg]           = ImVec4(0.02f, 0.02f, 0.02f, 0.00f);
    colors[ImGuiCol_ScrollbarGrab]         = ImVec4(0.30f, 0.35f, 0.40f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.40f, 0.45f, 0.50f, 1.00f);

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
            io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f); 

            auto current_time = std::chrono::high_resolution_clock::now();
            io.DeltaTime = std::chrono::duration<float>(current_time - last_frame_time).count();
            last_frame_time = current_time;
            if (io.DeltaTime <= 0.0f || io.DeltaTime > 0.1f) io.DeltaTime = 1.0f / 60.0f;

            glViewport(0, 0, width, height);

            ImGui_ImplOpenGL3_NewFrame();
            ImGui::NewFrame();

            if (menu_open) {
                // Bật tính năng Resize ở góc dưới phải (ResizeFromBottomRight) và Vuông vức (NoTitleBar)
                ImGui::SetNextWindowSize(ImVec2(580, 500), ImGuiCond_FirstUseEver);
                ImGui::SetNextWindowPos(ImVec2(50, 100), ImGuiCond_FirstUseEver);
                
                ImGui::Begin("##MainMenu", &menu_open, 
                    ImGuiWindowFlags_NoTitleBar | 
                    ImGuiWindowFlags_ResizeFromBottomRight | 
                    ImGuiWindowFlags_NoScrollbar);

                // --- 1. CUSTOM TITLE BAR ---
                ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.12f, 0.25f, 0.45f, 1.0f)); // Xanh navy
                ImGui::BeginChild("TitleBar", ImVec2(0, 40), false, ImGuiWindowFlags_NoScrollbar);
                {
                    // Chữ "Terraria Mod Menu" ra giữa
                    const char* title = "Terraria Mod Menu";
                    float text_width = ImGui::CalcTextSize(title).x;
                    ImGui::SetCursorPosX((ImGui::GetWindowWidth() - text_width) * 0.5f);
                    ImGui::SetCursorPosY(10);
                    ImGui::Text("%s", title); 

                    // Nút X nằm độc lập bên phải
                    ImGui::SetCursorPosX(ImGui::GetWindowWidth() - 40);
                    ImGui::SetCursorPosY(8);
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0,0,0,0)); // Tàng hình nền nút
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
                    if (ImGui::Button("X", ImVec2(30, 25))) menu_open = false;
                    ImGui::PopStyleColor(2);
                }
                ImGui::EndChild();
                ImGui::PopStyleColor();

                // --- 2. BODY ---
                ImGui::Dummy(ImVec2(0, 5)); // Khoảng trống nhỏ dưới thanh tiêu đề

                // Cột trái: Tabs (Có khung hộp bao quanh)
                ImGui::SetCursorPosX(10);
                ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.04f, 0.05f, 0.06f, 1.0f));
                ImGui::BeginChild("LeftTabs", ImVec2(130, ImGui::GetContentRegionAvail().y - 10), true);
                {
                    ImGui::Dummy(ImVec2(0, 5));
                    ImGui::Indent(8);
                    auto TabButton = [](const char* label, int id, int& current) {
                        bool isActive = (current == id);
                        ImGui::PushStyleColor(ImGuiCol_Button, isActive ? ImVec4(0.15f, 0.30f, 0.55f, 1.0f) : ImVec4(0.10f, 0.13f, 0.18f, 1.0f));
                        ImGui::PushStyleColor(ImGuiCol_Text, isActive ? ImVec4(1,1,1,1) : ImVec4(0.7f,0.7f,0.7f,1));
                        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 4.0f);
                        if (ImGui::Button(label, ImVec2(110, 40))) current = id;
                        ImGui::PopStyleVar();
                        ImGui::PopStyleColor(2);
                        ImGui::Dummy(ImVec2(0, 8));
                    };
                    TabButton("ESP", 0, current_tab);
                    TabButton("Aim", 1, current_tab);
                    TabButton("Function", 2, current_tab);
                    TabButton("Item", 3, current_tab);
                    ImGui::Unindent(8);
                }
                ImGui::EndChild();
                ImGui::PopStyleColor();

                ImGui::SameLine();

                // Cột phải: Nội dung
                ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.06f, 0.07f, 0.09f, 1.0f));
                ImGui::BeginChild("RightContent", ImVec2(0, ImGui::GetContentRegionAvail().y - 10), true);
                {
                    ImGui::Dummy(ImVec2(0, 5));
                    ImGui::Indent(15);
                    
                    if (current_tab == 0) {
                        static bool esp_enabled = false;
                        ImGui::Checkbox("ESP Enabled", &esp_enabled);
                        
                        ImGui::Dummy(ImVec2(0, 5));
                        ImGui::TextColored(ImVec4(0.25f, 0.60f, 1.0f, 1.0f), "Heroes");
                        
                        // Đường kẻ ngang (Separator) sáng màu
                        ImGui::PushStyleColor(ImGuiCol_Separator, ImVec4(0.20f, 0.25f, 0.35f, 1.0f));
                        ImGui::Separator();
                        ImGui::PopStyleColor();
                        
                        static bool enemy_heroes = false;
                        ImGui::Checkbox("Enemy Heroes", &enemy_heroes);
                        
                        ImGui::Dummy(ImVec2(0, 5));
                        static bool box = false, icon = false;
                        ImGui::Checkbox("Box", &box); ImGui::SameLine(160);
                        ImGui::Checkbox("Icon", &icon);
                        
                        static bool hp_arc = false, hp_text = false;
                        ImGui::Checkbox("HP Arc", &hp_arc); ImGui::SameLine(160);
                        ImGui::Checkbox("HP Text", &hp_text);
                        
                        static bool names = false, distance = false;
                        ImGui::Checkbox("Names", &names); ImGui::SameLine(160);
                        ImGui::Checkbox("Distance", &distance);
                        
                        static bool skill_cd = false, ult_hud = false;
                        ImGui::Checkbox("Skill CD", &skill_cd); ImGui::SameLine(160);
                        ImGui::Checkbox("Ult HUD", &ult_hud);

                        ImGui::Dummy(ImVec2(0, 15));
                        
                        static int combo_idx = 0;
                        ImGui::SetNextItemWidth(160);
                        ImGui::Combo("##combo", &combo_idx, "Always\0Enemy\0Local\0");
                        ImGui::SameLine();
                        ImGui::Text("Skill CD");

                    } else if (current_tab == 1) {
                        static bool aim_enabled = false;
                        ImGui::Checkbox("Aim Enabled", &aim_enabled);
                    } else {
                        ImGui::Text("Coming soon...");
                    }
                    
                    ImGui::Unindent(15);
                }
                ImGui::EndChild();
                ImGui::PopStyleColor();
                ImGui::End();
            }

            ImGui::Render();
            ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        }
    }
    return orig_eglSwapBuffers(dpy, surf);
}

extern "C" JNIEXPORT void JNICALL
Java_com_andreo_terraria_MainActivity_startHook(JNIEnv*, jobject) {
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
Java_com_andreo_terraria_MainActivity_nativeOnTouch(JNIEnv*, jobject, jint action, jfloat x, jfloat y) {
    if (!imgui_ready) return;
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(x, y);
    if (action == 0) {
        io.AddMouseButtonEvent(0, true); 
    } else if (action == 1 || action == 3) {
        io.AddMouseButtonEvent(0, false); 
    }
}
