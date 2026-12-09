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
#include <cmath>
#include <vector>

#include "imgui.h"
#include "imgui_internal.h"
#include "backends/imgui_impl_opengl3.h"
#include <shadowhook.h>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "TerrariaMod", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "TerrariaMod", __VA_ARGS__)

static char g_crash_path[256] = {0};
static std::vector<unsigned char> g_font_data;

static int g_icon_w = 0, g_icon_h = 0;
static std::vector<unsigned int> g_icon_pixels;
static GLuint g_icon_texture = 0;

static bool menu_disabled = false; 
static bool menu_open = true;
static bool show_exit_confirm = false; 

static bool imgui_ready = false; 
static bool g_backend_ready = false; // GL backend (shader/VBO/font texture) con song trong EGL context hien tai
static int current_tab = 0;
static bool is_hooked = false;
static auto last_frame_time = std::chrono::high_resolution_clock::now();

// Bien trang thai ESP
static bool esp_enabled = false;
static bool esp_enemies = false;
static bool esp_enemy_count = false; 
static bool esp_boss = false;
static bool esp_settings[8] = {false};

// Mang trang thai cho cac item (6 item)
static bool item_toggles[6] = {false}; 
static const char* item_names[] = {
    "Life Crystal", "Life Fruit", "Chest", "Enchanted Sword", "Extractinator", "Plantera's Bulb"
};
static const int item_count = sizeof(item_names) / sizeof(item_names[0]);

// Mac dinh vi tri Top (0)
static int esp_line_origin = 0; 

// Bien luu scroll de khoi phuc sau khi resume
static float g_saved_scroll_y = 0.0f;
static bool g_need_restore_scroll = false;

// Danh sach NPC rut gon
static const char* npc_names[] = {
    "Golfer", "Wizard", "Tortured Soul", "Skeleton Merchant",
    "Mechanic", "Tavernkeep", "Bound Goblin"
};
static const int npc_count = sizeof(npc_names) / sizeof(npc_names[0]);
static bool npc_toggles[7] = {false}; 

// ==================== THEME (DEEP SPACE) ====================
static const ImU32 COL_HDR_TOP    = IM_COL32(28, 40, 78, 255);    
static const ImU32 COL_HDR_BOT    = IM_COL32(9, 13, 28, 255);     
static const ImU32 COL_ACCENT     = IM_COL32(74, 118, 224, 255);  
static const ImU32 COL_TAB_IDLE   = IM_COL32(20, 24, 38, 255);    
static const ImU32 COL_TAB_HOVER  = IM_COL32(34, 42, 64, 255);    
static const ImU32 COL_TEXT_WHITE = IM_COL32(255, 255, 255, 255);
static const char* MENU_TITLE     = "Terraria Mod Menu";
static const float TAB_FONT_SIZE  = 22.0f;

static ImU32 LerpCol(ImU32 a, ImU32 b, float f) {
    int ar = a & 0xFF, ag = (a >> 8) & 0xFF, ab = (a >> 16) & 0xFF, aa = (a >> 24) & 0xFF;
    int br = b & 0xFF, bg = (b >> 8) & 0xFF, bb = (b >> 16) & 0xFF, ba = (b >> 24) & 0xFF;
    return IM_COL32(ar + (int)((br - ar) * f),
                    ag + (int)((bg - ag) * f),
                    ab + (int)((bb - ab) * f),
                    aa + (int)((ba - aa) * f));
}

// ==================== ESP ENGINE ====================
struct EspTarget {
    float cx, cy; float w, h; float hp, maxhp; float dist_tiles; const char* name; ImU32 color;
};

static std::vector<EspTarget> g_esp_targets;

static void EspText(ImDrawList* dl, ImFont* font, float size, float y, float center_x, ImU32 col, const char* txt) {
    if (!font) return; 
    ImVec2 ts = font->CalcTextSizeA(size, 100000.0f, 0.0f, txt);
    ImVec2 p(center_x - ts.x * 0.5f, y);
    dl->AddText(font, size, ImVec2(p.x + 1.0f, p.y + 1.0f), IM_COL32(0, 0, 0, 190), txt);
    dl->AddText(font, size, p, col, txt);
}

static void EspDrawCornerBox(ImDrawList* dl, float x, float y, float w, float h, ImU32 col) {
    const float lw = w * 0.25f, lh = h * 0.25f, th = 1.8f; const ImU32 sh = IM_COL32(0, 0, 0, 150);
    auto corner = [&](ImVec2 p1, ImVec2 p2, ImVec2 p3) {
        dl->AddLine(ImVec2(p1.x + 1, p1.y + 1), ImVec2(p2.x + 1, p2.y + 1), sh, th);
        dl->AddLine(ImVec2(p1.x + 1, p1.y + 1), ImVec2(p3.x + 1, p3.y + 1), sh, th);
        dl->AddLine(p1, p2, col, th); dl->AddLine(p1, p3, col, th);
    };
    corner(ImVec2(x, y), ImVec2(x + lw, y), ImVec2(x, y + lh));
    corner(ImVec2(x + w, y), ImVec2(x + w - lw, y), ImVec2(x + w, y + lh));
    corner(ImVec2(x, y + h), ImVec2(x + lw, y + h), ImVec2(x, y + h - lh));
    corner(ImVec2(x + w, y + h), ImVec2(x + w - lw, y + h), ImVec2(x + w, y + h - lh));
}

static void EspDrawHPBar(ImDrawList* dl, float x, float y, float h, float hp, float maxhp) {
    float pct = (maxhp > 0.0f) ? hp / maxhp : 0.0f;
    if (pct < 0.0f) pct = 0.0f; if (pct > 1.0f) pct = 1.0f;
    float bw = h * 0.10f; if (bw < 3.0f) bw = 3.0f; if (bw > 10.0f) bw = 10.0f;
    ImU32 fill = (pct > 0.6f) ? IM_COL32(60, 230, 110, 255) : (pct > 0.3f) ? IM_COL32(255, 205, 60, 255) : IM_COL32(255, 70, 70, 255);
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + bw, y + h), IM_COL32(0, 0, 0, 200));
    float fh = h * pct;
    if (fh > 1.0f) dl->AddRectFilled(ImVec2(x + 1, y + h - fh), ImVec2(x + bw - 1, y + h - 1), fill);
}

