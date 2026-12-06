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
#include "imgui_internal.h"
#include "backends/imgui_impl_opengl3.h"
#include <shadowhook.h>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "TerrariaMod", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "TerrariaMod", __VA_ARGS__)

static char g_crash_path[256] = {0};
static std::vector<unsigned char> g_font_data;

// ==================== THEME ====================
// Xanh dương rực rỡ (#3B82F6)
static const ImU32 COL_ACCENT = IM_COL32(59, 130, 246, 255); 
// Xanh đậm hơn một chút để làm gradient header (#2563EB)
static const ImU32 COL_ACCENT_DARK = IM_COL32(37, 99, 235, 255); 

static const ImU32 COL_TAB_IDLE = IM_COL32(50, 56, 66, 255); 
static const ImU32 COL_TAB_HOVER = IM_COL32(65, 72, 85, 255); 
static const ImU32 COL_TEXT_WHITE = IM_COL32(255, 255, 255, 255);
static const char* MENU_TITLE = "Terraria Mod Menu";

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
    font_config.OversampleH = 3;
    font_config.OversampleV = 3;
    font_config.PixelSnapH = true;
    font_config.FontDataOwnedByAtlas = false;

    if (!g_font_data.empty()) {
        io.Fonts->AddFontFromMemoryTTF(g_font_data.data(), g_font_data.size(), 28.0f, &font_config);
    } else {
        io.Fonts->AddFontDefault();
    }

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding    = 8.0f;
    style.ChildRounding     = 6.0f;
    style.FrameRounding     = 6.0f;
    style.ScrollbarRounding = 8.0f;
    style.GrabRounding      = 8.0f;

    style.WindowBorderSize  = 1.0f;
    style.FrameBorderSize   = 1.0f;
    style.WindowPadding     = ImVec2(0, 0);
    style.FramePadding      = ImVec2(10, 7);
    style.ItemSpacing       = ImVec2(8, 8);

    ImVec4* colors = style.Colors;
    // NỀN TỔNG THỂ
    colors[ImGuiCol_WindowBg]              = ImVec4(0.09f, 0.10f, 0.12f, 0.98f);
    colors[ImGuiCol_ChildBg]               = ImVec4(0.11f, 0.12f, 0.15f, 1.00f);
    colors[ImGuiCol_Text]                  = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
    colors[ImGuiCol_Border]                = ImVec4(0.20f, 0.25f, 0.30f, 1.00f);
    
    // Ô COMBO BOX & INPUT (Sáng lên, màu xanh khi active)
    colors[ImGuiCol_FrameBg]               = ImVec4(0.15f, 0.17f, 0.21f, 1.00f);
    colors[ImGuiCol_FrameBgHovered]        = ImVec4(0.20f, 0.23f, 0.28f, 1.00f);
    colors[ImGuiCol_FrameBgActive]         = ImVec4(0.23f, 0.51f, 0.96f, 1.00f); // Màu xanh sáng
    colors[ImGuiCol_CheckMark]             = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
    
    // DROPDOWN POPUP (Danh sách xổ xuống)
    colors[ImGuiCol_PopupBg]               = ImVec4(0.12f, 0.14f, 0.18f, 1.00f);
    colors[ImGuiCol_Header]                = ImVec4(0.23f, 0.51f, 0.96f, 1.00f); // Xanh khi hover item
    colors[ImGuiCol_HeaderHovered]         = ImVec4(0.28f, 0.56f, 1.00f, 1.00f);
    
    colors[ImGuiCol_Separator]             = ImVec4(0.20f, 0.25f, 0.30f, 1.00f);
    colors[ImGuiCol_ScrollbarBg]           = ImVec4(0.02f, 0.02f, 0.02f, 0.00f);
    colors[ImGuiCol_ScrollbarGrab]         = ImVec4(0.30f, 0.35f, 0.40f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.40f, 0.45f, 0.50f, 1.00f);

    ImGui_ImplOpenGL3_Init("#version 300 es");
    imgui_ready = true;
    LOGI("=== IMGUI READY ===");
}

static bool CustomCheckbox(const char* label, bool* v) {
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

    ImU32 bg_col = *v ? COL_ACCENT : (hovered ? IM_COL32(50, 56, 66, 255) : IM_COL32(35, 40, 48, 255));

    window->DrawList->AddRectFilled(check_bb.Min, check_bb.Max, bg_col, style.FrameRounding);
    if (!*v)
        window->DrawList->AddRect(check_bb.Min, check_bb.Max, IM_COL32(70, 80, 95, 255), style.FrameRounding, 0, 1.3f);

    if (*v) {
        ImVec2 check_pos(check_bb.Min.x + square_sz * 0.22f, check_bb.Min.y + square_sz * 0.22f);
        ImGui::RenderCheckMark(window->DrawList, check_pos, IM_COL32(255, 255, 255, 255), square_sz * 0.56f);
    }

    if (label_size.x > 0.0f) {
        ImGui::RenderText(ImVec2(check_bb.Max.x + style.ItemInnerSpacing.x, check_bb.Min.y + (square_sz - label_size.y) * 0.5f), label);
    }
    return pressed;
}

