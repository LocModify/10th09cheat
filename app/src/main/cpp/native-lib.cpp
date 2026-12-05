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
    font_config.OversampleH = 1; // Giảm xuống 1 để chữ đậm và sắc nét hơn
    font_config.OversampleV = 1;
    font_config.PixelSnapH = true;
    font_config.FontDataOwnedByAtlas = false; 

    if (!g_font_data.empty()) {
        io.Fonts->AddFontFromMemoryTTF(g_font_data.data(), g_font_data.size(), 32.0f, &font_config);
    } else {
        io.Fonts->AddFontDefault();
    }
    
    ImGuiStyle& style = ImGui::GetStyle();
    
    // GÓC BO TRÒN
    style.WindowRounding    = 8.0f;   
    style.ChildRounding     = 6.0f;   
    style.FrameRounding     = 4.0f;   
    style.ScrollbarRounding = 12.0f;  // Thanh cuộn bo tròn hẳn
    style.GrabRounding      = 4.0f;   
    
    style.WindowBorderSize  = 1.0f;
    style.FrameBorderSize   = 0.0f; // Tắt viền mặc định để tự vẽ
    style.WindowPadding     = ImVec2(0, 0);
    style.FramePadding      = ImVec2(10, 8); 
    style.ItemSpacing       = ImVec2(10, 10); 

    ImVec4* colors = style.Colors;
    
    // NỀN ĐEN
    colors[ImGuiCol_WindowBg]              = ImVec4(0.04f, 0.05f, 0.06f, 0.98f);
    colors[ImGuiCol_ChildBg]               = ImVec4(0.06f, 0.07f, 0.09f, 1.00f);
    colors[ImGuiCol_Text]                  = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
    colors[ImGuiCol_Border]                = ImVec4(0.15f, 0.20f, 0.28f, 1.00f); 
    
    // CHECKBOX (Khi tích sẽ có nền xanh)
    colors[ImGuiCol_FrameBg]               = ImVec4(0.10f, 0.13f, 0.18f, 1.00f);
    colors[ImGuiCol_FrameBgHovered]        = ImVec4(0.15f, 0.20f, 0.28f, 1.00f);
    colors[ImGuiCol_FrameBgActive]         = ImVec4(0.18f, 0.50f, 0.90f, 1.00f); 
    colors[ImGuiCol_CheckMark]             = ImVec4(1.00f, 1.00f, 1.00f, 1.00f); // Dấu tích màu trắng
    
    // NÚT BẤM (TAB)
    colors[ImGuiCol_Button]                = ImVec4(0.12f, 0.15f, 0.20f, 1.00f);
    colors[ImGuiCol_ButtonHovered]         = ImVec4(0.18f, 0.25f, 0.35f, 1.00f);
    colors[ImGuiCol_ButtonActive]          = ImVec4(0.20f, 0.50f, 0.90f, 1.00f);
    
    // TIÊU ĐỀ XANH NAVY
    colors[ImGuiCol_TitleBg]               = ImVec4(0.15f, 0.25f, 0.40f, 1.00f);
    colors[ImGuiCol_TitleBgActive]         = ImVec4(0.18f, 0.30f, 0.50f, 1.00f);
    
    // THANH CUỘN
    colors[ImGuiCol_ScrollbarBg]           = ImVec4(0.02f, 0.02f, 0.02f, 0.00f);
    colors[ImGuiCol_ScrollbarGrab]         = ImVec4(0.40f, 0.45f, 0.50f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.50f, 0.55f, 0.60f, 1.00f);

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
                ImGui::SetNextWindowSize(ImVec2(580, 480), ImGuiCond_FirstUseEver);
                ImGui::SetNextWindowPos(ImVec2(50, 100), ImGuiCond_FirstUseEver);
                
                ImGui::Begin("##MainMenu", &menu_open, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar);

                // --- 1. CUSTOM TITLE BAR ---
                ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.18f, 0.30f, 0.50f, 1.0f)); // Xanh navy đậm
                ImGui::BeginChild("TitleBar", ImVec2(0, 40), false, ImGuiWindowFlags_NoScrollbar);
                {
                    const char* title = "Terraria Mod Menu";
                    float text_width = ImGui::CalcTextSize(title).x;
                    ImGui::SetCursorPosX((ImGui::GetWindowWidth() - text_width) * 0.5f);
                    ImGui::SetCursorPosY(10);
                    ImGui::Text("%s", title); 

                    // Nút X nằm độc lập bên phải
                    ImGui::SetCursorPosX(ImGui::GetWindowWidth() - 40);
                    ImGui::SetCursorPosY(8);
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0,0,0,0));
                    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 1.0f, 1.0f, 1.0f));
                    if (ImGui::Button("X", ImVec2(30, 25))) menu_open = false;
                    ImGui::PopStyleColor(2);
                }
                ImGui::EndChild();
                ImGui::PopStyleColor();

                ImGui::Dummy(ImVec2(0, 5));

                // --- 2. BODY ---
                // Cột trái: Tabs (Khung hộp viền xanh)
                ImGui::SetCursorPosX(10);
                ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.04f, 0.05f, 0.06f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.20f, 0.25f, 0.35f, 1.0f)); // Viền khung
                ImGui::BeginChild("LeftTabs", ImVec2(130, ImGui::GetContentRegionAvail().y - 10), true);
                {
                    ImGui::Dummy(ImVec2(0, 8));
                    ImGui::Indent(8);
                    auto TabButton = [](const char* label, int id, int& current) {
                        bool isActive = (current == id);
                        ImGui::PushStyleColor(ImGuiCol_Button, isActive ? ImVec4(0.15f, 0.35f, 0.60f, 1.0f) : ImVec4(0.10f, 0.13f, 0.18f, 1.0f));
                        ImGui::PushStyleColor(ImGuiCol_Text, isActive ? ImVec4(1,1,1,1) : ImVec4(0.7f,0.7f,0.7f,1));
                        if (ImGui::Button(label, ImVec2(110, 42))) current = id; // Nút cao hơn 1 chút
                        ImGui::PopStyleColor(2);
                        ImGui::Dummy(ImVec2(0, 6)); // Khoảng cách giữa các tab
                    };
                    TabButton("ESP", 0, current_tab);
                    TabButton("Aim", 1, current_tab);
                    TabButton("Function", 2, current_tab);
                    TabButton("Item", 3, current_tab);
                    ImGui::Unindent(8);
                }
                ImGui::EndChild();
                ImGui::PopStyleColor(2);

                ImGui::SameLine();

                // Cột phải: Nội dung
                ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.06f, 0.07f, 0.09f, 1.0f));
                ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(0.20f, 0.25f, 0.35f, 1.0f));
                ImGui::BeginChild("RightContent", ImVec2(0, ImGui::GetContentRegionAvail().y - 10), true);
                {
                    ImGui::Dummy(ImVec2(0, 5));
                    ImGui::Indent(10);
                    
                    if (current_tab == 0) {
                        // Vẽ checkbox thủ công để có nền xanh khi active
                        auto CustomCheckbox = [](const char* label, bool* v) {
                            ImGuiWindow* window = ImGui::GetCurrentWindow();
                            if (window->SkipItems) return false;
                            
                            ImGuiContext& g = *GImGui;
                            const ImGuiStyle& style = g.Style;
                            const ImGuiID id = window->GetID(label);
                            const ImVec2 label_size = ImGui::CalcTextSize(label, NULL, true);

                            const float square_sz = ImGui::GetFrameHeight();
                            const ImVec2 pos = window->DC.CursorPos;
                            const ImRect total_bb(pos, ImVec2(pos.x + square_sz + (label_size.x > 0.0f ? style.ItemInnerSpacing.x + label_size.x : 0.0f), pos.y + square_sz));
                            
                            ImGui::ItemSize(total_bb, style.FramePadding.y);
                            if (!ImGui::ItemAdd(total_bb, id)) return false;

                            bool hovered, held;
                            bool pressed = ImGui::ButtonBehavior(total_bb, id, &hovered, &held);
                            if (pressed) { *v = !(*v); ImGui::MarkItemEdited(id); }

                            const ImRect check_bb(pos, ImVec2(pos.x + square_sz, pos.y + square_sz));
                            
                            // Vẽ nền (Xanh nếu được tích)
                            ImU32 bg_col = ImGui::GetColorU32((hovered && held) ? ImGuiCol_FrameBgActive : hovered ? ImGuiCol_FrameBgHovered : (*v ? ImVec4(0.18f, 0.50f, 0.90f, 1.0f) : ImGuiCol_FrameBg));
                            window->DrawList->AddRectFilled(check_bb.Min, check_bb.Max, bg_col, style.FrameRounding);
                            
                            // Vẽ viền
                            ImU32 border_col = ImGui::GetColorU32(ImVec4(0.25f, 0.60f, 1.0f, 1.0f));
                            window->DrawList->AddRect(check_bb.Min, check_bb.Max, border_col, style.FrameRounding, 0, 1.5f);

                            // Vẽ dấu tích
                            if (*v) {
                                ImGui::RenderCheckMark(window->DrawList, check_bb.Min + ImVec2(square_sz * 0.2f, square_sz * 0.2f), ImGui::GetColorU32(ImGuiCol_CheckMark), square_sz * 0.6f);
                            }

                            // Vẽ chữ
                            if (label_size.x > 0.0f) {
                                ImGui::RenderText(ImVec2(check_bb.Max.x + style.ItemInnerSpacing.x, check_bb.Min.y + style.FramePadding.y), label);
                            }
                            return pressed;
                        };

                        static bool esp_enabled = false;
                        CustomCheckbox("ESP Enabled", &esp_enabled);
                        
                        ImGui::Dummy(ImVec2(0, 5));
                        ImGui::TextColored(ImVec4(0.25f, 0.60f, 1.0f, 1.0f), "Heroes");
                        
                        ImGui::PushStyleColor(ImGuiCol_Separator, ImVec4(0.20f, 0.25f, 0.35f, 1.0f));
                        ImGui::Separator();
                        ImGui::PopStyleColor();
                        
                        static bool enemy_heroes = false;
                        CustomCheckbox("Enemy Heroes", &enemy_heroes);
                        
                        ImGui::Dummy(ImVec2(0, 5));
                        static bool box = false, icon = false;
                        CustomCheckbox("Box", &box); ImGui::SameLine(160);
                        CustomCheckbox("Icon", &icon);
                        
                        static bool hp_arc = false, hp_text = false;
                        CustomCheckbox("HP Arc", &hp_arc); ImGui::SameLine(160);
                        CustomCheckbox("HP Text", &hp_text);
                        
                        static bool names = false, distance = false;
                        CustomCheckbox("Names", &names); ImGui::SameLine(160);
                        CustomCheckbox("Distance", &distance);
                        
                        static bool skill_cd = false, ult_hud = false;
                        CustomCheckbox("Skill CD", &skill_cd); ImGui::SameLine(160);
                        CustomCheckbox("Ult HUD", &ult_hud);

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
                    
                    ImGui::Unindent(10);
                }
                ImGui::EndChild();
                ImGui::PopStyleColor(2);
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