// ==================== BOSS INDICATOR ====================
static void DrawBossIndicator(ImDrawList* dl, float sw, float sh, float bx, float by, ImU32 color) {
    float margin = 40.0f;
    bool on_screen = (bx > margin && bx < sw - margin && by > margin && by < sh - margin);
    
    if (on_screen) {
        float arrowY = by - 55.0f; 
        ImVec2 p1(bx, arrowY + 12.0f); 
        ImVec2 p2(bx - 10.0f, arrowY);
        ImVec2 p3(bx + 10.0f, arrowY);
        dl->AddTriangleFilled(p1, p2, p3, color);
    } else {
        ImVec2 center(sw * 0.5f, sh * 0.5f);
        float dx = bx - center.x; float dy = by - center.y;
        float angle = atan2f(dy, dx);
        
        float t_x = 999999.0f; float t_y = 999999.0f;
        if (dx > 0.1f) t_x = (sw - margin - center.x) / dx; else if (dx < -0.1f) t_x = (margin - center.x) / dx;
        if (dy > 0.1f) t_y = (sh - margin - center.y) / dy; else if (dy < -0.1f) t_y = (margin - center.y) / dy;
        
        float t = fminf(t_x, t_y);
        ImVec2 arrowPos(center.x + dx * t, center.y + dy * t);
        float size = 16.0f;
        ImVec2 p1(arrowPos.x + cosf(angle) * size, arrowPos.y + sinf(angle) * size);
        ImVec2 p2(arrowPos.x + cosf(angle + 2.5f) * size, arrowPos.y + sinf(angle + 2.5f) * size);
        ImVec2 p3(arrowPos.x + cosf(angle - 2.5f) * size, arrowPos.y + sinf(angle - 2.5f) * size);
        
        dl->AddTriangleFilled(p1, p2, p3, color);
    }
}

// ==================== DEMO GIA LAP MUC TIEU ====================
struct DemoEnt { float frac; int kind; float w, h; float hp, maxhp; float dist0, dist_amp; const char* name; ImU32 color; };
static DemoEnt g_demo_ents[] = {
    { 0.30f, 0,  60.0f, 126.0f,  100.0f, 100.0f,  8.0f, 3.0f, "Steve",          IM_COL32(255, 64, 64, 255) },
    { 0.62f, 0,  60.0f, 126.0f,   34.0f, 100.0f, 14.0f, 5.0f, "MaxFire99",      IM_COL32(255, 64, 64, 255) },
    { 0.14f, 0,  54.0f, 120.0f,   45.0f,  45.0f, 21.0f, 4.0f, "Zombie",         IM_COL32(255,150, 40, 255) },
    { 0.80f, 0,  48.0f,  66.0f,   25.0f,  25.0f, 26.0f, 6.0f, "Blue Slime",     IM_COL32(255,150, 40, 255) },
    { 0.42f, 1,  66.0f,  60.0f,   40.0f,  40.0f, 18.0f, 7.0f, "Demon Eye",      IM_COL32(255,150, 40, 255) },
    { 0.52f, 1, 200.0f, 230.0f,  860.0f,1400.0f, 33.0f, 8.0f, "Eye of Cthulhu", IM_COL32(178, 70,255, 255) },
};
static const int DEMO_N = (int)(sizeof(g_demo_ents) / sizeof(g_demo_ents[0]));

static void CollectDemoTargets(float screenW, float screenH) {
    g_esp_targets.clear();
    float t = (float)ImGui::GetTime();
    float ground_y = screenH * 0.72f;

    for (int i = 0; i < DEMO_N; i++) {
        DemoEnt& e = g_demo_ents[i];
        EspTarget tgt;
        tgt.name  = e.name; tgt.color = e.color; tgt.hp    = e.hp;
        tgt.maxhp = e.maxhp; tgt.w     = e.w;    tgt.h     = e.h;
        tgt.dist_tiles = e.dist0 + sinf(t * 0.25f + (float)i * 1.7f) * e.dist_amp;

        if (e.kind == 0) {
            float hop = fabsf(sinf(t * 1.6f + (float)i)) * 6.0f;
            tgt.cx = screenW * e.frac + sinf(t * 0.35f + (float)i * 2.1f) * screenW * 0.07f;
            tgt.cy = ground_y + hop - e.h * 0.5f;
        } else {
            float fly_y = (e.h > 100.0f) ? 0.30f : 0.42f;
            tgt.cx = screenW * e.frac + sinf(t * 0.30f + (float)i) * screenW * 0.13f;
            tgt.cy = screenH * fly_y + cosf(t * 0.9f + (float)i) * 26.0f;
        }
        g_esp_targets.push_back(tgt);
    }
}

