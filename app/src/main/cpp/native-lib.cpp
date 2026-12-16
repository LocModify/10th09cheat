#include <jni.h>
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#include "icon_data.h"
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
#include <cstdint>
#include <setjmp.h>
#include <cstdarg>

#include "imgui.h"
#include "imgui_internal.h"
#include "backends/imgui_impl_opengl3.h"
#include <shadowhook.h>

static void ModLog(int prio, const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    __android_log_print(prio, "TerrariaMod", "%s", buf);
    static const char* path = "/sdcard/Android/data/com.and.games505.TerrariaPaid/files/modlog.txt";
    FILE* f = fopen(path, "a");
    if (f) { fprintf(f, "%s\n", buf); fclose(f); }
}

#define LOGI(...) ModLog(ANDROID_LOG_INFO, __VA_ARGS__)
#define LOGE(...) ModLog(ANDROID_LOG_ERROR, __VA_ARGS__)

static char g_crash_path[256] = {0};
static std::vector<unsigned char> g_font_data;

static int g_icon_w = 0, g_icon_h = 0;
static std::vector<unsigned int> g_icon_pixels;
static GLuint g_icon_texture = 0;

static bool menu_disabled = false;
static bool menu_open = true;
static bool show_ball = true;
static bool show_exit_confirm = false;

static bool imgui_ready = false;
static bool g_backend_ready = false;
static int current_tab = 0;
static bool is_hooked = false;
static auto last_frame_time = std::chrono::high_resolution_clock::now();

static bool esp_enabled = false;
static bool esp_enemies = false;
static bool esp_enemy_count = false;
static bool esp_boss = false;
static bool esp_settings[8] = {false};

static bool item_toggles[6] = {false};
static const char* item_names[] = {
    "Life Crystal", "Life Fruit", "Chest", "Enchanted Sword", "Extractinator", "Plantera's Bulb"
};
static const int item_count = sizeof(item_names) / sizeof(item_names[0]);

static int esp_line_origin = 0;
static float g_saved_scroll_y = 0.0f;
static bool g_need_restore_scroll = false;

static const char* npc_names[] = {
    "Golfer", "Wizard", "Tortured Soul", "Skeleton Merchant",
    "Mechanic", "Tavernkeep", "Bound Goblin"
};
static const int npc_count = sizeof(npc_names) / sizeof(npc_names[0]);
static bool npc_toggles[7] = {false};

static const ImU32 COL_HDR_TOP    = IM_COL32(28, 40, 78, 255);
static const ImU32 COL_HDR_BOT    = IM_COL32(9, 13, 28, 255);
static const ImU32 COL_ACCENT     = IM_COL32(74, 118, 224, 255);
static const ImU32 COL_TAB_IDLE   = IM_COL32(20, 24, 38, 255);
static const ImU32 COL_TAB_HOVER  = IM_COL32(34, 42, 64, 255);
static const ImU32 COL_TEXT_WHITE = IM_COL32(255, 255, 255, 255);
static const char* MENU_TITLE     = "Terraria Mod Menu v3.5";
static const float TAB_FONT_SIZE  = 22.0f;

static ImU32 LerpCol(ImU32 a, ImU32 b, float f) {
    int ar = a & 0xFF, ag = (a >> 8) & 0xFF, ab = (a >> 16) & 0xFF, aa = (a >> 24) & 0xFF;
    int br = b & 0xFF, bg = (b >> 8) & 0xFF, bb = (b >> 16) & 0xFF, ba = (b >> 24) & 0xFF;
    return IM_COL32(ar + (int)((br - ar) * f), ag + (int)((bg - ag) * f),
                    ab + (int)((bb - ab) * f), aa + (int)((ba - aa) * f));
}

struct EspTarget {
    float cx, cy; float w, h; float hp, maxhp; float dist_tiles; char name[64]; bool is_boss; ImU32 color;
};

static std::vector<EspTarget> g_esp_targets;

static void EspText(ImDrawList* dl, ImFont* font, float size, float y, float center_x, ImU32 col, const char* txt) {
    if (!font) return;
    ImVec2 ts = font->CalcTextSizeA(size, 100000.0f, 0.0f, txt);
    ImVec2 p(center_x - ts.x * 0.5f, y);
    dl->AddText(font, size, ImVec2(p.x + 1.0f, p.y + 1.0f), IM_COL32(0, 0, 0, 200), txt);
    dl->AddText(font, size, p, col, txt);
}

static void EspDrawCornerBox(ImDrawList* dl, float x, float y, float w, float h, ImU32 col) {
    const float lw = w * 0.25f, lh = h * 0.25f, th = 2.0f; const ImU32 sh = IM_COL32(0, 0, 0, 180);
    auto corner = [&](ImVec2 p1, ImVec2 p2, ImVec2 p3) {
        dl->AddLine(ImVec2(p1.x + 1, p1.y + 1), ImVec2(p2.x + 1, p2.y + 1), sh, th + 1.5f);
        dl->AddLine(ImVec2(p1.x + 1, p1.y + 1), ImVec2(p3.x + 1, p3.y + 1), sh, th + 1.5f);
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
    float bw = h * 0.12f;
    if (bw < 4.0f) bw = 4.0f;
    if (bw > 12.0f) bw = 12.0f;
    dl->AddRectFilled(ImVec2(x - 1, y - 1), ImVec2(x + bw + 1, y + h + 1), IM_COL32(0, 0, 0, 250));
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + bw, y + h), IM_COL32(25, 25, 30, 250));
    ImU32 fill = (pct > 0.6f) ? IM_COL32(90, 255, 130, 255)
               : (pct > 0.3f) ? IM_COL32(255, 230, 80, 255)
               : IM_COL32(255, 80, 80, 255);
    float fh = h * pct;
    if (fh > 1.0f) {
        dl->AddRectFilled(ImVec2(x + 1, y + h - fh), ImVec2(x + bw - 1, y + h - 1), fill);
        dl->AddRect(ImVec2(x + 1, y + h - fh), ImVec2(x + bw - 1, y + h - 1), IM_COL32(255, 255, 255, 230), 0.0f, 0, 1.0f);
    }
}

static void DrawOffscreenArrow(ImDrawList* dl, float sw, float sh, float bx, float by, ImU32 color) {
    float margin = 40.0f;
    bool on_screen = (bx > margin && bx < sw - margin && by > margin && by < sh - margin);
    if (on_screen) {
        float arrowY = by - 55.0f;
        dl->AddTriangleFilled(ImVec2(bx, arrowY + 12.0f), ImVec2(bx - 10.0f, arrowY), ImVec2(bx + 10.0f, arrowY), color);
    } else {
        ImVec2 center(sw * 0.5f, sh * 0.5f);
        float dx = bx - center.x; float dy = by - center.y;
        float angle = atan2f(dy, dx);
        float t_x = 999999.0f; float t_y = 999999.0f;
        if (dx > 0.1f) t_x = (sw - margin - center.x) / dx; else if (dx < -0.1f) t_x = (margin - center.x) / dx;
        if (dy > 0.1f) t_y = (sh - margin - center.y) / dy; else if (dy < -0.1f) t_y = (margin - center.y) / dy;
        float t = fminf(t_x, t_y);
        ImVec2 ap(center.x + dx * t, center.y + dy * t);
        float size = 18.0f;
        ImVec2 p1(ap.x + cosf(angle) * size, ap.y + sinf(angle) * size);
        ImVec2 p2(ap.x + cosf(angle + 2.5f) * size, ap.y + sinf(angle + 2.5f) * size);
        ImVec2 p3(ap.x + cosf(angle - 2.5f) * size, ap.y + sinf(angle - 2.5f) * size);
        dl->AddTriangleFilled(p1, p2, p3, color);
        dl->AddTriangle(p1, p2, p3, IM_COL32(0, 0, 0, 200), 1.5f);
    }
}

