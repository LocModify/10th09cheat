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
// Màu xanh chủ đạo, đồng bộ với checkbox và tab active
static const ImU32 COL_ACCENT = IM_COL32(64, 122, 202, 255);

// Màu nền tab (tối, nhưng không quá đen)
static const ImU32 COL_TAB_IDLE   = IM_COL32(38, 42, 49, 255);
static const ImU32 COL_TAB_HOVER  = IM_COL32(53, 60, 70, 255);

// Màu chữ tab: Trắng sáng khi active, Xám sáng khi không active
static const ImU32 COL_TEXT_ACTIVE = IM_COL32(255, 255, 255, 255);
static const ImU32 COL_TEXT_IDLE   = IM_COL32(220, 225, 230, 255);

static const char* MENU_TITLE = "Terraria Mod Menu";
static const float TAB_FONT_SIZE = 22.0f;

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

    io.FontGlobalScale = 1.0f;

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding    = 10.0f;
    style.ChildRounding     = 8.0f;
    style.FrameRounding     = 6.0f;
    style.ScrollbarRounding = 8.0f;
    style.GrabRounding      = 8.0f;

    style.WindowBorderSize  = 1.0f;
    style.FrameBorderSize   = 1.0f;
    style.WindowPadding     = ImVec2(0, 0);
    style.FramePadding      = ImVec2(10, 7);
    style.ItemSpacing       = ImVec2(8, 8);
    style.ScrollbarSize     = 14.0f;

    ImVec4* colors = style.Colors;
    colors[ImGuiCol_WindowBg]              = ImVec4(0.063f, 0.071f, 0.086f, 0.97f);
    colors[ImGuiCol_ChildBg]               = ImVec4(0.082f, 0.094f, 0.114f, 1.00f);
    colors[ImGuiCol_Text]                  = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
    colors[ImGuiCol_TextDisabled]          = ImVec4(0.55f, 0.58f, 0.63f, 1.00f);
    colors[ImGuiCol_Border]                = ImVec4(0.18f, 0.21f, 0.25f, 1.00f);

    colors[ImGuiCol_FrameBg]               = ImVec4(0.114f, 0.125f, 0.149f, 1.00f);
    colors[ImGuiCol_FrameBgHovered]        = ImVec4(0.169f, 0.192f, 0.227f, 1.00f);
    colors[ImGuiCol_FrameBgActive]         = ImVec4(0.251f, 0.478f, 0.792f, 1.00f);
    colors[ImGuiCol_CheckMark]             = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);

    colors[ImGuiCol_Button]                = ImVec4(0.114f, 0.125f, 0.149f, 1.00f);
    colors[ImGuiCol_ButtonHovered]         = ImVec4(0.169f, 0.192f, 0.227f, 1.00f);
    colors[ImGuiCol_ButtonActive]          = ImVec4(0.251f, 0.478f, 0.792f, 1.00f);

    colors[ImGuiCol_PopupBg]               = ImVec4(0.071f, 0.078f, 0.094f, 0.98f);
    colors[ImGuiCol_Separator]             = ImVec4(0.165f, 0.188f, 0.224f, 1.00f);

    colors[ImGuiCol_ScrollbarBg]           = ImVec4(0.02f, 0.02f, 0.02f, 0.00f);
    colors[ImGuiCol_ScrollbarGrab]         = ImVec4(0.28f, 0.32f, 0.38f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.36f, 0.41f, 0.48f, 1.00f);
    colors[ImGuiCol_ScrollbarGrabActive]   = ImVec4(0.45f, 0.51f, 0.59f, 1.00f);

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

    ImU32 bg_col;
    if (*v) {
        bg_col = COL_ACCENT;
    } else if (hovered) {
        bg_col = IM_COL32(43, 49, 58, 255);
    } else {
        bg_col = IM_COL32(29, 32, 38, 255);
    }

    window->DrawList->AddRectFilled(check_bb.Min, check_bb.Max, bg_col, style.FrameRounding);
    if (!*v)
        window->DrawList->AddRect(check_bb.Min, check_bb.Max, IM_COL32(58, 66, 78, 255), style.FrameRounding, 0, 1.3f);

    if (*v) {
        ImVec2 check_pos(check_bb.Min.x + square_sz * 0.22f, check_bb.Min.y + square_sz * 0.22f);
        ImGui::RenderCheckMark(window->DrawList, check_pos, IM_COL32(255, 255, 255, 255), square_sz * 0.56f);
    }

    if (label_size.x > 0.0f) {
        ImGui::RenderText(ImVec2(check_bb.Max.x + style.ItemInnerSpacing.x, check_bb.Min.y + (square_sz - label_size.y) * 0.5f), label);
    }
    return pressed;
}