static void RunESP() {
    if (!esp_enabled) return;

    ImVec2 disp = ImGui::GetIO().DisplaySize;
    float sw = disp.x, sh = disp.y;
    if (sw <= 1.0f || sh <= 1.0f) return;

    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    if (!dl) return;
    
    ImFont* font = ImGui::GetFont();
    if (!font) return; 

    CollectDemoTargets(sw, sh);
    
    ImVec2 origin(sw * 0.5f, sh); 
    if (esp_line_origin == 0) origin = ImVec2(sw * 0.5f, 0.0f);
    else if (esp_line_origin == 1) origin = ImVec2(sw * 0.5f, sh * 0.5f);

    for (size_t i = 0; i < g_esp_targets.size(); i++) {
        EspTarget& e = g_esp_targets[i];
        float bx = e.cx - e.w * 0.5f;
        float by = e.cy - e.h * 0.5f;

        if (esp_settings[0]) dl->AddLine(origin, ImVec2(e.cx, e.cy), IM_COL32(120, 160, 255, 140), 1.4f);
        if (esp_settings[1]) EspDrawCornerBox(dl, bx, by, e.w, e.h, e.color);
        if (esp_settings[3]) EspDrawHPBar(dl, bx + e.w + 3.0f, by, e.h, e.hp, e.maxhp);

        float below_y = by + e.h + 3.0f;

        if (esp_settings[5]) EspText(dl, font, 20.0f, by - 24.0f, e.cx, IM_COL32(235, 240, 255, 255), e.name);
        if (esp_settings[4]) { 
            char hbuf[32]; snprintf(hbuf, sizeof(hbuf), "%d/%d", (int)e.hp, (int)e.maxhp);
            EspText(dl, font, 18.0f, below_y, e.cx, IM_COL32(255, 255, 255, 235), hbuf);
            below_y += 21.0f;
        }
        if (esp_settings[6]) { 
            char dbuf[32]; snprintf(dbuf, sizeof(dbuf), "%.0fm", e.dist_tiles);
            EspText(dl, font, 18.0f, below_y, e.cx, IM_COL32(150, 200, 255, 235), dbuf);
        }
        
        if (esp_settings[7] && e.maxhp > 500.0f) {
            DrawBossIndicator(dl, sw, sh, e.cx, e.cy, IM_COL32(255, 50, 50, 255));
        }
    }

    // Ve Enemy Count o giua phia tren
    if (esp_enemy_count) {
        char count_str[64];
        snprintf(count_str, sizeof(count_str), "Enemies: %d", (int)g_esp_targets.size());
        float ts = 24.0f;
        ImVec2 t_size = font->CalcTextSizeA(ts, 100000.0f, 0.0f, count_str);
        ImVec2 t_pos(sw * 0.5f - t_size.x * 0.5f, 50.0f);
        
        dl->AddText(font, ts, ImVec2(t_pos.x + 1, t_pos.y + 1), IM_COL32(0, 0, 0, 255), count_str);
        dl->AddText(font, ts, t_pos, IM_COL32(255, 50, 50, 255), count_str);
    }

    g_esp_targets.clear();
}

void native_crash_handler(int sig) {
    int fd = open(g_crash_path, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd != -1) {
        const char* msg = "\n=== NATIVE CRASH ===\nSignal: "; write(fd, msg, strlen(msg));
        char sig_str[16]; sprintf(sig_str, "%d\n", sig); write(fd, sig_str, strlen(sig_str)); close(fd);
    }
    signal(sig, SIG_DFL); raise(sig);
}

extern "C" JNIEXPORT void JNICALL
Java_com_andreo_terraria_MainActivity_initNativeCrashHandler(JNIEnv* env, jobject, jstring path) {
    const char* c_path = env->GetStringUTFChars(path, 0);
    strncpy(g_crash_path, c_path, sizeof(g_crash_path) - 1);
    env->ReleaseStringUTFChars(path, c_path);
    signal(SIGSEGV, native_crash_handler); signal(SIGABRT, native_crash_handler); signal(SIGFPE, native_crash_handler);
}

extern "C" JNIEXPORT void JNICALL
Java_com_andreo_terraria_MainActivity_loadFontFromAssets(JNIEnv* env, jobject, jbyteArray fontData) {
    jsize length = env->GetArrayLength(fontData);
    jbyte* bytes = env->GetByteArrayElements(fontData, nullptr);
    g_font_data.assign((unsigned char*)bytes, (unsigned char*)bytes + length);
    env->ReleaseByteArrayElements(fontData, bytes, JNI_ABORT);
}

extern "C" JNIEXPORT void JNICALL
Java_com_andreo_terraria_MainActivity_loadIconFromAssets(JNIEnv* env, jobject, jint w, jint h, jintArray pixels) {
    g_icon_w = w; g_icon_h = h;
    jsize len = env->GetArrayLength(pixels); jint* arr = env->GetIntArrayElements(pixels, nullptr);
    g_icon_pixels.resize(len);
    for (int i = 0; i < len; i++) {
        int c = arr[i];
        g_icon_pixels[i] = ((c >> 16) & 0xFF) | (((c >> 8) & 0xFF) << 8) | ((c & 0xFF) << 16) | (((c >> 24) & 0xFF) << 24);
    }
    env->ReleaseIntArrayElements(pixels, arr, JNI_ABORT);
}

extern "C" JNIEXPORT void JNICALL
Java_com_andreo_terraria_MainActivity_resetImgui(JNIEnv*, jobject) {
    // Duoc goi khi GLSurfaceView tao surface/EGL context moi (onSurfaceCreated).
    // Chi dung lai GL backend + icon texture vi texture/program cu da chet theo
    // EGL context bi huy. GIU NGUYEN ImGui context -> scroll, vi tri menu,
    // trang thai checkbox KHONG bi reset qua pause/resume.
    if (ImGui::GetCurrentContext() != nullptr && g_backend_ready) {
        ImGui_ImplOpenGL3_Shutdown();
    }
    g_backend_ready = false;
    g_icon_texture = 0;
    imgui_ready = false;
    g_need_restore_scroll = true;
}

extern "C" JNIEXPORT void JNICALL
Java_com_andreo_terraria_MainActivity_pauseImgui(JNIEnv*, jobject) {
    // Khong pha gi ca: khi pause, GLThread dung ve -> khong frame nao chay,
    // hook eglSwapBuffers khong duoc goi. ImGui context + GL backend giu nguyen.
    // Chi danh dau de khoi phuc scroll o frame dau tien sau resume,
    // phong truong hop he thong huy EGL context khi app o background.
    g_need_restore_scroll = true;
}

EGLBoolean (*orig_eglSwapBuffers)(EGLDisplay, EGLSurface) = nullptr;