// ==================== IL2CPP BRIDGE ====================
namespace il2 {
static void* (*f_domain_get)();
static void* (*f_domain_assemblies)(void*, size_t*);
static void* (*f_assembly_image)(void*);
static const char* (*f_image_name)(void*);
static void* (*f_class_from_name)(void*, const char*, const char*);
static void* (*f_field_from_name)(void*, const char*);
static void* (*f_method_from_name)(void*, const char*, int);
static void  (*f_field_static_get)(void*, void*);
static void  (*f_field_get_value)(void*, void*, void*);
static void* (*f_get_corlib)();
static void* (*f_thread_attach)(void*);
static void* (*f_array_class_get)(void*, unsigned int);
static int   (*f_class_is_assignable)(void*, void*);
static int   (*f_string_len)(void*);
static char16_t* (*f_string_chars)(void*);
static void* (*f_nested_types)(void*, void**);
static const char* (*f_class_get_name)(void*);
static const char* (*f_class_namespace)(void*);
static int   (*f_image_class_count)(void*);
static void* (*f_image_class)(void*, int);
static void* (*f_class_get_fields)(void*, void**);
static const char* (*f_field_get_name)(void*);
static void* (*f_class_get_parent)(void*);
static const void* (*f_field_get_type)(void*);
static const char* (*f_type_get_name)(const void*);
static int   (*f_field_get_flags)(void*);
static bool logged_fail = false;
static void* game_image_cache = nullptr;

static bool init() {
    if (f_domain_get != nullptr) return true;
    void* h = dlopen("libil2cpp.so", RTLD_LAZY | RTLD_GLOBAL);
    if (!h) {
        if (!logged_fail) { logged_fail = true; LOGE("ESP: libil2cpp.so chua load"); }
        return false;
    }
    f_domain_get          = (void* (*)())dlsym(h, "il2cpp_domain_get");
    f_domain_assemblies   = (void* (*)(void*, size_t*))dlsym(h, "il2cpp_domain_get_assemblies");
    f_assembly_image      = (void* (*)(void*))dlsym(h, "il2cpp_assembly_get_image");
    f_image_name          = (const char* (*)(void*))dlsym(h, "il2cpp_image_get_name");
    f_class_from_name     = (void* (*)(void*, const char*, const char*))dlsym(h, "il2cpp_class_from_name");
    f_field_from_name     = (void* (*)(void*, const char*))dlsym(h, "il2cpp_class_get_field_from_name");
    f_method_from_name    = (void* (*)(void*, const char*, int))dlsym(h, "il2cpp_class_get_method_from_name");
    f_field_static_get    = (void (*)(void*, void*))dlsym(h, "il2cpp_field_static_get_value");
    f_field_get_value     = (void (*)(void*, void*, void*))dlsym(h, "il2cpp_field_get_value");
    f_get_corlib          = (void* (*)())dlsym(h, "il2cpp_get_corlib");
    f_thread_attach       = (void* (*)(void*))dlsym(h, "il2cpp_thread_attach");
    f_array_class_get     = (void* (*)(void*, unsigned int))dlsym(h, "il2cpp_array_class_get");
    f_class_is_assignable = (int (*)(void*, void*))dlsym(h, "il2cpp_class_is_assignable_from");
    f_string_len          = (int (*)(void*))dlsym(h, "il2cpp_string_length");
    f_string_chars        = (char16_t* (*)(void*))dlsym(h, "il2cpp_string_chars");
    f_nested_types        = (void* (*)(void*, void**))dlsym(h, "il2cpp_class_get_nested_types");
    f_class_get_name      = (const char* (*)(void*))dlsym(h, "il2cpp_class_get_name");
    f_class_namespace     = (const char* (*)(void*))dlsym(h, "il2cpp_class_get_namespace");
    f_image_class_count   = (int (*)(void*))dlsym(h, "il2cpp_image_get_class_count");
    f_image_class         = (void* (*)(void*, int))dlsym(h, "il2cpp_image_get_class");
    f_class_get_fields    = (void* (*)(void*, void**))dlsym(h, "il2cpp_class_get_fields");
    f_field_get_name      = (const char* (*)(void*))dlsym(h, "il2cpp_field_get_name");
    f_class_get_parent    = (void* (*)(void*))dlsym(h, "il2cpp_class_get_parent");
    f_field_get_type      = (const void* (*)(void*))dlsym(h, "il2cpp_field_get_type");
    f_type_get_name       = (const char* (*)(const void*))dlsym(h, "il2cpp_type_get_name");
    f_field_get_flags     = (int (*)(void*))dlsym(h, "il2cpp_field_get_flags");
    if (!(f_domain_get && f_field_from_name && f_class_from_name && f_method_from_name
        && f_field_static_get && f_field_get_value)) {
        if (!logged_fail) { logged_fail = true; LOGE("ESP: thieu symbol il2cpp"); }
        return false;
    }
    return true;
}

static bool ContainsCI(const char* haystack, const char* needle) {
    if (!haystack || !needle) return false;
    size_t nlen = strlen(needle);
    if (nlen == 0) return true;
    for (const char* p = haystack; *p; p++) {
        size_t i = 0;
        while (i < nlen && p[i]) {
            char a = p[i]; if (a >= 'A' && a <= 'Z') a += 32;
            char b = needle[i]; if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) break;
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

static void* find_class_by_scan(void* img, const char* cls_name, const char* ns_hint, const char* must_field) {
    if (!init() || !f_image_class_count || !f_image_class || !f_class_get_name) return nullptr;
    void* imgs[128];
    int ni = 0;
    if (img) {
        imgs[ni++] = img;
    } else {
        if (!f_domain_get() || !f_domain_assemblies || !f_assembly_image) return nullptr;
        size_t n = 0;
        void** asms = (void**)f_domain_assemblies(f_domain_get(), &n);
        if (!asms) return nullptr;
        for (size_t i = 0; i < n && ni < 128; i++) {
            void* im = f_assembly_image(asms[i]);
            if (im) imgs[ni++] = im;
        }
    }
    for (int i = 0; i < ni; i++) {
        int total = f_image_class_count(imgs[i]);
        if (total <= 0 || total > 65536) continue;
        for (int c = 0; c < total; c++) {
            void* ck = f_image_class(imgs[i], c);
            if (!ck) continue;
            const char* nm = f_class_get_name(ck);
            if (!nm || strcmp(nm, cls_name) != 0) continue;
            if (ns_hint && f_class_namespace) {
                const char* ns = f_class_namespace(ck);
                if (!ns || strstr(ns, ns_hint) == nullptr) continue;
            }
            if (must_field && f_field_from_name && !f_field_from_name(ck, must_field)) continue;
            return ck;
        }
    }
    return nullptr;
}

static void* game_image() {
    if (game_image_cache) return game_image_cache;
    if (!init() || !f_domain_get()) return nullptr;
    size_t n = 0;
    void** asms = (void**)f_domain_assemblies(f_domain_get(), &n);
    if (!asms || !f_image_name) return nullptr;
    for (size_t i = 0; i < n; i++) {
        void* img = f_assembly_image ? f_assembly_image(asms[i]) : nullptr;
        if (img && strstr(f_image_name(img), "Assembly-CSharp")) { game_image_cache = img; return img; }
    }
    if (f_assembly_image) {
        for (size_t i = 0; i < n; i++) {
            void* img = f_assembly_image(asms[i]);
            if (img && find_class_by_scan(img, "Main", nullptr, "npc")) { game_image_cache = img; return img; }
        }
    }
    return nullptr;
}

static void* find_class_any_image(const char* namesp, const char* name) {
    if (!init() || !f_domain_get() || !f_domain_assemblies || !f_assembly_image || !f_class_from_name) return nullptr;
    size_t n = 0;
    void** asms = (void**)f_domain_assemblies(f_domain_get(), &n);
    if (!asms) return nullptr;
    for (size_t i = 0; i < n; i++) {
        void* im = f_assembly_image(asms[i]);
        if (!im) continue;
        void* k = f_class_from_name(im, namesp, name);
        if (k) return k;
    }
    return nullptr;
}

static void* find_field_fuzzy(void* klass, const char* keyword) {
    if (!klass || !f_class_get_fields || !f_field_get_name) return nullptr;
    void* k = klass;
    int depth = 0;
    while (k && depth < 8) {
        void* iter = nullptr;
        void* exact = nullptr;
        void* partial = nullptr;
        void* f;
        while ((f = f_class_get_fields(k, &iter)) != nullptr) {
            const char* n = f_field_get_name(f);
            if (!n) continue;
            if (strcmp(n, keyword) == 0) { exact = f; break; }
            if (!partial && ContainsCI(n, keyword)) partial = f;
        }
        if (exact) return exact;
        if (partial) return partial;
        k = f_class_get_parent ? f_class_get_parent(k) : nullptr;
        depth++;
    }
    return nullptr;
}
} // namespace il2

struct V2 { float x, y; };

static void* g_main_class = nullptr;
static void* g_npc_class = nullptr;
static void* g_player_class = nullptr;
static void* g_sets_class = nullptr;
static void* g_lang_class = nullptr;
static void* g_localizedtext_class = nullptr;
static void* g_string_class = nullptr;
static void* g_bool_class = nullptr;
static void* g_npc_arr_class = nullptr;
static void* g_player_arr_class = nullptr;
static void* g_bool_arr_class = nullptr;

static void* g_main_npc_field = nullptr;
static void* g_main_player_field = nullptr;
static void* g_main_myplayer_field = nullptr;
static void* g_main_screenpos_field = nullptr;
static void* g_main_screenwidth_field = nullptr;
static void* g_main_screenheight_field = nullptr;
static void* g_main_gamemenu_field = nullptr;

static void* g_lang_npcname_field = nullptr;
static void* g_localizedtext_value_field = nullptr;

static void* g_m_get_myplayer = nullptr;
static void* g_m_get_screenpos = nullptr;

static void* g_f_active = nullptr;
static void* g_f_life = nullptr;
static void* g_f_lifemax = nullptr;
static void* g_f_type = nullptr;
static void* g_f_netid = nullptr;
static void* g_f_boss = nullptr;
static void* g_f_townnpc = nullptr;
static void* g_f_friendly = nullptr;
static void* g_f_pos = nullptr;
static void* g_f_width = nullptr;
static void* g_f_height = nullptr;
static void* g_f_name = nullptr;
static void* g_f_givenname = nullptr;
static void* g_player_pos_field = nullptr;

static void* g_set_critter = nullptr;
static void* g_set_bossbest = nullptr;
static void* g_set_projnpc = nullptr;

static void* g_main_gvm_field = nullptr;
static void* g_gvm_zoom_field = nullptr;
static void* g_gvm_matrix_field = nullptr;

static volatile int  g_scan_stage = 0;
static volatile int  g_npc_len = -1;
static volatile int  g_npc_alive = -1;
static volatile int  g_dbg_pass_filters = 0;   // NPC lot qua filter
static volatile int  g_dbg_last_skip = 0;      // ly do skip cuoi cung
static volatile int  g_dbg_targets = 0;        // so target ve ra
static volatile int  g_dbg_rt_flags = 0;       // bitmask field nao thieu

static bool g_rt_ok = false;
static bool g_thread_attached = false;

static thread_local sigjmp_buf g_esp_jmp;
static thread_local volatile sig_atomic_t g_in_esp_scan = 0;
static volatile int g_esp_fault_count = 0;
static struct sigaction g_old_segv, g_old_bus, g_old_ill, g_old_fpe, g_old_abrt, g_old_trap;
static bool g_esp_guard_installed = false;

struct NpcNameEntry { int32_t netID; char name[48]; bool valid; };
static NpcNameEntry g_name_cache[256];
static int g_name_cache_count = 0;

static const int kBossIds[] = {
    4, 13, 14, 15, 35, 50, 68, 113, 114, 125, 126, 127, 128, 129, 130, 131,
    134, 135, 136, 222, 245, 246, 247, 248, 249, 262, 263, 264, 266, 268,
    325, 327, 328, 344, 345, 346, 370, 392, 393, 394, 395, 396, 397, 398,
    400, 401, 422, 439, 440, 454, 455, 456, 457, 458, 459, 473, 474, 475,
    476, 491, 493, 507, 517, 618, 636, 657, 668
};
static const int kCritterIds[] = {
    46, 47, 55, 57, 74, 148, 149, 168, 220, 230, 252, 258, 297, 298, 300,
    303, 337, 355, 356, 357, 358, 359, 360, 361, 442, 443, 445, 447, 592, 593, 669
};

static bool InIdList(const int* list, int count, int id) {
    for (int i = 0; i < count; i++) if (list[i] == id) return true;
    return false;
}

static void* Field(void* klass, const char* name) {
    return (klass && il2::f_field_from_name) ? il2::f_field_from_name(klass, name) : nullptr;
}

static bool ReadU8(void* obj, void* f, uint8_t* out) {
    if (!obj || !f || !il2::f_field_get_value) return false;
    *out = 0; il2::f_field_get_value(obj, f, out); return true;
}
static bool ReadI32(void* obj, void* f, int32_t* out) {
    if (!obj || !f || !il2::f_field_get_value) return false;
    *out = 0; il2::f_field_get_value(obj, f, out); return true;
}
static bool ReadF2(void* obj, void* f, V2* out) {
    if (!obj || !f || !il2::f_field_get_value) return false;
    out->x = 0.0f; out->y = 0.0f; il2::f_field_get_value(obj, f, out); return true;
}
static bool ReadRef(void* obj, void* f, void** out) {
    if (!obj || !f || !il2::f_field_get_value) return false;
    *out = nullptr; il2::f_field_get_value(obj, f, out); return *out != nullptr;
}

static bool ReadArrayHeader(void* arr, void* expectArrClass, void** outData, int* outLen) {
    if (!arr) return false;
    if (expectArrClass && il2::f_class_is_assignable) {
        void* arrKlass = *(void**)arr;
        if (!arrKlass) return false;
        if (!il2::f_class_is_assignable(expectArrClass, arrKlass)) return false;
    }
#ifdef __LP64__
    const int kLenOff = 0x18, kDataOff = 0x20;
#else
    const int kLenOff = 0x0C, kDataOff = 0x10;
#endif
    int len = *(const int*)((const char*)arr + kLenOff);
    if (len <= 0 || len > 1024) return false;
    *outData = (void*)((const char*)arr + kDataOff);
    *outLen = len;
    return true;
}

static bool GetSetBool(void* field, int id) {
    if (!field || !il2::f_field_static_get) return false;
    void* arr = nullptr;
    il2::f_field_static_get(field, &arr);
    void* data = nullptr; int len = 0;
    if (!ReadArrayHeader(arr, g_bool_arr_class, &data, &len)) return false;
    if (id < 0 || id >= len) return false;
    return ((const uint8_t*)data)[id] != 0;
}

static bool SafeCopyString(void* s, char* out, int cap) {
    if (!s || !il2::f_string_len || !il2::f_string_chars) return false;
    if (((uintptr_t)s & 0x7) != 0 || (uintptr_t)s < 0x1000) return false;
    if (g_string_class) {
        void* k = *(void**)s;
        if (k != g_string_class) return false;
    }
    int n = il2::f_string_len(s);
    if (n <= 0 || n > 4096) return false;
    const char16_t* chars = il2::f_string_chars(s);
    if (!chars) return false;
    int o = 0;
    for (int i = 0; i < n && o < cap - 4; i++) {
        char16_t c = chars[i];
        if (c < 0x80) { if (c < 0x20 && c != ' ') continue; out[o++] = (char)c; }
        else if (c < 0x800) { out[o++] = (char)(0xC0 | (c >> 6)); out[o++] = (char)(0x80 | (c & 0x3F)); }
        else {
            out[o++] = (char)(0xE0 | (c >> 12));
            out[o++] = (char)(0x80 | ((c >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (c & 0x3F));
        }
    }
    out[o] = 0;
    return o > 0;
}

static bool ReadNpcNameFromLang(int32_t netID, char* out, int cap) {
    out[0] = 0;
    if (!g_lang_npcname_field || !il2::f_field_static_get) return false;
    if (netID <= 0 || netID > 10000) return false;
    void* arr = nullptr;
    il2::f_field_static_get(g_lang_npcname_field, &arr);
    if (!arr) return false;
#ifdef __LP64__
    const int kLenOff = 0x18, kDataOff = 0x20;
#else
    const int kLenOff = 0x0C, kDataOff = 0x10;
#endif
    int len = *(int*)((char*)arr + kLenOff);
    if (len <= 0 || netID >= len) return false;
    void* elem = ((void**)((char*)arr + kDataOff))[netID];
    if (!elem) return false;
    if (!elem) return false;
// DEBUG: xem elem là class gì
if (netID == 37) {
    static bool logged_nm37 = false;
    if (!logged_nm37) {
        logged_nm37 = true;
        void* k = *(void**)elem;
        const char* kn = (k && il2::f_class_get_name) ? il2::f_class_get_name(k) : "?";
        const char* kns = (k && il2::f_class_namespace) ? il2::f_class_namespace(k) : "?";
        LOGI("ESP: nm[37] elem=%p klass=%s.%s", elem, kns ? kns : "?", kn ? kn : "?");
    }
}
    if (SafeCopyString(elem, out, cap)) return true;
    if (g_localizedtext_value_field) {
        void* s = nullptr;
        if (ReadRef(elem, g_localizedtext_value_field, &s)) {
            return SafeCopyString(s, out, cap);
        }
    }
    return false;
}

static bool ReadNpcName(void* npc, int32_t netID, char* out, int cap) {
    out[0] = 0;
    if (netID > 0) {
        for (int i = 0; i < g_name_cache_count; i++) {
            if (g_name_cache[i].netID == netID && g_name_cache[i].valid && g_name_cache[i].name[0]) {
                snprintf(out, cap, "%s", g_name_cache[i].name);
                return true;
            }
        }
    }
    if (netID > 0 && ReadNpcNameFromLang(netID, out, cap)) {
        if (g_name_cache_count < 256) {
            NpcNameEntry& e = g_name_cache[g_name_cache_count++];
            e.netID = netID; e.valid = true;
            snprintf(e.name, sizeof(e.name), "%s", out);
        }
        return true;
    }
    void* nameObj = nullptr;
    if (g_f_name && ReadRef(npc, g_f_name, &nameObj)) {
        if (SafeCopyString(nameObj, out, cap)) return true;
    }
    if (g_f_givenname && ReadRef(npc, g_f_givenname, &nameObj)) {
        if (SafeCopyString(nameObj, out, cap)) return true;
    }
    return false;
}

static bool HasCI(const char* s, const char* kw) {
    if (!s || !kw) return false;
    size_t n = strlen(kw); if (!n) return false;
    for (const char* p = s; *p; ++p) {
        size_t k = 0;
        while (k < n && p[k]) {
            char a = p[k], b = kw[k];
            if (a >= 'A' && a <= 'Z') a += 32;
            if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) break;
            k++;
        }
        if (k == n) return true;
    }
    return false;
}

// ================== W2S v3.5 : tu dong do & kiem chung ==================
struct WCand { void* f; char type[72]; };
static WCand g_v2_cands[256];   static int g_v2_n = 0;
static WCand g_mat_cands[256];  static int g_mat_n = 0;
static WCand g_flt_cands[256];  static int g_flt_n = 0;
static bool  g_cands_built = false;
static int   g_cand_dump_left = 0;

static float g_w2s_a = 1.0f, g_w2s_b = 0.0f, g_w2s_c = 0.0f;
static float g_w2s_d = 0.0f, g_w2s_e = 1.0f, g_w2s_f = 0.0f;
static float g_w2s_zoom = 1.0f;
static bool  g_w2s_ok = false;
static int   g_w2s_src = 0;
static bool  g_w2s_dbg = true;
static bool  g_dbg_hud = true;
static bool  g_w2s_logged = false;
static bool  g_w2s_rescan = true;
static bool  g_anchor_player = false;   // true = luon neo vao player (bo qua screenPosition)

static float g_k_manual = 0.0f;
static float g_off_x = 0.0f, g_off_y = 0.0f;
static float g_k_zoom   = 0.0f;
static float g_k_pl     = 0.0f;
static float g_k_used   = 0.0f;
static V2    g_dbg_sp   = {0, 0};
static V2    g_dbg_pl   = {0, 0};
static int32_t g_dbg_gw = 0, g_dbg_gh = 0;
static float g_dbg_zoomf = 0.0f;
static float g_dbg_m[4] = {0, 0, 0, 0};
static int   g_dbg_nsp = 0, g_dbg_nmat = 0, g_dbg_nflt = 0;
static float g_dbg_sp_err = 0.0f;
static char  g_dbg_pick_sp[80]  = {0};
static char  g_dbg_pick_mat[80] = {0};
static float g_mat16[16];
static bool  g_mat_ok = false;
static void* g_gvm_obj = nullptr;
static void* g_gvm_inst[24]; static int g_gvm_inst_n = 0;
static void* g_gvm_zoom_v2[8]; static int g_gvm_zoom_v2_n = 0;
static float g_k_gvmzoom = 0.0f;

static const char* FTypeName(void* f) {
    if (!f || !il2::f_field_get_type || !il2::f_type_get_name) return "";
    const void* t = il2::f_field_get_type(f);
    if (!t) return "";
    const char* n = il2::f_type_get_name(t);
    return n ? n : "";
}

static void WCandPush(WCand* arr, int* n, void* f, const char* tn) {
    if (*n >= 256) return;
    arr[*n].f = f;
    snprintf(arr[*n].type, sizeof(arr[*n].type), "%s", tn ? tn : "");
    (*n)++;
}

// Quet toan bo field STATIC cua Terraria.Main (+ class cha) va phan loai theo KIEU
static void BuildCandidates() {
    g_v2_n = g_mat_n = g_flt_n = 0;
    g_cands_built = true;
    if (!g_main_class || !il2::f_class_get_fields || !il2::f_field_get_name) return;
    if (!il2::f_field_get_type || !il2::f_type_get_name || !il2::f_field_get_flags) return;
    void* k = g_main_class;
    int depth = 0;
    while (k && depth < 4) {
        void* iter = nullptr; void* f = nullptr;
        while ((f = il2::f_class_get_fields(k, &iter)) != nullptr) {
            int flags = il2::f_field_get_flags(f);
            if (!(flags & 0x0010)) continue;            // FIELD_ATTRIBUTE_STATIC
            const char* tn = FTypeName(f);
            if (!tn || !tn[0]) continue;
            if (strstr(tn, "Vector2"))              WCandPush(g_v2_cands,  &g_v2_n,  f, tn);
            else if (strstr(tn, "Matrix"))          WCandPush(g_mat_cands, &g_mat_n, f, tn);
            else if (!strcmp(tn, "System.Single"))  WCandPush(g_flt_cands, &g_flt_n, f, tn);
            if (g_cand_dump_left > 0) {
                g_cand_dump_left--;
                LOGI("MAINFIELD: %s : %s", il2::f_field_get_name(f), tn);
            }
        }
        k = il2::f_class_get_parent ? il2::f_class_get_parent(k) : nullptr;
        depth++;
    }
    // --- luoi an toan: them field da biet chac chan ---
    if (g_main_screenpos_field) WCandPush(g_v2_cands, &g_v2_n, g_main_screenpos_field, "UnityEngine.Vector2");
    // --- GVM: cac field Matrix la INSTANCE, doc bang f_field_get_value ---
    g_gvm_inst_n = 0; g_gvm_zoom_v2_n = 0;
    if (g_main_gvm_field && il2::f_field_static_get) {
        void* gvm = nullptr;
        il2::f_field_static_get(g_main_gvm_field, &gvm);
        if (gvm && ((uintptr_t)gvm & 0x7) == 0 && (uintptr_t)gvm > 0x10000) {
            g_gvm_obj = gvm;
            void* k2 = *(void**)gvm;
            if (k2) {
                void* it = nullptr; void* f2 = nullptr;
                while ((f2 = il2::f_class_get_fields(k2, &it)) != nullptr) {
                    const char* tn = FTypeName(f2);
                    if (!tn || !strstr(tn, "Matrix")) continue;
                    if (g_gvm_inst_n < 24) g_gvm_inst[g_gvm_inst_n++] = f2;
                    const char* fn = il2::f_field_get_name(f2);
                    if (fn && strstr(tn, "Vector2") && HasCI(fn, "zoom") && !HasCI(fn, "matrix")) {
                        if (g_gvm_zoom_v2_n < 8) g_gvm_zoom_v2[g_gvm_zoom_v2_n++] = f2;
                    }
                    if (g_cand_dump_left > 0) {
                        g_cand_dump_left--;
                        LOGI("GVMFIELD: %s : %s", fn ? fn : "?", tn);
                    }
                }
            }
        }
    }
    LOGI("W2S: cands v2=%d mat=%d float=%d gvmMat=%d", g_v2_n, g_mat_n, g_flt_n, g_gvm_inst_n);
}

// Chon field Matrix co scale hop le (bo qua identity / rac)
static bool ReadGvmMatrix(float* m11, float* m22, float* m41, float* m42) {
    memset(g_mat16, 0, sizeof(g_mat16));
    g_mat_ok = false;
    g_dbg_nmat = g_mat_n;
    for (int pass = 0; pass < 2 && !g_mat_ok; pass++) {
        int n = (pass == 0) ? g_gvm_inst_n : g_mat_n;
        for (int i = 0; i < n; i++) {
            float m[16]; memset(m, 0, sizeof(m));
            void* fld = (pass == 0) ? g_gvm_inst[i] : g_mat_cands[i].f;
            if (pass == 0) {
                if (!g_gvm_obj) continue;
                il2::f_field_get_value(g_gvm_obj, fld, m);
            } else {
                il2::f_field_static_get(fld, m);
            }
            float ax = fabsf(m[0]), ay = fabsf(m[5]);
            if (ax < 0.2f || ax > 12.0f || ay < 0.2f || ay > 12.0f) continue;
            if (fabsf(ax - ay) > 0.02f * (ax + ay)) continue;
            if (fabsf(m[1]) > 0.05f || fabsf(m[4]) > 0.05f) continue;
            memcpy(g_mat16, m, sizeof(g_mat16));
            g_mat_ok = true;
            snprintf(g_dbg_pick_mat, sizeof(g_dbg_pick_mat), "%s%s",
                     (pass == 0) ? "gvm." : "st.", il2::f_field_get_name(fld));
            break;
        }
    }
    if (!g_mat_ok) return false;
    if (m11) *m11 = g_mat16[0];
    if (m22) *m22 = g_mat16[5];
    if (m41) *m41 = g_mat16[12];
    if (m42) *m42 = g_mat16[13];
    return true;
}

// Tim screenPosition: field Vector2 static nao cho ty le (pc-sp) dung bang ty le man hinh
static bool TryScreenPosition(float pcx, float pcy, float sw, float sh, V2* outSp, float* outK) {
    g_dbg_nsp = g_v2_n;
    g_dbg_sp_err = 0.0f;
    if (g_v2_n <= 0) return false;
    bool found = false;
    float bestErr = 1e9f; V2 bestSp = {0, 0}; float bestK = 0.0f;
    const char* bestName = "";
    for (int i = 0; i < g_v2_n; i++) {
        V2 v = {0.0f, 0.0f};
        il2::f_field_static_get(g_v2_cands[i].f, &v);
        if (!(v.x == v.x) || !(v.y == v.y)) continue;
        if (fabsf(v.x) > 2.0e6f || fabsf(v.y) > 2.0e6f) continue;
        float dx = pcx - v.x, dy = pcy - v.y;
        if (dx <= 2.0f || dy <= 2.0f) continue;
        if (dx > 2.0e5f || dy > 2.0e5f) continue;
        float kx = sw / (2.0f * dx), ky = sh / (2.0f * dy);
        if (kx < 0.2f || kx > 20.0f) continue;
        if (ky < 0.2f || ky > 20.0f) continue;
        const char* nm = il2::f_field_get_name(g_v2_cands[i].f);
        float err = fabsf(kx / ky - 1.0f);
        if (err > 0.35f) continue;
        if (nm && HasCI(nm, "screen")) err *= 0.05f;      // uu tien ten co "screen"
        if (err < bestErr) { bestErr = err; bestSp = v; bestK = (kx + ky) * 0.5f; bestName = nm; found = true; }
    }
    if (!found) return false;
    *outSp = bestSp; *outK = bestK;
    g_dbg_sp_err = bestErr;
    snprintf(g_dbg_pick_sp, sizeof(g_dbg_pick_sp), "%s", bestName ? bestName : "?");
    return true;
}
static bool IsInGameMenu() {
    if (!g_main_gamemenu_field || !il2::f_field_static_get) return false;
    uint8_t v = 0;
    il2::f_field_static_get(g_main_gamemenu_field, &v);
    return v != 0;
}

static struct sigaction* OldHandlerFor(int sig) {
    if (sig == SIGSEGV) return &g_old_segv;
    if (sig == SIGBUS)  return &g_old_bus;
    if (sig == SIGILL)  return &g_old_ill;
    if (sig == SIGFPE)  return &g_old_fpe;
    if (sig == SIGABRT) return &g_old_abrt;
    if (sig == SIGTRAP) return &g_old_trap;
    return nullptr;
}

static void EspFaultHandler(int sig, siginfo_t* info, void* uctx) {
    if (g_in_esp_scan) {
        g_in_esp_scan = 0;
        LOGE("ESP: bat signal %d trong luc quet -> longjmp", sig);
        siglongjmp(g_esp_jmp, 1);
    }
    struct sigaction* old2 = OldHandlerFor(sig);
    if (old2 && (old2->sa_flags & SA_SIGINFO) && old2->sa_sigaction) { old2->sa_sigaction(sig, info, uctx); return; }
    if (old2 && old2->sa_handler != SIG_DFL && old2->sa_handler != SIG_IGN && old2->sa_handler != SIG_ERR) {
        old2->sa_handler(sig); return;
    }
    struct sigaction sa; memset(&sa, 0, sizeof(sa)); sa.sa_handler = SIG_DFL;
    sigaction(sig, &sa, nullptr);
    sigset_t m; sigemptyset(&m); sigaddset(&m, sig); sigprocmask(SIG_UNBLOCK, &m, nullptr);
    raise(sig);
}

static bool EspInitRuntime() {
    if (g_rt_ok) return true;
    if (!il2::init()) return false;

    if (!g_thread_attached && il2::f_thread_attach && il2::f_domain_get) {
        void* th = il2::f_thread_attach(il2::f_domain_get());
        g_thread_attached = true;
        if (!th) LOGE("ESP: il2cpp_thread_attach null");
    }

    if (!g_esp_guard_installed) {
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_sigaction = EspFaultHandler;
        sa.sa_flags = SA_SIGINFO | SA_NODEFER;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGSEGV, &sa, &g_old_segv);
        sigaction(SIGBUS,  &sa, &g_old_bus);
        sigaction(SIGILL,  &sa, &g_old_ill);
        sigaction(SIGFPE,  &sa, &g_old_fpe);
        sigaction(SIGABRT, &sa, &g_old_abrt);
        sigaction(SIGTRAP, &sa, &g_old_trap);
        g_esp_guard_installed = true;
    }

    void* img = il2::game_image();
    if (!img) return false;

    void* corlib = il2::f_get_corlib ? il2::f_get_corlib() : nullptr;
    if (!g_string_class && corlib) g_string_class = il2::f_class_from_name(corlib, "System", "String");
    if (!g_bool_class && corlib) g_bool_class = il2::f_class_from_name(corlib, "System", "Boolean");

    if (!g_main_class) g_main_class = il2::f_class_from_name(img, "Terraria", "Main");
    if (!g_main_class) g_main_class = il2::find_class_any_image("Terraria", "Main");
    if (!g_main_class) g_main_class = il2::find_class_by_scan(nullptr, "Main", nullptr, "npc");
    if (!g_main_class) return false;
    if (!g_npc_class) g_npc_class = il2::f_class_from_name(img, "Terraria", "NPC");
    if (!g_npc_class) g_npc_class = il2::find_class_any_image("Terraria", "NPC");
    if (!g_player_class) g_player_class = il2::f_class_from_name(img, "Terraria", "Player");
    if (!g_player_class) g_player_class = il2::find_class_any_image("Terraria", "Player");

    if (!g_lang_class) g_lang_class = il2::f_class_from_name(img, "Terraria", "Lang");
    if (!g_lang_class) g_lang_class = il2::find_class_any_image("Terraria", "Lang");
    if (g_lang_class && !g_lang_npcname_field) g_lang_npcname_field = Field(g_lang_class, "npcName");
    if (g_lang_class && !g_lang_npcname_field) g_lang_npcname_field = il2::find_field_fuzzy(g_lang_class, "npcName");

    if (!g_localizedtext_class) {
        g_localizedtext_class = il2::f_class_from_name(img, "Terraria.Localization", "LocalizedText");
        if (!g_localizedtext_class) g_localizedtext_class = il2::find_class_any_image("Terraria.Localization", "LocalizedText");
        if (g_localizedtext_class && !g_localizedtext_value_field) {
            g_localizedtext_value_field = Field(g_localizedtext_class, "Value");
            if (!g_localizedtext_value_field) g_localizedtext_value_field = il2::find_field_fuzzy(g_localizedtext_class, "Value");
        }
    }

    if (!g_sets_class) {
        void* npcid_class = il2::f_class_from_name(img, "Terraria.ID", "NPCID");
        if (!npcid_class) npcid_class = il2::find_class_any_image("Terraria.ID", "NPCID");
        if (npcid_class && il2::f_nested_types && il2::f_class_get_name) {
            void* iter = nullptr; void* nk = nullptr;
            while ((nk = il2::f_nested_types(npcid_class, &iter)) != nullptr) {
                const char* nn = il2::f_class_get_name(nk);
                if (nn && strcmp(nn, "Sets") == 0) { g_sets_class = nk; break; }
            }
        }
    }

    if (il2::f_array_class_get) {
        if (!g_npc_arr_class && g_npc_class) g_npc_arr_class = il2::f_array_class_get(g_npc_class, 1);
        if (!g_player_arr_class && g_player_class) g_player_arr_class = il2::f_array_class_get(g_player_class, 1);
        if (!g_bool_arr_class && g_bool_class) g_bool_arr_class = il2::f_array_class_get(g_bool_class, 1);
    }

    if (!g_main_npc_field)      g_main_npc_field      = Field(g_main_class, "npc");
    if (!g_main_npc_field)      g_main_npc_field      = il2::find_field_fuzzy(g_main_class, "npc");
    if (!g_main_player_field)   g_main_player_field   = Field(g_main_class, "player");
    if (!g_main_myplayer_field) g_main_myplayer_field = Field(g_main_class, "myPlayer");
    if (!g_main_myplayer_field) g_main_myplayer_field = il2::find_field_fuzzy(g_main_class, "myPlayer");
    if (!g_main_screenpos_field) g_main_screenpos_field = Field(g_main_class, "screenPosition");
    if (!g_main_screenpos_field) g_main_screenpos_field = il2::find_field_fuzzy(g_main_class, "screenPosition");
    if (!g_main_gamemenu_field) g_main_gamemenu_field = Field(g_main_class, "gameMenu");
    if (!g_main_gamemenu_field) g_main_gamemenu_field = il2::find_field_fuzzy(g_main_class, "gameMenu");
    if (!g_main_gamemenu_field) g_main_gamemenu_field = il2::find_field_fuzzy(g_main_class, "GameMenu");
    if (!g_main_screenwidth_field)  g_main_screenwidth_field  = Field(g_main_class, "screenWidth");
if (!g_main_screenwidth_field)  g_main_screenwidth_field  = il2::find_field_fuzzy(g_main_class, "screenWidth");
if (!g_main_screenheight_field) g_main_screenheight_field = Field(g_main_class, "screenHeight");

    if (!g_main_gvm_field) g_main_gvm_field = Field(g_main_class, "GameViewMatrix");
    if (!g_main_gvm_field) g_main_gvm_field = il2::find_field_fuzzy(g_main_class, "GameViewMatrix");
    if (!g_main_gvm_field) g_main_gvm_field = il2::find_field_fuzzy(g_main_class, "ViewMatrix");

    if (!g_m_get_myplayer)  g_m_get_myplayer  = il2::f_method_from_name(g_main_class, "get_myPlayer", 0);
    if (!g_m_get_screenpos) g_m_get_screenpos = il2::f_method_from_name(g_main_class, "get_screenPosition", 0);

    if (g_npc_class) {
        if (!g_f_active)    g_f_active    = Field(g_npc_class, "active");
        if (!g_f_active)    g_f_active    = il2::find_field_fuzzy(g_npc_class, "active");
        if (!g_f_life)      g_f_life      = Field(g_npc_class, "life");
        if (!g_f_life)      g_f_life      = il2::find_field_fuzzy(g_npc_class, "life");
        if (!g_f_lifemax)   g_f_lifemax   = Field(g_npc_class, "lifeMax");
        if (!g_f_type)      g_f_type      = Field(g_npc_class, "type");
        if (!g_f_netid)     g_f_netid     = Field(g_npc_class, "netID");
        if (!g_f_boss)      g_f_boss      = Field(g_npc_class, "boss");
        if (!g_f_townnpc)   g_f_townnpc   = Field(g_npc_class, "townNPC");
        if (!g_f_friendly)  g_f_friendly  = Field(g_npc_class, "friendly");
        if (!g_f_pos)       g_f_pos       = Field(g_npc_class, "position");
        if (!g_f_pos)       g_f_pos       = il2::find_field_fuzzy(g_npc_class, "position");
        if (!g_f_width)     g_f_width     = Field(g_npc_class, "width");
        if (!g_f_height)    g_f_height    = Field(g_npc_class, "height");
        if (!g_f_name)      g_f_name      = Field(g_npc_class, "name");
        if (!g_f_givenname) g_f_givenname = Field(g_npc_class, "_givenName");
    }
    if (g_player_class && !g_player_pos_field) g_player_pos_field = Field(g_player_class, "position");

    if (g_sets_class) {
        if (!g_set_critter)  g_set_critter  = Field(g_sets_class, "CountsAsCritter");
        if (!g_set_bossbest) g_set_bossbest = Field(g_sets_class, "ShouldBeCountedAsBossForBestiary");
        if (!g_set_projnpc)  g_set_projnpc  = Field(g_sets_class, "ProjectileNPC");
    }

    g_dbg_rt_flags = 0;
    if (!g_main_npc_field)      g_dbg_rt_flags |= 1;
    if (!g_npc_class)           g_dbg_rt_flags |= 2;
    if (!g_f_active)            g_dbg_rt_flags |= 4;
    if (!g_f_life)              g_dbg_rt_flags |= 8;
    if (!g_f_pos)               g_dbg_rt_flags |= 16;
    if (!g_main_screenpos_field)g_dbg_rt_flags |= 32;
    // khong bat buoc screenPosition nua: thieu thi W2S tu neo vao player
    g_rt_ok = g_main_npc_field && g_npc_class && g_f_active && g_f_life && g_f_pos;
    if (g_rt_ok) {
        LOGI("ESP: Runtime ready! | langClass=%d npcNameField=%d locText=%d locVal=%d gameMenu=%d gvm=%d mat=%d zoom=%d",
             g_lang_class != nullptr, g_lang_npcname_field != nullptr,
             g_localizedtext_class != nullptr, g_localizedtext_value_field != nullptr,
             g_main_gamemenu_field != nullptr, g_main_gvm_field != nullptr,
             g_gvm_matrix_field != nullptr, g_gvm_zoom_field != nullptr);
    }
    return g_rt_ok;
}

static V2 GetZoom();
static bool GetPlayerPos(float* px, float* py);

static V2 GetZoom() {
    if (g_w2s_ok) return {g_w2s_zoom, g_w2s_zoom};
    return {1.0f, 1.0f};
}

static V2 GetCam() {
    if (g_main_screenpos_field && il2::f_field_static_get) {
        V2 v = {0.0f, 0.0f};
        il2::f_field_static_get(g_main_screenpos_field, &v);
        if (v.x == v.x && v.y == v.y) return v;
    }
    return {0.0f, 0.0f};
}

static bool GetPlayerPos(float* px, float* py) {
    if (!g_main_player_field || !g_player_arr_class || !g_player_pos_field || !il2::f_field_static_get) return false;
    void* arr = nullptr;
    il2::f_field_static_get(g_main_player_field, &arr);
    void* data = nullptr; int len = 0;
    if (!ReadArrayHeader(arr, g_player_arr_class, &data, &len)) return false;
    int my = -1;
    if (g_main_myplayer_field) il2::f_field_static_get(g_main_myplayer_field, &my);
    if (my < 0) my = 0;
    if (my >= len) return false;
    void* p = ((void**)data)[my];
    if (!p) return false;
    V2 pos = {0.0f, 0.0f};
    if (!ReadF2(p, g_player_pos_field, &pos)) return false;
    *px = pos.x; *py = pos.y;
    return true;
}

// ================= W2S v4: screenPosition x he so px/world =================
static float PlausibleK(float k) { return (k > 0.15f && k < 64.0f) ? k : 0.0f; }

// ================= W2S v3.5 : tu dong do + kiem chung =================
static void UpdateW2S(float sw, float sh) {
    g_w2s_ok = false; g_w2s_src = 0;
    if (sw <= 1.0f || sh <= 1.0f) return;
    if (g_main_class && (!g_cands_built || g_w2s_rescan)) {
        g_w2s_rescan = false;
        BuildCandidates();
        g_w2s_logged = false;
    }

    // ---------- vi tri player (tam) ----------
    float pwx = 0.0f, pwy = 0.0f; bool havePl = GetPlayerPos(&pwx, &pwy);
    if (havePl) { pwx += 10.0f; pwy += 21.0f; }        // Player.Center (20x42)
    g_dbg_pl.x = pwx; g_dbg_pl.y = pwy;

    g_dbg_gw = 0; g_dbg_gh = 0;
    if (g_main_screenwidth_field  && il2::f_field_static_get) il2::f_field_static_get(g_main_screenwidth_field,  &g_dbg_gw);
    if (g_main_screenheight_field && il2::f_field_static_get) il2::f_field_static_get(g_main_screenheight_field, &g_dbg_gh);

    // ---------- 1. screenPosition ----------
    V2 sp = {0.0f, 0.0f}; bool haveSp = false; float kSp = 0.0f;
    if (havePl) haveSp = TryScreenPosition(pwx, pwy, sw, sh, &sp, &kSp);
    g_dbg_sp = sp; g_k_pl = kSp;

    // ---------- 2. ma tran game ----------
    float m11 = 0, m22 = 0, m41 = 0, m42 = 0;
    bool matOk = ReadGvmMatrix(&m11, &m22, &m41, &m42);
    g_dbg_m[0] = g_mat16[0]; g_dbg_m[1] = g_mat16[5];
    g_dbg_m[2] = g_mat16[12]; g_dbg_m[3] = g_mat16[13];
    bool matReal = matOk && fabsf(m11 - 1.0f) > 0.02f;

    // ---------- 3. zoom field (float static) ----------
    g_dbg_zoomf = 0.0f; g_k_zoom = 0.0f; g_dbg_nflt = g_flt_n;
    if (g_flt_n > 0 && g_gvm_zoom_field) {
        const char* zn = il2::f_field_get_name(g_gvm_zoom_field);
        for (int i = 0; i < g_flt_n; i++) {
            if (strcmp(il2::f_field_get_name(g_flt_cands[i].f), zn) != 0) continue;
            float fv = 0.0f;
            il2::f_field_static_get(g_flt_cands[i].f, &fv);
            if (fv == fv && fv > 0.2f && fv < 12.0f) { g_dbg_zoomf = fv; g_k_zoom = fv; }
            break;
        }
    }

    // ---------- 3b. K tu GVM.Zoom (instance Vector2) ----------
    g_k_gvmzoom = 0.0f;
    float ds = 1.0f;
    if (g_dbg_gw > 100) { float d0 = sw / (float)g_dbg_gw; if (d0 > 0.2f && d0 < 8.0f) ds = d0; }
    if (g_gvm_obj && g_gvm_zoom_v2_n > 0) {
        for (int i = 0; i < g_gvm_zoom_v2_n; i++) {
            V2 zf = {0.0f, 0.0f};
            if (!ReadF2(g_gvm_obj, g_gvm_zoom_v2[i], &zf)) continue;
            if (!(zf.x == zf.x) || zf.x < 0.2f || zf.x > 12.0f) continue;
            g_k_gvmzoom = zf.x * ds;
            break;
        }
    }

    // ---------- 4. chon nguon ----------
    float k = 0.0f; int src = 0;
    if (g_k_manual > 0.05f)                     { k = g_k_manual;     src = 5; }
    else if (haveSp && kSp > 0)                 { k = kSp;            src = 3; }
    else if (PlausibleK(g_k_gvmzoom) > 0.0f)    { k = g_k_gvmzoom;    src = 2; }
    else if (matReal)                           { k = fabsf(m11);     src = 1; }
    else if (PlausibleK(g_k_used) > 0.0f)       { k = g_k_used;       src = 6; }
    else                                        { k = 1.0f;           src = 0; }

    if (haveSp && !g_anchor_player) {
        g_w2s_a = k; g_w2s_b = 0.0f; g_w2s_c = -sp.x * k + g_off_x;
        g_w2s_d = 0.0f; g_w2s_e = k; g_w2s_f = -sp.y * k + g_off_y;
    } else if (havePl) {
        g_w2s_a = k; g_w2s_b = 0.0f; g_w2s_c = sw * 0.5f - pwx * k + g_off_x;
        g_w2s_d = 0.0f; g_w2s_e = k; g_w2s_f = sh * 0.5f - pwy * k + g_off_y;
    } else {
        return;
    }
    g_w2s_zoom = k; g_k_used = k; g_w2s_src = src; g_w2s_ok = true;

    if (!g_w2s_logged) {
        g_w2s_logged = true;
        LOGI("W2S v3.5: src=%d K=%.3f sp=%.1f,%.1f pl=%.1f,%.1f gw=%d gh=%d ds=%.3f kSp=%.3f kGvmZoom=%.3f | spPick=%s err=%.3f (n=%d) | matPick=%s m=%.2f,%.2f,%.0f,%.0f (n=%d) | fltN=%d",
             src, k, sp.x, sp.y, pwx, pwy, (int)g_dbg_gw, (int)g_dbg_gh, ds, kSp, g_k_gvmzoom,
             g_dbg_pick_sp[0] ? g_dbg_pick_sp : "-", g_dbg_sp_err, g_dbg_nsp,
             g_dbg_pick_mat[0] ? g_dbg_pick_mat : "-",
             g_mat16[0], g_mat16[5], g_mat16[12], g_mat16[13], g_dbg_nmat, g_dbg_nflt);
        // dump toan bo float static de biet zoom that nam o dau
        for (int i = 0; i < g_flt_n && i < 60; i++) {
            float fv = 0.0f;
            il2::f_field_static_get(g_flt_cands[i].f, &fv);
            LOGI("MAINFLOAT: %s = %.4f", il2::f_field_get_name(g_flt_cands[i].f), fv);
        }
        for (int i = 0; i < g_v2_n && i < 60; i++) {
            V2 vv = {0.0f, 0.0f};
            il2::f_field_static_get(g_v2_cands[i].f, &vv);
            LOGI("MAINV2: %s = %.2f,%.2f", il2::f_field_get_name(g_v2_cands[i].f), vv.x, vv.y);
        }
    }
}

static inline void WorldToScreen(float wx, float wy, float* sx, float* sy) {
    if (!g_w2s_ok) { *sx = -1e6f; *sy = -1e6f; return; }
    *sx = g_w2s_a * wx + g_w2s_b * wy + g_w2s_c;
    *sy = g_w2s_d * wx + g_w2s_e * wy + g_w2s_f;
}
static bool NameMatchesToggled(const char* nm) {
    if (!nm || !nm[0]) return false;
    for (int i = 0; i < npc_count; i++) {
        if (!npc_toggles[i] || !npc_names[i][0]) continue;
        const char* a = nm; const char* b = npc_names[i];
        while (*a && *b) {
            char ca = *a, cb = *b;
            if (ca >= 'A' && ca <= 'Z') ca += 32;
            if (cb >= 'A' && cb <= 'Z') cb += 32;
            if (ca != cb) break;
            a++; b++;
        }
        if (*a == 0 && *b == 0) return true;
    }
    return false;
}

static bool AnyNpcToggled() {
    for (int i = 0; i < npc_count; i++) if (npc_toggles[i]) return true;
    return false;
}

static void ScanESPInner(float sw, float sh);

static void ScanESP(float sw, float sh) {
    g_esp_targets.clear();
    g_npc_alive = -1;
    g_npc_len = -1;
    g_scan_stage = 0;
    if (g_esp_fault_count >= 5) return;
    if (sigsetjmp(g_esp_jmp, 1) != 0) {
        g_in_esp_scan = 0;
        g_esp_fault_count++;
        g_esp_targets.clear();
        g_npc_alive = -1;
        LOGE("ESP: chan loi doc nho thu %d", g_esp_fault_count);
        if (g_esp_fault_count >= 5) { esp_enabled = false; LOGE("ESP: qua 5 loi -> tu tat"); }
        return;
    }
    g_in_esp_scan = 1;
    if (!EspInitRuntime()) { g_in_esp_scan = 0; return; }
    g_scan_stage = 1;
    ScanESPInner(sw, sh);
    g_in_esp_scan = 0;
}

static void ScanESPInner(float sw, float sh) {
    if (!il2::f_field_static_get) return;

    void* arr = nullptr;
    il2::f_field_static_get(g_main_npc_field, &arr);
    if (!arr) return;

    void* npcData = nullptr; int npcLen = 0;
    if (!ReadArrayHeader(arr, g_npc_arr_class, &npcData, &npcLen)) return;
    g_npc_alive = 0;
    g_npc_len = npcLen;
    g_dbg_pass_filters = 0;
    g_scan_stage = 2;

    static bool s_dbg_v32 = false;
if (!s_dbg_v32) {
    s_dbg_v32 = true;
    ImVec2 disp = ImGui::GetIO().DisplaySize;
    float dpx = 0, dpy = 0; GetPlayerPos(&dpx, &dpy);
    float dm11=0, dm22=0, dm41=0, dm42=0;
    bool hasM = ReadGvmMatrix(&dm11, &dm22, &dm41, &dm42);
    V2 cam = GetCam(); V2 zoom = GetZoom();
    float zfx=0, zfy=0;
    if (g_main_gvm_field && g_gvm_zoom_field) {
        void* gvm = nullptr; il2::f_field_static_get(g_main_gvm_field, &gvm);
        if (gvm) { V2 zf={0,0}; if (ReadF2(gvm, g_gvm_zoom_field, &zf)) { zfx=zf.x; zfy=zf.y; } }
    }
    int32_t sw_log = 0, sh_log = 0;
    if (g_main_screenwidth_field && il2::f_field_static_get) il2::f_field_static_get(g_main_screenwidth_field, &sw_log);
    if (g_main_screenheight_field && il2::f_field_static_get) il2::f_field_static_get(g_main_screenheight_field, &sh_log);
    LOGI("ESP: DBG matField=%d zoomField=%d gameMenuField=%d swField=%d | mat=%d[%.3f,%.3f,%.1f,%.1f] | cam=%.1f,%.1f | zoom=%.3f,%.3f | _zoom=%.3f,%.3f | ply=%.1f,%.1f | disp=%.0fx%.0f | screenW=%d screenH=%d",
         g_gvm_matrix_field != nullptr, g_gvm_zoom_field != nullptr, g_main_gamemenu_field != nullptr,
         g_main_screenwidth_field != nullptr,
         hasM ? 1 : 0, dm11, dm22, dm41, dm42,
         cam.x, cam.y, zoom.x, zoom.y, zfx, zfy,
         dpx, dpy, disp.x, disp.y, sw_log, sh_log);
}
    V2 cam = GetCam();
    V2 zoom = GetZoom();
    g_scan_stage = 3;

    float px = 0.0f, py = 0.0f;
    GetPlayerPos(&px, &py);

    bool npcFilterOn = AnyNpcToggled();

    for (int i = 0; i < npcLen; i++) {
        void* npc = ((void**)npcData)[i];
        if (!npc) continue;
        if (((uintptr_t)npc & 0x7) != 0 || (uintptr_t)npc < 0x10000) continue;
        if (il2::f_class_is_assignable && g_npc_class) {
            void* npcKlass = *(void**)npc;
            if (!npcKlass || !il2::f_class_is_assignable(g_npc_class, npcKlass)) continue;
        }

        uint8_t active = 0;
        if (!ReadU8(npc, g_f_active, &active) || !active) continue;
        int32_t life = 0;
        if (!ReadI32(npc, g_f_life, &life) || life <= 0) continue;
        g_scan_stage = 4;
        g_npc_alive++;

        if (!esp_enemies && !esp_boss && !npcFilterOn) continue;

        uint8_t town = 0;
        ReadU8(npc, g_f_townnpc, &town);
        uint8_t friendly = 0;
        if (g_f_friendly) ReadU8(npc, g_f_friendly, &friendly);

        int32_t type = 0, netID = 0;
        ReadI32(npc, g_f_type, &type);
        ReadI32(npc, g_f_netid, &netID);
        if (netID <= 0) netID = type;

        uint8_t bossFlag = 0;
        ReadU8(npc, g_f_boss, &bossFlag);
        bool isBoss = bossFlag != 0
            || GetSetBool(g_set_bossbest, netID)
            || InIdList(kBossIds, sizeof(kBossIds) / sizeof(int), netID);
        bool isCritter = GetSetBool(g_set_critter, netID)
            || InIdList(kCritterIds, sizeof(kCritterIds) / sizeof(int), netID);
        bool isProjNpc = GetSetBool(g_set_projnpc, netID);

        char nm[64]; nm[0] = 0;
        bool got_name = ReadNpcName(npc, netID, nm, sizeof(nm));

        if (town || friendly) {
            if (!npcFilterOn || !got_name || !NameMatchesToggled(nm)) continue;
        } else {
            if (isCritter || isProjNpc) continue;
            if (esp_enemies && !isBoss) { }
            else if (esp_boss && isBoss) { }
            else continue;
        }

        V2 pos = {0.0f, 0.0f};
        if (!ReadF2(npc, g_f_pos, &pos)) continue;
        if (!(pos.x == pos.x) || !(pos.y == pos.y)) continue;
        if (fabsf(pos.x) > 1e7f || fabsf(pos.y) > 1e7f) continue;

        int32_t w = 0, h = 0;
        ReadI32(npc, g_f_width, &w);
        ReadI32(npc, g_f_height, &h);
        if (w <= 0 || h <= 0 || w > 8192 || h > 8192) continue;

        float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        WorldToScreen(pos.x, pos.y, &x0, &y0);
        WorldToScreen(pos.x + (float)w, pos.y + (float)h, &x1, &y1);
        if (x0 < -1.0e5f || y0 < -1.0e5f) continue;
        float bw = fabsf(x1 - x0), bh = fabsf(y1 - y0);
        if (bw < 6.0f) bw = 6.0f;
        if (bh < 6.0f) bh = 6.0f;
        float cx = (x0 + x1) * 0.5f;
        float cy = (y0 + y1) * 0.5f;
        (void)zoom; (void)cam;

        float dcx = pos.x + w * 0.5f - px;
        float dcy = pos.y + h * 0.5f - py;
        float dist_tiles = sqrtf(dcx * dcx + dcy * dcy) / 16.0f;

        bool offscreen = (cx + bw * 0.5f < 0.0f || cx - bw * 0.5f > sw ||
                          cy + bh * 0.5f < 0.0f || cy - bh * 0.5f > sh);
        if (offscreen && !isBoss && !(town || friendly)) {
            if (dist_tiles > 150.0f) continue;
        }

        int32_t lifeMax = 0;
        ReadI32(npc, g_f_lifemax, &lifeMax);
        if (lifeMax <= 0) lifeMax = life;

        EspTarget t;
        memset(&t, 0, sizeof(EspTarget));
        t.cx = cx; t.cy = cy; t.w = bw; t.h = bh;
        t.hp = (float)life; t.maxhp = (float)lifeMax;
        t.dist_tiles = dist_tiles;
        t.is_boss = isBoss;
        t.color = isBoss ? IM_COL32(190, 90, 255, 255)
                : town ? IM_COL32(80, 220, 120, 255)
                : IM_COL32(255, 150, 40, 255);
        if (got_name) snprintf(t.name, sizeof(t.name), "%s", nm);
        else snprintf(t.name, sizeof(t.name), "#%d", netID);
        g_esp_targets.push_back(t);
        g_dbg_pass_filters++;
        if (g_esp_targets.size() >= 200) break;
    }
}

static void RunESP() {
    static bool esp_was_on = false;
    if (esp_enabled && !esp_was_on) {
        LOGI("ESP: bat dau quet");
        g_esp_fault_count = 0;
    }
    if (!esp_enabled && esp_was_on) LOGI("ESP: da tat");
    esp_was_on = esp_enabled;
    if (!esp_enabled) return;

    ImVec2 disp = ImGui::GetIO().DisplaySize; float sw = disp.x, sh = disp.y;
    if (sw <= 1.0f || sh <= 1.0f) return;
    ImDrawList* dl = ImGui::GetBackgroundDrawList(); if (!dl) return;
    ImFont* font = ImGui::GetFont(); if (!font) return;

    UpdateW2S(sw, sh);
    ScanESP(sw, sh);
    ImVec2 origin(sw * 0.5f, sh);
    if (esp_line_origin == 0) origin = ImVec2(sw * 0.5f, 0.0f);
    else if (esp_line_origin == 1) origin = ImVec2(sw * 0.5f, sh * 0.5f);

    for (size_t i = 0; i < g_esp_targets.size(); i++) {
        EspTarget& e = g_esp_targets[i];
        bool offscr = (e.cx + e.w * 0.5f < 0.0f || e.cx - e.w * 0.5f > sw ||
                       e.cy + e.h * 0.5f < 0.0f || e.cy - e.h * 0.5f > sh);
        if (offscr) {
            DrawOffscreenArrow(dl, sw, sh, e.cx, e.cy, e.color);
            continue;
        }
        float bx = e.cx - e.w * 0.5f; float by = e.cy - e.h * 0.5f;
        if (esp_settings[0]) dl->AddLine(origin, ImVec2(e.cx, e.cy), IM_COL32(120, 160, 255, 140), 1.4f);
        if (esp_settings[1]) EspDrawCornerBox(dl, bx, by, e.w, e.h, e.color);
        if (esp_settings[3]) EspDrawHPBar(dl, bx + e.w + 3.0f, by, e.h, e.hp, e.maxhp);
        float below_y = by + e.h + 4.0f;
        if (esp_settings[5]) EspText(dl, font, 20.0f, by - 26.0f, e.cx, IM_COL32(240, 245, 255, 255), e.name);
        if (esp_settings[4]) {
            char hbuf[32]; snprintf(hbuf, sizeof(hbuf), "%d/%d", (int)e.hp, (int)e.maxhp);
            EspText(dl, font, 18.0f, below_y, e.cx, IM_COL32(255, 255, 255, 245), hbuf);
            below_y += 21.0f;
        }
        if (esp_settings[6]) {
            char dbuf[32]; snprintf(dbuf, sizeof(dbuf), "%.0fm", e.dist_tiles);
            EspText(dl, font, 18.0f, below_y, e.cx, IM_COL32(170, 215, 255, 245), dbuf);
        }
    }

    if (esp_enemy_count && !IsInGameMenu()) {
        char count_str[64];
        snprintf(count_str, sizeof(count_str), "Enemies: %d", (int)g_esp_targets.size());
        float ts = 26.0f;
        ImVec2 t_size = font->CalcTextSizeA(ts, 100000.0f, 0.0f, count_str);
        ImVec2 t_pos(sw * 0.5f - t_size.x * 0.5f, 50.0f);
        dl->AddText(font, ts, ImVec2(t_pos.x + 1, t_pos.y + 1), IM_COL32(0, 0, 0, 255), count_str);
        dl->AddText(font, ts, ImVec2(t_pos.x - 1, t_pos.y + 1), IM_COL32(0, 0, 0, 255), count_str);
        dl->AddText(font, ts, ImVec2(t_pos.x + 1, t_pos.y - 1), IM_COL32(0, 0, 0, 255), count_str);
        dl->AddText(font, ts, ImVec2(t_pos.x - 1, t_pos.y - 1), IM_COL32(0, 0, 0, 255), count_str);
        dl->AddText(font, ts, t_pos, IM_COL32(255, 60, 60, 255), count_str);
    }

    if (g_dbg_hud) {
        char b[900];
        snprintf(b, sizeof(b),
            "ESP v3.5  rt=%d flags=%d stage=%d\n"
            "src=%d ok=%d  K=%.3f  off=%.0f,%.0f\n"
            "sp=%.0f,%.0f  pl=%.0f,%.0f\n"
            "spPick=%s  err=%.3f  nV2=%d\n"
            "matPick=%s  nMat=%d\n"
            "M=%.3f %.3f %.1f %.1f\n"
            "gw=%d gh=%d zoomF=%.3f nFlt=%d\n"
            "npc len=%d alive=%d pass=%d tgt=%d\n"
            "fault=%d en=%d boss=%d fr=%d",
            (int)g_rt_ok, (int)g_dbg_rt_flags, (int)g_scan_stage,
            g_w2s_src, (int)g_w2s_ok, g_k_used, g_off_x, g_off_y,
            g_dbg_sp.x, g_dbg_sp.y, g_dbg_pl.x, g_dbg_pl.y,
            g_dbg_pick_sp[0] ? g_dbg_pick_sp : "-", g_dbg_sp_err, g_dbg_nsp,
            g_dbg_pick_mat[0] ? g_dbg_pick_mat : "-", g_dbg_nmat,
            g_dbg_m[0], g_dbg_m[1], g_dbg_m[2], g_dbg_m[3],
            (int)g_dbg_gw, (int)g_dbg_gh, g_dbg_zoomf, g_dbg_nflt,
            (int)g_npc_len, (int)g_npc_alive, (int)g_dbg_pass_filters, (int)g_dbg_targets,
            (int)g_esp_fault_count, (int)esp_enemies, (int)esp_boss,
            (int)(g_f_friendly != nullptr));
        dl->AddRectFilled(ImVec2(8, 8), ImVec2(660, 340), IM_COL32(0, 0, 0, 150), 4.0f);
        dl->AddText(font, 19.0f, ImVec2(16, 14), IM_COL32(120, 255, 160, 255), b);
    }

    if (g_w2s_dbg && g_w2s_ok) {
        float pcx = 0, pcy = 0;
        if (GetPlayerPos(&pcx, &pcy)) {
            float px0 = 0, py0 = 0;
            WorldToScreen(pcx + 10.0f, pcy + 21.0f, &px0, &py0);
            dl->AddCircle(ImVec2(px0, py0), 22.0f, IM_COL32(0, 255, 80, 230), 40, 2.5f);
            dl->AddCircleFilled(ImVec2(px0, py0), 3.0f, IM_COL32(0, 255, 80, 230));
            float tx0 = 0, ty0 = 0, tx1 = 1, ty1 = 0;
            WorldToScreen(0.0f, 0.0f, &tx0, &ty0);
            WorldToScreen(16.0f, 16.0f, &tx1, &ty1);
            float tile = fabsf(tx1 - tx0);
            if (tile > 4.0f && tile < 600.0f)
                dl->AddRect(ImVec2(630.0f, 330.0f), ImVec2(630.0f + tile, 330.0f + tile), IM_COL32(0, 255, 80, 230), 0, 0, 2.0f);
            char dbg[192];
            snprintf(dbg, sizeof(dbg), "tile16 = %.1f px   K = %.2f", tile, g_k_used);
            dl->AddText(font, 22.0f, ImVec2(630.0f, 300.0f), IM_COL32(0, 255, 80, 255), dbg);
        }
    }
    g_dbg_targets = (int)g_esp_targets.size();
    g_esp_targets.clear();
}

static void native_crash_handler(int sig) {
    int fd = open(g_crash_path, O_WRONLY | O_CREAT | O_APPEND, 0666);
    if (fd != -1) {
        const char* msg = "\n=== NATIVE CRASH ===\nSignal: "; write(fd, msg, strlen(msg));
        char sig_str[16]; sprintf(sig_str, "%d\n", sig); write(fd, sig_str, strlen(sig_str)); close(fd);
    }
    signal(sig, SIG_DFL); raise(sig);
}

EGLBoolean (*orig_eglSwapBuffers)(EGLDisplay, EGLSurface) = nullptr;

static bool LoadSystemFont() {
    if (!g_font_data.empty()) return true;
    FILE* f = fopen("/system/fonts/Roboto-Regular.ttf", "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END); long size = ftell(f); fseek(f, 0, SEEK_SET);
    g_font_data.resize(size); fread(g_font_data.data(), 1, size, f); fclose(f);
    return true;
}

static void init_imgui() {
    if (imgui_ready) return;
    if (ImGui::GetCurrentContext() == nullptr) {
        IMGUI_CHECKVERSION(); ImGui::CreateContext(); ImGuiIO& io = ImGui::GetIO(); io.IniFilename = nullptr;
        ImFontConfig font_config;
        font_config.OversampleH = 3; font_config.OversampleV = 3;
        font_config.PixelSnapH = true; font_config.FontDataOwnedByAtlas = false;
        LoadSystemFont();
        if (!g_font_data.empty()) {
            ImFont* f = io.Fonts->AddFontFromMemoryTTF(g_font_data.data(), g_font_data.size(), 32.0f, &font_config);
            if (!f) io.Fonts->AddFontDefault();
            io.FontGlobalScale = 1.0f;
        } else {
            io.Fonts->AddFontDefault(); io.FontGlobalScale = 1.3f;
        }
        ImGuiStyle& style = ImGui::GetStyle();
        style.WindowRounding = 8.0f; style.ChildRounding = 6.0f; style.FrameRounding = 8.0f;
        style.ScrollbarRounding = 8.0f; style.GrabRounding = 8.0f; style.PopupRounding = 8.0f;
        style.AntiAliasedLines = true; style.AntiAliasedFill = true;
        style.WindowBorderSize = 1.0f; style.FrameBorderSize = 1.0f; style.PopupBorderSize = 1.0f;
        style.WindowPadding = ImVec2(0, 0); style.FramePadding = ImVec2(10, 7); style.ItemSpacing = ImVec2(8, 8);
        ImVec4* colors = style.Colors;
        colors[ImGuiCol_WindowBg] = ImVec4(0.025f, 0.032f, 0.055f, 0.98f);
        colors[ImGuiCol_ChildBg] = ImVec4(0.035f, 0.045f, 0.075f, 1.00f);
        colors[ImGuiCol_PopupBg] = ImVec4(0.04f, 0.05f, 0.08f, 1.00f);
        colors[ImGuiCol_Text] = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
        colors[ImGuiCol_Border] = ImVec4(0.15f, 0.20f, 0.35f, 1.00f);
        colors[ImGuiCol_FrameBg] = ImVec4(0.07f, 0.09f, 0.15f, 1.00f);
        colors[ImGuiCol_FrameBgHovered] = ImVec4(0.11f, 0.14f, 0.24f, 1.00f);
        colors[ImGuiCol_FrameBgActive] = ImVec4(0.29f, 0.46f, 0.88f, 1.00f);
        colors[ImGuiCol_CheckMark] = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
        colors[ImGuiCol_Header] = ImVec4(0.29f, 0.46f, 0.88f, 1.00f);
        colors[ImGuiCol_HeaderHovered] = ImVec4(0.34f, 0.52f, 0.94f, 1.00f);
        colors[ImGuiCol_Separator] = ImVec4(0.10f, 0.13f, 0.22f, 1.00f);
        colors[ImGuiCol_ScrollbarBg] = ImVec4(0.02f, 0.02f, 0.02f, 0.00f);
        colors[ImGuiCol_ScrollbarGrab] = ImVec4(0.18f, 0.22f, 0.34f, 1.00f);
        colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(0.26f, 0.32f, 0.46f, 1.00f);
        colors[ImGuiCol_Button] = ImVec4(0.11f, 0.17f, 0.34f, 1.00f);
        colors[ImGuiCol_ButtonHovered] = ImVec4(0.29f, 0.46f, 0.88f, 1.00f);
        colors[ImGuiCol_ButtonActive] = ImVec4(0.09f, 0.14f, 0.27f, 1.00f);
    }
    if (g_backend_ready && ImGui::GetCurrentContext() != nullptr) { ImGui_ImplOpenGL3_Shutdown(); g_backend_ready = false; }
    g_icon_texture = 0;
    int w, h, comp; unsigned char* data = stbi_load_from_memory(my_icon, my_icon_len, &w, &h, &comp, 4);
    if (data) {
        g_icon_w = w; g_icon_h = h; g_icon_pixels.resize(w * h);
        for (int i = 0; i < w * h; i++) {
            unsigned char r = data[i*4+0]; unsigned char g = data[i*4+1];
            unsigned char b = data[i*4+2]; unsigned char a = data[i*4+3];
            g_icon_pixels[i] = (a << 24) | (b << 16) | (g << 8) | r;
        }
        glGenTextures(1, &g_icon_texture); glBindTexture(GL_TEXTURE_2D, g_icon_texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, g_icon_w, g_icon_h, 0, GL_RGBA, GL_UNSIGNED_BYTE, g_icon_pixels.data());
        glGenerateMipmap(GL_TEXTURE_2D); glBindTexture(GL_TEXTURE_2D, 0);
        stbi_image_free(data);
    }
    ImGui_ImplOpenGL3_Init("#version 300 es");
    g_backend_ready = true; imgui_ready = true;
}

static bool CustomCheckbox(const char* label, bool* v) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;
    ImGuiContext& g = *GImGui; const ImGuiStyle& style = g.Style;
    const ImGuiID id = window->GetID(label);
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
static float SparkHash(int i, int salt) { float v = sinf((float)(i * 127 + salt * 311)) * 43758.5453f; return v - std::floor(v); }
static void InitSparks() {
    for (int i = 0; i < SPARK_MAX; i++) {
        Spark& s = g_sparks[i];
        s.x = SparkHash(i, 1); s.y = SparkHash(i, 2); s.size = 0.9f + SparkHash(i, 3) * 1.5f;
        s.speed = 0.015f + SparkHash(i, 4) * 0.035f; s.phase = SparkHash(i, 5) * 6.2831f;
        s.bright = 0.50f + SparkHash(i, 6) * 0.50f;
    }
    g_sparks_ready = true;
}
static void DrawSparks(const ImVec2& pos, const ImVec2& size, int count) {
    if (count > SPARK_MAX) count = SPARK_MAX;
    if (!g_sparks_ready) InitSparks();
    float t = (float)ImGui::GetTime(); ImDrawList* dl = ImGui::GetWindowDrawList(); if (!dl) return;
    for (int i = 0; i < count; i++) {
        Spark& s = g_sparks[i]; float y = s.y - t * s.speed; y -= std::floor(y);
        ImVec2 pt(pos.x + s.x * size.x, pos.y + y * size.y);
        float tw = 0.5f + 0.5f * sinf(t * 1.7f + s.phase);
        int alpha = (int)((s.bright * (0.20f + 0.80f * tw)) * 230.0f);
        if (alpha < 6) continue;
        dl->AddCircleFilled(pt, s.size, IM_COL32(220, 232, 255, alpha));
        if (s.size > 1.7f) dl->AddCircle(pt, s.size * 2.4f, IM_COL32(190, 215, 255, alpha / 6), 12, 1.0f);
    }
}

static bool CustomComboBox(const char* label, int* current_item, const char* const items[], int items_count, float width) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;
    ImGuiContext& g = *GImGui; const ImGuiStyle& style = g.Style; const ImGuiID id = window->GetID(label);
    const float square_sz = ImGui::GetFrameHeight();
    const ImVec2 pos = window->DC.CursorPos; const ImVec2 size(width, square_sz);
    ImGui::ItemSize(ImRect(pos, ImVec2(pos.x + size.x, pos.y + size.y)), style.FramePadding.y);
    if (!ImGui::ItemAdd(ImRect(pos, ImVec2(pos.x + size.x, pos.y + size.y)), id)) return false;
    bool hovered, held;
    bool pressed = ImGui::ButtonBehavior(ImRect(pos, ImVec2(pos.x + size.x, pos.y + size.y)), id, &hovered, &held);
    if (pressed) { ImGui::OpenPopup(label); }
    ImU32 bg_col = IM_COL32(37, 55, 85, 255); ImU32 arrow_bg_col = IM_COL32(59, 89, 140, 255);
    ImDrawList* dl = window->DrawList;
    dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), bg_col, 8.0f, ImDrawFlags_RoundCornersLeft);
    dl->AddRectFilled(ImVec2(pos.x + size.x - 30, pos.y), ImVec2(pos.x + size.x, pos.y + size.y), arrow_bg_col, 8.0f, ImDrawFlags_RoundCornersRight);
    ImVec2 txtSize = ImGui::CalcTextSize(items[*current_item]);
    float textX = pos.x + (size.x - 30 - txtSize.x) * 0.5f;
    ImGui::RenderText(ImVec2(textX, pos.y + style.FramePadding.y), items[*current_item]);
    float arrow_x = pos.x + size.x - 15; float arrow_y = pos.y + size.y * 0.5f;
    dl->AddTriangleFilled(ImVec2(arrow_x - 7, arrow_y - 4), ImVec2(arrow_x + 7, arrow_y - 4), ImVec2(arrow_x, arrow_y + 5), IM_COL32(255, 255, 255, 255));
    bool value_changed = false;
    if (ImGui::BeginPopup(label)) {
        ImGui::SetWindowPos(ImVec2(pos.x, pos.y + size.y + 2.0f)); ImGui::SetWindowSize(ImVec2(width, 0));
        DrawSparks(ImGui::GetWindowPos(), ImGui::GetWindowSize(), 15);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10, 8));
        for (int i = 0; i < items_count; i++) {
            ImGui::PushID(i);
            ImVec2 item_pos = ImGui::GetCursorScreenPos();
            if (ImGui::Selectable("##item", *current_item == i, 0, ImVec2(width, 30))) { *current_item = i; value_changed = true; }
            ImVec2 item_txt_size = ImGui::CalcTextSize(items[i]);
            ImVec2 item_txt_pos = ImVec2(item_pos.x + (width - item_txt_size.x) * 0.5f, item_pos.y + (30 - item_txt_size.y) * 0.5f);
            ImGui::GetWindowDrawList()->AddText(item_txt_pos, ImGui::GetColorU32(ImGuiCol_Text), items[i]);
            ImGui::PopID();
        }
        ImGui::PopStyleVar(); ImGui::EndPopup();
    }
    return value_changed;
}