// ==================== FLOATING BALL (Nút bật menu) ====================
static ImVec2 ball_pos(0, 0);
static bool ball_placed = false;

static void DrawBall(float width, float height) {
    if (!ball_placed) {
        ball_pos = ImVec2(width - 80.0f, height * 0.35f);
        ball_placed = true;
    }

    ImGui::SetNextWindowPos(ball_pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(64, 64));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
    ImGui::Begin("##Ball", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoNav |
                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground);
    ImGui::InvisibleButton("##ballbtn", ImVec2(64, 64));

    static bool dragging = false;
    static ImVec2 drag_off(0, 0);
    static float drag_total = 0;

    ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsItemActivated()) {
        dragging = true;
        drag_total = 0;
        drag_off = ImVec2(io.MousePos.x - ball_pos.x, io.MousePos.y - ball_pos.y);
    }
    if (dragging && ImGui::IsItemActive()) {
        ImVec2 np(io.MousePos.x - drag_off.x, io.MousePos.y - drag_off.y);
        drag_total += ImFabs(np.x - ball_pos.x) + ImFabs(np.y - ball_pos.y);
        np.x = ImClamp(np.x, 6.0f, width - 70.0f);
        np.y = ImClamp(np.y, 6.0f, height - 70.0f);
        ball_pos = np;
    }
    if (ImGui::IsItemDeactivated()) {
        dragging = false;
        if (drag_total < 14.0f) menu_open = true; // Chạm nhẹ để mở menu
        ball_pos.x = (ball_pos.x + 32.0f > width * 0.5f) ? (width - 70.0f) : 6.0f; // Tự động nép vào lề
    }

    ImVec2 wp = ImGui::GetWindowPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImVec2 c(wp.x + 32.0f, wp.y + 32.0f);
    dl->AddCircleFilled(c, 30.0f, IM_COL32(244, 247, 251, 255));
    dl->AddCircle(c, 17.0f, COL_ACCENT, 0, 3.2f);
    dl->AddCircleFilled(c, 6.5f, COL_ACCENT);

    ImGui::End();
    ImGui::PopStyleColor();
}