static void init_imgui() {
    if (imgui_ready) return;

    // 1) ImGui context: chi tao khi chua co. Khi resume tu pause/onSurfaceCreated,
    //    context cu van con song -> scroll, vi tri menu, trang thai giu nguyen.
    if (ImGui::GetCurrentContext() == nullptr) {
        IMGUI_CHECKVERSION(); 
        ImGui::CreateContext(); 
        ImGuiIO& io = ImGui::GetIO(); 
        io.IniFilename = nullptr;

        ImFontConfig font_config;
        font_config.OversampleH = 3; font_config.OversampleV = 3; font_config.PixelSnapH = true; font_config.FontDataOwnedByAtlas = false;

        if (!g_font_data.empty()) {
            ImFont* f = io.Fonts->AddFontFromMemoryTTF(g_font_data.data(), g_font_data.size(), 32.0f, &font_config);
            if (!f) io.Fonts->AddFontDefault();
            io.FontGlobalScale = 1.0f;
        } else {
            io.Fonts->AddFontDefault(); io.FontGlobalScale = 1.3f; 
        }

        ImGuiStyle& style = ImGui::GetStyle();
        style.WindowRounding = 8.0f; style.ChildRounding = 6.0f; style.FrameRounding = 8.0f; 
        style.ScrollbarRounding = 8.0f; style.GrabRounding = 8.0f;
        style.PopupRounding = 8.0f; 
        style.AntiAliasedLines = true; style.AntiAliasedFill = true;
        style.WindowBorderSize = 1.0f; style.FrameBorderSize = 1.0f; style.PopupBorderSize = 1.0f;
        style.WindowPadding = ImVec2(0, 0); style.FramePadding = ImVec2(10, 7); style.ItemSpacing = ImVec2(8, 8);

        ImVec4* colors = style.Colors;
        colors[ImGuiCol_WindowBg]              = ImVec4(0.025f, 0.032f, 0.055f, 0.98f);
        colors[ImGuiCol_ChildBg]               = ImVec4(0.035f, 0.045f, 0.075f, 1.00f);
        colors[ImGuiCol_PopupBg]               = ImVec4(0.04f, 0.05f, 0.08f, 1.00f); 
        colors[ImGuiCol_Text]                  = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
        colors[ImGuiCol_Border]                = ImVec4(0.15f, 0.20f, 0.35f, 1.00f); 
        colors[ImGuiCol_FrameBg]               = ImVec4(0.07f, 0.09f, 0.15f, 1.00f);
        colors[ImGuiCol_FrameBgHovered]        = ImVec4(0.11f, 0.14f, 0.24f, 1.00f);
        colors[ImGuiCol_FrameBgActive]         = ImVec4(0.29f, 0.46f, 0.88f, 1.00f); 
        colors[ImGuiCol_CheckMark]             = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
        colors[ImGuiCol_Header]                = ImVec4(0.29f, 0.46f, 0.88f, 1.00f); 
        colors[ImGuiCol_HeaderHovered]         = ImVec4(0.34f, 0.52f, 0.94f, 1.00f);
        colors[ImGuiCol_Separator]             = ImVec4(0.10f, 0.13f, 0.22f, 1.00f);
        colors[ImGuiCol_ScrollbarBg]           = ImVec4(0.02f, 0.02f, 0.02f, 0.00f);
        colors[ImGuiCol_ScrollbarGrab]         = ImVec4(0.18f, 0.22f, 0.34f, 1.00f);
        colors[ImGuiCol_ScrollbarGrabHovered]  = ImVec4(0.26f, 0.32f, 0.46f, 1.00f);
        colors[ImGuiCol_Button]                = ImVec4(0.11f, 0.17f, 0.34f, 1.00f);
        colors[ImGuiCol_ButtonHovered]         = ImVec4(0.29f, 0.46f, 0.88f, 1.00f);
        colors[ImGuiCol_ButtonActive]          = ImVec4(0.09f, 0.14f, 0.27f, 1.00f);
    }

    // 2) GL backend + icon texture: dung lai moi khi EGL context moi.
    //    Cac GL object (shader/VBO/texture) nam trong EGL context, khi context
    //    bi huy chung chet theo -> phai Init lai backend de build lai.
    if (g_backend_ready && ImGui::GetCurrentContext() != nullptr) {
        ImGui_ImplOpenGL3_Shutdown();
        g_backend_ready = false;
    }
    g_icon_texture = 0;
    if (!g_icon_pixels.empty()) {
        glGenTextures(1, &g_icon_texture); glBindTexture(GL_TEXTURE_2D, g_icon_texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, g_icon_w, g_icon_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, g_icon_pixels.data());
        glGenerateMipmap(GL_TEXTURE_2D); glBindTexture(GL_TEXTURE_2D, 0);
    }

    ImGui_ImplOpenGL3_Init("#version 300 es");
    g_backend_ready = true;
    imgui_ready = true;
}

static bool CustomCheckbox(const char* label, bool* v) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;
    
    ImGuiContext& g = *GImGui; const ImGuiStyle& style = g.Style; const ImGuiID id = window->GetID(label);
    const ImVec2 label_size = ImGui::CalcTextSize(label, NULL, true);

    const float square_sz = ImGui::GetFrameHeight();
    const ImVec2 pos = window->DC.CursorPos;
    const ImRect total_bb(pos, ImVec2(pos.x + square_sz + (label_size.x > 0.0f ? style.ItemInnerSpacing.x + label_size.x : 0.0f), pos.y + square_sz));
    
    ImGui::ItemSize(total_bb, style.FramePadding.y);
    if (!ImGui::ItemAdd(total_bb, id)) return false;

    const ImRect check_bb(pos, ImVec2(pos.x + square_sz, pos.y + square_sz));
    bool hovered, held;
    bool pressed = ImGui::ButtonBehavior(check_bb, id, &hovered, &held);
    if (pressed) { *v = !(*v); ImGui::MarkItemEdited(id); }

    ImU32 bg_col = *v ? COL_ACCENT : ((hovered && held) ? IM_COL32(36, 44, 66, 255) : IM_COL32(21, 26, 41, 255));
    window->DrawList->AddRectFilled(check_bb.Min, check_bb.Max, bg_col, style.FrameRounding);
    if (!*v) window->DrawList->AddRect(check_bb.Min, check_bb.Max, IM_COL32(56, 66, 96, 255), style.FrameRounding, 0, 1.3f);

    if (*v) {
        ImVec2 check_pos(check_bb.Min.x + square_sz * 0.22f, check_bb.Min.y + square_sz * 0.22f);
        ImGui::RenderCheckMark(window->DrawList, check_pos, IM_COL32(255, 255, 255, 255), square_sz * 0.56f);
    }
    if (label_size.x > 0.0f) ImGui::RenderText(ImVec2(check_bb.Max.x + style.ItemInnerSpacing.x, check_bb.Min.y + (square_sz - label_size.y) * 0.5f), label);
    return pressed;
}