static ImVec2 ball_pos(0, 0); static bool ball_placed = false;
static void DrawBall(float width, float height) {
    float base_size = 90.0f;
    if (!ball_placed) { ball_pos = ImVec2((width - base_size) * 0.5f, 50.0f); ball_placed = true; }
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
    } else {
        ImVec2 c(wp.x + base_size * 0.5f, wp.y + base_size * 0.5f); float r = base_size * 0.5f - 2.0f;
        dl->AddCircleFilled(c, r, IM_COL32(18, 26, 48, 235), 48);
        dl->AddCircle(c, r, IM_COL32(74, 118, 224, 255), 48, 2.5f);
        float bw = r * 0.62f;
        for (int i = 0; i < 3; i++) {
            float y = c.y - r * 0.30f + i * r * 0.30f;
            dl->AddRectFilled(ImVec2(c.x - bw * 0.5f, y - 2.5f), ImVec2(c.x + bw * 0.5f, y + 2.5f), IM_COL32(235, 240, 255, 255), 2.0f);
        }
    }
    ImGui::End(); ImGui::PopStyleColor();
}

static void DrawMenu() {
    ImGui::SetNextWindowSize(ImVec2(650, 500), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(60, 110), ImGuiCond_FirstUseEver);
    ImGui::Begin("##MainMenu", &menu_open, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse);
    ImVec2 p = ImGui::GetWindowPos(); ImVec2 sz = ImGui::GetWindowSize();
    ImDrawList* dl = ImGui::GetWindowDrawList(); ImGuiStyle& style = ImGui::GetStyle(); ImFont* font = ImGui::GetFont();
    if (!font) { ImGui::End(); return; }
    const float HDR_H = 46.0f;
    ImGui::SetCursorPos(ImVec2(0, 0)); ImGui::InvisibleButton("##title_drag", ImVec2(sz.x - 80, HDR_H));
    static ImVec2 drag_offset(0, 0);
    if (ImGui::IsItemActivated()) drag_offset = ImVec2(ImGui::GetIO().MousePos.x - p.x, ImGui::GetIO().MousePos.y - p.y);
    if (ImGui::IsItemActive()) ImGui::SetWindowPos(ImVec2(ImGui::GetIO().MousePos.x - drag_offset.x, ImGui::GetIO().MousePos.y - drag_offset.y));
    const int NSEG = 24; const float seg_h = HDR_H / (float)NSEG;
    for (int i = 0; i < NSEG; i++) {
        float f = (float)i / (float)(NSEG - 1);
        ImU32 c = LerpCol(COL_HDR_TOP, COL_HDR_BOT, f);
        float y0 = p.y + seg_h * (float)i; float y1 = p.y + seg_h * (float)(i + 1) + 0.5f;
        float rnd = (i == 0) ? style.WindowRounding : 0.0f;
        ImDrawFlags fl = (i == 0) ? ImDrawFlags_RoundCornersTop : 0;
        dl->AddRectFilled(ImVec2(p.x, y0), ImVec2(p.x + sz.x, y1), c, rnd, fl);
    }
    dl->AddRect(p, ImVec2(p.x + sz.x, p.y + HDR_H), IM_COL32(90, 120, 190, 140), style.WindowRounding, ImDrawFlags_RoundCornersTop, 1.0f);
    DrawSparks(ImVec2(p.x, p.y), ImVec2(sz.x, HDR_H), 14);
    ImVec2 tsz = font->CalcTextSizeA(TAB_FONT_SIZE, 100000.0f, 0.0f, MENU_TITLE);
    dl->AddText(font, TAB_FONT_SIZE, ImVec2(p.x + (sz.x - tsz.x) * 0.5f, p.y + (HDR_H - tsz.y) * 0.5f), COL_TEXT_WHITE, MENU_TITLE);
    ImGui::SetCursorPos(ImVec2(sz.x - 42, 9)); if (ImGui::InvisibleButton("##close", ImVec2(34, 28))) show_exit_confirm = true;
    ImVec2 cm = ImGui::GetItemRectMin(); ImVec2 cx = ImGui::GetItemRectMax(); ImVec2 cc((cm.x + cx.x) * 0.5f, (cm.y + cx.y) * 0.5f); float xr = 7.0f;
    dl->AddLine(ImVec2(cc.x - xr, cc.y - xr), ImVec2(cc.x + xr, cc.y + xr), COL_TEXT_WHITE, 2.4f);
    dl->AddLine(ImVec2(cc.x + xr, cc.y - xr), ImVec2(cc.x - xr, cc.y + xr), COL_TEXT_WHITE, 2.4f);
    ImGui::SetCursorPos(ImVec2(sz.x - 42 - 34, 9)); if (ImGui::InvisibleButton("##minimize", ImVec2(34, 28))) menu_open = false;
    ImVec2 mm = ImGui::GetItemRectMin(); ImVec2 mx = ImGui::GetItemRectMax(); ImVec2 mc((mm.x + mx.x) * 0.5f, (mm.y + mx.y) * 0.5f);
    dl->AddLine(ImVec2(mc.x - 7.0f, mc.y), ImVec2(mc.x + 7.0f, mc.y), COL_TEXT_WHITE, 2.4f);
    const float body_y = HDR_H + 10.0f; const float body_h = sz.y - body_y - 8.0f;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.015f, 0.02f, 0.038f, 1.00f));
    ImGui::SetCursorPos(ImVec2(8, body_y)); ImGui::BeginChild("LeftTabs", ImVec2(150, body_h), true);
    {
        DrawSparks(ImGui::GetWindowPos(), ImGui::GetWindowSize(), 22); float child_width = ImGui::GetWindowWidth();
        auto TabButton = [&font, child_width](const char* label, int id, int& current) {
            ImGui::PushID(id); ImVec2 size(130, 44);
            ImGui::SetCursorPosX((child_width - size.x) * 0.5f);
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
        TabButton("ESP", 0, current_tab); TabButton("Aim", 1, current_tab);
        TabButton("Function", 2, current_tab); TabButton("Item", 3, current_tab);
    } ImGui::EndChild(); ImGui::PopStyleColor();
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.045f, 0.055f, 0.095f, 1.00f));
    ImGui::SetCursorPos(ImVec2(166, body_y)); ImGui::BeginChild("RightContent", ImVec2(sz.x - 174.0f, body_h), true);
    {
        if (g_need_restore_scroll) { ImGui::SetScrollY(g_saved_scroll_y); g_need_restore_scroll = false; }
        else g_saved_scroll_y = ImGui::GetScrollY();
        DrawSparks(ImGui::GetWindowPos(), ImGui::GetWindowSize(), 48); ImGui::Indent(12); ImGui::Dummy(ImVec2(0, 4));
        if (current_tab == 0) {
            CustomCheckbox("ESP Enabled", &esp_enabled); ImGui::Dummy(ImVec2(0, 4));
            CustomCheckbox("Calibrate (W2S debug)", &g_w2s_dbg);
            CustomCheckbox("Debug HUD", &g_dbg_hud);
            CustomCheckbox("Anchor = Player (bo screenPos)", &g_anchor_player);
            ImGui::PushItemWidth(210.0f);
            ImGui::SliderFloat("##kscale", &g_k_manual, 0.0f, 6.0f, "K manual = %.3f");
            if (ImGui::IsItemDeactivatedAfterEdit()) g_w2s_logged = false;
            ImGui::SliderFloat("##offx", &g_off_x, -1000.0f, 1000.0f, "Offset X = %.0f");
            ImGui::SliderFloat("##offy", &g_off_y, -1000.0f, 1000.0f, "Offset Y = %.0f");
            ImGui::PopItemWidth();
            if (ImGui::Button("Auto  (K=0, off=0)")) { g_k_manual = 0.0f; g_off_x = 0.0f; g_off_y = 0.0f; g_w2s_logged = false; }
            ImGui::SameLine();
            if (ImGui::Button("Rescan fields")) { g_w2s_rescan = true; g_cand_dump_left = 400; g_w2s_logged = false; }
            ImGui::Dummy(ImVec2(0, 4)); ImGui::Separator();
            ImGui::TextColored(ImVec4(0.42f, 0.60f, 1.0f, 1.0f), "ESP Settings");
            CustomCheckbox("Line", &esp_settings[0]); ImGui::SameLine(180); CustomCheckbox("Box", &esp_settings[1]);
            CustomCheckbox("Mobs", &esp_enemy_count); ImGui::SameLine(180); CustomCheckbox("HP Bar", &esp_settings[3]);
            CustomCheckbox("HP Text", &esp_settings[4]); ImGui::SameLine(180); CustomCheckbox("Names", &esp_settings[5]);
            CustomCheckbox("Distance", &esp_settings[6]); ImGui::SameLine(180); CustomCheckbox("Boss Ind", &esp_settings[7]);
            ImGui::Dummy(ImVec2(0, 4)); const char* line_pos_items[] = { "Top", "Center", "Bottom" };
            CustomComboBox("##LinePos", &esp_line_origin, line_pos_items, 3, 160.0f);
            ImGui::SameLine(); ImGui::AlignTextToFramePadding(); ImGui::Text("Line Position");
            ImGui::Dummy(ImVec2(0, 8)); ImGui::Separator();
            ImGui::TextColored(ImVec4(0.42f, 0.60f, 1.0f, 1.0f), "Enemies");
            CustomCheckbox("Enemies", &esp_enemies);
            ImGui::Dummy(ImVec2(0, 8)); ImGui::Separator();
            ImGui::TextColored(ImVec4(0.42f, 0.60f, 1.0f, 1.0f), "NPC");
            for (int i = 0; i < npc_count; i++) CustomCheckbox(npc_names[i], &npc_toggles[i]);
            ImGui::Dummy(ImVec2(0, 8)); ImGui::Separator();
            ImGui::TextColored(ImVec4(0.42f, 0.60f, 1.0f, 1.0f), "Bosses");
            CustomCheckbox("Boss ESP", &esp_boss);
            ImGui::Dummy(ImVec2(0, 8)); ImGui::Separator();
            ImGui::TextColored(ImVec4(0.42f, 0.60f, 1.0f, 1.0f), "Items");
            for (int i = 0; i < item_count; i++) CustomCheckbox(item_names[i], &item_toggles[i]);
        } else if (current_tab == 1) { static bool aim_enabled = false; CustomCheckbox("Aim Enabled", &aim_enabled); }
        else if (current_tab == 2) { ImGui::Text("Function Settings - Coming soon"); }
        else if (current_tab == 3) { ImGui::Text("Item Settings - Coming soon"); }
        ImGui::Unindent(12);
    } ImGui::EndChild(); ImGui::PopStyleColor(); ImGui::End();

    if (show_exit_confirm) { ImGui::OpenPopup("Close Confirmation"); show_exit_confirm = false; }
    ImVec2 viewport_center = ImVec2(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f);
    ImGui::SetNextWindowPos(viewport_center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(300, 150));
    if (ImGui::BeginPopupModal("Close Confirmation", NULL, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize)) {
        float win_w = ImGui::GetWindowWidth(); const char* text = "Close Menu?"; float tw = ImGui::CalcTextSize(text).x;
        ImGui::Dummy(ImVec2(0, 20)); ImGui::SetCursorPosX((win_w - tw) * 0.5f);
        ImGui::TextColored(ImVec4(1,1,1,1), "%s", text); ImGui::Dummy(ImVec2(0, 25));
        float bw = 90.0f; float spacing = 20.0f;
        float start_x = (win_w - (bw * 2 + spacing)) * 0.5f; ImGui::SetCursorPosX(start_x);
        auto CenterButton = [](const char* label, ImVec2 size) {
            ImVec2 pos = ImGui::GetCursorScreenPos();
            bool pressed = ImGui::InvisibleButton(label, size); bool hovered = ImGui::IsItemHovered();
            ImU32 bg = ImGui::GetColorU32(hovered ? ImGuiCol_ButtonHovered : ImGuiCol_Button);
            if (pressed) bg = ImGui::GetColorU32(ImGuiCol_ButtonActive);
            ImGui::GetWindowDrawList()->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), bg, 4.0f);
            ImVec2 textSize = ImGui::CalcTextSize(label);
            ImVec2 textPos = ImVec2(pos.x + (size.x - textSize.x) * 0.5f, pos.y + (size.y - textSize.y) * 0.5f - 1.0f);
            ImGui::GetWindowDrawList()->AddText(textPos, IM_COL32(255, 255, 255, 255), label);
            return pressed;
        };
        if (CenterButton("Yes", ImVec2(bw, 35))) { menu_open = false; show_ball = false; ImGui::CloseCurrentPopup(); }
        ImGui::SameLine(0, spacing); if (CenterButton("No", ImVec2(bw, 35))) { ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
}