// ==================== FLOATING BALL ====================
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
        if (drag_total < 14.0f) menu_open = true;
        ball_pos.x = (ball_pos.x + 32.0f > width * 0.5f) ? (width - 70.0f) : 6.0f;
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
    ImGui::SetNextWindowSize(ImVec2(600, 480), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(60, 110), ImGuiCond_FirstUseEver);
    ImGui::Begin("##MainMenu", &menu_open, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse);

    ImVec2 p = ImGui::GetWindowPos();
    ImVec2 sz = ImGui::GetWindowSize();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiStyle& style = ImGui::GetStyle();

    // ===== 1. HEADER GRADIENT BÓNG & TRONG =====
    const float HDR_H = 46.0f;

    // Gradient chính: Từ xanh đậm ở trên xuống xanh sáng hơn ở dưới
    ImU32 top_col = IM_COL32(30, 60, 110, 255);    // Xanh navy đậm
    ImU32 bot_col = IM_COL32(60, 130, 220, 255);   // Xanh sáng hơn

    // Vẽ nền gradient
    dl->AddRectFilledMultiColor(
        p, ImVec2(p.x + sz.x, p.y + HDR_H),
        top_col, top_col, bot_col, bot_col
    );

    // Lớp phủ gradient trong suốt để tạo hiệu ứng "bóng" (highlight)
    dl->AddRectFilledMultiColor(
        p, ImVec2(p.x + sz.x, p.y + HDR_H * 0.4f),
        IM_COL32(255, 255, 255, 40), IM_COL32(255, 255, 255, 40),
        IM_COL32(255, 255, 255, 0),  IM_COL32(255, 255, 255, 0)
    );

    // Viền mỏng để tăng độ sắc nét
    dl->AddRect(
        p, ImVec2(p.x + sz.x, p.y + HDR_H),
        IM_COL32(100, 150, 255, 150), style.WindowRounding, ImDrawFlags_RoundCornersTop, 1.0f
    );

    // ===== 2. TITLE =====
    {
        ImFont* font = ImGui::GetFont();
        ImVec2 tsz = font->CalcTextSizeA(TAB_FONT_SIZE, 100000.0f, 0.0f, MENU_TITLE);
        dl->AddText(font, TAB_FONT_SIZE,
                    ImVec2(p.x + (sz.x - tsz.x) * 0.5f, p.y + (HDR_H - tsz.y) * 0.5f),
                    IM_COL32(255, 255, 255, 255), MENU_TITLE);
    }

    // ===== 3. NÚT CLOSE (X) =====
    ImGui::SetCursorPos(ImVec2(sz.x - 42, 9));
    if (ImGui::InvisibleButton("##close", ImVec2(34, 28))) menu_open = false;
    ImVec2 cm = ImGui::GetItemRectMin();
    ImVec2 cx = ImGui::GetItemRectMax();
    ImVec2 cc((cm.x + cx.x) * 0.5f, (cm.y + cx.y) * 0.5f);
    float xr = 7.0f;
    dl->AddLine(ImVec2(cc.x - xr, cc.y - xr), ImVec2(cc.x + xr, cc.y + xr), IM_COL32(240, 244, 250, 255), 2.4f);
    dl->AddLine(ImVec2(cc.x + xr, cc.y - xr), ImVec2(cc.x - xr, cc.y + xr), IM_COL32(240, 244, 250, 255), 2.4f);

    // ===== 4. BODY =====
    const float body_y = HDR_H + 10.0f;
    const float body_h = sz.y - body_y - 8.0f;

    // --- Cột tab trái (Rộng hơn: 170px, nút 150x46) ---
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.039f, 0.047f, 0.059f, 1.00f));
    ImGui::SetCursorPos(ImVec2(8, body_y));
    ImGui::BeginChild("LeftTabs", ImVec2(170, body_h), true);
    {
        ImGui::SetCursorPos(ImVec2(10, 10));
        auto TabButton = [](const char* label, int id, int& current) {
            ImGui::PushID(id);
            ImVec2 pos = ImGui::GetCursorScreenPos();
            ImVec2 size(150, 46); // Kích thước lớn hơn

            bool clicked = ImGui::InvisibleButton(label, size);
            if (clicked) current = id;

            bool isActive = (current == id);
            bool hovered = ImGui::IsItemHovered();

            ImU32 bg_col = isActive ? COL_ACCENT : (hovered ? COL_TAB_HOVER : COL_TAB_IDLE);
            ImGui::GetWindowDrawList()->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), bg_col, 7.0f);

            // Chữ tab căn giữa hoàn hảo, màu sáng
            ImFont* font = ImGui::GetFont();
            ImVec2 textSize = font->CalcTextSizeA(TAB_FONT_SIZE, 100000.0f, 0.0f, label);
            ImVec2 textPos = ImVec2(pos.x + (size.x - textSize.x) * 0.5f, pos.y + (size.y - textSize.y) * 0.5f);
            ImU32 text_col = isActive ? COL_TEXT_ACTIVE : COL_TEXT_IDLE;
            ImGui::GetWindowDrawList()->AddText(font, TAB_FONT_SIZE, textPos, text_col, label);

            ImGui::PopID();
            ImGui::Dummy(ImVec2(0, 2));
        };

        TabButton("ESP", 0, current_tab);
        TabButton("Aim", 1, current_tab);
        TabButton("Function", 2, current_tab);
        TabButton("Item", 3, current_tab);
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    // --- Cột nội dung phải ---
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.082f, 0.094f, 0.114f, 1.00f));
    ImGui::SetCursorPos(ImVec2(186, body_y)); // Dịch sang phải do cột trái rộng hơn
    ImGui::BeginChild("RightContent", ImVec2(sz.x - 194.0f, body_h), true);
    {
        ImGui::Indent(12);
        ImGui::Dummy(ImVec2(0, 4));

        if (current_tab == 0) {
            static bool esp_enabled = false;
            CustomCheckbox("ESP Enabled", &esp_enabled);

            ImGui::Dummy(ImVec2(0, 4));
            ImGui::TextColored(ImVec4(0.30f, 0.53f, 0.85f, 1.0f), "Heroes");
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

            if (menu_open) DrawMenu();
            else DrawBall((float)width, (float)height);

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