struct Spark { float x, y, size, speed, phase, bright; };
static const int SPARK_MAX = 128; static Spark g_sparks[SPARK_MAX]; static bool g_sparks_ready = false;

static float SparkHash(int i, int salt) {
    float v = sinf((float)(i * 127 + salt * 311)) * 43758.5453f;
    return v - std::floor(v); 
}

static void InitSparks() {
    for (int i = 0; i < SPARK_MAX; i++) {
        Spark& s = g_sparks[i];
        s.x = SparkHash(i, 1); s.y = SparkHash(i, 2); s.size = 0.9f + SparkHash(i, 3) * 1.5f;
        s.speed = 0.015f + SparkHash(i, 4) * 0.035f; s.phase = SparkHash(i, 5) * 6.2831f; s.bright = 0.50f + SparkHash(i, 6) * 0.50f;
    }
    g_sparks_ready = true;
}

static void DrawSparks(const ImVec2& pos, const ImVec2& size, int count) {
    if (count > SPARK_MAX) count = SPARK_MAX;
    if (!g_sparks_ready) InitSparks();
    float t = (float)ImGui::GetTime();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (!dl) return;
    
    for (int i = 0; i < count; i++) {
        Spark& s = g_sparks[i];
        float y = s.y - t * s.speed;
        y -= std::floor(y); 
        ImVec2 pt(pos.x + s.x * size.x, pos.y + y * size.y);
        float tw = 0.5f + 0.5f * sinf(t * 1.7f + s.phase);
        int alpha = (int)((s.bright * (0.20f + 0.80f * tw)) * 230.0f);
        if (alpha < 6) continue;
        dl->AddCircleFilled(pt, s.size, IM_COL32(220, 232, 255, alpha));
        if (s.size > 1.7f) dl->AddCircle(pt, s.size * 2.4f, IM_COL32(190, 215, 255, alpha / 6), 12, 1.0f);
    }
}

// Custom Combo Box chuan xac, can giua chu
static bool CustomComboBox(const char* label, int* current_item, const char* const items[], int items_count, float width) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;

    ImGuiContext& g = *GImGui;
    const ImGuiStyle& style = g.Style;
    const ImGuiID id = window->GetID(label);
    
    const float square_sz = ImGui::GetFrameHeight();
    const ImVec2 pos = window->DC.CursorPos;
    const ImVec2 size(width, square_sz);
    
    ImGui::ItemSize(ImRect(pos, ImVec2(pos.x + size.x, pos.y + size.y)), style.FramePadding.y);
    if (!ImGui::ItemAdd(ImRect(pos, ImVec2(pos.x + size.x, pos.y + size.y)), id)) return false;

    bool hovered, held;
    bool pressed = ImGui::ButtonBehavior(ImRect(pos, ImVec2(pos.x + size.x, pos.y + size.y)), id, &hovered, &held);
    
    if (pressed) {
        ImGui::OpenPopup(label);
    }

    ImU32 bg_col = IM_COL32(37, 55, 85, 255);
    ImU32 arrow_bg_col = IM_COL32(59, 89, 140, 255);
    ImDrawList* dl = window->DrawList;
    
    // Bo goc to hon (8.0f)
    dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), bg_col, 8.0f, ImDrawFlags_RoundCornersLeft);
    dl->AddRectFilled(ImVec2(pos.x + size.x - 30, pos.y), ImVec2(pos.x + size.x, pos.y + size.y), arrow_bg_col, 8.0f, ImDrawFlags_RoundCornersRight);

    // Ve text hien tai, CAN GIUA
    ImVec2 txtSize = ImGui::CalcTextSize(items[*current_item]);
    float textX = pos.x + (size.x - 30 - txtSize.x) * 0.5f;
    ImGui::RenderText(ImVec2(textX, pos.y + style.FramePadding.y), items[*current_item]);
    
    // Ve mui ten TO HON
    float arrow_x = pos.x + size.x - 15;
    float arrow_y = pos.y + size.y * 0.5f;
    dl->AddTriangleFilled(
        ImVec2(arrow_x - 7, arrow_y - 4),
        ImVec2(arrow_x + 7, arrow_y - 4),
        ImVec2(arrow_x, arrow_y + 5),
        IM_COL32(255, 255, 255, 255)
    );

    bool value_changed = false;
    if (ImGui::BeginPopup(label)) {
        ImGui::SetWindowPos(ImVec2(pos.x, pos.y + size.y + 2.0f));
        ImGui::SetWindowSize(ImVec2(width, 0));

        DrawSparks(ImGui::GetWindowPos(), ImGui::GetWindowSize(), 15);
        
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10, 8));
        for (int i = 0; i < items_count; i++) {
            ImGui::PushID(i);
            ImVec2 item_pos = ImGui::GetCursorScreenPos();
            if (ImGui::Selectable("##item", *current_item == i, 0, ImVec2(width, 30))) {
                *current_item = i;
                value_changed = true;
            }
            // CAN GIUA CHU TRONG ITEM
            ImVec2 item_txt_size = ImGui::CalcTextSize(items[i]);
            ImVec2 item_txt_pos = ImVec2(item_pos.x + (width - item_txt_size.x) * 0.5f, item_pos.y + (30 - item_txt_size.y) * 0.5f);
            ImGui::GetWindowDrawList()->AddText(item_txt_pos, ImGui::GetColorU32(ImGuiCol_Text), items[i]);
            ImGui::PopID();
        }
        ImGui::PopStyleVar();
        ImGui::EndPopup();
    }
    return value_changed;
}