static EGLBoolean hook_eglSwapBuffers(EGLDisplay dpy, EGLSurface surf) {
    if (menu_disabled) return orig_eglSwapBuffers(dpy, surf);
    if (!orig_eglSwapBuffers) return EGL_FALSE;
    if (eglGetCurrentContext() != EGL_NO_CONTEXT && surf != EGL_NO_SURFACE) {
        if (!imgui_ready) init_imgui();
        if (imgui_ready) {
            EGLint width = 0, height = 0;
            eglQuerySurface(dpy, surf, EGL_WIDTH,  &width); eglQuerySurface(dpy, surf, EGL_HEIGHT, &height);
            if (width > 0 && height > 0) {
                ImGuiIO& io = ImGui::GetIO(); io.DisplaySize = ImVec2((float)width, (float)height);
                io.DisplayFramebufferScale = ImVec2(1.0f, 1.0f);
                auto current_time = std::chrono::high_resolution_clock::now();
                io.DeltaTime = std::chrono::duration<float>(current_time - last_frame_time).count();
                last_frame_time = current_time;
                if (io.DeltaTime <= 0.0f || io.DeltaTime > 0.1f) io.DeltaTime = 1.0f / 60.0f;
                GLint last_program; glGetIntegerv(GL_CURRENT_PROGRAM, &last_program);
                GLint last_texture; glGetIntegerv(GL_TEXTURE_BINDING_2D, &last_texture);
                GLint last_array_buffer; glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &last_array_buffer);
                GLint last_viewport[4]; glGetIntegerv(GL_VIEWPORT, last_viewport);
                glViewport(0, 0, width, height);
                ImGui_ImplOpenGL3_NewFrame(); ImGui::NewFrame();
                RunESP();
                if (menu_open) DrawMenu();
                else if (show_ball) DrawBall((float)width, (float)height);
                ImGui::Render(); ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
                glUseProgram(last_program); glBindTexture(GL_TEXTURE_2D, last_texture);
                glBindBuffer(GL_ARRAY_BUFFER, last_array_buffer);
                glViewport(last_viewport[0], last_viewport[1], last_viewport[2], last_viewport[3]);
            }
        }
    }
    return orig_eglSwapBuffers(dpy, surf);
}