// ==================== MENU CHINH ====================
static void DrawMenu() {
    ImGui::SetNextWindowSize(ImVec2(650, 500), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(60, 110), ImGuiCond_FirstUseEver);
    ImGui::Begin("##MainMenu", &menu_open, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse);

    ImVec2 p = ImGui::GetWindowPos();
    ImVec2 sz = ImGui::GetWindowSize();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiStyle& style = ImGui::GetStyle();
    ImFont* font = ImGui::GetFont(); 
    float fontSize = ImGui::GetFontSize(); 

    // ===== 1. HEADER (GRADIENT XANH RỰC RỠ) =====
    const float HDR_H = 46.0f;

    // Vẽ nền gradient từ xanh đậm lên xanh sáng
    dl->AddRectFilledMultiColor(
        p, ImVec2(p.x + sz.x, p.y + HDR_H),
        COL_ACCENT_DARK, COL_ACCENT_DARK, COL_ACCENT, COL_ACCENT
    );
    
    // Viền sáng bóng ở trên
    dl->AddLine(ImVec2(p.x + style.WindowRounding, p.y + 1), ImVec2(p.x + sz.x - style.WindowRounding, p.y + 1), IM_COL32(255, 255, 255, 100), 1.5f);
    // Viền ngoài
    dl->AddRect(p, ImVec2(p.x + sz.x, p.y + HDR_H), IM_COL32(100, 150, 255, 200), style.WindowRounding, ImDrawFlags_RoundCornersTop, 1.0f);

    // Title
    ImVec2 tsz = font->CalcTextSizeA(fontSize, 100000.0f, 0.0f, MENU_TITLE);
    dl->AddText(font, fontSize, ImVec2(p.x + (sz.x - tsz.x) * 0.5f, p.y + (HDR_H - tsz.y) * 0.5f), COL_TEXT_WHITE, MENU_TITLE);

    // Nút Close (X)
    ImGui::SetCursorPos(ImVec2(sz.x - 42, 9));
    if (ImGui::InvisibleButton("##close", ImVec2(34, 28))) menu_open = false;
    ImVec2 cm = ImGui::GetItemRectMin();
    ImVec2 cx = ImGui::GetItemRectMax();
    ImVec2 cc((cm.x + cx.x) * 0.5f, (cm.y + cx.y) * 0.5f);
    float xr = 7.0f;
    dl->AddLine(ImVec2(cc.x - xr, cc.y - xr), ImVec2(cc.x + xr, cc.y + xr), COL_TEXT_WHITE, 2.4f);
    dl->AddLine(ImVec2(cc.x + xr, cc.y - xr), ImVec2(cc.x - xr, cc.y + xr), COL_TEXT_WHITE, 2.4f);

    // ===== 2. BODY =====
    const float body_y = HDR_H + 10.0f;
    const float body_h = sz.y - body_y - 8.0f;

    // --- Cột Tab ---
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.06f, 0.07f, 0.09f, 1.00f));
    ImGui::SetCursorPos(ImVec2(8, body_y));
    ImGui::BeginChild("LeftTabs", ImVec2(180, body_h), true);
    {
        float child_width = ImGui::GetWindowWidth();
        
        auto TabButton = [&font, fontSize, child_width](const char* label, int id, int& current) {
            ImGui::PushID(id);
            ImVec2 size(150, 45); 
            float pos_x = (child_width - size.x) * 0.5f; 
            
            ImGui::SetCursorPosX(pos_x);
            ImVec2 pos = ImGui::GetCursorScreenPos();

            if (ImGui::InvisibleButton(label, size)) current = id;

            bool isActive = (current == id);
            bool hovered = ImGui::IsItemHovered();

            ImU32 bg_col = isActive ? COL_ACCENT : (hovered ? COL_TAB_HOVER : COL_TAB_IDLE);
            ImGui::GetWindowDrawList()->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), bg_col, 6.0f);

            ImVec2 textSize = font->CalcTextSizeA(fontSize, 100000.0f, 0.0f, label);
            ImVec2 textPos = ImVec2(pos.x + (size.x - textSize.x) * 0.5f, pos.y + (size.y - textSize.y) * 0.5f);
            ImGui::GetWindowDrawList()->AddText(font, fontSize, textPos, COL_TEXT_WHITE, label);

            ImGui::PopID();
            ImGui::Dummy(ImVec2(0, 8)); 
        };

        ImGui::SetCursorPosY(10); 
        TabButton("ESP", 0, current_tab);
        TabButton("Aim", 1, current_tab);
        TabButton("Function", 2, current_tab);
        TabButton("Item", 3, current_tab);
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    // --- Cột Nội dung (Bên phải) ---
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.10f, 0.11f, 0.14f, 1.00f));
    ImGui::SetCursorPos(ImVec2(196, body_y)); 
    ImGui::BeginChild("RightContent", ImVec2(sz.x - 204.0f, body_h), true);
    {
        ImGui::Indent(12);
        ImGui::Dummy(ImVec2(0, 4));

        if (current_tab == 0) {
            static bool esp_enabled = false;
            CustomCheckbox("ESP Enabled", &esp_enabled);

            ImGui::Dummy(ImVec2(0, 4));
            ImGui::TextColored(ImVec4(0.23f, 0.51f, 0.96f, 1.0f), "Heroes"); // Chữ xanh sáng
            ImGui::Separator();

            static bool enemy_heroes = false;
            CustomCheckbox("Enemy Heroes", &enemy_heroes);

            static bool box = false, icon = false;
            CustomCheckbox("Box", &box); ImGui::SameLine(200); CustomCheckbox("Icon", &icon);

            static bool hp_arc = false, hp_text = false;
            CustomCheckbox("HP Arc", &hp_arc); ImGui::SameLine(200); CustomCheckbox("HP Text", &hp_text);

            static bool names = false, distance = false;
            CustomCheckbox("Names", &names); ImGui::SameLine(200); CustomCheckbox("Distance", &distance);

            static bool skill_cd = false, ult_hud = false;
            CustomCheckbox("Skill CD", &skill_cd); ImGui::SameLine(200); CustomCheckbox("Ult HUD", &ult_hud);

            ImGui::Dummy(ImVec2(0, 4));

            static int combo_idx = 0;
            ImGui::SetNextItemWidth(180);
            ImGui::Combo("##skillcd_mode", &combo_idx, "Always\0Enemy\0Local\0");
            ImGui::SameLine();
            ImGui::Text("Skill CD");
        } else if (current_tab == 1) {
            static bool aim_enabled = false;
            CustomCheckbox("Aim Enabled", &aim_enabled);
        } else {
            const char* msg = "Coming soon...";
            ImVec2 ts = ImGui::CalcTextSize(msg);
            ImVec2 cw = ImGui::GetWindowSize();
            ImGui::SetCursorPos(ImVec2((cw.x - ts.x) * 0.5f, body_h * 0.35f));
            ImGui::TextColored(ImVec4(0.55f, 0.58f, 0.63f, 1.0f), "%s", msg);
        }

        ImGui::Unindent(12);
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    ImGui::End();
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

            // LOGIC BẬT TẮT MENU VÀ NÚT NỔI
            if (menu_open) {
                DrawMenu();
            } else {
                DrawBall((float)width, (float)height);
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