static ImVec2 ball_pos(0, 0); static bool ball_placed = false;

static void DrawBall(float width, float height) {
    float base_size = 90.0f;   
    if (!ball_placed) { ball_pos = ImVec2(width - base_size - 20.0f, height * 0.35f); ball_placed = true; }

    ImGui::SetNextWindowPos(ball_pos, ImGuiCond_Always); ImGui::SetNextWindowSize(ImVec2(base_size, base_size));
    ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0, 0, 0, 0));
    ImGui::Begin("##BallWindow", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoBackground);
    ImGui::InvisibleButton("##ballbtn", ImVec2(base_size, base_size));

    static bool dragging = false; static ImVec2 drag_off(0, 0); static float drag_total = 0;
    ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsItemActivated()) { dragging = true; drag_total = 0; drag_off = ImVec2(io.MousePos.x - ball_pos.x, io.MousePos.y - ball_pos.y); }
    if (dragging && ImGui::IsItemActive()) {
        ImVec2 np(io.MousePos.x - drag_off.x, io.MousePos.y - drag_off.y);
        drag_total += ImFabs(np.x - ball_pos.x) + ImFabs(np.y - ball_pos.y);
        np.x = ImClamp(np.x, 6.0f, width - base_size - 6.0f); np.y = ImClamp(np.y, 6.0f, height - base_size - 6.0f);
        ball_pos = np;
    }
    if (ImGui::IsItemDeactivated()) { dragging = false; if (drag_total < 14.0f) menu_open = true; }

    ImVec2 wp = ImGui::GetWindowPos(); ImDrawList* dl = ImGui::GetWindowDrawList();
    if (g_icon_texture != 0) {
        ImVec2 icon_p1(wp.x, wp.y); ImVec2 icon_p2(wp.x + base_size, wp.y + base_size);
        dl->AddImageRounded((ImTextureID)(intptr_t)g_icon_texture, icon_p1, icon_p2, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, base_size * 0.5f, ImDrawFlags_RoundCornersAll);
        ImVec2 center(wp.x + base_size * 0.5f, wp.y + base_size * 0.5f);
        dl->AddCircle(center, base_size * 0.5f - 1.0f, IM_COL32(255, 255, 255, 255), 64, 1.5f);
    }
    ImGui::End(); ImGui::PopStyleColor();
}