static void* hook_worker(void*) {
    int init_res = shadowhook_init(SHADOWHOOK_MODE_UNIQUE, false);
    if (init_res != 0) { LOGE("Loi ShadowHook: %d", init_res); return nullptr; }
    for (int i = 0; i < 300; i++) {
        if (shadowhook_hook_sym_name("libEGL.so", "eglSwapBuffers", (void*)hook_eglSwapBuffers, (void**)&orig_eglSwapBuffers)) {
            is_hooked = true; LOGI("=== DA HOOK eglSwapBuffers ===");
            return nullptr;
        }
        usleep(100 * 1000);
    }
    LOGE("Khong hook duoc eglSwapBuffers"); return nullptr;
}

extern "C" jint JNI_OnLoad(JavaVM* vm, void* reserved) {
    strncpy(g_crash_path, "/sdcard/Android/data/com.and.games505.TerrariaPaid/files/crash.txt", sizeof(g_crash_path) - 1);
    signal(SIGSEGV, native_crash_handler);
    signal(SIGABRT, native_crash_handler);
    signal(SIGFPE, native_crash_handler);

    shadowhook_init(SHADOWHOOK_MODE_UNIQUE, false);
    pthread_t t;
    if (pthread_create(&t, nullptr, hook_worker, nullptr) == 0) pthread_detach(t);
    LOGI("=== native-lib v3.4 w2s-screenpos-k (2026-12-16) ===");
    return JNI_VERSION_1_6;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_unity3d_player_UnityPlayerActivity_nativeOnTouch(JNIEnv*, jobject, jint action, jfloat x, jfloat y) {
    if (menu_disabled || !imgui_ready) return JNI_FALSE;
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(x, y);
    if (action == 0) io.AddMouseButtonEvent(0, true);
    else if (action == 1 || action == 3) io.AddMouseButtonEvent(0, false);
    return (io.WantCaptureMouse) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL Java_com_andreo_terraria_MainActivity_startHook(JNIEnv*, jobject) {}
extern "C" JNIEXPORT jboolean JNICALL Java_com_andreo_terraria_MainActivity_nativeOnTouch(JNIEnv*, jobject, jint action, jfloat x, jfloat y) {
    if (menu_disabled || !imgui_ready) return JNI_FALSE;
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(x, y);
    if (action == 0) io.AddMouseButtonEvent(0, true);
    else if (action == 1 || action == 3) io.AddMouseButtonEvent(0, false);
    return (io.WantCaptureMouse) ? JNI_TRUE : JNI_FALSE;
}
extern "C" JNIEXPORT void JNICALL Java_com_andreo_terraria_MainActivity_initNativeCrashHandler(JNIEnv*, jobject, jstring path) {}
extern "C" JNIEXPORT void JNICALL Java_com_andreo_terraria_MainActivity_loadFontFromAssets(JNIEnv*, jobject, jbyteArray fontData) {}
extern "C" JNIEXPORT void JNICALL Java_com_andreo_terraria_MainActivity_loadIconFromAssets(JNIEnv*, jobject, jint w, jint h, jintArray pixels) {}
extern "C" JNIEXPORT void JNICALL Java_com_andreo_terraria_MainActivity_resetImgui(JNIEnv*, jobject) {
    if (ImGui::GetCurrentContext() != nullptr && g_backend_ready) ImGui_ImplOpenGL3_Shutdown();
    g_backend_ready = false; imgui_ready = false; g_need_restore_scroll = true;
}
extern "C" JNIEXPORT void JNICALL Java_com_andreo_terraria_MainActivity_pauseImgui(JNIEnv*, jobject) {
    g_need_restore_scroll = true;
}