static void DrawMenu() {
    ImGui::SetNextWindowSize(ImVec2(650, 500), ImGuiCond_FirstUseEver); ImGui::SetNextWindowPos(ImVec2(60, 110), ImGuiCond_FirstUseEver);
    ImGui::Begin("##MainMenu", &menu_open, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse);

    ImVec2 p = ImGui::GetWindowPos(); ImVec2 sz = ImGui::GetWindowSize(); ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGuiStyle& style = ImGui::GetStyle(); ImFont* font = ImGui::GetFont();
    if (!font) { ImGui::End(); return; } 

    const float HDR_H = 46.0f;

    // --- Thanh keo tha MUOT MA (Invisible Button) ---
    ImGui::SetCursorPos(ImVec2(0, 0));
    ImGui::InvisibleButton("##title_drag", ImVec2(sz.x - 80, HDR_H));
    
    static ImVec2 drag_offset(0, 0);
    if (ImGui::IsItemActivated()) {
        drag_offset = ImVec2(ImGui::GetIO().MousePos.x - p.x, ImGui::GetIO().MousePos.y - p.y);
    }
    if (ImGui::IsItemActive()) {
        ImGui::SetWindowPos(ImVec2(ImGui::GetIO().MousePos.x - drag_offset.x, ImGui::GetIO().MousePos.y - drag_offset.y));
    }

    // --- Ve Header Gradient ---
    const int NSEG = 24; const float seg_h = HDR_H / (float)NSEG;
    for (int i = 0; i < NSEG; i++) {
        float f = (float)i / (float)(NSEG - 1);
        ImU32 c = LerpCol(COL_HDR_TOP, COL_HDR_BOT, f);
        float y0 = p.y + seg_h * (float)i;
        float y1 = p.y + seg_h * (float)(i + 1) + 0.5f; 
        float rnd = (i == 0) ? style.WindowRounding : 0.0f;
        ImDrawFlags fl = (i == 0) ? ImDrawFlags_RoundCornersTop : 0;
        dl->AddRectFilled(ImVec2(p.x, y0), ImVec2(p.x + sz.x, y1), c, rnd, fl);
    }
    dl->AddRect(p, ImVec2(p.x + sz.x, p.y + HDR_H), IM_COL32(90, 120, 190, 140), style.WindowRounding, ImDrawFlags_RoundCornersTop, 1.0f);

    DrawSparks(ImVec2(p.x, p.y), ImVec2(sz.x, HDR_H), 14);
    ImVec2 tsz = font->CalcTextSizeA(TAB_FONT_SIZE, 100000.0f, 0.0f, MENU_TITLE);
    dl->AddText(font, TAB_FONT_SIZE, ImVec2(p.x + (sz.x - tsz.x) * 0.5f, p.y + (HDR_H - tsz.y) * 0.5f), COL_TEXT_WHITE, MENU_TITLE);

    ImGui::SetCursorPos(ImVec2(sz.x - 42, 9));
    if (ImGui::InvisibleButton("##close", ImVec2(34, 28))) show_exit_confirm = true;
    ImVec2 cm = ImGui::GetItemRectMin(); ImVec2 cx = ImGui::GetItemRectMax(); ImVec2 cc((cm.x + cx.x) * 0.5f, (cm.y + cx.y) * 0.5f);
    float xr = 7.0f;
    dl->AddLine(ImVec2(cc.x - xr, cc.y - xr), ImVec2(cc.x + xr, cc.y + xr), COL_TEXT_WHITE, 2.4f);
    dl->AddLine(ImVec2(cc.x + xr, cc.y - xr), ImVec2(cc.x - xr, cc.y + xr), COL_TEXT_WHITE, 2.4f);

    ImGui::SetCursorPos(ImVec2(sz.x - 42 - 34, 9));
    if (ImGui::InvisibleButton("##minimize", ImVec2(34, 28))) menu_open = false; 
    ImVec2 mm = ImGui::GetItemRectMin(); ImVec2 mx = ImGui::GetItemRectMax(); ImVec2 mc((mm.x + mx.x) * 0.5f, (mm.y + mx.y) * 0.5f);
    dl->AddLine(ImVec2(mc.x - 7.0f, mc.y), ImVec2(mc.x + 7.0f, mc.y), COL_TEXT_WHITE, 2.4f);

    const float body_y = HDR_H + 10.0f; const float body_h = sz.y - body_y - 8.0f;

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.015f, 0.02f, 0.038f, 1.00f));
    ImGui::SetCursorPos(ImVec2(8, body_y));
    ImGui::BeginChild("LeftTabs", ImVec2(150, body_h), true);
    {
        DrawSparks(ImGui::GetWindowPos(), ImGui::GetWindowSize(), 22);
        float child_width = ImGui::GetWindowWidth();
        
        auto TabButton = [&font, child_width](const char* label, int id, int& current) {
            ImGui::PushID(id); ImVec2 size(130, 44); ImGui::SetCursorPosX((child_width - size.x) * 0.5f);
            ImVec2 pos = ImGui::GetCursorScreenPos();
            if (ImGui::InvisibleButton(label, size)) current = id;
            bool isActive = (current == id); bool hovered = ImGui::IsItemHovered();
            ImU32 bg_col = isActive ? COL_ACCENT : (hovered ? COL_TAB_HOVER : COL_TAB_IDLE);
            ImGui::GetWindowDrawList()->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), bg_col, 7.0f);
            ImVec2 textSize = font->CalcTextSizeA(TAB_FONT_SIZE, 100000.0f, 0.0f, label);
            ImGui::GetWindowDrawList()->AddText(font, TAB_FONT_SIZE, ImVec2(pos.x + (size.x - textSize.x) * 0.5f, pos.y + (size.y - textSize.y) * 0.5f), COL_TEXT_WHITE, label);
            ImGui::PopID(); ImGui::Dummy(ImVec2(0, 2)); 
        };
        ImGui::SetCursorPosY(10); 
        TabButton("ESP", 0, current_tab); TabButton("Aim", 1, current_tab); TabButton("Function", 2, current_tab); TabButton("Item", 3, current_tab);
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();

    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.045f, 0.055f, 0.095f, 1.00f));
    ImGui::SetCursorPos(ImVec2(166, body_y)); 
    ImGui::BeginChild("RightContent", ImVec2(sz.x - 174.0f, body_h), true);
    {
        // Scroll state: frame dau tien sau resume -> khoi phuc gia tri da luu
        // truoc khi pause. Cac frame binh thuong -> luu scroll hien tai moi frame.
        // (Ban cu ghi g_saved_scroll_y = GetScrollY() TRUOC khi check restore ->
        //  ngay frame dau sau khi context moi duoc tao, g_saved_scroll_y bi ghi
        //  de = 0 -> restore luon ve 0, voi band-aid cu vo dung.)
        if (g_need_restore_scroll) {
            ImGui::SetScrollY(g_saved_scroll_y);
            g_need_restore_scroll = false;
        } else {
            g_saved_scroll_y = ImGui::GetScrollY();
        }
        
        DrawSparks(ImGui::GetWindowPos(), ImGui::GetWindowSize(), 48);
        ImGui::Indent(12); ImGui::Dummy(ImVec2(0, 4));
        
        if (current_tab == 0) {
            CustomCheckbox("ESP Enabled", &esp_enabled);
            ImGui::Dummy(ImVec2(0, 4)); ImGui::Separator(); 
            ImGui::TextColored(ImVec4(0.42f, 0.60f, 1.0f, 1.0f), "ESP Settings"); 
            
            CustomCheckbox("Line", &esp_settings[0]); ImGui::SameLine(180); CustomCheckbox("Box", &esp_settings[1]); 
            CustomCheckbox("Mobs", &esp_enemy_count); ImGui::SameLine(180); CustomCheckbox("HP Bar", &esp_settings[3]);
            CustomCheckbox("HP Text", &esp_settings[4]); ImGui::SameLine(180); CustomCheckbox("Names", &esp_settings[5]);
            CustomCheckbox("Distance", &esp_settings[6]); ImGui::SameLine(180); CustomCheckbox("Boss Indicator", &esp_settings[7]);

            // Line position inline
            ImGui::Dummy(ImVec2(0, 4));
            const char* line_pos_items[] = { "Top", "Center", "Bottom" };
            CustomComboBox("##LinePos", &esp_line_origin, line_pos_items, 3, 160.0f); 
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::Text("Line Position"); 

            ImGui::Dummy(ImVec2(0, 8)); ImGui::Separator(); 
            ImGui::TextColored(ImVec4(0.42f, 0.60f, 1.0f, 1.0f), "Enemies"); 
            CustomCheckbox("Enemies", &esp_enemies);

            ImGui::Dummy(ImVec2(0, 8)); ImGui::Separator(); 
            ImGui::TextColored(ImVec4(0.42f, 0.60f, 1.0f, 1.0f), "NPC"); 
            for (int i = 0; i < npc_count; i++) CustomCheckbox(npc_names[i], &npc_toggles[i]);

            ImGui::Dummy(ImVec2(0, 8)); ImGui::Separator(); 
            ImGui::TextColored(ImVec4(0.42f, 0.60f, 1.0f, 1.0f), "Bosses"); 
            CustomCheckbox("Boss ESP", &esp_boss);

            // ===== PHAN ITEMS MOI =====
            ImGui::Dummy(ImVec2(0, 8)); ImGui::Separator(); 
            ImGui::TextColored(ImVec4(0.42f, 0.60f, 1.0f, 1.0f), "Items"); 
            for (int i = 0; i < item_count; i++) {
                CustomCheckbox(item_names[i], &item_toggles[i]);
            
            }

        } else if (current_tab == 1) {
            static bool aim_enabled = false; CustomCheckbox("Aim Enabled", &aim_enabled);
        } else if (current_tab == 2) {
            ImGui::Text("Function Settings - Coming soon");
        } else if (current_tab == 3) {
            ImGui::Text("Item Settings - Coming soon");
        }
        ImGui::Unindent(12);
    }
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::End();

    if (show_exit_confirm) { ImGui::OpenPopup("Close Confirmation"); show_exit_confirm = false; }

    ImVec2 viewport_center = ImVec2(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f);
    ImGui::SetNextWindowPos(viewport_center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f)); ImGui::SetNextWindowSize(ImVec2(300, 150));

    if (ImGui::BeginPopupModal("Close Confirmation", NULL, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize)) {
        float win_w = ImGui::GetWindowWidth(); const char* text = "Close Menu?";
        float tw = ImGui::CalcTextSize(text).x;
        ImGui::Dummy(ImVec2(0, 20)); ImGui::SetCursorPosX((win_w - tw) * 0.5f);
        ImGui::TextColored(ImVec4(1,1,1,1), "%s", text);
        ImGui::Dummy(ImVec2(0, 25));
        
        float bw = 90.0f; float spacing = 20.0f; float start_x = (win_w - (bw * 2 + spacing)) * 0.5f; ImGui::SetCursorPosX(start_x);
        
        auto CenterButton = [](const char* label, ImVec2 size) {
            ImVec2 pos = ImGui::GetCursorScreenPos();
            bool pressed = ImGui::InvisibleButton(label, size);
            bool hovered = ImGui::IsItemHovered();
            ImU32 bg = ImGui::GetColorU32(hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button);
            if (pressed) bg = ImGui::GetColorU32(ImGuiCol_ButtonActive);
            ImGui::GetWindowDrawList()->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), bg, 4.0f);
            ImVec2 textSize = ImGui::CalcTextSize(label);
            ImVec2 textPos = ImVec2(pos.x + (size.x - textSize.x) * 0.5f, pos.y + (size.y - textSize.y) * 0.5f - 1.0f);
            ImGui::GetWindowDrawList()->AddText(textPos, IM_COL32(255, 255, 255, 255), label);
            return pressed;
        };

        if (CenterButton("Yes", ImVec2(bw, 35))) { menu_open = false; menu_disabled = true; ImGui::CloseCurrentPopup(); }
        ImGui::SameLine(0, spacing);
        if (CenterButton("No", ImVec2(bw, 35))) { ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
}

static EGLBoolean hook_eglSwapBuffers(EGLDisplay dpy, EGLSurface surf) {
    if (menu_disabled) return orig_eglSwapBuffers(dpy, surf);
    if (!orig_eglSwapBuffers) return EGL_FALSE;
    
    if (!imgui_ready) {
        init_imgui();
    }

    if (imgui_ready && surf != EGL_NO_SURFACE) {
        EGLint width = 0, height = 0;
        eglQuerySurface(dpy, surf, EGL_WIDTH,  &width); eglQuerySurface(dpy, surf, EGL_HEIGHT, &height);
        if (width > 0 && height > 0) {
            ImGuiIO& io = ImGui::GetIO();
            io.DisplaySize = ImVec2((float)width, (float)height); io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);

            auto current_time = std::chrono::high_resolution_clock::now();
            io.DeltaTime = std::chrono::duration<float>(current_time - last_frame_time).count(); last_frame_time = current_time;
            if (io.DeltaTime <= 0.0f || io.DeltaTime > 0.1f) io.DeltaTime = 1.0f / 60.0f;

            glViewport(0, 0, width, height);
            ImGui_ImplOpenGL3_NewFrame(); ImGui::NewFrame();

            RunESP();   
            if (menu_open) DrawMenu(); else DrawBall((float)width, (float)height);

            ImGui::Render(); ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
        }
    }
    return orig_eglSwapBuffers(dpy, surf);
}

extern "C" JNIEXPORT void JNICALL
Java_com_andreo_terraria_MainActivity_startHook(JNIEnv*, jobject) {
    if (is_hooked) return;
    LOGI("=== BAT DAU KHOI TAO SHADOWHOOK ===");
    int init_res = shadowhook_init(SHADOWHOOK_MODE_UNIQUE, false);
    if (init_res != 0) { LOGE("Loi khoi tao ShadowHook: %d", init_res); return; }
    shadowhook_hook_sym_name("libEGL.so", "eglSwapBuffers", (void*)hook_eglSwapBuffers, (void**)&orig_eglSwapBuffers);
    is_hooked = true;
    LOGI("=== DA CAI HOOK XONG ===");
}

extern "C" JNIEXPORT void JNICALL
Java_com_andreo_terraria_MainActivity_nativeOnTouch(JNIEnv*, jobject, jint action, jfloat x, jfloat y) {
    if (menu_disabled || !imgui_ready) return;
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(x, y);
    if (action == 0) io.AddMouseButtonEvent(0, true);
    else if (action == 1 || action == 3) io.AddMouseButtonEvent(0, false);
}
