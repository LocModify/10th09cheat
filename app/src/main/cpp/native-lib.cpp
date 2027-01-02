#include <jni.h>
#include <time.h>
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#include "icon_data.h"
#include <android/log.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <dlfcn.h>
#include <sys/mman.h>
#include <pthread.h>
#include <signal.h>
#include <unistd.h>
#include <fcntl.h>
#include <cstring>
#include <cctype>
#include <cstdio>
#include <chrono>
#include <cmath>
#include <vector>
#include <cstdint>
#include <cstdlib>
#include <ctime>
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
static float g_menu_rect[4] = {0, 0, 0, 0};   // x0 y0 x1 y1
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
static bool esp_settings[8] = {false, false, false, false, false, false, false, false};

// ==================== AIMBOT v3.45 ====================
// Ngun ly: hook Main.get_MouseWorld + get_MouseWorld2 — moi vu khi trong game
// (cung/sung/phi tieu/boomerang/giao/roi/kiem...) doc MouseWorld de xac dinh
// huong ngam. Khi Aimbot bat va co dich trong tam 120 tiles, ham hook tra ve
// toa do world cua dich gan nhat => moi vu khi ngam chinh xac vao dich.
// struct 2 float = HFA tren arm64 (tra ve qua s0/s1) — trung ABI Vector2 cua game.
struct AimVec2 { float x; float y; };
typedef AimVec2 (*AimMwFn)();

static volatile uint64_t g_aim_pos_atomic = 0;    // toa do world target (2 float) — render ghi, game doc
static volatile int32_t  g_aim_valid_atomic = 0;  // 1 = co target hop le
// v3.56: du doan huong di chuyen tu dong — GOP CHUNG VAO Aimbot (khong UI).
// Ban kinh ngam la hang so noi bo. Thong so ten de tinh lead:
static float g_aim_range_px = 2800.0f;            // ban kinh ngam (px, 1920 = 32 tiles)
static float g_aim_pred_scr_x = 0.0f, g_aim_pred_scr_y = 0.0f;  // reticle: diem du doan cua dich
static float g_aim_mouse_scr_x = 0.0f, g_aim_mouse_scr_y = 0.0f;  // v3.59: diem ngam ballistic cho chuot
static void* g_f_vel = nullptr;                   // NPC.velocity (Vector2)
static void* g_f_helditem = nullptr;              // v3.59: Player.HeldItem
static void* g_f_shootspd = nullptr;              // v3.59: Item.shootSpeed
static const float AIM_PROJ_SPEED_PXS = 390.0f;   // ten bay ~6.5 px/tick (~390px/s)
static const float AIM_PROJ_GRAV     = 0.05f;     // v3.59: trong luc ten aiStyle 1 (apex ~s^2/2g ~ 27 tiles)

// v3.57: tra vu khi vao inventory — Item.netDefaults(int) (ban mobile KHONG
// co SetDefaults(int) 1 tham so; netDefaults la ham chuan 1 tham so)
static void* g_item_class = nullptr;             // Terraria.Item
static void* g_m_item_netdefaults = nullptr;     // Item.netDefaults(int)
static void* g_m_item_setdefs2 = nullptr;        // Item.SetDefaults(int, ItemVariant) — du phong
static void* g_player_inventory_field = nullptr; // Player.inventory
static void* g_item_stack_field = nullptr;       // Item.stack
static void* g_item_arr_class = nullptr;         // Item[]
static AimMwFn g_aim_orig_mw  = nullptr;          // trampoline get_MouseWorld
static AimMwFn g_aim_orig_mw2 = nullptr;          // trampoline get_MouseWorld2
static bool    g_aim_hook_done = false;

// marker (chi render thread dung)
static bool g_aim_enabled = false;   // Aimbot
static bool g_attack_enabled = false; // tu danh quai trong pham vi
static bool g_homing_enabled = false; // dan tu duoi dich
static bool g_fastatk_enabled = false, g_nokb_enabled = false, g_jump_enabled = false, g_dash_enabled = false;
static bool g_steal_enabled = false, g_pierce_enabled = false, g_split_enabled = false;
static float g_atk_speed = 2.0f;
static bool g_ignore_enabled = false; // quai khong de y
static bool g_keep_enabled = false;   // do tieu hao khong bi tru
static volatile int g_item_action = 0, g_item_arg = 0;   // viec cho tick game lam
static int g_give_stack = 1;
static bool g_crit_enabled = false;   // 100% chi mang
static char g_wname[7000][48];        // ten moi vat pham (tao 1 lan tu game)
static int g_wid[7000];
static int g_fav[12] = {0};           // vat pham yeu thich
static bool g_fav_delete = false;     // dang o che do xoa yeu thich
static bool g_nofall_enabled = false, g_freefly_enabled = false;
static float g_fly_speed = 10.0f;     // px moi tick
static float g_fly_vx = 0.0f, g_fly_vy = 0.0f;   // van toc bay co quan tinh
static bool g_aura_enabled = true;    // hao quang khi bay
static bool g_sleep_enabled = false;  // tua nhanh thoi gian khi ngu
static int g_sleep_rate = 30;         // goc cua game khi ngu la 5
static bool g_freeze_time = false, g_nospawn_enabled = false;
static bool g_stop_corrupt = false, g_stop_crimson = false, g_stop_hallow = false;
static bool g_grow_enabled = false;
static int g_grow_rate = 5;
static volatile int g_world_action = 0;   // nut bam trong tab World, tick game xu ly
// ----- Build -----
static volatile bool g_build_preview = false;
static volatile int g_build_x = 0, g_build_y = 0;    // o goc tren trai
static volatile int g_build_cmd = 0;                  // 1 bat xem truoc, 2 xay, 3 hoan tac
static volatile int g_build_left = 0;                 // so o con dang xay
static volatile bool g_build_can_undo = false;
static volatile int g_build_blocked = 0, g_build_missing = 0;
static bool g_no_drops = false;
static int g_build_mode = 0;          // 0 nha NPC, 1 dau truong
static int g_arena_len = 150, g_arena_gap = 10, g_arena_floors = 3, g_arena_item = 94;   // 94 = Wood Platform
static char g_pquery[48] = "";
static bool g_kb_plat = false, g_kb_find = false;
static bool g_wplat[7000];
// o can ve anh vat pham (toa do man hinh): luong ve ghi, luong game doc
struct IconSlot { int32_t id; float x, y, size; };
static IconSlot g_icon_next[32], g_icon_slots[32];
static int g_icon_next_n = 0;
static volatile int g_icon_slot_n = 0;
static volatile float g_disp_w = 0.0f, g_disp_h = 0.0f;
static void (*g_orig_cursor)(void*) = nullptr;
static void hook_DrawCursor(void* method);
static float g_build_panel[4] = {0, 0, 0, 0};         // khung bang Build
static float g_build_box[4] = {0, 0, 0, 0};           // khung nha tren man hinh (de keo)
static volatile float g_fx_x = 0.0f, g_fx_y = 0.0f;   // tam nhan vat (toa do the gioi)
static volatile int g_fx_frames = 0;  // > 0: dang bay, ve hao quang
static bool g_vanity_enabled = false; // o trang tri cung cho chi so
static volatile bool g_sell_req = false;
static volatile int g_wcount = 0;
static volatile bool g_want_names = false;
static char g_query[48] = "";         // o tim vu khi
static int g_query_id = 0;            // != 0: da chon 1 mon trong de xuat
static volatile bool g_kb_open = false, g_kb_close = false;
static int g_split_count = 3;
static bool g_local_using = false;    // dang o trong ItemCheck cua nguoi choi
static int g_attack_range = 25;       // o gach
static bool AimOn() { return g_aim_enabled || g_attack_enabled; }
static bool g_dodge_enabled = false; // tu ne chieu
static bool g_heal_enabled = false;  // hoi mau nhanh
static bool g_god_enabled = false;   // bat tu
static bool g_mana_enabled = false;  // vo han mana
static bool g_def_enabled = false;   // phong thu toi da
static bool g_onehit_enabled = false, g_fly_enabled = false, g_speed_enabled = false, g_noclip_enabled = false;
static bool g_craft_enabled = false, g_minion_enabled = false, g_nocd_enabled = false, g_mine_enabled = false;
static float g_speed_mult = 2.0f;
static bool g_buff_enabled = false, g_invis_enabled = false, g_gravi_enabled = false;
static bool g_calm_enabled = false, g_battle_enabled = false, g_luck_enabled = false;
static bool g_range_enabled = false;
static const bool g_respawn_enabled = true;   // chuc nang an, luon bat
static bool g_tp_enabled = false;
static volatile bool g_tp_pending = false;
static bool g_area_enabled = false;   // dao dien rong
static int g_area_size = 4;
static bool g_light_enabled = false, g_reveal_enabled = false, g_freeze_enabled = false;
static bool g_vein_enabled = false, g_fish_enabled = false;
static bool g_aim_wall = false;      // ban ca dich sau tuong
static bool g_aim_draw = false;      // ve khung do + duong ngam
static float g_aim_scr_x = 0.0f, g_aim_scr_y = 0.0f;     // screen pos target
static float g_aim_scr_w = 0.0f, g_aim_scr_h = 0.0f;     // kich thuoc box target
static float g_aim_pscr_x = 0.0f, g_aim_pscr_y = 0.0f;   // screen pos player
static bool g_aim_scr_valid = false;

static inline AimVec2 AimTargetGet() {
    AimVec2 v; v.x = 0.0f; v.y = 0.0f;
    if (!__atomic_load_n(&g_aim_valid_atomic, __ATOMIC_RELAXED)) return v;
    uint64_t p = __atomic_load_n(&g_aim_pos_atomic, __ATOMIC_RELAXED);
    uint32_t lo = (uint32_t)(p & 0xffffffffULL), hi = (uint32_t)(p >> 32);
    memcpy(&v.x, &lo, 4); memcpy(&v.y, &hi, 4);
    return v;
}

static AimVec2 hook_MouseWorld() {
    if (__atomic_load_n(&g_aim_valid_atomic, __ATOMIC_RELAXED)) return AimTargetGet();
    if (g_aim_orig_mw) return g_aim_orig_mw();
    AimVec2 v; v.x = 0.0f; v.y = 0.0f; return v;
}

static AimVec2 hook_MouseWorld2() {
    if (__atomic_load_n(&g_aim_valid_atomic, __ATOMIC_RELAXED)) return AimTargetGet();
    if (g_aim_orig_mw2) return g_aim_orig_mw2();
    AimVec2 v; v.x = 0.0f; v.y = 0.0f; return v;
}

// v3.46: ghi mouse qua Player.Update — dich vu khi giua input (ngon tay) va nguoi tieu thu (ItemCheck)
static void  (*g_aim_orig_pupd)(void*, int32_t) = nullptr;   // Player.Update(int i)
static bool   g_aim_pupd_hooked = false;
static void*  g_main_mousex_field = nullptr;     // Main.mouseX (static int)
static void*  g_main_mousey_field = nullptr;     // Main.mouseY (static int)
static void*  g_main_mouseleft_field = nullptr;  // Main.mouseLeft (static bool)
// He so affine MouseWorld = A + B*mouse — tu calibrate bang 2 mau do, khong can
// biet cong thuc zoom cua game (PC/Mobile co the khac nhau)
static volatile int32_t  g_aim_aff_ok = 0;
static volatile uint64_t g_aim_aff_a = 0;
static volatile uint64_t g_aim_aff_b = 0;
static uint32_t g_aim_calib_timer = 0;

static inline uint64_t AimPack(AimVec2 v) {
    uint32_t lo, hi; memcpy(&lo, &v.x, 4); memcpy(&hi, &v.y, 4);
    return ((uint64_t)hi << 32) | (uint64_t)lo;
}
static inline AimVec2 AimUnpack(uint64_t p) {
    AimVec2 v;
    uint32_t lo = (uint32_t)(p & 0xffffffffULL), hi = (uint32_t)(p >> 32);
    memcpy(&v.x, &lo, 4); memcpy(&v.y, &hi, 4);
    return v;
}

// v3.47: mouse coords bac 2 (screen coords tu AimScan — cong thuc ESP dang khop man hinh)
static volatile uint64_t g_aim_mouse_atomic = 0;
static volatile int32_t  g_aim_mouse_valid_atomic = 0;

// v3.47: shadowhook API load bang dlsym (func_addr = hook theo dia chi tho, bat
// buoc cho ham il2cpp khong export; sym_addr chi hook duoc symbol co ten)
typedef void* (*AimHookApi)(void*, void*, void**);
static AimHookApi sh_func_addr_api = nullptr;
static AimHookApi sh_sym_addr_api  = nullptr;
static int  (*sh_get_errno)(void)  = nullptr;
static int* sh_errno_var           = nullptr;

// ---- v3.47: PLAN C — hook inline arm64 tu viet (chi khi shadowhook that bai) ----
static void*  g_aim_trampoline_page = nullptr;
static size_t g_aim_trampoline_used = 0;

static bool AimInsIsPcRel(uint32_t ins) {
    if ((ins & 0x7C000000) == 0x14000000) return true;   // B / BL
    if ((ins & 0x9F000000) == 0x90000000) return true;   // ADRP
    if ((ins & 0x9F000000) == 0x10000000) return true;   // ADR
    if ((ins & 0x7E000000) == 0x34000000) return true;   // CBZ / CBNZ
    if ((ins & 0x7E000000) == 0x36000000) return true;   // TBZ / TBNZ
    if ((ins & 0x3B000000) == 0x18000000) return true;   // LDR/PRFM literal
    return false;
}

static void* AimMakeTrampoline(void* target, const uint32_t* src) {
    if (!g_aim_trampoline_page) {
        void* p = mmap(nullptr, 4096, PROT_READ | PROT_WRITE | PROT_EXEC,
                       MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (p == MAP_FAILED) return nullptr;
        g_aim_trampoline_page = p;
    }
    if (g_aim_trampoline_used + 32 > 4096) return nullptr;
    uint8_t* base = (uint8_t*)g_aim_trampoline_page + g_aim_trampoline_used;
    uint32_t* dst = (uint32_t*)base;
    for (int k = 0; k < 4; k++) dst[k] = src[k];      // 4 lenh goc (khong PC-relative)
    uint32_t* tail = dst + 4;
    tail[0] = 0x58000051;                             // LDR X17, [PC, #8]
    tail[1] = 0xD61F0220;                             // BR X17
    *(void**)(tail + 2) = (void*)((uintptr_t)target + 16);   // quay ve lenh thu 5
    __builtin___clear_cache((char*)base, (char*)base + 32);
    g_aim_trampoline_used += 32;
    return (void*)base;
}

static bool AimManualHook(void* target, void* repl, void** orig_out) {
#if defined(__aarch64__)
    if (!target || ((uintptr_t)target & 0x3) != 0) return false;
    const uint32_t* src = (const uint32_t*)target;
    for (int k = 0; k < 4; k++) if (AimInsIsPcRel(src[k])) return false;   // prologue phuc tap — bo
    void* tramp = AimMakeTrampoline(target, src);
    if (!tramp) return false;
    uintptr_t page = (uintptr_t)target & ~0xFFFULL;
    if (mprotect((void*)page, 0x2000, PROT_READ | PROT_WRITE | PROT_EXEC) != 0 &&
        mprotect((void*)page, 0x1000, PROT_READ | PROT_WRITE | PROT_EXEC) != 0) return false;
    volatile uint32_t* t = (volatile uint32_t*)target;
    *(volatile void**)(t + 2) = repl;                 // ghi .quad truoc (chua "song")
    t[0] = 0x58000051;                                // LDR X17, [PC, #8]
    __builtin___clear_cache((char*)target, (char*)target + 16);
    t[1] = 0xD61F0220;                                // BR X17 -> hook chay
    __builtin___clear_cache((char*)target, (char*)target + 16);
    if (orig_out) *orig_out = tramp;
    return true;
#else
    (void)target; (void)repl; (void)orig_out;
    return false;
#endif
}

static float ESP_BOX_SCALE_W = 2.0f;
static float ESP_BOX_SCALE_H = 1.75f;

static bool item_toggles[7] = {false};
static const char* item_names[] = {
    "Life Crystal", "Life Fruit", "Chest", "Enchanted Sword", "Extractinator", "Plantera's Bulb", "Huge Dragon Egg"};
static const int item_count = sizeof(item_names) / sizeof(item_names[0]);

static int esp_line_origin = 0;
static float g_saved_scroll_y = 0.0f;
static float s_tab_scroll[16] = {0.0f};   // moi tab 1 o (id lon nhat: World = 12)
float g_dbg_scroll_y = -1.0f; // v3.34: debug scroll cho harness test
float g_dbg_scroll_max = -1.0f;
int g_dbg_swipe_dump = 0;     // v3.34: bat log chi tiet swipe cho harness
// v3.34: trang thai vuot-de-cuon (file-scope de harness build gian static van on dinh)
static bool s_swipe = false; static float s_swipe_y0 = 0.0f, s_swipe_last = 0.0f, s_swipe_was_down = 0.0f;
static float s_scroll_target = 0.0f;   // v3.39: vi tri cuon muc tieu (low-pass cho muot)
static int   s_scroll_tab = 0;
static bool  s_menu_was_open = false;
static bool g_need_restore_scroll = false;

// v3.44 FIX: bỏ town Mechanic (netID 124) — chỉ giữ Bound Mechanic (netID 123).
// Match theo netID bên dưới để không lẫn town/bound.
static const char* npc_names[] = {
    "Golfer", "Bound Wizard", "Tortured Soul", "Skeleton Merchant",
    "Tavernkeep", "Bound Goblin",
    "Bound Mechanic", "Webbed Stylist", "Sleeping Angler",
    "Unconscious Man", "Old Shaking Chest", "Clumsy Balloon Slime",
    "Mystic Frog"
};
static const int npc_count = sizeof(npc_names) / sizeof(npc_names[0]);
static bool npc_toggles[14] = {false};
// netID tương ứng cho từng toggle — dùng match chính xác (Lang.npcName bound có thể
// là "Bound Mechanic" hoặc "Mechanic" tuỳ ngôn ngữ, netID check loại ambiguity)
static const int32_t npc_toggle_ids[] = {
    588, 106, 534, 453,   // Golfer, Bound Wizard, Tortured Soul, Skeleton Merchant
    550, 105,             // Tavernkeep, Bound Goblin
    123, 354, 376,        // Bound Mechanic, Webbed Stylist, Sleeping Angler
    579, 685, 686, 687    // Unconscious Man, Old Shaking Chest, Clumsy Balloon Slime, Mystic Frog
};

static const ImU32 COL_TEXT_WHITE = IM_COL32(255, 255, 255, 255);
// v3.36 UI: TRONG SUOT THAT SU — giam toan bo cac lop chong (bong do 105 +
// vo 72/92 + panel 150 cong don thanh ~70% do qua toi). Gio: bong 42, vo 44/58,
// panel kinh toi nhe 88 — game hien ro phia sau giong demo.
static const ImU32 UI_GLASS_TOP   = IM_COL32(22, 26, 40, 30);
static const ImU32 UI_GLASS_BOT   = IM_COL32(10, 12, 22, 40);
static const ImU32 UI_ACCENT      = IM_COL32(154, 163, 184, 255);   // Steel #9aa3b8
static const ImU32 UI_ACCENT_CYAN = IM_COL32(25, 195, 255, 255);    // #19c3ff (orb demo)
static const ImU32 UI_ACCENT_PINK = IM_COL32(255, 79, 154, 255);    // #ff4f9a (orb demo)
static const ImU32 UI_TRACK_ON    = IM_COL32(214, 226, 248, 255);   // switch ON: trang-xanh sang nhu demo
static const ImU32 UI_TEXT        = IM_COL32(255, 255, 255, 255);  // v3.37: trang TINH — chu sang hon, ro hon
static const ImU32 UI_TEXT_MUTED  = IM_COL32(255, 255, 255, 240);  // v3.37: 150 -> 205
static const ImU32 UI_TEXT_DIM    = IM_COL32(255, 255, 255, 215);  // v3.37: 100 -> 150
static const ImU32 UI_BORDER      = IM_COL32(255, 255, 255, 46);
static const ImU32 UI_PANEL_BG    = IM_COL32(14, 17, 28, 64);    // v3.36: kinh toi rat nhe — game hien ro xuyen qua
static const ImU32 UI_PANEL_BD    = IM_COL32(255, 255, 255, 32);
// v3.35: mau kinh long DUY NHAT cho tat ca nut summon (bo 4 mau phan nhom)
static const ImU32 UI_SUMMON_BTN  = IM_COL32(150, 162, 185, 255);

static const ImU32 COL_LINE        = IM_COL32(255, 255, 255, 110);
static const ImU32 COL_LINE_NPC    = IM_COL32(80, 220, 255, 170);   // cyan — NPC/bound
static const ImU32 COL_LINE_BOSS   = IM_COL32(255, 60, 60, 190);    // đỏ — boss
static const ImU32 COL_DIST        = IM_COL32(255, 255, 255, 255);
static const ImU32 COL_HP_TEXT     = IM_COL32(90, 255, 130, 255);
static const ImU32 COL_ENEMY_COUNT = IM_COL32(255, 25, 25, 255);

static ImU32 LerpCol(ImU32 a, ImU32 b, float f) {
    int ar = a & 0xFF, ag = (a >> 8) & 0xFF, ab = (a >> 16) & 0xFF, aa = (a >> 24) & 0xFF;
    int br = b & 0xFF, bg = (b >> 8) & 0xFF, bb = (b >> 16) & 0xFF, ba = (b >> 24) & 0xFF;
    return IM_COL32(ar + (int)((br - ar) * f), ag + (int)((bg - ag) * f),
                    ab + (int)((bb - ab) * f), aa + (int)((ba - aa) * f));
}

struct EspTarget {
    float cx, cy; float w, h; float hp, maxhp; float dist_tiles; char name[64]; bool is_boss; ImU32 color; bool is_town;
    bool is_npc;
    int32_t net_id; bool skip;
};

static std::vector<EspTarget> g_esp_targets;

// v3.33 UI: font dam that (Roboto-Bold tren Android / LiberationSans-Bold o may test)
static ImFont* g_font_bold = nullptr;
static std::vector<unsigned char> g_font_bold_data;

// v3.37: bong chu mem — chu trang noi ro tren moi nen sang khi menu trong suot
static void AddTextShadowed(ImDrawList* dl, ImFont* font, float fs, ImVec2 pos, ImU32 col, const char* txt) {
    dl->AddText(font, fs, ImVec2(pos.x + 1.2f, pos.y + 1.2f), IM_COL32(0, 0, 0, 150), txt);
    dl->AddText(font, fs, pos, col, txt);
}

static void AddTextCrisp(ImDrawList* dl, ImFont* font, float fs, ImVec2 pos, ImU32 col, const char* txt, bool extra_bold = false) {
    if (!dl || !font || !txt || !txt[0]) return;
    const ImU32 out = IM_COL32(0, 0, 0, 225);
    const ImU32 shd = IM_COL32(0, 0, 0, 185);
    dl->AddText(font, fs, ImVec2(pos.x + 1.4f, pos.y + 1.6f), shd, txt);
    dl->AddText(font, fs, ImVec2(pos.x - 1.0f, pos.y), out, txt);
    dl->AddText(font, fs, ImVec2(pos.x + 1.0f, pos.y), out, txt);
    dl->AddText(font, fs, ImVec2(pos.x, pos.y - 1.0f), out, txt);
    dl->AddText(font, fs, ImVec2(pos.x, pos.y + 1.0f), out, txt);
    dl->AddText(font, fs, pos, col, txt);
    if (extra_bold || !g_font_bold) {
        dl->AddText(font, fs, ImVec2(pos.x + 0.8f, pos.y), col, txt);
    }
}

static void DrawCenterText(ImDrawList* dl, ImVec2 boxMin, ImVec2 boxSize, float fontSize, const char* text, ImU32 col, ImFont* font_override = nullptr) {
    ImFont* font = font_override ? font_override : ImGui::GetFont();
    if (!font || !text || !text[0]) return;
    ImVec2 ts = font->CalcTextSizeA(fontSize, 100000.0f, 0.0f, text);
    ImVec2 tp(boxMin.x + (boxSize.x - ts.x) * 0.5f,
              boxMin.y + (boxSize.y - ts.y) * 0.5f);
    AddTextShadowed(dl, font, fontSize, tp, col, text);
}

static void EspText(ImDrawList* dl, ImFont* font, float size, float y, float center_x, ImU32 col, const char* txt) {
    if (!font) return;
    ImVec2 ts = font->CalcTextSizeA(size, 100000.0f, 0.0f, txt);
    ImVec2 p(center_x - ts.x * 0.5f, y);
    dl->AddText(font, size, ImVec2(p.x + 1.0f, p.y + 1.0f), IM_COL32(0, 0, 0, 200), txt);
    dl->AddText(font, size, p, col, txt);
}

static void EspTextPlain(ImDrawList* dl, ImFont* font, float size, float y, float center_x, ImU32 col, const char* txt) {
    if (!font) return;
    ImVec2 ts = font->CalcTextSizeA(size, 100000.0f, 0.0f, txt);
    ImVec2 p(center_x - ts.x * 0.5f, y);
    dl->AddText(font, size, p, col, txt);
}

static void EspTextClamped(ImDrawList* dl, ImFont* font, float size, float y, float center_x, ImU32 col, const char* txt, float sw, float sh) {
    if (!font || !txt[0]) return;
    ImVec2 ts = font->CalcTextSizeA(size, 100000.0f, 0.0f, txt);
    float x = center_x - ts.x * 0.5f;
    const float pad = 6.0f;
    if (x < pad) x = pad;
    if (x + ts.x > sw - pad) x = sw - pad - ts.x;
    float yy = y;
    if (yy < pad) yy = pad;
    if (yy + ts.y > sh - pad) yy = sh - pad - ts.y;
    const ImU32 shd = IM_COL32(0, 0, 0, 200);
    dl->AddText(font, size, ImVec2(x + 1, yy + 1), shd, txt);
    dl->AddText(font, size, ImVec2(x - 1, yy + 1), shd, txt);
    dl->AddText(font, size, ImVec2(x + 1, yy - 1), shd, txt);
    dl->AddText(font, size, ImVec2(x - 1, yy - 1), shd, txt);
    dl->AddText(font, size, ImVec2(x, yy), col, txt);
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
    dl->AddRectFilled(ImVec2(x, y), ImVec2(x + bw, y + h), IM_COL32(20, 30, 20, 250));
    ImU32 fill = (pct > 0.6f) ? IM_COL32(40, 220, 70, 255)
               : (pct > 0.3f) ? IM_COL32(40, 200, 60, 255)
               : IM_COL32(30, 170, 50, 255);
    float fh = h * pct;
    if (fh > 1.0f) {
        dl->AddRectFilled(ImVec2(x + 1, y + h - fh), ImVec2(x + bw - 1, y + h - 1), fill);
        dl->AddRect(ImVec2(x + 1, y + h - fh), ImVec2(x + bw - 1, y + h - 1), IM_COL32(180, 255, 200, 230), 0.0f, 0, 1.0f);
    }
}

static ImVec2 DrawOffscreenArrow(ImDrawList* dl, float sw, float sh, float ox, float oy, float bx, float by, ImU32 color, bool drawArrow) {
    const float margin = 2.0f;
    float dx = bx - ox, dy = by - oy;
    float t = 999999.0f;
    if (dx > 0.001f)       t = fminf(t, (sw - margin - ox) / dx);
    else if (dx < -0.001f) t = fminf(t, (margin - ox) / dx);
    if (dy > 0.001f)       t = fminf(t, (sh - margin - oy) / dy);
    else if (dy < -0.001f) t = fminf(t, (margin - oy) / dy);
    float angle = atan2f(dy, dx);
    if (t <= 0.0f || t >= 999999.0f) t = 1.0f;
    ImVec2 ap(ox + dx * t, oy + dy * t);
    if (drawArrow) {
        float size = 18.0f;
        ImVec2 p1(ap.x + cosf(angle) * size, ap.y + sinf(angle) * size);
        ImVec2 p2(ap.x + cosf(angle + 2.5f) * size, ap.y + sinf(angle + 2.5f) * size);
        ImVec2 p3(ap.x + cosf(angle - 2.5f) * size, ap.y + sinf(angle - 2.5f) * size);
        dl->AddTriangleFilled(p1, p2, p3, color);
        dl->AddTriangle(p1, p2, p3, IM_COL32(0, 0, 0, 200), 1.5f);
    }
    return ap;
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
static void  (*f_field_static_set)(void*, void*);   // v3.39: ghi static field (event boss)
static void  (*f_field_get_value)(void*, void*, void*);
static void  (*f_field_set_value)(void*, void*, void*);
static int32_t (*f_field_get_offset)(void*);
static void* (*f_get_corlib)();
static void* (*f_thread_attach)(void*);
static void* (*f_array_class_get)(void*, unsigned int);
static int   (*f_class_is_assignable)(void*, void*);
static int   (*f_string_len)(void*);
static char16_t* (*f_string_chars)(void*);
static void* (*f_string_new)(const char*);
static void* (*f_nested_types)(void*, void**);
static const char* (*f_class_get_name)(void*);
static const char* (*f_class_namespace)(void*);
static int   (*f_image_class_count)(void*);
static void* (*f_image_class)(void*, int);
static void* (*f_class_get_fields)(void*, void**);
static const char* (*f_field_get_name)(void*);
static void* (*f_class_get_parent)(void*);
static void* (*f_runtime_invoke)(void*, void*, void**, void**);
static void* (*f_object_new)(void*);
static void* (*f_class_get_methods)(void*, void**);
static const char* (*f_method_get_name)(void*);
static int   (*f_method_get_param_count)(void*);
static const void* (*f_method_get_param)(void*, unsigned int);   // v3.40: doc kieu tham so method
static void* (*f_class_from_type)(const void*);                   // v3.40: Il2CppType -> class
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
    f_field_static_set    = (void (*)(void*, void*))dlsym(h, "il2cpp_field_static_set_value");
    f_field_get_value     = (void (*)(void*, void*, void*))dlsym(h, "il2cpp_field_get_value");
    f_field_set_value     = (void (*)(void*, void*, void*))dlsym(h, "il2cpp_field_set_value");
    f_field_get_offset    = (int32_t (*)(void*))dlsym(h, "il2cpp_field_get_offset");
    f_get_corlib          = (void* (*)())dlsym(h, "il2cpp_get_corlib");
    f_thread_attach       = (void* (*)(void*))dlsym(h, "il2cpp_thread_attach");
    f_array_class_get     = (void* (*)(void*, unsigned int))dlsym(h, "il2cpp_array_class_get");
    f_class_is_assignable = (int (*)(void*, void*))dlsym(h, "il2cpp_class_is_assignable_from");
    f_string_len          = (int (*)(void*))dlsym(h, "il2cpp_string_length");
    f_string_chars        = (char16_t* (*)(void*))dlsym(h, "il2cpp_string_chars");
    f_string_new          = (void* (*)(const char*))dlsym(h, "il2cpp_string_new");
    f_nested_types        = (void* (*)(void*, void**))dlsym(h, "il2cpp_class_get_nested_types");
    f_class_get_name      = (const char* (*)(void*))dlsym(h, "il2cpp_class_get_name");
    f_class_namespace     = (const char* (*)(void*))dlsym(h, "il2cpp_class_get_namespace");
    f_image_class_count   = (int (*)(void*))dlsym(h, "il2cpp_image_get_class_count");
    f_image_class         = (void* (*)(void*, int))dlsym(h, "il2cpp_image_get_class");
    f_class_get_fields    = (void* (*)(void*, void**))dlsym(h, "il2cpp_class_get_fields");
    f_field_get_name      = (const char* (*)(void*))dlsym(h, "il2cpp_field_get_name");
    f_class_get_parent    = (void* (*)(void*))dlsym(h, "il2cpp_class_get_parent");
    f_runtime_invoke      = (void* (*)(void*, void*, void**, void**))dlsym(h, "il2cpp_runtime_invoke");
    f_object_new          = (void* (*)(void*))dlsym(h, "il2cpp_object_new");
    f_class_get_methods   = (void* (*)(void*, void**))dlsym(h, "il2cpp_class_get_methods");
    f_method_get_name     = (const char* (*)(void*))dlsym(h, "il2cpp_method_get_name");
    f_method_get_param_count = (int (*)(void*))dlsym(h, "il2cpp_method_get_param_count");
    f_method_get_param      = (const void* (*)(void*, unsigned int))dlsym(h, "il2cpp_method_get_param");
    f_class_from_type       = (void* (*)(const void*))dlsym(h, "il2cpp_class_from_type");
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
static void* g_main_maxtilesx_field = nullptr;
static void* g_main_maxtilesy_field = nullptr;
// v3.42: da xoa toan bo state su kien (snowMoon / invasion) — menu chi con boss thuan.

static void* g_lang_npcname_field = nullptr;
static void* g_localizedtext_value_field = nullptr;

static void* g_localuser_class = nullptr;
static void* g_localuser_active_field = nullptr;
static void* g_localuser_gamestate_field = nullptr;
static void* g_lugs_class = nullptr;
static void* g_lugs_screenpos_field = nullptr;
static void* g_lugs_screenwidth_field = nullptr;
static void* g_lugs_screenheight_field = nullptr;
static void* g_lugs_myplayer_field = nullptr;
static void* g_lugs_gamemenu_field = nullptr;
static volatile float g_zoom_cache = 1.0f;
static volatile sig_atomic_t g_fault_sig = 0;

static void* GetLugs();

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
static void* g_player_direction_field = nullptr;
static void (*g_aim_orig_ichk)(void*) = nullptr;   // v3.52: Player.ItemCheck()
static bool g_aim_ichk_hooked = false;

// v3.53: chuoi mouse thuc cua ban mobile — LocalUser.Active -> GameState
static void* g_lu_active_field = nullptr;      // LocalUser.Active (static)
static void* g_lu_gamestate_field = nullptr;   // LocalUser.GameState (instance)
static void* g_gs_mousex_field = nullptr;      // LocalUserGameState.mouseX
static void* g_gs_mousey_field = nullptr;      // LocalUserGameState.mouseY
static void* g_gs_mouseX_field = nullptr;      // LocalUserGameState.MouseX
static void* g_gs_mouseY_field = nullptr;      // LocalUserGameState.MouseY
static void* g_gs_mouseinfo_field = nullptr;   // LocalUserGameState.MouseInfo
static void* g_set_critter = nullptr;
static void* g_set_bossbest = nullptr;
static void* g_set_projnpc = nullptr;

static void* g_main_gvm_field = nullptr;
static void* g_gvm_zoom_field = nullptr;
static void* g_gvm_matrix_field = nullptr;

static void* g_main_gamezoom_field = nullptr;
static void* g_main_gamezoomtarget_field = nullptr;
static void* g_player_width_field = nullptr;
static void* g_player_height_field = nullptr;

static volatile int  g_scan_stage = 0;
static volatile int  g_npc_len = -1;
static volatile int  g_npc_alive = -1;
static volatile int  g_skip_esp_frames = 0;   // v3.38: skip ESP after summon (giảm race với game main thread)
static volatile float g_scroll_vel = 0.0f;    // v3.38: scroll momentum velocity
static volatile bool  g_scroll_momentum = false;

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
static bool ReadF1(void* obj, void* f, float* out) {
    if (!obj || !f || !il2::f_field_get_value) return false;
    *out = 0.0f; il2::f_field_get_value(obj, f, out); return true;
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
    if (SafeCopyString(elem, out, cap)) return true;
    if (g_localizedtext_value_field) {
        void* s = nullptr;
        if (ReadRef(elem, g_localizedtext_value_field, &s)) {
            if (SafeCopyString(s, out, cap)) return true;
        }
    }
    if (il2::f_class_get_fields && il2::f_field_get_name && il2::f_class_get_name && il2::f_field_get_value) {
        void* k = *(void**)elem;
        const char* kn = k ? il2::f_class_get_name(k) : nullptr;
        if (kn && strstr(kn, "LocalizedText")) {
            void* iter = nullptr; void* f;
            while ((f = il2::f_class_get_fields(k, &iter)) != nullptr) {
                void* s = nullptr;
                il2::f_field_get_value(elem, f, &s);
                if (s && ((uintptr_t)s & 7) == 0) {
                    void* sk = *(void**)s;
                    if (sk && il2::f_class_is_assignable && g_string_class &&
                        il2::f_class_is_assignable(g_string_class, sk)) {
                        if (SafeCopyString(s, out, cap)) return true;
                    }
                }
            }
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

static bool ReadGvmMatrix(float* m11, float* m22, float* m41, float* m42) {
    if (!g_main_gvm_field || !il2::f_field_static_get) return false;
    void* gvm = nullptr;
    il2::f_field_static_get(g_main_gvm_field, &gvm);
    if (!gvm) return false;

    if (!g_gvm_matrix_field || !g_gvm_zoom_field) {
        void* gvm_class = *(void**)gvm;
        if (gvm_class) {
            if (!g_gvm_matrix_field) g_gvm_matrix_field = Field(gvm_class, "_transformationMatrix");
            if (!g_gvm_zoom_field)   g_gvm_zoom_field   = Field(gvm_class, "_zoom");
            if (!g_gvm_matrix_field) g_gvm_matrix_field = il2::find_field_fuzzy(gvm_class, "matrix");
            if (!g_gvm_zoom_field)   g_gvm_zoom_field   = il2::find_field_fuzzy(gvm_class, "zoom");
        }
        if (!g_gvm_matrix_field || !g_gvm_zoom_field) {
            void* img = il2::game_image();
            void* svm = img ? il2::f_class_from_name(img, "Terraria.Graphics", "SpriteViewMatrix") : nullptr;
            if (!svm) svm = il2::find_class_any_image("Terraria.Graphics", "SpriteViewMatrix");
            if (svm) {
                if (!g_gvm_matrix_field) g_gvm_matrix_field = Field(svm, "_transformationMatrix");
                if (!g_gvm_zoom_field)   g_gvm_zoom_field   = Field(svm, "_zoom");
                if (!g_gvm_matrix_field) g_gvm_matrix_field = il2::find_field_fuzzy(svm, "matrix");
                if (!g_gvm_zoom_field)   g_gvm_zoom_field   = il2::find_field_fuzzy(svm, "zoom");
            }
        }
    }

    if (!g_gvm_matrix_field || !il2::f_field_get_value) return false;
    float mat[16];
    memset(mat, 0, sizeof(mat));
    il2::f_field_get_value(gvm, g_gvm_matrix_field, mat);
    *m11 = mat[0];
    *m22 = mat[5];
    *m41 = mat[12];
    *m42 = mat[13];
    return true;
}

static bool IsInGameMenu() {
    void* lug = GetLugs();
    if (lug && g_lugs_gamemenu_field) {
        uint8_t v = 0;
        if (ReadU8(lug, g_lugs_gamemenu_field, &v)) return v != 0;
    }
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
        g_fault_sig = sig;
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
            g_localizedtext_value_field = Field(g_localizedtext_class, "_value");
            if (!g_localizedtext_value_field) g_localizedtext_value_field = Field(g_localizedtext_class, "Value");
            if (!g_localizedtext_value_field) g_localizedtext_value_field = il2::find_field_fuzzy(g_localizedtext_class, "value");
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
    // v3.46: fields mouse de Aimbot ghi toa do ngam
    if (!g_main_mousex_field)    g_main_mousex_field    = Field(g_main_class, "mouseX");
    if (!g_main_mousey_field)    g_main_mousey_field    = Field(g_main_class, "mouseY");
    if (!g_main_mouseleft_field) g_main_mouseleft_field = Field(g_main_class, "mouseLeft");
    // v3.57: Item class + netDefaults + Player.inventory (tra vu khi)
    if (!g_item_class) {
        g_item_class = il2::f_class_from_name(img, "Terraria", "Item");
        if (!g_item_class) g_item_class = il2::f_class_from_name(img, "", "Item");
        if (!g_item_class) g_item_class = il2::find_class_any_image("Terraria", "Item");
        if (!g_item_class) g_item_class = il2::find_class_any_image("", "Item");
    }
    if (g_item_class) {
        if (!g_m_item_netdefaults) g_m_item_netdefaults = il2::f_method_from_name(g_item_class, "netDefaults", 1);
        if (!g_m_item_setdefs2)    g_m_item_setdefs2    = il2::f_method_from_name(g_item_class, "SetDefaults", 2);
        if (!g_item_stack_field)   g_item_stack_field   = Field(g_item_class, "stack");
        if (!g_item_arr_class && il2::f_array_class_get)
            g_item_arr_class = il2::f_array_class_get(g_item_class, 1);
    }
    if (g_player_class && !g_player_inventory_field)
        g_player_inventory_field = Field(g_player_class, "inventory");
    if (g_player_class && !g_player_inventory_field)
        g_player_inventory_field = il2::find_field_fuzzy(g_player_class, "inventory");
    // v3.53: mouse that cua ban mobile — Main.mouseX chi la property, du lieu
    // nam trong LocalUserGameState (modlog v3.52: mousefield=THIEU-FIELD)
    if (!g_lu_active_field) {
        void* lu = g_localuser_class;
        if (!lu) lu = il2::f_class_from_name(img, "", "LocalUser");
        if (!lu) lu = il2::find_class_any_image("", "LocalUser");
        if (lu) {
            if (!g_localuser_class) g_localuser_class = lu;
            g_lu_active_field = Field(lu, "Active");
            if (!g_lu_active_field) g_lu_active_field = il2::find_field_fuzzy(lu, "Active");
            g_lu_gamestate_field = Field(lu, "GameState");
            if (!g_lu_gamestate_field) g_lu_gamestate_field = il2::find_field_fuzzy(lu, "GameState");
            void* gs = g_lugs_class;
            if (!gs) gs = il2::f_class_from_name(img, "", "LocalUserGameState");
            if (!gs) gs = il2::find_class_any_image("", "LocalUserGameState");
            if (gs) {
                g_gs_mousex_field = Field(gs, "mouseX");
                if (!g_gs_mousex_field) g_gs_mousex_field = il2::find_field_fuzzy(gs, "mouseX");
                g_gs_mousey_field = Field(gs, "mouseY");
                if (!g_gs_mousey_field) g_gs_mousey_field = il2::find_field_fuzzy(gs, "mouseY");
                g_gs_mouseX_field = Field(gs, "MouseX");
                if (!g_gs_mouseX_field) g_gs_mouseX_field = il2::find_field_fuzzy(gs, "MouseX");
                g_gs_mouseY_field = Field(gs, "MouseY");
                if (!g_gs_mouseY_field) g_gs_mouseY_field = il2::find_field_fuzzy(gs, "MouseY");
                g_gs_mouseinfo_field = Field(gs, "MouseInfo");
                if (!g_gs_mouseinfo_field) g_gs_mouseinfo_field = il2::find_field_fuzzy(gs, "MouseInfo");
            }
            LOGI("Aim: LU=%p Active=%p GS=%p gsCls=%p mX=%p mY=%p MX=%p MY=%p MI=%p",
                 lu, g_lu_active_field, g_lu_gamestate_field, gs,
                 g_gs_mousex_field, g_gs_mousey_field,
                 g_gs_mouseX_field, g_gs_mouseY_field, g_gs_mouseinfo_field);
        }
    }
    if (!g_main_player_field)   g_main_player_field   = Field(g_main_class, "player");
    if (!g_main_myplayer_field) g_main_myplayer_field = Field(g_main_class, "myPlayer");
    if (!g_main_myplayer_field) g_main_myplayer_field = il2::find_field_fuzzy(g_main_class, "myPlayer");
    if (!g_main_screenpos_field) g_main_screenpos_field = Field(g_main_class, "screenPosition");
    if (!g_main_screenpos_field) g_main_screenpos_field = il2::find_field_fuzzy(g_main_class, "screenPosition");
    if (!g_main_screenwidth_field)  g_main_screenwidth_field  = Field(g_main_class, "screenWidth");
    if (!g_main_screenwidth_field)  g_main_screenwidth_field  = il2::find_field_fuzzy(g_main_class, "screenWidth");
    if (!g_main_screenheight_field) g_main_screenheight_field = Field(g_main_class, "screenHeight");
    if (!g_main_gamemenu_field) g_main_gamemenu_field = Field(g_main_class, "gameMenu");
    if (!g_main_gamemenu_field) g_main_gamemenu_field = il2::find_field_fuzzy(g_main_class, "gameMenu");
    if (!g_main_maxtilesx_field) g_main_maxtilesx_field = Field(g_main_class, "maxTilesX");
    if (!g_main_maxtilesy_field) g_main_maxtilesy_field = Field(g_main_class, "maxTilesY");

    if (!g_main_gvm_field) g_main_gvm_field = Field(g_main_class, "GameViewMatrix");
    if (!g_main_gvm_field) g_main_gvm_field = il2::find_field_fuzzy(g_main_class, "GameViewMatrix");
    if (!g_main_gvm_field) g_main_gvm_field = il2::find_field_fuzzy(g_main_class, "ViewMatrix");

    if (!g_main_gamezoom_field) g_main_gamezoom_field = Field(g_main_class, "GameZoom");
    if (!g_main_gamezoom_field) g_main_gamezoom_field = il2::find_field_fuzzy(g_main_class, "GameZoom");
    if (!g_main_gamezoomtarget_field) g_main_gamezoomtarget_field = Field(g_main_class, "GameZoomTarget");
    if (!g_main_gamezoomtarget_field) g_main_gamezoomtarget_field = il2::find_field_fuzzy(g_main_class, "GameZoomTarget");

    if (g_player_class) {
        if (!g_player_width_field)  g_player_width_field  = Field(g_player_class, "width");
        if (!g_player_height_field) g_player_height_field = Field(g_player_class, "height");
        if (!g_player_direction_field) g_player_direction_field = Field(g_player_class, "direction");
        if (!g_player_direction_field) g_player_direction_field = il2::find_field_fuzzy(g_player_class, "direction");
    }
    
    if (!g_localuser_class) {
        g_localuser_class = il2::f_class_from_name(img, "", "LocalUser");
        if (!g_localuser_class) g_localuser_class = il2::find_class_any_image("", "LocalUser");
    }
    if (g_localuser_class) {
        if (!g_localuser_active_field)    g_localuser_active_field    = Field(g_localuser_class, "Active");
        if (!g_localuser_gamestate_field) g_localuser_gamestate_field = Field(g_localuser_class, "GameState");
    }
    if (!g_lugs_class) {
        g_lugs_class = il2::f_class_from_name(img, "", "LocalUserGameState");
        if (!g_lugs_class) g_lugs_class = il2::find_class_any_image("", "LocalUserGameState");
    }
    if (g_lugs_class) {
        if (!g_lugs_screenpos_field)    g_lugs_screenpos_field    = Field(g_lugs_class, "screenPosition");
        if (!g_lugs_screenwidth_field)  g_lugs_screenwidth_field  = Field(g_lugs_class, "screenWidth");
        if (!g_lugs_screenheight_field) g_lugs_screenheight_field = Field(g_lugs_class, "screenHeight");
        if (!g_lugs_myplayer_field)     g_lugs_myplayer_field     = Field(g_lugs_class, "myPlayer");
        if (!g_lugs_gamemenu_field)     g_lugs_gamemenu_field     = Field(g_lugs_class, "gameMenu");
    }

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
        if (!g_f_friendly)  g_f_friendly  = il2::find_field_fuzzy(g_npc_class, "friendly");
        if (!g_f_pos)       g_f_pos       = Field(g_npc_class, "position");
        if (!g_f_pos)       g_f_pos       = il2::find_field_fuzzy(g_npc_class, "position");
        if (!g_f_vel)       g_f_vel       = Field(g_npc_class, "velocity");
        if (!g_f_vel)       g_f_vel       = il2::find_field_fuzzy(g_npc_class, "velocity");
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

    bool haveCam = (g_localuser_active_field && g_localuser_gamestate_field && g_lugs_screenpos_field)
                || g_main_gvm_field
                || (g_main_player_field && g_player_pos_field);
    g_rt_ok = g_main_npc_field && g_npc_class
        && g_f_active && g_f_life && g_f_pos && haveCam;
    if (g_rt_ok) {
        LOGI("ESP: Runtime ready! v3.43 | luCls=%d lugSP=%d gvm=%d sw=%d sh=%d dir=%d",
             g_localuser_class != nullptr, g_lugs_screenpos_field != nullptr,
             g_main_gvm_field != nullptr, g_main_screenwidth_field != nullptr,
             g_main_screenheight_field != nullptr, g_player_direction_field != nullptr);
    }
    return g_rt_ok;
}

static V2 GetZoom();
static bool GetPlayerPos(float* px, float* py);
static float GetGameZoom();
static bool ReadScreenSize(int32_t* outW, int32_t* outH);

static void* GetLugs() {
    if (!g_localuser_active_field || !g_localuser_gamestate_field || !il2::f_field_static_get) return nullptr;
    void* lu = nullptr;
    il2::f_field_static_get(g_localuser_active_field, &lu);
    if (!lu) return nullptr;
    if (((uintptr_t)lu & 0x7) != 0 || (uintptr_t)lu < 0x10000) return nullptr;
    void* lug = nullptr;
    if (!ReadRef(lu, g_localuser_gamestate_field, &lug)) return nullptr;
    if (((uintptr_t)lug & 0x7) != 0 || (uintptr_t)lug < 0x10000) return nullptr;
    return lug;
}

static bool ReadScreenSize(int32_t* outW, int32_t* outH) {
    bool okw = false, okh = false;
    int32_t w = 0, h = 0;
    void* lug = GetLugs();
    if (lug) {
        if (g_lugs_screenwidth_field) {
            int32_t v = 0;
            if (ReadI32(lug, g_lugs_screenwidth_field, &v) && v > 100 && v <= 10000) { w = v; okw = true; }
        }
        if (g_lugs_screenheight_field) {
            int32_t v = 0;
            if (ReadI32(lug, g_lugs_screenheight_field, &v) && v > 100 && v <= 10000) { h = v; okh = true; }
        }
    }
    if (!okw && g_main_screenwidth_field && il2::f_field_static_get) {
        int32_t v = 0; il2::f_field_static_get(g_main_screenwidth_field, &v);
        if (v > 100 && v <= 10000) { w = v; okw = true; }
    }
    if (!okh && g_main_screenheight_field && il2::f_field_static_get) {
        int32_t v = 0; il2::f_field_static_get(g_main_screenheight_field, &v);
        if (v > 100 && v <= 10000) { h = v; okh = true; }
    }
    if (!okh && okw) h = w;
    *outW = okw ? w : 0;
    *outH = okh ? h : 0;
    return okw;
}

static V2 GetZoom() {
    ImVec2 disp = ImGui::GetIO().DisplaySize;
    float zgx = 0.0f, zgy = 0.0f;
    if (g_main_gvm_field && g_gvm_zoom_field && il2::f_field_static_get) {
        void* gvm = nullptr;
        il2::f_field_static_get(g_main_gvm_field, &gvm);
        V2 z = {0.0f, 0.0f};
        if (gvm && ReadF2(gvm, g_gvm_zoom_field, &z)) { zgx = fabsf(z.x); zgy = fabsf(z.y); }
    }
    int32_t tw = 0, th = 0;
    bool haveSS = ReadScreenSize(&tw, &th);
    float rsx = 1.0f, rsy = 1.0f;
    if (haveSS && tw > 100 && disp.x > 100.0f) {
        rsx = disp.x / (float)tw;
        rsy = (th > 100 && disp.y > 100.0f) ? disp.y / (float)th : rsx;
    }
    if (rsx < 0.05f || rsx > 8.0f) rsx = 1.0f;
    if (rsy < 0.05f || rsy > 8.0f) rsy = rsx;
    if (zgx > 0.05f && zgx < 8.0f) {
        float zx = zgx * rsx;
        float zy = ((zgy > 0.05f && zgy < 8.0f) ? zgy : zgx) * rsy;
        if (zx > 0.02f && zx < 12.0f && zy > 0.02f && zy < 12.0f) return {zx, zy};
    }
    if (haveSS && tw > 100 && disp.x > 100.0f) {
        float zx = disp.x / (float)tw;
        float zy = (th > 100 && disp.y > 100.0f) ? disp.y / (float)th : zx;
        if (zx > 0.05f && zx < 8.0f && zy > 0.05f && zy < 8.0f) return {zx, zy};
    }
    float m11 = 0.0f, m22 = 0.0f, m41 = 0.0f, m42 = 0.0f;
    if (ReadGvmMatrix(&m11, &m22, &m41, &m42)) {
        float ax = fabsf(m11), ay = fabsf(m22);
        if (ax > 0.05f && ax < 8.0f && ay > 0.05f && ay < 8.0f) return {ax, ay};
    }
    float gz = GetGameZoom();
    if (gz > 0.05f && gz < 8.0f) return {gz, gz};
    return {1.0f, 1.0f};
}

static V2 GetCam() {
    void* lug = GetLugs();
    if (lug && g_lugs_screenpos_field) {
        V2 v = {0.0f, 0.0f};
        if (ReadF2(lug, g_lugs_screenpos_field, &v) &&
            v.x == v.x && v.y == v.y &&
            fabsf(v.x) < 1e7f && fabsf(v.y) < 1e7f &&
            (v.x != 0.0f || v.y != 0.0f)) return v;
    }
    if (g_main_screenpos_field && il2::f_field_static_get) {
        V2 v = {0.0f, 0.0f};
        il2::f_field_static_get(g_main_screenpos_field, &v);
        if (v.x == v.x && v.y == v.y &&
            fabsf(v.x) < 1e7f && fabsf(v.y) < 1e7f) return v;
    }
    float m11, m22, m41, m42;
    if (ReadGvmMatrix(&m11, &m22, &m41, &m42)) {
        float ax = fabsf(m11), ay = fabsf(m22);
        if (ax > 0.05f && ax < 8.0f && ay > 0.05f && ay < 8.0f) {
            V2 cam;
            cam.x = -m41 / m11;
            cam.y = -m42 / m22;
            if (cam.x == cam.x && cam.y == cam.y &&
                (cam.x != 0.0f || cam.y != 0.0f) &&
                fabsf(cam.x) < 1e6f && fabsf(cam.y) < 1e6f) return cam;
        }
    }
    float px = 0.0f, py = 0.0f;
    if (GetPlayerPos(&px, &py)) {
        ImVec2 disp = ImGui::GetIO().DisplaySize;
        V2 z = GetZoom();
        if (z.x <= 0.01f) z.x = 1.0f;
        if (z.y <= 0.01f) z.y = 1.0f;
        V2 r;
        r.x = px + 10.0f - (disp.x * 0.5f) / z.x;
        r.y = py + 21.0f - (disp.y * 0.5f) / z.y;
        if (r.x == r.x && r.y == r.y && fabsf(r.x) < 1e6f && fabsf(r.y) < 1e6f) return r;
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
    void* lugMy = GetLugs();
    if (lugMy && g_lugs_myplayer_field) ReadI32(lugMy, g_lugs_myplayer_field, &my);
    if (my < 0 && g_main_myplayer_field) il2::f_field_static_get(g_main_myplayer_field, &my);
    if (my < 0) my = 0;
    if (my >= len) return false;
    void* p = ((void**)data)[my];
    if (!p) return false;
    V2 pos = {0.0f, 0.0f};
    if (!ReadF2(p, g_player_pos_field, &pos)) return false;
    *px = pos.x; *py = pos.y;
    return true;
}

static float GetGameZoom() {
    if (g_main_gamezoom_field && il2::f_field_static_get) {
        float z = 1.0f;
        il2::f_field_static_get(g_main_gamezoom_field, &z);
        if (z > 0.05f && z < 8.0f) return z;
    }
    if (g_main_gamezoomtarget_field && il2::f_field_static_get) {
        float z = 1.0f;
        il2::f_field_static_get(g_main_gamezoomtarget_field, &z);
        if (z > 0.05f && z < 8.0f) return z;
    }
    return 1.0f;
}

static bool GetPlayerCenter(float* pcx, float* pcy) {
    if (!g_main_player_field || !g_player_arr_class || !g_player_pos_field || !il2::f_field_static_get) return false;
    void* arr = nullptr;
    il2::f_field_static_get(g_main_player_field, &arr);
    void* data = nullptr; int len = 0;
    if (!ReadArrayHeader(arr, g_player_arr_class, &data, &len)) return false;
    int my = -1;
    void* lugMy = GetLugs();
    if (lugMy && g_lugs_myplayer_field) ReadI32(lugMy, g_lugs_myplayer_field, &my);
    if (my < 0 && g_main_myplayer_field) il2::f_field_static_get(g_main_myplayer_field, &my);
    if (my < 0) my = 0;
    if (my >= len) return false;
    void* p = ((void**)data)[my];
    if (!p) return false;
    V2 pos = {0.0f, 0.0f};
    if (!ReadF2(p, g_player_pos_field, &pos)) return false;
    int32_t pw = 20, ph = 42;
    if (g_player_width_field)  ReadI32(p, g_player_width_field,  &pw);
    if (g_player_height_field) ReadI32(p, g_player_height_field, &ph);
    if (pw <= 0 || pw > 1000) pw = 20;
    if (ph <= 0 || ph > 1000) ph = 42;
    *pcx = pos.x + pw * 0.5f;
    *pcy = pos.y + ph * 0.5f;
    return true;
}

static void* GetLocalPlayer() {
    if (!g_main_player_field || !g_player_arr_class || !il2::f_field_static_get) return nullptr;
    void* arr = nullptr;
    il2::f_field_static_get(g_main_player_field, &arr);
    void* data = nullptr; int len = 0;
    if (!ReadArrayHeader(arr, g_player_arr_class, &data, &len)) return nullptr;
    int my = -1;
    void* lugMy = GetLugs();
    if (lugMy && g_lugs_myplayer_field) ReadI32(lugMy, g_lugs_myplayer_field, &my);
    if (my < 0 && g_main_myplayer_field) il2::f_field_static_get(g_main_myplayer_field, &my);
    if (my < 0) my = 0;
    if (my >= len) return nullptr;
    return ((void**)data)[my];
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
static void SummonTick(void);
static void DedupeEspTargets(float zoom);   // v3.39: gop khung ESP boss nhieu phan than

static void ScanESP(float sw, float sh) {
    // v3.38: skip frames sau spawn để game main thread ổn định (giảm crash race)
    if (g_skip_esp_frames > 0) { g_skip_esp_frames--; return; }
    // v3.39: quét ESP 30Hz thay vì mỗi frame — giảm tải render thread, menu cuộn mượt hơn,
    // giảm cửa sổ race với game main thread khi spam boss (nguyên nhân crash ESP+spam).
    static unsigned int s_scan_div = 0;
    if ((++s_scan_div & 1u) != 0u) return;   // giữ target frame trước, chỉ quét cách 1 frame
    static double s_last_fault_t = -999.0;
    g_esp_targets.clear();
    g_npc_alive = -1;
    g_npc_len = -1;
    g_scan_stage = 0;
    if (g_esp_fault_count >= 5) {
        if (ImGui::GetTime() - s_last_fault_t > 5.0) g_esp_fault_count = 0;
        else return;
    }
    if (sigsetjmp(g_esp_jmp, 1) != 0) {
        g_in_esp_scan = 0;
        g_esp_fault_count++;
        g_esp_targets.clear();
        g_npc_alive = -1;
        s_last_fault_t = ImGui::GetTime();
        LOGE("ESP: chan loi doc nho thu %d (stage %d, sig %d)",
             g_esp_fault_count, g_scan_stage, (int)g_fault_sig);
        g_fault_sig = 0;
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
    g_scan_stage = 2;

    float pcx = 0.0f, pcy = 0.0f;
    if (!GetPlayerCenter(&pcx, &pcy)) {
        float px0 = 0.0f, py0 = 0.0f;
        if (!GetPlayerPos(&px0, &py0)) return;
        pcx = px0 + 10.0f; pcy = py0 + 21.0f;
    }

    g_scan_stage = 10;
    V2 cam = GetCam();
    g_scan_stage = 11;
    V2 zoomV = GetZoom();
    float zx = zoomV.x > 0.01f ? zoomV.x : 1.0f;
    float zy = zoomV.y > 0.01f ? zoomV.y : 1.0f;
    g_zoom_cache = zx;

    static bool s_dbg_zoom = false;
    static float s_last_zx = -1.0f;
    static double s_last_log_t = -10.0;
    double now_t = ImGui::GetTime();
    if ((!s_dbg_zoom || fabsf(zx - s_last_zx) > 0.02f) && now_t - s_last_log_t > 3.0) {
        s_dbg_zoom = true;
        s_last_zx = zx;
        s_last_log_t = now_t;
        LOGI("ESP v3.47: cam=%.1f,%.1f | zoom=%.4f | disp=%.0fx%.0f | pc=%.1f,%.1f",
             cam.x, cam.y, zx, sw, sh, pcx, pcy);
    }

    g_scan_stage = 20;
    float px = pcx, py = pcy;
    bool npcFilterOn = AnyNpcToggled();
    static bool s_dbg_name = false;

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
        int nameIdx = (type > 0) ? type : netID;
        bool got_name = ReadNpcName(npc, nameIdx, nm, sizeof(nm));
        if (!s_dbg_name && netID > 0) {
            s_dbg_name = true;
            LOGI("ESP: name test | type=%d netID=%d idx=%d got=%d nm='%s'", type, netID, nameIdx, got_name, nm);
        }

        bool nameHit = false;
if (npcFilterOn) {
    // match theo netID trước — chính xác, không lẫn town/bound
    for (int k = 0; k < npc_count; k++) {
        if (npc_toggles[k] && netID == npc_toggle_ids[k]) { nameHit = true; break; }
    }
    // fallback: name match (cho trường hợp netID lạ hoặc ngôn ngữ khác)
    if (!nameHit && got_name && NameMatchesToggled(nm)) nameHit = true;
}
if (town) {
    if (!nameHit) continue;
} else if (nameHit) {
    // Bound NPC được toggle tên → hiển thị (kể cả Sleeping Angler/Mystic Frog là critter)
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

        float bw = (float)w * zx * ESP_BOX_SCALE_W;
        float bh = (float)h * zy * ESP_BOX_SCALE_H;
        float wx = pos.x + w * 0.5f;
        float wy = pos.y + h * 0.5f;
        float cx = (wx - cam.x) * zx;
        float cy = (wy - cam.y) * zy;

        float dcx = pos.x + w * 0.5f - px;
        float dcy = pos.y + h * 0.5f - py;
        float dist_tiles = sqrtf(dcx * dcx + dcy * dcy) / 16.0f;

        bool offscreen = (cx + bw * 0.5f < 0.0f || cx - bw * 0.5f > sw ||
                          cy + bh * 0.5f < 0.0f || cy - bh * 0.5f > sh);
        if (offscreen && !isBoss && !town) {
            if (dist_tiles > 200.0f) continue;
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
        t.is_town = town != 0;
        t.is_npc = (town != 0) || nameHit;   // town hoặc bound/NPC toggle
        t.net_id = netID;
        t.color = isBoss ? IM_COL32(190, 90, 255, 255)
                : town ? IM_COL32(80, 220, 120, 255)
                : IM_COL32(255, 150, 40, 255);
        if (got_name) snprintf(t.name, sizeof(t.name), "%s", nm);
        else snprintf(t.name, sizeof(t.name), "#%d", netID);
        g_esp_targets.push_back(t);
        if (g_esp_targets.size() >= 120) break;   // v3.39: 200 -> 120 (bớt vẽ, bớt crash)
    }

    // v3.39: boss nhiều phần thân (wyvern/golem/saucer/Moon Lord/Destroyer...) vẽ 1 khung
    DedupeEspTargets(zx);
}

// ==================== AIMBOT v3.45: scan dich gan nhat + cau hook ====================

static void* volatile g_aim_npc = nullptr;   // NPC dang khoa

static void AimSetTarget(int valid, float wx, float wy) {
    uint32_t lo, hi;
    memcpy(&lo, &wx, 4); memcpy(&hi, &wy, 4);
    __atomic_store_n(&g_aim_pos_atomic, ((uint64_t)hi << 32) | (uint64_t)lo, __ATOMIC_RELAXED);
    __atomic_store_n(&g_aim_valid_atomic, valid, __ATOMIC_RELAXED);
}

// v3.46: do "duong thang" MouseWorld = A + B*mouse bang 2 mau lieu. Chay tren
// GAME thread (trong hook Player.Update — khong ai ghi mouse giua 2 mau) hoac
// render thread khi fallback. Dung cho moi cong thuc zoom cua game.
// v3.53: instance LocalUserGameState dang hoat dong (null neu chua san sang)
static void* AimGameState(void) {
    if (!g_lu_active_field || !g_lu_gamestate_field ||
        !il2::f_field_static_get || !il2::f_field_get_value) return nullptr;
    void* active = nullptr;
    il2::f_field_static_get(g_lu_active_field, &active);
    if (!active) return nullptr;
    void* gs = nullptr;
    il2::f_field_get_value(active, g_lu_gamestate_field, &gs);
    return gs;
}

// v3.53: ghi X/Y vao MOI nguon mouse (MouseInfo la MouseState: _x@0x0, _y@0x4)
static void AimWriteMouseXY(int32_t vx, int32_t vy) {
    if (g_main_mousex_field && il2::f_field_static_set)
        il2::f_field_static_set(g_main_mousex_field, &vx);
    if (g_main_mousey_field && il2::f_field_static_set)
        il2::f_field_static_set(g_main_mousey_field, &vy);
    void* gs = AimGameState();
    if (!gs || !il2::f_field_get_value || !il2::f_field_set_value) return;
    // v3.54 FIX CRASH: API instance field la (obj, field, value) — giong cac
    // set_value ESP dang chay tot. v3.53 truyen nguoc (field, obj) => game coi
    // FieldInfo la object => segfault ngay khi co dich.
    if (g_gs_mousex_field) il2::f_field_set_value(gs, g_gs_mousex_field, &vx);
    if (g_gs_mousey_field) il2::f_field_set_value(gs, g_gs_mousey_field, &vy);
    if (g_gs_mouseX_field) il2::f_field_set_value(gs, g_gs_mouseX_field, &vx);
    if (g_gs_mouseY_field) il2::f_field_set_value(gs, g_gs_mouseY_field, &vy);
    if (g_gs_mouseinfo_field) {
        uint8_t ms[40];
        il2::f_field_get_value(gs, g_gs_mouseinfo_field, ms);
        memcpy(ms + 0, &vx, 4);
        memcpy(ms + 4, &vy, 4);
        il2::f_field_set_value(gs, g_gs_mouseinfo_field, ms);
    }
}

static void AimCalibrate(void) {
    if (!g_aim_orig_mw || !g_gs_mousex_field || !g_gs_mousey_field ||
        !il2::f_field_get_value || !il2::f_field_set_value) return;
    void* gs = AimGameState();
    if (!gs) return;
    int32_t mx0 = 0, my0 = 0;
    il2::f_field_get_value(gs, g_gs_mousex_field, &mx0);
    il2::f_field_get_value(gs, g_gs_mousey_field, &my0);
    g_aim_calib_timer = 0;
    if (mx0 * mx0 + my0 * my0 < 2500) {
        static bool s_skip_logged = false;
        if (!s_skip_logged) { s_skip_logged = true;
            LOGE("Aim: calib bo qua (mouse gan 0: %d,%d)", mx0, my0); }
        return;   // mouse gan (0,0) — khong du phan biet, thu lan sau
    }
    AimVec2 w0 = g_aim_orig_mw();
    int32_t mx1 = mx0 + 400, my1 = my0 + 300;
    AimWriteMouseXY(mx1, my1);
    AimVec2 w1 = g_aim_orig_mw();
    AimWriteMouseXY(mx0, my0);   // restore
    float bx = (w1.x - w0.x) / 400.0f;
    float by = (w1.y - w0.y) / 300.0f;
    if (!(fabsf(bx) > 0.02f && fabsf(bx) < 8.0f && fabsf(by) > 0.02f && fabsf(by) < 8.0f)) {
        __atomic_store_n(&g_aim_aff_ok, 0, __ATOMIC_RELAXED);
        LOGE("Aim: calib LOI (bx=%.4f by=%.4f) w0=(%.1f,%.1f) w1=(%.1f,%.1f)",
             bx, by, w0.x, w0.y, w1.x, w1.y);
        return;
    }
    AimVec2 A; A.x = w0.x - bx * (float)mx0; A.y = w0.y - by * (float)my0;
    AimVec2 B; B.x = bx; B.y = by;
    AimVec2 wv = g_aim_orig_mw();
    int32_t mxv = 0, myv = 0;
    il2::f_field_get_value(gs, g_gs_mousex_field, &mxv);
    il2::f_field_get_value(gs, g_gs_mousey_field, &myv);
    float err = fabsf(A.x + bx * (float)mxv - wv.x) + fabsf(A.y + by * (float)myv - wv.y);
    if (err > 6.0f) {
        __atomic_store_n(&g_aim_aff_ok, 0, __ATOMIC_RELAXED);
        LOGE("Aim: calib verify LOI err=%.1f", err);
        return;
    }
    __atomic_store_n(&g_aim_aff_a, AimPack(A), __ATOMIC_RELAXED);
    __atomic_store_n(&g_aim_aff_b, AimPack(B), __ATOMIC_RELAXED);
    __atomic_store_n(&g_aim_aff_ok, 1, __ATOMIC_RELAXED);
    LOGI("Aim: calib OK B=(%.4f,%.4f) A=(%.0f,%.0f)", bx, by, A.x, A.y);
}

// v3.47: ghi mouseX/mouseY = dich. 2 bac: he so affine tu calib (chinh xac tuyet
// doi) hoac screen coords do AimScan tinh san (cong thuc ESP dang khop man hinh).
static void AimGameTickWriteMouse(void) {
    if (!g_gs_mousex_field || !g_gs_mousey_field ||
        !il2::f_field_get_value || !il2::f_field_set_value) return;
    void* npc = g_aim_npc;
    if (npc && __atomic_load_n(&g_aim_valid_atomic, __ATOMIC_RELAXED)) {
        uint8_t act = 0; V2 pos = {0.0f, 0.0f}; int32_t w = 0, h = 0;
        if (ReadU8(npc, g_f_active, &act) && act && ReadF2(npc, g_f_pos, &pos) &&
            ReadI32(npc, g_f_width, &w) && ReadI32(npc, g_f_height, &h))
            AimSetTarget(1, pos.x + w * 0.5f, pos.y + h * 0.5f);
    }
    float mx = 0.0f, my = 0.0f;
    if (__atomic_load_n(&g_aim_aff_ok, __ATOMIC_RELAXED) == 1) {
        AimVec2 A = AimUnpack(__atomic_load_n(&g_aim_aff_a, __ATOMIC_RELAXED));
        AimVec2 B = AimUnpack(__atomic_load_n(&g_aim_aff_b, __ATOMIC_RELAXED));
        if (fabsf(B.x) < 0.02f || fabsf(B.y) < 0.02f) return;
        AimVec2 t = AimTargetGet();
        mx = (t.x - A.x) / B.x;
        my = (t.y - A.y) / B.y;
        // A chua vi tri camera luc calib, di chuyen la bi cu => do lai moi lan ghi
        void* gs = AimGameState();
        if (gs && g_aim_orig_mw) {
            int32_t cx = 0, cy = 0;
            il2::f_field_get_value(gs, g_gs_mousex_field, &cx);
            il2::f_field_get_value(gs, g_gs_mousey_field, &cy);
            AimVec2 w = g_aim_orig_mw();
            mx = (float)cx + (t.x - w.x) / B.x;
            my = (float)cy + (t.y - w.y) / B.y;
        }
    } else {
        if (!__atomic_load_n(&g_aim_mouse_valid_atomic, __ATOMIC_RELAXED)) return;
        AimVec2 m = AimUnpack(__atomic_load_n(&g_aim_mouse_atomic, __ATOMIC_RELAXED));
        mx = m.x; my = m.y;
    }
    // v3.52: BO gate mouseLeft. Vu khi kieu "tha de ban" (ban khi NHA tay —
    // mouseLeft da false tai tick game doc aim) bi gate cu chan mat ngam.
    // Luon ghi khi Aimbot bat + co dich; mo menu thi AimScan tu vo hieu target.
    AimWriteMouseXY((int32_t)mx, (int32_t)my);
}

// v3.52: hook Player.ItemCheck() (0 tham so, RVA 0x1381E98) — diem ghi MUON NHAT
// trong tick, chay ngay truoc toan bo logic ngam cua vu khi (useStyle doc mouse
// o day). Neu co code gi ghi de mouse giua Player.Update va ItemCheck thi day
// van thang.
static void AutoFish(void* self);   // fwd

static void AutoAttack(void* self);   // fwd

static void FellTree(void* self);     // fwd
typedef void (*EquipFwd)(void*, int32_t, void*);
static void hook_UpdateEquips(void* self, int32_t i, void* method);
static void** EquipsOrigSlot();
static void AreaAtCursor(void* self);
static void FastAttack(void* self);
static void* ItemBeforeUse(void* self, int32_t* stack);
static void ItemAfterUse(void* item, int32_t stack);

static void hook_ItemCheck(void* self) {
    if (g_fish_enabled && self == GetLocalPlayer()) AutoFish(self);
    if (AimOn() && __atomic_load_n(&g_aim_valid_atomic, __ATOMIC_RELAXED)) {
        if (__atomic_load_n(&g_aim_aff_ok, __ATOMIC_RELAXED) != 1 || ++g_aim_calib_timer >= 120u)
            AimCalibrate();
        AimGameTickWriteMouse();
        if (g_attack_enabled) AutoAttack(self);
    }
    bool local = self == GetLocalPlayer();
    g_local_using = local;
    int32_t before = 0;
    void* used = local ? ItemBeforeUse(self, &before) : nullptr;
    if (g_aim_orig_ichk) g_aim_orig_ichk(self);
    if (used) ItemAfterUse(used, before);
    g_local_using = false;
    if (g_vein_enabled && local) FellTree(self);
    if (g_area_enabled && local) AreaAtCursor(self);
    if (g_fastatk_enabled && local) FastAttack(self);
}

static void SurvivalTick(void* self);

static void SurvivalPost(void* self);

// Player.Hurt: tham so thu 9, 10 nam tren stack, khai bao intptr_t de chuyen nguyen ven
typedef double (*HurtFn)(void*, void*, intptr_t, intptr_t, intptr_t, intptr_t, intptr_t, intptr_t, intptr_t, intptr_t);
static HurtFn g_orig_hurt = nullptr;
static double hook_Hurt(void* self, void* src, intptr_t dmg, intptr_t dir, intptr_t pvp, intptr_t quiet,
                        intptr_t crit, intptr_t cd, intptr_t dodge, intptr_t method) {
    if (g_god_enabled && self == GetLocalPlayer()) return 0.0;
    return g_orig_hurt ? g_orig_hurt(self, src, dmg, dir, pvp, quiet, crit, cd, dodge, method) : 0.0;
}

// ===== POWER: field + hook =====
static void *g_pw_blockrange, *g_pw_maxminion, *g_pw_maxturret, *g_pw_pick, *g_pw_tile, *g_pw_wall;
static bool PowerPrePos(void* self, float* x, float* y);
static void PowerPost(void* self, bool havePre, float ox, float oy);

typedef void (*ResetFn)(void*, void*);
static ResetFn g_orig_reset = nullptr;
static uintptr_t g_il2_base = 0;
static void hook_ResetEffects(void* self, void* method) {
    if (g_orig_reset) g_orig_reset(self, method);
    if ((!g_minion_enabled && !g_range_enabled && !g_nokb_enabled && !g_ignore_enabled && !g_crit_enabled && !g_nofall_enabled) ||
        self != GetLocalPlayer()) return;
    if (g_nofall_enabled && g_player_class) {
        static void* f_nofall = nullptr;
        if (!f_nofall) f_nofall = Field(g_player_class, "noFallDmg");
        uint8_t on = 1;
        if (f_nofall) il2::f_field_set_value(self, f_nofall, &on);
    }
    if (g_crit_enabled && g_player_class) {
        static void *f_mc = nullptr, *f_rc = nullptr, *f_gc = nullptr;
        if (!f_mc) f_mc = Field(g_player_class, "meleeCrit");
        if (!f_rc) f_rc = Field(g_player_class, "rangedCrit");
        if (!f_gc) f_gc = Field(g_player_class, "magicCrit");
        int32_t c = 100;
        if (f_mc) il2::f_field_set_value(self, f_mc, &c);
        if (f_rc) il2::f_field_set_value(self, f_rc, &c);
        if (f_gc) il2::f_field_set_value(self, f_gc, &c);
    }
    if (g_ignore_enabled && g_player_class) {
        static void *f_noaggro = nullptr;
        if (!f_noaggro) f_noaggro = Field(g_player_class, "npcTypeNoAggro");
        void* arr = nullptr;
        if (f_noaggro && ReadRef(self, f_noaggro, &arr)) {
            int32_t len = *(int32_t*)((char*)arr + 0x18);
            if (len > 0 && len < 5000) memset((char*)arr + 0x20, 1, len);
        }
    }
    if (g_nokb_enabled && g_player_class) {
        static void *f_nokb = nullptr, *f_immune = nullptr;
        if (!f_nokb) f_nokb = Field(g_player_class, "noKnockback");
        if (!f_immune) f_immune = Field(g_player_class, "buffImmune");
        uint8_t on = 1;
        if (f_nokb) il2::f_field_set_value(self, f_nokb, &on);
        void* arr = nullptr;
        if (f_immune && ReadRef(self, f_immune, &arr)) {
            // slow, confused, cursed, silenced, darkness, chilled, frozen, webbed, stoned, tongued,
            // obstructed, blackout
            static const int cc[] = {32, 31, 33, 23, 22, 46, 47, 149, 156, 38, 163, 80};
            int32_t len = *(int32_t*)((char*)arr + 0x18);
            for (int id : cc) if (id < len) *((uint8_t*)arr + 0x20 + id) = 1;
        }
    }
    if (g_range_enabled && g_il2_base) {
        ((void (*)(int32_t, void*))(g_il2_base + 0x1317DACULL))(30, nullptr);   // set_tileRangeX
        ((void (*)(int32_t, void*))(g_il2_base + 0x1317E58ULL))(30, nullptr);   // set_tileRangeY
    }
    if (g_minion_enabled) {
        int32_t m = 100;
        if (g_pw_maxminion) il2::f_field_set_value(self, g_pw_maxminion, &m);
        if (g_pw_maxturret) il2::f_field_set_value(self, g_pw_maxturret, &m);
    }
}
// Player.PickAmmo: tham so thu 9 (dontConsume) nam tren stack
static HurtFn g_orig_ammo = nullptr;
static double hook_PickAmmo(void* self, void* item, intptr_t a, intptr_t b, intptr_t c, intptr_t dmg,
                            intptr_t kb, intptr_t used, intptr_t dontConsume, intptr_t method) {
    if (g_nocd_enabled && self == GetLocalPlayer()) dontConsume = 1;
    return g_orig_ammo ? g_orig_ammo(self, item, a, b, c, dmg, kb, used, dontConsume, method) : 0.0;
}

// ===== FREE CRAFT: moi cong thuc deu du dieu kien, khong tru nguyen lieu =====
typedef intptr_t (*GenFn)(intptr_t, intptr_t, intptr_t, intptr_t, intptr_t);
#define CRAFT_HOOK(name, value) \
    static GenFn g_o_##name = nullptr; \
    static intptr_t hk_##name(intptr_t a, intptr_t b, intptr_t c, intptr_t d, intptr_t e) { \
        if (g_craft_enabled) return (value); \
        return g_o_##name ? g_o_##name(a, b, c, d, e) : 0; \
    }
CRAFT_HOOK(EnoughR, 1)
CRAFT_HOOK(EnoughA, 1)
CRAFT_HOOK(TimesR, 999)
CRAFT_HOOK(TimesA, 999)
CRAFT_HOOK(TileReq, 1)
CRAFT_HOOK(EnvReq, 1)
CRAFT_HOOK(CanLocal, 1)
// Player.AllowsRespawnTimerSkip: chuc nang an cua game "cham de hoi sinh ngay"
static GenFn g_o_SkipRespawn = nullptr;
static intptr_t hk_SkipRespawn(intptr_t a, intptr_t b, intptr_t c, intptr_t d, intptr_t e) {
    if (g_respawn_enabled && (void*)a == GetLocalPlayer()) return 1;
    return g_o_SkipRespawn ? g_o_SkipRespawn(a, b, c, d, e) : 0;
}
// CommonDrop*.TryDroppingItem: tu so = mau so => chac chan roi
#define DROP_HOOK(name) \
    static GenFn g_o_##name = nullptr; \
    static intptr_t hk_##name(intptr_t a, intptr_t b, intptr_t c, intptr_t d, intptr_t e) { \
        if (!g_luck_enabled || !a) return g_o_##name(a, b, c, d, e); \
        int32_t old = *(int32_t*)(a + 0x20); \
        *(int32_t*)(a + 0x20) = *(int32_t*)(a + 0x14); \
        intptr_t r = g_o_##name(a, b, c, d, e); \
        *(int32_t*)(a + 0x20) = old; \
        return r; \
    }
DROP_HOOK(Drop1)
DROP_HOOK(Drop2)
DROP_HOOK(Drop3)
DROP_HOOK(Drop4)
static void TeleportToTile(float tx, float ty);

// Main.TriggerPing: game goi khi cham doi len ban do lon, toa do da chinh xac
typedef void (*PingFn)(V2, void*);
static PingFn g_orig_ping = nullptr;
static void hook_TriggerPing(V2 pos, void* method) {
    if (g_orig_ping) g_orig_ping(pos, method);
    if (g_tp_enabled) {
        TeleportToTile(pos.x, pos.y);
        g_tp_pending = true;   // dong ban do o tick sau
    }
}

static bool FreezeNpc(void* npc);             // fwd
static int VeinOreAt(int32_t x, int32_t y);    // fwd
static void VeinMine(int32_t x, int32_t y, int ore);
static void AutoFish(void* self);

static bool IgnoredAI(void* npc, void* method);   // fwd

// NPC.AI: bo qua AI cua quai dang bi dong bang (va cham, mien thuong van chay)
typedef void (*SelfFn)(void*, void*);
static SelfFn g_orig_npcai = nullptr;
static void hook_NpcAI(void* self, void* method) {
    if (g_freeze_enabled && FreezeNpc(self)) return;
    if (g_ignore_enabled && g_orig_npcai && IgnoredAI(self, method)) return;
    if (g_orig_npcai) g_orig_npcai(self, method);
}

// Main.UpdateTimeRate: game dat dayRate (ngu = 5), sau do tang len theo thanh keo
typedef void (*TimeFn)(void*);
static TimeFn g_orig_timerate = nullptr;
static void WorldAction(int action);   // fwd
static void BuildTick();
static void hook_UpdateTimeRate(void* method) {
    if (g_world_action) { int a = g_world_action; g_world_action = 0; WorldAction(a); }
    BuildTick();
    if (g_orig_timerate) g_orig_timerate(method);
    if (g_freeze_time && g_main_class && il2::f_field_static_set) {   // dayRate = 0: dong ho dung
        static void* f_stop = nullptr;
        if (!f_stop) f_stop = Field(g_main_class, "dayRate");
        int32_t zero = 0;
        if (f_stop) il2::f_field_static_set(f_stop, &zero);
        return;
    }
    if (!g_sleep_enabled || !g_main_class || !g_player_class || !il2::f_field_static_set) return;
    static void *f_sleep = nullptr, *f_rate = nullptr;
    if (!f_sleep) f_sleep = Field(g_player_class, "sleeping");
    if (!f_rate) f_rate = Field(g_main_class, "dayRate");
    void* me = GetLocalPlayer();
    if (!me || !f_sleep || !f_rate) return;
    uint8_t helper[64] = {0};                    // PlayerSleepingHelper, byte dau = isSleeping
    il2::f_field_get_value(me, f_sleep, helper);
    if (!helper[0]) return;
    int32_t rate = g_sleep_rate;
    il2::f_field_static_set(f_rate, &rate);
}

// ----- tab World -----
static void SetMainStatic(const char* name, void* value) {
    if (!g_main_class || !il2::f_field_static_set) return;
    void* f = Field(g_main_class, name);
    if (f) il2::f_field_static_set(f, value);
}

static void SetClock(bool day, double time) {
    uint8_t d = day ? 1 : 0;
    SetMainStatic("dayTime", &d);
    SetMainStatic("time", &time);
}

static void WorldAction(int action) {
    if (!g_il2_base) return;
    auto run = [](uint64_t rva) { ((void (*)(void*))(g_il2_base + rva))(nullptr); };
    auto runBool = [](uint64_t rva, uint8_t v) { ((void (*)(uint8_t, void*))(g_il2_base + rva))(v, nullptr); };
    auto invade = [](int32_t type) { ((void (*)(int32_t, void*))(g_il2_base + 0x1118268ULL))(type, nullptr); };
    uint8_t on = 1, off = 0;
    float wind = 0.0f;
    int32_t none = 0;
    switch (action) {
    case 1: SetClock(true, 0.0); break;
    case 2: SetClock(true, 27000.0); break;
    case 3: SetClock(false, 0.0); break;
    case 4: SetClock(false, 16200.0); break;
    case 5: ((void (*)(uint8_t, uint64_t, uint8_t, void*))(g_il2_base + 0x1118A74ULL))(0, 0, 0, nullptr); break;  // StartRain
    case 6: runBool(0x11189D4ULL, 1); break;                  // StopRain
    case 7: run(0xC63B38ULL); break;                          // StartSandstorm
    case 8: run(0xC63AECULL); break;                          // StopSandstorm
    case 9: SetMainStatic("windSpeedTarget", &wind); break;
    case 10: wind = 0.8f; SetMainStatic("windSpeedTarget", &wind); break;
    case 11: SetClock(false, 0.0); SetMainStatic("bloodMoon", &on); break;
    case 12: SetClock(true, 0.0); SetMainStatic("eclipse", &on); break;
    case 13: SetClock(false, 0.0); run(0x10488C8ULL); break;   // startPumpkinMoon
    case 14: SetClock(false, 0.0); run(0x1048AC0ULL); break;   // startSnowMoon
    case 15: invade(1); break;                                 // Goblin
    case 16: invade(2); break;                                 // Frost Legion
    case 17: invade(3); break;                                 // Pirates
    case 18: invade(4); break;                                 // Martians
    case 19: runBool(0x1119434ULL, 1); break;                  // StartSlimeRain
    case 20: ((uint8_t (*)(uint8_t, void*))(g_il2_base + 0x173005CULL))(0, nullptr); break;   // dropMeteor
    case 21: run(0x1909338ULL); break;                         // TriggerLunarApocalypse
    case 22: run(0xC39828ULL); break;                          // Party
    case 23: run(0xC5F490ULL); break;                          // Lantern Night
    case 24:
        SetMainStatic("bloodMoon", &off); SetMainStatic("eclipse", &off);
        run(0x10487A8ULL);                                     // stopMoonEvent
        SetMainStatic("invasionType", &none); SetMainStatic("invasionSize", &none);
        runBool(0x10D1C1CULL, 1); runBool(0x11189D4ULL, 1); run(0xC63AECULL);
        break;
    case 25: run(0x15F5A38ULL); break;                         // Chest.SetupTravelShop
    default: break;
    }
}

static int TileTypeAt(int32_t x, int32_t y);
// loai gach nhiem nao dang bi chan lan
static bool SpreadBlocked(int ty) {
    static const int corrupt[] = {23, 24, 25, 32, 112, 163, 398, 400, 661};
    static const int crimson[] = {199, 200, 201, 203, 205, 234, 352, 399, 401, 662};
    static const int hallow[]  = {109, 110, 113, 115, 116, 117, 164, 402, 403, 492};
    if (g_stop_corrupt) for (int v : corrupt) if (v == ty) return true;
    if (g_stop_crimson) for (int v : crimson) if (v == ty) return true;
    if (g_stop_hallow)  for (int v : hallow)  if (v == ty) return true;
    return false;
}
static bool AnySpreadStop() { return g_stop_corrupt || g_stop_crimson || g_stop_hallow; }

typedef void (*HardFn)(int32_t, int32_t, int32_t, void*);
static HardFn g_orig_hard = nullptr;
static void hook_HardUpdate(int32_t i, int32_t j, int32_t type, void* method) {
    if (AnySpreadStop() && SpreadBlocked(type)) return;
    if (g_orig_hard) g_orig_hard(i, j, type, method);
}
typedef void (*TileUpFn)(int32_t, int32_t, uint8_t, int32_t, void*);
static TileUpFn g_orig_over = nullptr, g_orig_under = nullptr;
static void hook_OverTile(int32_t i, int32_t j, uint8_t spawns, int32_t dist, void* method) {
    if (AnySpreadStop() && SpreadBlocked(TileTypeAt(i, j))) return;
    if (g_orig_over) g_orig_over(i, j, spawns, dist, method);
}
static void hook_UnderTile(int32_t i, int32_t j, uint8_t spawns, int32_t dist, void* method) {
    if (AnySpreadStop() && SpreadBlocked(TileTypeAt(i, j))) return;
    if (g_orig_under) g_orig_under(i, j, spawns, dist, method);
}

typedef void (*VoidFn)(void*);
static VoidFn g_orig_world = nullptr, g_orig_spawn = nullptr;
static void hook_UpdateWorld(void* method) {
    int n = g_grow_enabled ? (g_grow_rate < 1 ? 1 : (g_grow_rate > 20 ? 20 : g_grow_rate)) : 1;
    for (int k = 0; k < n && g_orig_world; k++) g_orig_world(method);
}
static void hook_SpawnNPC(void* method) {
    if (!g_nospawn_enabled && g_orig_spawn) g_orig_spawn(method);
}
#define WORLD_HOOKS(X) \
    X(g_orig_hard, hook_HardUpdate, 0x18ABA84ULL, "hardUpdateWorld") \
    X(g_orig_over, hook_OverTile, 0x18B99C8ULL, "OvergroundTile") \
    X(g_orig_under, hook_UnderTile, 0x18C16ECULL, "UndergroundTile") \
    X(g_orig_world, hook_UpdateWorld, 0x18B74F4ULL, "UpdateWorld") \
    X(g_orig_spawn, hook_SpawnNPC, 0x12C7888ULL, "SpawnNPC")
static void* AimHookOne(void* fn, void* repl, void** orig, const char* tag);   // fwd
static void WorldHooksInstall(uintptr_t base) {
#define WORLD_INSTALL(orig, repl, rva, tag) \
    if (!orig && !AimHookOne((void*)(base + rva), (void*)repl, (void**)&orig, tag)) LOGE("World: hook that bai %s", tag);
    WORLD_HOOKS(WORLD_INSTALL)
#undef WORLD_INSTALL
}

// Item.NewItem (3 ban): tra ve o "rong" 400 khi mod dang xay. 16 tham so de chuyen nguyen ven ca stack
typedef intptr_t (*ManyFn)(intptr_t, intptr_t, intptr_t, intptr_t, intptr_t, intptr_t, intptr_t, intptr_t,
                           intptr_t, intptr_t, intptr_t, intptr_t, intptr_t, intptr_t, intptr_t, intptr_t);
#define DROP_BLOCK(n) \
    static ManyFn g_orig_newitem##n = nullptr; \
    static intptr_t hook_NewItem##n(intptr_t a, intptr_t b, intptr_t c, intptr_t d, intptr_t e, intptr_t f, intptr_t g, intptr_t h, \
                                    intptr_t i, intptr_t j, intptr_t k, intptr_t l, intptr_t m, intptr_t o, intptr_t p, intptr_t q) { \
        if (g_no_drops) return 400; \
        return g_orig_newitem##n(a, b, c, d, e, f, g, h, i, j, k, l, m, o, p, q); \
    }
DROP_BLOCK(1)
DROP_BLOCK(2)
DROP_BLOCK(3)

// thanh icon buff: hien 3.5 giay sau khi bat Full Buff roi an (buff van con)
static bool BuffIconsHidden() {
    static double since = 0.0;
    if (!g_buff_enabled) { since = 0.0; return false; }
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    double now = ts.tv_sec + ts.tv_nsec * 1e-9;
    if (since == 0.0) since = now;
    return now - since > 3.5;
}
static SelfFn g_orig_guibuffs = nullptr, g_orig_resbuffs = nullptr;
static void hook_GUIBuffsDraw(void* self, void* method) {
    if (!BuffIconsHidden() && g_orig_guibuffs) g_orig_guibuffs(self, method);
}
static void hook_ResourceBuffs(void* self, void* method) {
    if (!BuffIconsHidden() && g_orig_resbuffs) g_orig_resbuffs(self, method);
}

// WorldGen.KillWall: khi bua pha 1 tuong, pha luon vung xung quanh (theo co Area Mining)
typedef void (*WallFn)(int32_t, int32_t, uint8_t, void*);
static WallFn g_orig_wall = nullptr;
static void hook_KillWall(int32_t x, int32_t y, uint8_t fail, void* method) {
    if (!g_orig_wall) return;
    g_orig_wall(x, y, fail, method);
    if (!g_area_enabled || !g_local_using || fail) return;
    int n = g_area_size < 2 ? 2 : (g_area_size > 10 ? 10 : g_area_size);
    int lo = -(n - 1) / 2;
    for (int dx = lo; dx < lo + n; dx++)
        for (int dy = lo; dy < lo + n; dy++)
            if ((dx || dy) && x + dx > 5 && y + dy > 5) g_orig_wall(x + dx, y + dy, 0, method);
}

static int TileTypeAt(int32_t x, int32_t y);   // fwd

static bool ProjIsNormal(int idx);   // fwd

// Projectile.NewProjectile: ban them vai vien toa hinh quat
typedef int32_t (*NewProjFn)(void*, float, float, float, float, int32_t, int32_t, float, int32_t,
                             float, float, float, void*, void*);
static NewProjFn g_orig_newproj = nullptr;
static int32_t hook_NewProjectile(void* src, float x, float y, float sx, float sy, int32_t type, int32_t dmg,
                                  float kb, int32_t owner, float a0, float a1, float a2, void* mod, void* method) {
    int32_t idx = g_orig_newproj(src, x, y, sx, sy, type, dmg, kb, owner, a0, a1, a2, mod, method);
    if (g_split_enabled && g_local_using && dmg > 0 && (sx != 0.0f || sy != 0.0f) && ProjIsNormal(idx)) {
        int n = g_split_count < 2 ? 2 : (g_split_count > 9 ? 9 : g_split_count);
        for (int k = 1; k < n; k++) {
            float ang = 0.11f * (float)((k + 1) / 2) * ((k & 1) ? 1.0f : -1.0f);
            float c = cosf(ang), s = sinf(ang);
            g_orig_newproj(src, x, y, sx * c - sy * s, sx * s + sy * c, type, dmg, kb, owner, a0, a1, a2, mod, method);
        }
    }
    return idx;
}

// Player.PickTile: dao them cac o xung quanh bang chinh ham cua game
typedef void (*PickFn)(void*, int32_t, int32_t, int32_t, int32_t, void*);
static PickFn g_orig_pick = nullptr;
static void AreaMine(void* self, int32_t x, int32_t y, int32_t power, int32_t dmg, void* method);
static void hook_PickTile(void* self, int32_t x, int32_t y, int32_t power, int32_t dmg, void* method) {
    if (!g_orig_pick) return;
    bool local = self == GetLocalPlayer();
    int ore = (g_vein_enabled && local) ? VeinOreAt(x, y) : -1;   // nho loai quang truoc khi dao
    g_orig_pick(self, x, y, power, dmg, method);
    if (ore >= 0 && VeinOreAt(x, y) != ore) VeinMine(x, y, ore);   // o goc da vo
    if (g_area_enabled && local) AreaMine(self, x, y, power, dmg, method);
}

// CraftLocally(recipe, quickCraft, sources, ingredients): lam rong danh sach nguyen lieu
static GenFn g_o_CraftLocal = nullptr;
static intptr_t hk_CraftLocal(intptr_t a, intptr_t b, intptr_t c, intptr_t d, intptr_t e) {
    if (g_craft_enabled && d) *(int32_t*)(d + 0x18) = 0;   // List<T>._size
    return g_o_CraftLocal ? g_o_CraftLocal(a, b, c, d, e) : 0;
}

static void hook_PlayerUpdateInner(void* self, int32_t i);
static void hook_PlayerUpdate(void* self, int32_t i) {
    float ox = 0.0f, oy = 0.0f;
    bool have = PowerPrePos(self, &ox, &oy);
    hook_PlayerUpdateInner(self, i);
    SurvivalPost(self);
    PowerPost(self, have, ox, oy);
}

static void hook_PlayerUpdateInner(void* self, int32_t i) {
    SurvivalTick(self);
    if (AimOn() && g_aim_orig_pupd &&
        __atomic_load_n(&g_aim_valid_atomic, __ATOMIC_RELAXED)) {
        if (__atomic_load_n(&g_aim_aff_ok, __ATOMIC_RELAXED) != 1 || ++g_aim_calib_timer >= 120u)
            AimCalibrate();
        AimGameTickWriteMouse();
    }
    if (g_aim_orig_pupd) g_aim_orig_pupd(self, i);
}

// Quet NPC moi frame, tim dich gan nhat (kem player center). Chay tren render
// thread, dung cung co che chan loi siglongjmp nhu ESP (cung thread, khong long).
static bool TileSolidAt(int32_t tx, int32_t ty);   // fwd: dung de doan diem roi
static bool EnsureSummonReady();

// duong dan tu (x0,y0) toi (x1,y1) co bi gach chan khong
static bool AimRayClear(float x0, float y0, float x1, float y1) {
    float dx = x1 - x0, dy = y1 - y0;
    int n = (int)(sqrtf(dx * dx + dy * dy) / 12.0f);
    for (int k = 1; k < n; k++) {
        float f = (float)k / (float)n;
        if (TileSolidAt((int32_t)((x0 + dx * f) / 16.0f), (int32_t)((y0 + dy * f) / 16.0f))) return false;
    }
    return true;
}
// dich bat tu / dang mien sat thuong: ban vao khong mat mau
static bool AimImmune(void* npc) {
    static void *f_no = nullptr, *f_im = nullptr;
    if (!f_no && g_npc_class) f_no = il2::find_field_fuzzy(g_npc_class, "dontTakeDamage");
    if (!f_im && g_npc_class) f_im = il2::find_field_fuzzy(g_npc_class, "immortal");
    uint8_t a = 0, b = 0;
    if (f_no) ReadU8(npc, f_no, &a);
    if (f_im) ReadU8(npc, f_im, &b);
    return a || b;
}
// thay duoc = nam trong man hinh va ho tam hoac dinh dau
static bool AimCanSee(float pcx, float pcy, float wx, float wy, float h, V2 cam, float zx, float zy) {
    ImVec2 ds = ImGui::GetIO().DisplaySize;
    float sx = (wx - cam.x) * zx, sy = (wy - cam.y) * zy;
    if (sx < -200.0f || sy < -200.0f || sx > ds.x + 200.0f || sy > ds.y + 200.0f) return false;
    if (g_aim_wall) return true;
    return AimRayClear(pcx, pcy, wx, wy) || AimRayClear(pcx, pcy, wx, wy - h * 0.4f);
}

static void AimScan(void) {
    if (!AimOn() || show_exit_confirm || IsInGameMenu()) {
        AimSetTarget(0, 0.0f, 0.0f);
        g_aim_scr_valid = false;
        __atomic_store_n(&g_aim_mouse_valid_atomic, 0, __ATOMIC_RELAXED);
        return;
    }
    static int s_aim_faults = 0;
    static double s_aim_last_fault = -999.0;
    if (s_aim_faults >= 5) {
        if (ImGui::GetTime() - s_aim_last_fault > 5.0) s_aim_faults = 0;
        else { AimSetTarget(0, 0.0f, 0.0f); g_aim_scr_valid = false; return; }
    }
    if (sigsetjmp(g_esp_jmp, 1) != 0) {
        s_aim_faults++;
        s_aim_last_fault = ImGui::GetTime();
        AimSetTarget(0, 0.0f, 0.0f);
        g_aim_scr_valid = false;
        LOGE("Aim: chan loi doc nho thu %d (sig %d)", s_aim_faults, (int)g_fault_sig);
        g_fault_sig = 0;
        return;
    }
    g_in_esp_scan = 1;
    float pcx = 0.0f, pcy = 0.0f;
    do {
        if (!EspInitRuntime()) break;
        EnsureSummonReady();   // can WorldGen.SolidTile de biet dich co bi che
        // v3.46: fallback khi hook Player.Update that bai — calib + ghi mouse tu
        // render thread (du aim chi dut khi ngon tay giu yen, van tot hon khong)
        if (!g_aim_pupd_hooked && g_aim_orig_mw && g_main_mousex_field && g_main_mousey_field &&
            il2::f_field_static_get && il2::f_field_static_set) {
            if (__atomic_load_n(&g_aim_aff_ok, __ATOMIC_RELAXED) != 1 || ++g_aim_calib_timer >= 120u)
                AimCalibrate();
        }
        if (!GetPlayerCenter(&pcx, &pcy)) break;
        void* arr = nullptr;
        il2::f_field_static_get(g_main_npc_field, &arr);
        if (!arr) break;
        void* npcData = nullptr; int npcLen = 0;
        if (!ReadArrayHeader(arr, g_npc_arr_class, &npcData, &npcLen)) break;
        V2 cam = GetCam();
        V2 zoomV = GetZoom();
        float zx = zoomV.x > 0.01f ? zoomV.x : 1.0f;
        float zy = zoomV.y > 0.01f ? zoomV.y : 1.0f;

        float best_d2 = g_aim_range_px * g_aim_range_px;   // v3.55: ban kinh tuy chinh
        float bwx = 0.0f, bwy = 0.0f, bww = 0.0f, bwh = 0.0f;
        float bvx = 0.0f, bvy = 0.0f;
        int   bi = -1;
        bool found = false;

        // v3.55: KHOA MUC TIEU — giu dich dang ngam den khi chet hoac ra khoi
        // 1.3x ban kinh. Chi doi dich moi neu gan hon 2.5 lan dich hien tai
        // (chong rung giua 2 dich gan nhau — nguyen nhan chinh cua "khong dinh").
        static int s_lock_i = -1;
        static float s_svx = 0.0f, s_svy = 0.0f;    // v3.56: van toc lam muot cua dich bi khoa
        static float s_last_lx = 0.0f, s_last_ly = 0.0f;  // v3.57: vi tri dich khoa frame truoc
        static float s_rvx = 0.0f, s_rvy = 0.0f;          // v3.59: vel tho frame truoc (tinh gia toc)
        static uint8_t s_rvel_ok = 0;
        static float s_acc_x = 0.0f, s_acc_y = 0.0f;      // v3.59: gia toc lam muot (px/tick^2)
        static double s_scan_t = 0.0;                      // v3.59: gio thuc giua 2 lan quet
        static float g_shoot_spd = 6.5f;                   // v3.59: shootSpeed vu khi dang cam (px/tick)
        static double s_spd_chk_t = 0.0;
        static void* s_f_useammo = nullptr;
        static int32_t s_use_ammo = 40;   // 40 = ten, 97 = dan, khac = bay thang
        struct timespec ts59; clock_gettime(CLOCK_MONOTONIC, &ts59);
        double now59 = (double)ts59.tv_sec + (double)ts59.tv_nsec * 1e-9;
        float dt_ticks = (float)(now59 - s_scan_t) * 60.0f;
        if (!(dt_ticks > 0.2f) || dt_ticks > 12.0f) dt_ticks = 1.0f;
        s_scan_t = now59;
        // v3.59: toc do dan THEO VU KHI DANG CAM (Item.shootSpeed, px/tick)
        if (now59 - s_spd_chk_t > 0.5) {
            s_spd_chk_t = now59;
            if (!g_f_helditem && g_player_class) g_f_helditem = il2::find_field_fuzzy(g_player_class, "HeldItem");
            if (!g_f_shootspd && g_item_class) g_f_shootspd = il2::find_field_fuzzy(g_item_class, "shootSpeed");
            void* pl59 = GetLocalPlayer();
            void* held59 = nullptr;
            if (pl59 && g_f_helditem && ReadRef(pl59, g_f_helditem, &held59) && held59 && g_f_shootspd) {
                float sp59 = 0.0f;
                ReadF1(held59, g_f_shootspd, &sp59);
                if (sp59 > 1.5f && sp59 < 30.0f) g_shoot_spd = sp59;
                if (!s_f_useammo && g_item_class) s_f_useammo = il2::find_field_fuzzy(g_item_class, "useAmmo");
                if (s_f_useammo) ReadI32(held59, s_f_useammo, &s_use_ammo);
            }
        }
        if (s_lock_i >= 0 && s_lock_i < npcLen) {
            void* npc = ((void**)npcData)[s_lock_i];
            if (npc && ((uintptr_t)npc & 0x7) == 0 && (uintptr_t)npc >= 0x10000) {
                void* k = *(void**)npc;
                if (!il2::f_class_is_assignable || !g_npc_class ||
                    (k && il2::f_class_is_assignable(g_npc_class, k))) {
                    uint8_t active = 0; int32_t life = 0;
                    uint8_t town = 0, fr = 0;
                    if (g_f_townnpc) ReadU8(npc, g_f_townnpc, &town);
                    if (g_f_friendly) ReadU8(npc, g_f_friendly, &fr);
                    if (ReadU8(npc, g_f_active, &active) && active &&
                        ReadI32(npc, g_f_life, &life) && life > 0 && !town && !fr) {
                        V2 pos = {0.0f, 0.0f};
                        if (ReadF2(npc, g_f_pos, &pos) && pos.x == pos.x && pos.y == pos.y) {
                            int32_t w = 0, h = 0;
                            ReadI32(npc, g_f_width, &w);
                            ReadI32(npc, g_f_height, &h);
                            if (w > 0 && h > 0 && w <= 8192 && h <= 8192) {
                                float wx = pos.x + w * 0.5f, wy = pos.y + h * 0.5f;
                                float ddx = wx - pcx, ddy = wy - pcy;
                                float hys = g_aim_range_px * 1.3f;
                                if (ddx * ddx + ddy * ddy < hys * hys &&
                                    !AimImmune(npc) && AimCanSee(pcx, pcy, wx, wy, (float)h, cam, zx, zy)) {
                                    best_d2 = ddx * ddx + ddy * ddy;
                                    bi = s_lock_i;
                                    bwx = wx; bwy = wy;
                                    bww = (float)w; bwh = (float)h;
                                    if (g_f_vel) { V2 vel = {0.0f, 0.0f}; ReadF2(npc, g_f_vel, &vel); bvx = vel.x; bvy = vel.y; }
                                    found = true;
                                }
                            }
                        }
                    }
                }
            }
        }
        if (!found) s_lock_i = -1;

        for (int i = 0; i < npcLen; i++) {
            void* npc = ((void**)npcData)[i];
            if (!npc) continue;
            if (((uintptr_t)npc & 0x7) != 0 || (uintptr_t)npc < 0x10000) continue;
            if (il2::f_class_is_assignable && g_npc_class) {
                void* k = *(void**)npc;
                if (!k || !il2::f_class_is_assignable(g_npc_class, k)) continue;
            }
            uint8_t active = 0;
            if (!ReadU8(npc, g_f_active, &active) || !active) continue;
            int32_t life = 0;
            if (!ReadI32(npc, g_f_life, &life) || life <= 0) continue;
            uint8_t town = 0; ReadU8(npc, g_f_townnpc, &town);
            uint8_t fr = 0;   if (g_f_friendly) ReadU8(npc, g_f_friendly, &fr);
            if (town || fr) continue;
            int32_t type = 0, netID = 0;
            ReadI32(npc, g_f_type, &type);
            ReadI32(npc, g_f_netid, &netID);
            if (netID <= 0) netID = type;
            if (GetSetBool(g_set_critter, netID) ||
                InIdList(kCritterIds, sizeof(kCritterIds) / sizeof(int), netID)) continue;
            if (GetSetBool(g_set_projnpc, netID)) continue;

            V2 pos = {0.0f, 0.0f};
            if (!ReadF2(npc, g_f_pos, &pos)) continue;
            if (!(pos.x == pos.x) || !(pos.y == pos.y)) continue;
            int32_t w = 0, h = 0;
            ReadI32(npc, g_f_width, &w);
            ReadI32(npc, g_f_height, &h);
            if (w <= 0 || h <= 0 || w > 8192 || h > 8192) continue;

            float wx = pos.x + w * 0.5f, wy = pos.y + h * 0.5f;
            float dx = wx - pcx, dy = wy - pcy;
            float d2 = dx * dx + dy * dy;
            // v3.55: khi da khoa dich, chi doi neu dich moi gan hon 2.5 lan
            float switch_d2 = (bi >= 0) ? best_d2 * 0.65f : best_d2;
            if (d2 < switch_d2 && !AimImmune(npc) && AimCanSee(pcx, pcy, wx, wy, (float)h, cam, zx, zy)) {
                best_d2 = d2; bi = i;
                bwx = wx; bwy = wy; bww = (float)w; bwh = (float)h;
                if (g_f_vel) { V2 vel = {0.0f, 0.0f}; ReadF2(npc, g_f_vel, &vel); bvx = vel.x; bvy = vel.y; }
                found = true;
            }
        }
        if (found) {
            // v3.57: doan huong di chuyen chinh xac hon —
            //  (a) moi khoa => dat van toc gan day;
            //  (b) slot NPC bi tai su dung boi dich khac (vi tri nhay >600px
            //      giua 2 frame lien tiep) => dat lai van toc;
            //  (c) dich QUAY DAU (van toc nguoc chieu vs van toc lam muot)
            //      => dat lai ngay thay vi trung binh lag di sau;
            //  (d) binh thuong lam muot EMA 0.55/0.45.
            if (bi != s_lock_i) {
                s_svx = bvx; s_svy = bvy;
                s_last_lx = bwx; s_last_ly = bwy;
                s_rvx = bvx; s_rvy = bvy; s_rvel_ok = 0;
                s_acc_x = 0.0f; s_acc_y = 0.0f;
            } else {
                float jx = bwx - s_last_lx, jy = bwy - s_last_ly;
                s_last_lx = bwx; s_last_ly = bwy;
                if (jx * jx + jy * jy > 600.0f * 600.0f) {
                    s_svx = bvx; s_svy = bvy;
                    s_rvx = bvx; s_rvy = bvy; s_rvel_ok = 0;
                    s_acc_x = 0.0f; s_acc_y = 0.0f;
                } else if (s_svx * bvx + s_svy * bvy < 0.0f &&
                           bvx * bvx + bvy * bvy > 0.25f) {
                    s_svx = bvx; s_svy = bvy;
                    s_rvx = bvx; s_rvy = bvy; s_rvel_ok = 0;
                    s_acc_x = 0.0f; s_acc_y = 0.0f;
                } else {
                    // v3.58: dich nhanh (|v| > 3 px/tick) => EMA nang hon
                    float w = (bvx * bvx + bvy * bvy) > 9.0f ? 0.72f : 0.45f;
                    s_svx = s_svx * (1.0f - w) + bvx * w;
                    s_svy = s_svy * (1.0f - w) + bvy * w;
                    // v3.59: gia toc cua dich — bat quy dao cong (dich bay vong)
                    if (s_rvel_ok && dt_ticks > 0.2f) {
                        float arx = (bvx - s_rvx) / dt_ticks;
                        float ary = (bvy - s_rvy) / dt_ticks;
                        if (arx * arx + ary * ary < 0.8f * 0.8f) {
                            s_acc_x = s_acc_x * 0.82f + arx * 0.18f;
                            s_acc_y = s_acc_y * 0.82f + ary * 0.18f;
                        }
                    } else {
                        s_rvel_ok = 1;
                    }
                    s_rvx = bvx; s_rvy = bvy;
                }
            }
            s_lock_i = bi;
        }

        g_aim_npc = found ? ((void**)npcData)[s_lock_i] : nullptr;
        if (found) {
            // ngam thang vao tam dich (khong doan huong): chuot nam dung tren dich
            // nen yoyo / Zenith cung tu bay toi dung khoang cach
            float px = bwx, py = bwy;
            float pex = bwx, pey = bwy;
            AimSetTarget(1, px, py);
            g_aim_scr_x = (bwx - cam.x) * zx;
            g_aim_scr_y = (bwy - cam.y) * zy;
            g_aim_scr_w = bww * zx * ESP_BOX_SCALE_W;
            g_aim_scr_h = bwh * zy * ESP_BOX_SCALE_H;
            g_aim_pscr_x = (pcx - cam.x) * zx;
            g_aim_pscr_y = (pcy - cam.y) * zy;
            g_aim_pred_scr_x = (pex - cam.x) * zx;
            g_aim_pred_scr_y = (pey - cam.y) * zy;
            g_aim_mouse_scr_x = (px - cam.x) * zx;
            g_aim_mouse_scr_y = (py - cam.y) * zy;
            g_aim_scr_valid = true;
            // v3.47: mouse coords bac 2 cho game thread (dung khi chua calib duoc)
            // v3.55: dung vi tri DU DOAN de con tro chuot trung diem dich se den
            {
                AimVec2 ms; ms.x = g_aim_mouse_scr_x; ms.y = g_aim_mouse_scr_y;
                __atomic_store_n(&g_aim_mouse_atomic, AimPack(ms), __ATOMIC_RELAXED);
                __atomic_store_n(&g_aim_mouse_valid_atomic, 1, __ATOMIC_RELAXED);
            }
            if (!g_aim_pupd_hooked) AimGameTickWriteMouse();   // fallback ghi tu render thread
        } else {
            g_aim_pred_scr_x = 0.0f; g_aim_pred_scr_y = 0.0f;
            g_aim_mouse_scr_x = 0.0f; g_aim_mouse_scr_y = 0.0f;
            AimSetTarget(0, 0.0f, 0.0f);
            g_aim_scr_valid = false;
            __atomic_store_n(&g_aim_mouse_valid_atomic, 0, __ATOMIC_RELAXED);
        }
    } while (0);
    g_in_esp_scan = 0;
    // v3.46: log trang thai moi 5s — xem modlog.txt de biet aim co chay khong
    static double s_aim_status_t = 0.0;
    double now3 = ImGui::GetTime();
    if (AimOn() && now3 - s_aim_status_t > 5.0) {
        s_aim_status_t = now3;
        AimVec2 tg = AimTargetGet();
        LOGI("Aim status: target=%s w=(%.0f,%.0f) | MW=%d MW2=%d Pupd=%d Ichk=%d GS=%d calib=%d",
             g_aim_scr_valid ? "CO" : "KHONG", tg.x, tg.y,
             g_aim_orig_mw ? 1 : 0, g_aim_orig_mw2 ? 1 : 0,
             g_aim_pupd_hooked ? 1 : 0, g_aim_ichk_hooked ? 1 : 0,
             (g_gs_mousex_field && g_gs_mousey_field) ? 1 : 0,
             (int)__atomic_load_n(&g_aim_aff_ok, __ATOMIC_RELAXED));
    }
}

// Cai hook get_MouseWorld / get_MouseWorld2 (1 lan). Uu tien methodPointer doc
// tu Il2CppMethodInfo (offset 0), kiem tra bang dladdr con thuoc libil2cpp; neu
// khong duoc thi dung base + RVA lay tu dump.cs cua dung ban game nay.
static void* AimHookOne(void* fn, void* repl, void** orig, const char* tag);   // v3.47: fwd
static void WorldHooksInstall(uintptr_t base);

static void AimEnsureHooks(void) {
    if (g_aim_hook_done) return;
    if (!EspInitRuntime() || !g_main_class || !il2::f_method_from_name) return;
    static int s_aim_tries = 0;
    if (++s_aim_tries > 600) { g_aim_hook_done = true; LOGE("Aim: bo cuoc hook sau 600 lan thu"); return; }

    if (!sh_func_addr_api || !sh_sym_addr_api) {
        void* shh = dlopen("libshadowhook.so", RTLD_LAZY | RTLD_GLOBAL);
        if (shh) {
            if (!sh_func_addr_api) sh_func_addr_api = (AimHookApi)dlsym(shh, "shadowhook_hook_func_addr");
            if (!sh_sym_addr_api)  sh_sym_addr_api  = (AimHookApi)dlsym(shh, "shadowhook_hook_sym_addr");
            if (!sh_get_errno)     sh_get_errno     = (int (*)(void))dlsym(shh, "shadowhook_get_errno");
            if (!sh_errno_var)     sh_errno_var     = (int*)dlsym(shh, "shadowhook_errno");
        }
        if (s_aim_tries == 1)
            LOGI("Aim: shadowhook API func_addr=%s sym_addr=%s",
                 sh_func_addr_api ? "CO" : "KHONG", sh_sym_addr_api ? "CO" : "KHONG");
    }

    void* h = dlopen("libil2cpp.so", RTLD_LAZY | RTLD_GLOBAL);
    if (!h) { if (s_aim_tries == 1) LOGE("Aim: khong mo duoc libil2cpp.so"); return; }
    void* basesym = dlsym(h, "il2cpp_domain_get");
    Dl_info di; memset(&di, 0, sizeof(di));
    if (!basesym || !dladdr(basesym, &di) || !di.dli_fbase) { return; }
    uintptr_t base = (uintptr_t)di.dli_fbase;

    void* fn1 = nullptr;
    void* m1 = il2::f_method_from_name(g_main_class, "get_MouseWorld", 0);
    if (m1) {
        Dl_info d1; memset(&d1, 0, sizeof(d1));
        void* p = *(void**)m1;
        if (p && dladdr(p, &d1) && d1.dli_fbase == di.dli_fbase) fn1 = p;
    }
    if (!fn1) fn1 = (void*)(base + 0x10164E8ULL);   // RVA get_MouseWorld (dump.cs)

    void* fn2 = nullptr;
    void* m2 = il2::f_method_from_name(g_main_class, "get_MouseWorld2", 0);
    if (m2) {
        Dl_info d2; memset(&d2, 0, sizeof(d2));
        void* p2 = *(void**)m2;
        if (p2 && dladdr(p2, &d2) && d2.dli_fbase == di.dli_fbase) fn2 = p2;
    }
    if (!fn2) fn2 = (void*)(base + 0x1016610ULL);   // RVA get_MouseWorld2 (dump.cs)

    void* fn3 = nullptr;
    if (g_player_class) {
        void* m3 = il2::f_method_from_name(g_player_class, "Update", 1);
        if (m3) {
            Dl_info d3; memset(&d3, 0, sizeof(d3));
            void* p3 = *(void**)m3;
            if (p3 && dladdr(p3, &d3) && d3.dli_fbase == di.dli_fbase) fn3 = p3;
        }
    }
    if (!fn3) fn3 = (void*)(base + 0x12F5B70ULL);   // RVA Player.Update(int i) (dump.cs)
    // v3.52: Player.ItemCheck() — 0 tham so, co that trong dump.cs (RVA 0x1381E98)
    void* fn5 = nullptr;
    if (g_player_class) {
        void* m5 = il2::f_method_from_name(g_player_class, "ItemCheck", 0);
        if (m5) {
            Dl_info d5; memset(&d5, 0, sizeof(d5));
            void* p5 = *(void**)m5;
            if (p5 && dladdr(p5, &d5) && d5.dli_fbase == di.dli_fbase) fn5 = p5;
        }
    }
    if (!fn5) fn5 = (void*)(base + 0x1381E98ULL);   // RVA Player.ItemCheck (dump.cs)

    void* r1 = AimHookOne(fn1, (void*)hook_MouseWorld,   (void**)&g_aim_orig_mw,  "MouseWorld");
    void* r2 = AimHookOne(fn2, (void*)hook_MouseWorld2,  (void**)&g_aim_orig_mw2, "MouseWorld2");
    void* r3 = AimHookOne(fn3, (void*)hook_PlayerUpdate, (void**)&g_aim_orig_pupd, "PlayerUpdate");
    g_aim_pupd_hooked = (r3 != nullptr);
    void* r5 = AimHookOne(fn5, (void*)hook_ItemCheck, (void**)&g_aim_orig_ichk, "ItemCheck");
    g_aim_ichk_hooked = (r5 != nullptr);
    if (!g_orig_hurt &&
        !AimHookOne((void*)(base + 0x1337F9CULL), (void*)hook_Hurt, (void**)&g_orig_hurt, "Hurt"))   // RVA Player.Hurt (dump.cs)
        LOGE("God: hook Player.Hurt that bai");
    if (!g_orig_reset &&
        !AimHookOne((void*)(base + 0x1328F68ULL), (void*)hook_ResetEffects, (void**)&g_orig_reset, "ResetEffects"))
        LOGE("Power: hook ResetEffects that bai");
    if (!g_orig_ammo &&
        !AimHookOne((void*)(base + 0x13EF048ULL), (void*)hook_PickAmmo, (void**)&g_orig_ammo, "PickAmmo"))
        LOGE("Power: hook PickAmmo that bai");
    g_il2_base = base;
#define CRAFT_INSTALL(name, rva) \
    if (!g_o_##name && !AimHookOne((void*)(base + rva), (void*)hk_##name, (void**)&g_o_##name, #name)) \
        LOGE("Craft: hook " #name " that bai");
    CRAFT_INSTALL(EnoughR, 0x16A0BC8ULL)
    CRAFT_INSTALL(EnoughA, 0x16A0F48ULL)
    CRAFT_INSTALL(TimesR, 0x16A10E0ULL)
    CRAFT_INSTALL(TimesA, 0x16A0FA8ULL)
    CRAFT_INSTALL(TileReq, 0x16A0A4CULL)
    CRAFT_INSTALL(EnvReq, 0x16A0A90ULL)
    CRAFT_INSTALL(CanLocal, 0x9BA100ULL)
    CRAFT_INSTALL(CraftLocal, 0x9B9314ULL)
    CRAFT_INSTALL(SkipRespawn, 0x13AA12CULL)
    CRAFT_INSTALL(Drop1, 0xA58ADCULL)
    CRAFT_INSTALL(Drop2, 0xA58E90ULL)
    CRAFT_INSTALL(Drop3, 0xA58F20ULL)
    CRAFT_INSTALL(Drop4, 0xA592B4ULL)
    if (!g_orig_ping &&
        !AimHookOne((void*)(base + 0x10E9EA8ULL), (void*)hook_TriggerPing, (void**)&g_orig_ping, "TriggerPing"))
        LOGE("Teleport: hook TriggerPing that bai");
    if (!g_orig_pick &&
        !AimHookOne((void*)(base + 0x13E1B38ULL), (void*)hook_PickTile, (void**)&g_orig_pick, "PickTile"))
        LOGE("Area mine: hook PickTile that bai");
    if (!g_orig_npcai &&
        !AimHookOne((void*)(base + 0x125F898ULL), (void*)hook_NpcAI, (void**)&g_orig_npcai, "NPC.AI"))
        LOGE("Freeze: hook NPC.AI that bai");
    if (!g_orig_timerate &&
        !AimHookOne((void*)(base + 0x1031F70ULL), (void*)hook_UpdateTimeRate, (void**)&g_orig_timerate, "UpdateTimeRate"))
        LOGE("World: hook UpdateTimeRate that bai");
    WorldHooksInstall(base);
    if (!g_orig_cursor &&
        !AimHookOne((void*)(base + 0x10C0D0CULL), (void*)hook_DrawCursor, (void**)&g_orig_cursor, "DrawCursor"))
        LOGE("Icon: hook DrawInterface_36_Cursor that bai");
    if (!g_orig_newitem1) AimHookOne((void*)(base + 0xF5A388ULL), (void*)hook_NewItem1, (void**)&g_orig_newitem1, "NewItem1");
    if (!g_orig_newitem2) AimHookOne((void*)(base + 0xF5432CULL), (void*)hook_NewItem2, (void**)&g_orig_newitem2, "NewItem2");
    if (!g_orig_newitem3) AimHookOne((void*)(base + 0xF5A5CCULL), (void*)hook_NewItem3, (void**)&g_orig_newitem3, "NewItem3");
    if (!*EquipsOrigSlot() &&
        !AimHookOne((void*)(base + 0x133DC9CULL), (void*)hook_UpdateEquips, EquipsOrigSlot(), "UpdateEquips"))
        LOGE("Vanity: hook UpdateEquips that bai");
    if (!g_orig_newproj &&
        !AimHookOne((void*)(base + 0x14C4944ULL), (void*)hook_NewProjectile, (void**)&g_orig_newproj, "NewProjectile"))
        LOGE("Split: hook NewProjectile that bai");
    if (!g_orig_wall &&
        !AimHookOne((void*)(base + 0x1888040ULL), (void*)hook_KillWall, (void**)&g_orig_wall, "KillWall"))
        LOGE("Area wall: hook KillWall that bai");
    if (!g_orig_guibuffs &&
        !AimHookOne((void*)(base + 0x1A092FCULL), (void*)hook_GUIBuffsDraw, (void**)&g_orig_guibuffs, "GUIBuffs.Draw"))
        LOGE("Buff: hook GUIBuffs.Draw that bai");
    if (!g_orig_resbuffs &&
        !AimHookOne((void*)(base + 0x10B6168ULL), (void*)hook_ResourceBuffs, (void**)&g_orig_resbuffs, "ResourceBuffs"))
        LOGE("Buff: hook DrawInterface_Resources_Buffs that bai");
#undef CRAFT_INSTALL
    if (r1 && r3) {
        g_aim_hook_done = true;
        LOGI("Aim: hook OK (MouseWorld=%p PlayerUpdate=%p ItemCheck=%s MW2=%s gs=%s MI=%s)",
             fn1, fn3, r5 ? "OK" : "FAIL", r2 ? "OK" : "FAIL",
             (g_gs_mousex_field && g_gs_mousey_field) ? "OK" : "THIEU",
             g_gs_mouseinfo_field ? "OK" : "THIEU");
    } else {
        static bool s_logged_fail = false;
        if (!s_logged_fail) { s_logged_fail = true; LOGE("Aim: hook chua OK (r1=%p r2=%p r3=%p) — se thu lai", r1, r2, r3); }
    }
}

// v3.47: hook 1 dia chi — thu func_addr roi sym_addr, cuoi cung la hook thu cong
static void* AimHookOne(void* fn, void* repl, void** orig, const char* tag) {
    void* r = nullptr;
    if (sh_func_addr_api) r = sh_func_addr_api(fn, repl, orig);
    if (!r && sh_sym_addr_api) r = sh_sym_addr_api(fn, repl, orig);
    if (r) return r;
    int e = -1;
    if (sh_get_errno) e = sh_get_errno();
    else if (sh_errno_var) e = *sh_errno_var;
    if (AimManualHook(fn, repl, orig)) {
        LOGI("Aim: hook THU CONG %s OK (target=%p, shadowhook errno=%d)", tag, fn, e);
        return (void*)0x1;   // khac 0 = co hook
    }
    LOGE("Aim: hook %s THAT BAI ca 2 kieu (shadowhook errno=%d)", tag, e);
    return nullptr;
}

// ==================== SUMMON v3.30 ====================
struct SummonEntry { const char* name; int32_t id; };

static void* g_m_npc_newnpc = nullptr;
static bool g_summon_init_tried = false;
static int s_spawn_stagger = 0;
static void* g_npc_homeless_field = nullptr;
static void* g_npc_homedespawn_field = nullptr;
static void* g_npc_hometilex_field = nullptr;
static void* g_npc_hometiley_field = nullptr;
static void* g_worldgen_class = nullptr;
static void* g_m_solidtile = nullptr;
static void* g_m_src_town = nullptr;
static void* g_m_src_natural = nullptr;
static void* g_m_src_boss = nullptr;
static void* g_m_npc_spawnboss = nullptr;      // v3.41: NPC.SpawnBoss(int,int,int,int,float*4)
static void* g_m_npc_spawn_onplayer = nullptr; // v3.41: NPC.SpawnOnPlayer(int,int,float*4)
static void* g_m_updatehome = nullptr;
static void* g_m_npc_setdefaults = nullptr;
static void* g_m_npc_setgivenname = nullptr;
static void* g_m_npc_townuniq = nullptr;
static void* g_f_npc_active = nullptr;
static void* g_f_npc_type = nullptr;
static void* g_f_npc_target = nullptr;
static void* g_f_npc_whoami = nullptr;
static void* g_f_npc_timeleft = nullptr;    // v3.41: keo dai song boss su kien (boss-only)
static void* g_f_npc_variation = nullptr;
static void* g_f_npc_givenname = nullptr;
static void* g_f_npc_shop = nullptr;
static int32_t g_off_whoami = 0;
static int32_t g_off_variation = 0;
static volatile int32_t g_pin_idx = -1;
static volatile int32_t g_pin_type = 0;
static volatile float  g_pin_px = 0.0f, g_pin_py = 0.0f;
static volatile double g_pin_until = 0.0;
static volatile int    g_pin_active = 0;
static int32_t g_off_pos = 0, g_off_act = 0, g_off_typ = 0, g_off_hl = 0, g_off_hdx = 0, g_off_hdy = 0, g_off_hdes = 0;
static char g_dbg_line[192] = {0};
static char g_summon_msg[96] = {0};
static bool g_rescue_enabled = true;

static int32_t ReadStaticI32Field(void* field, int32_t def) {
    if (!field || !il2::f_field_static_get) return def;
    int32_t v = def;
    il2::f_field_static_get(field, &v);
    return (v > 0 && v < 1000000) ? v : def;
}

// v3.39: ghi static field (dung de bat event cho boss su kien)
static void WriteStaticBoolField(void* field, uint8_t v) {
    if (field && il2::f_field_static_set) il2::f_field_static_set(field, &v);
}
static void WriteStaticI32FieldVal(void* field, int32_t v) {
    if (field && il2::f_field_static_set) il2::f_field_static_set(field, &v);
}
static int32_t ReadStaticI32Raw(void* field, int32_t def) {
    if (!field || !il2::f_field_static_get) return def;
    int32_t v = def;
    il2::f_field_static_get(field, &v);
    return v;
}

// v3.39: box spawn du lon theo tung boss (King Slime 98x92, Queen Bee 132x104,
// Golem than 120x150 + dau, Martian Saucer) — tranh boss materialize chui vao dat
// roi khong hoat dong/roi xuyen ban do.
static void BossSpawnBox(int32_t type, int* hw, int* hu) {
    *hw = 4; *hu = 8;
    if (type == 50)       { *hw = 4; *hu = 7;  }   // King Slime
    else if (type == 222) { *hw = 5; *hu = 7;  }   // Queen Bee
    else if (type == 245) { *hw = 4; *hu = 14; }   // Golem (than + dau deo theo)
    else if (type == 392) { *hw = 4; *hu = 10; }   // Martian Saucer
}

// v3.42: da xoa ActivateBossEvent/RestoreBossEvent — khong con boss su kien trong menu
// (Martian Saucer / Frost Moon / Mothron / Dutchman / DD2), khong can bat event nua.

// v3.39: nhom phan than cung 1 boss (ID lay tu NPCID cua game dump)
// -> ESP chi ve 1 khung/boss thay vi ca chuc khung cho wyvern/golem/saucer/Moon Lord.
static int EspGroupHead(int32_t netID) {
    static const int kEspBossGroups[][8] = {
        {7, 8, 9, 0, 0, 0, 0, 0},               // Devourer (worm corrupt) — v3.50 FIX
        {10, 11, 12, 0, 0, 0, 0, 0},            // Giant Worm — v3.50 FIX
        {13, 14, 15, 0, 0, 0, 0, 0},            // Eater of Worlds
        {87, 88, 89, 90, 91, 92, 0, 0},         // Wyvern (dau/chan/than/duoi)
        {113, 114, 0, 0, 0, 0, 0, 0},           // Wall of Flesh + mat
        {127, 128, 129, 130, 131, 0, 0, 0},     // Skeletron Prime + tay
        {134, 135, 136, 139, 0, 0, 0, 0},       // Destroyer + probes
        {245, 246, 247, 248, 249, 0, 0, 0},     // Golem than/dau/2 ban tay
        {262, 263, 264, 0, 0, 0, 0, 0},         // Plantera + tentacles
        {266, 267, 0, 0, 0, 0, 0, 0},           // Brain of Cthulhu + creepers
        {392, 393, 394, 395, 0, 0, 0, 0},       // Martian Saucer (than/ten/cannon/core)
        {396, 397, 398, 399, 400, 0, 0, 0},     // Moon Lord
        {477, 478, 479, 0, 0, 0, 0, 0}          // Mothron + trung + spawn
    };
    for (int gi = 0; gi < (int)(sizeof(kEspBossGroups) / sizeof(kEspBossGroups[0])); gi++)
        for (int ki = 0; ki < 8 && kEspBossGroups[gi][ki]; ki++)
            if (kEspBossGroups[gi][ki] == netID) return kEspBossGroups[gi][0];
    return -1;
}

// v3.40: gop nhom phan than thanh 1 khung BAO CA THE THAN (bounding box dai ra) —
// wyvern/EoW/Destroyer... truoc day chi co o vuong nho o 1 phan, gio box phu ca
// chieudai con boss. Nguon: phan lon nhat lam seed; moi vong hap thu phan than keo
// lien (tam nam trong seed box + margin); lap den khi khong con hap thu duoc.
// Boss cung loai dung xa nhau (khong ket noi chuoi) van giu khung rieng.
// v3.51: gom theo TÊN cho worm nhiều đốt khi netID không nằm trong bảng boss
// (World Feeder name lấy từ Lang theo index khác, không phải 10-12)
static int WormNameGroup(const char* nm) {
    if (!nm || !nm[0]) return 0;
    static const char* kws[] = {
        "worm", "feeder", "devourer", "serpent", "digger", "tunneler",
        "eater of worlds", "wyvern", "leech", "crawler"
    };
    bool match = false;
    for (int i = 0; i < (int)(sizeof(kws) / sizeof(kws[0])); i++) {
        if (il2::ContainsCI(nm, kws[i])) { match = true; break; }
    }
    if (!match) return 0;
    uint32_t h = 2166136261u;
    for (const char* p = nm; *p; p++) { h ^= (uint8_t)*p; h *= 16777619u; }
    return -(int)(h & 0x3FFFFFFF) - 1;   // group âm, khác 0
}
static void DedupeEspTargets(float zoom) {
    int n = (int)g_esp_targets.size();
    if (n <= 1) return;
    if (n > 200) n = 200;
    int grp[256];
    uint8_t done[256];
    memset(done, 0, sizeof(done));
for (int i = 0; i < n; i++) {
    int32_t id = g_esp_targets[i].net_id;
    int g = (id > 0) ? EspGroupHead(id) : -1;
    static const int16_t kWorm[][2] = {{7,9},{10,12},{13,15},{39,41},{87,92},{95,97},{98,100},
        {117,119},{134,136},{402,404},{412,414},{454,459},{510,512},{513,515},{621,623}};
    for (const auto& r : kWorm)
        if (id >= r[0] && id <= r[1]) { g = r[0]; break; }
    if (g < 0) g = WormNameGroup(g_esp_targets[i].name);   // v3.51: fallback theo tên
    grp[i] = g;
}
    
    // v3.50 debug: log group cho worm
static double s_last_log = -100.0;
double now_l = ImGui::GetTime();
if (now_l - s_last_log > 5.0) {
    s_last_log = now_l;
    int wf_cnt = 0, wf_grp = -1;
    for (int i = 0; i < n; i++) {
        if (g_esp_targets[i].net_id >= 10 && g_esp_targets[i].net_id <= 12) {
            wf_cnt++; wf_grp = grp[i];
        }
    }
    if (wf_cnt > 0) LOGI("Dedupe: WorldFeeder count=%d grp=%d", wf_cnt, wf_grp);
}
    
    float m = 300.0f * (zoom > 0.01f ? zoom : 1.0f);   // v3.50: 120 -> 300 (worm dài)
    for (int i = 0; i < n; i++) {
        if (grp[i] == 0 || done[i] || g_esp_targets[i].skip) continue;
        int seed = i;
        float bestA = g_esp_targets[i].w * g_esp_targets[i].h;
        for (int j = i + 1; j < n; j++)
            if (grp[j] == grp[i] && !done[j] && !g_esp_targets[j].skip) {
                float a = g_esp_targets[j].w * g_esp_targets[j].h;
                if (a > bestA) { bestA = a; seed = j; }
            }
        float minX = g_esp_targets[seed].cx - g_esp_targets[seed].w * 0.5f;
        float maxX = g_esp_targets[seed].cx + g_esp_targets[seed].w * 0.5f;
        float minY = g_esp_targets[seed].cy - g_esp_targets[seed].h * 0.5f;
        float maxY = g_esp_targets[seed].cy + g_esp_targets[seed].h * 0.5f;
        bool grew = true;
        while (grew) {
            grew = false;
            for (int j = 0; j < n; j++) {
                if (j == seed || grp[j] != grp[seed] || done[j] || g_esp_targets[j].skip) continue;
                float jx0 = g_esp_targets[j].cx - g_esp_targets[j].w * 0.5f;
                float jx1 = g_esp_targets[j].cx + g_esp_targets[j].w * 0.5f;
                float jy0 = g_esp_targets[j].cy - g_esp_targets[j].h * 0.5f;
                float jy1 = g_esp_targets[j].cy + g_esp_targets[j].h * 0.5f;
                if (g_esp_targets[j].cx < minX - m || g_esp_targets[j].cx > maxX + m ||
                    g_esp_targets[j].cy < minY - m || g_esp_targets[j].cy > maxY + m) continue;
                if (jx0 < minX) minX = jx0;
                if (jx1 > maxX) maxX = jx1;
                if (jy0 < minY) minY = jy0;
                if (jy1 > maxY) maxY = jy1;
                g_esp_targets[j].skip = true;
                grew = true;
            }
        }
        EspTarget& sref = g_esp_targets[seed];
        for (int j = 0; j < n; j++)   // hien mau cua khuc bi mat mau nhieu nhat
            if (grp[j] == grp[seed] && g_esp_targets[j].maxhp == sref.maxhp && g_esp_targets[j].hp < sref.hp)
                sref.hp = g_esp_targets[j].hp;
        sref.cx = (minX + maxX) * 0.5f;
        sref.cy = (minY + maxY) * 0.5f;
        sref.w = maxX - minX;
        sref.h = maxY - minY;
        done[seed] = 1;
    }
}

static const SummonEntry kSummonTown[] = {
    {"Travelling Merchant", 368},
    {"Merchant", 17}, {"Nurse", 18}, {"Arms Dealer", 19}, {"Dryad", 20},
    {"Guide", 22}, {"Demolitionist", 38}, {"Clothier", 54},
    {"Goblin Tinkerer", 107}, {"Wizard", 108}, {"Mechanic", 124},
    {"Santa Claus", 142}, {"Truffle", 160}, {"Pirate", 229},
    {"Steampunker", 178}, {"Cyborg", 209}, {"Painter", 227},
    {"Witch Doctor", 228}, {"Party Girl", 208}, {"Dye Trader", 207},
    {"Skeleton Merchant", 453}, {"Tax Collector", 441}, {"Tavernkeep", 550},
    {"Golfer", 588}, {"Zoologist", 633}, {"Princess", 663}, {"Old Man", 37}
};
static const int kSummonTownCount = sizeof(kSummonTown) / sizeof(SummonEntry);

static const SummonEntry kSummonBound[] = {
    {"Unconscious Man", 579},
    {"Webbed Stylist", 354},
    {"Bound Goblin", 105},
    {"Bound Wizard", 106},
    {"Bound Mechanic", 123},
    {"Sleeping Angler", 376},
    {"Tortured Soul", 534},
    {"Bound Golfer", 589},
    {"Old Shaking Chest", 685},
    {"Clumsy Balloon Slime", 686},
    {"Mystic Frog", 687}
};
static const int kSummonBoundCount = sizeof(kSummonBound) / sizeof(SummonEntry);

// v3.42: BO HET boss su kien theo yeu cau (Dark Mage/Ogre/Betsy = Old One's Army,
// Mothron = Nhat thuc, Flying Dutchman = Pirate, Martian Saucer, 3 boss Frost Moon).
// Chi con boss thuan — spawn khong can event nao.
static const SummonEntry kSummonBoss[] = {
    {"King Slime", 50}, {"Eye of Cthulhu", 4}, {"Eater of Worlds", 13},
    {"Brain of Cthulhu", 266}, {"Queen Bee", 222}, {"Deerclops", 668},
    {"Skeletron", 35}, {"Wall of Flesh", 113},
    {"Queen Slime", 657}, {"The Twins", 125},
    {"The Destroyer", 134}, {"Skeletron Prime", 127},
    {"Plantera", 262}, {"Golem", 245},
    {"Duke Fishron", 370}, {"Empress of Light", 636},
    {"Lunatic Cultist", 439}, {"Moon Lord", 396}
};
static const int kSummonBossCount = sizeof(kSummonBoss) / sizeof(SummonEntry);

// v3.57: tra 1 item vao slot trong dau tien cua inventory (0-9 hotbar uu
// tien). Dung netDefaults(int) — ham chuan cua Item trong ban mobile.
static bool GiveItemToInventory(int32_t itemId) {
    if (!g_player_inventory_field || !g_item_class ||
        (!g_m_item_netdefaults && !g_m_item_setdefs2)) return false;
    void* player = GetLocalPlayer();
    if (!player) return false;
    void* arr = nullptr;
    il2::f_field_get_value(player, g_player_inventory_field, &arr);
    if (!arr) return false;
    void* data = nullptr; int len = 0;
    if (!ReadArrayHeader(arr, g_item_arr_class, &data, &len)) return false;
    int slot = -1;
    for (int i = 0; i < 50 && i < len; i++) {
        void* item = ((void**)data)[i];
        if (!item) continue;
        int32_t stack = 0;
        if (g_item_stack_field) ReadI32(item, g_item_stack_field, &stack);
        if (stack <= 0) { slot = i; break; }
    }
    if (slot < 0) return false;
    void* item = ((void**)data)[slot];
    if (!item) return false;
    void* exc = nullptr;
    if (g_m_item_netdefaults) {
        void* args[1] = { &itemId };
        il2::f_runtime_invoke(g_m_item_netdefaults, item, args, &exc);
    } else {
        void* nullVariant = nullptr;
        void* args[2] = { &itemId, &nullVariant };
        il2::f_runtime_invoke(g_m_item_setdefs2, item, args, &exc);
    }
    return exc == nullptr;
}

static const SummonEntry kSummonEnemy[] = {
    {"Blue Slime", 1}, {"Demon Eye", 2}, {"Zombie", 3}, {"Eater of Souls", 6},
    {"Goblin Scout", 73}, {"Corruptor", 94}, {"Meteor Head", 23}, {"Fire Imp", 24},
    {"Antlion", 69}, {"Hornet", 42}, {"Demon", 62}, {"Angry Bones", 31},
    {"Voodoo Demon", 66}, {"Pixie", 75}, {"Wraith", 82}, {"Unicorn", 86},
    {"Clown", 109}, {"Chaos Elemental", 120}, {"Illuminant Bat", 137}, {"Necromancer", 283},
    {"Giant Tortoise", 153}, {"Vampire", 159}, {"Black Recluse", 163}, {"Ichor Sticker", 268},
    {"Derpling", 177}, {"Angry Trapper", 175}, {"Face Monster", 181}, {"Floaty Gross", 182},
    {"Crimera", 173}, {"Ice Tortoise", 154}, {"Lihzahrd", 198}, {"Flying Snake", 226},
    {"Moss Hornet", 176}, {"Blood Crawler", 239}, {"Ice Golem", 243}, {"Rainbow Slime", 244},
    {"Rusty Armored Bones", 269}, {"Blue Armored Bones", 276}, {"Paladin", 290}, {"Skeleton Sniper", 291},
    {"Tactical Skeleton", 292}, {"Diabolist", 285}, {"Skeleton Commando", 293}
};
static const int kSummonEnemyCount = sizeof(kSummonEnemy) / sizeof(SummonEntry);

static const SummonEntry kMeleeWeapons[] = {
    {"SWORDS", 0},
    {"Wooden Sword", 24},
    {"Cactus Sword", 881},
    {"Copper Shortsword", 3507},
    {"Tin Shortsword", 3501},
    {"Iron Shortsword", 6},
    {"Lead Shortsword", 3495},
    {"Silver Shortsword", 3513},
    {"Tungsten Shortsword", 3489},
    {"Gold Shortsword", 3519},
    {"Platinum Shortsword", 3483},
    {"Copper Broadsword", 3508},
    {"Tin Broadsword", 3502},
    {"Iron Broadsword", 4},
    {"Lead Broadsword", 3496},
    {"Silver Broadsword", 3514},
    {"Tungsten Broadsword", 3490},
    {"Gold Broadsword", 3520},
    {"Platinum Broadsword", 3484},
    {"Boreal Wood Sword", 2745},
    {"Palm Wood Sword", 2517},
    {"Rich Mahogany Sword", 656},
    {"Ebonwood Sword", 653},
    {"Shadewood Sword", 921},
    {"Bone Sword", 1166},
    {"Starfury", 65},
    {"Muramasa", 155},
    {"Blade of Grass", 190},
    {"Ice Blade", 724},
    {"Bee Keeper", 1123},
    {"Falcon Blade", 2608},
    {"Enchanted Sword", 989},
    {"Fiery Greatsword", 121},
    {"Night's Edge", 273},
    {"Frostbrand", 676},
    {"Beam Sword", 723},
    {"Cutlass", 672},
    {"Excalibur", 368},
    {"Mythril Sword", 484},
    {"Adamantite Sword", 482},
    {"Orichalcum Sword", 1192},
    {"Titanium Sword", 1199},
    {"Chlorophyte Saber", 1227},
    {"Chlorophyte Claymore", 1226},
    {"True Night's Edge", 675},
    {"True Excalibur", 674},
    {"Death Sickle", 1327},
    {"Keybrand", 671},
    {"Bladetongue", 3211},
    {"Fetid Baghnakhs", 3013},
    {"Psycho Knife", 3106},
    {"Christmas Tree Sword", 1928},
    {"The Horseman's Blade", 1826},
    {"Seedler", 3018},
    {"Influx Waver", 2880},
    {"Meowmere", 3063},
    {"Star Wrath", 3065},
    {"Solar Eruption", 3473},
    {"Zenith", 4956},
    {"YOYOS", 0},
    {"Wooden Yoyo", 3278},
    {"Rally", 3285},
    {"Malaise", 3279},
    {"Artery", 3280},
    {"Amazon", 3281},
    {"Code 1", 3262},
    {"Chik", 3283},
    {"Cascade", 3282},
    {"Valor", 3317},
    {"Format C", 3315},
    {"Code 2", 3284},
    {"Hive Five", 5294},
    {"Red's Yoyo", 3287},
    {"Gradient", 3316},
    {"Valkyrie", 3288},
    {"Amarok", 3289},
    {"Yelets", 3286},
    {"The Terrarian", 3389},
    {"SPEARS", 0},
    {"Spear", 280},
    {"Trident", 277},
    {"Swordfish", 2332},
    {"Dark Lance", 274},
    {"Obsidian Swordfish", 2331},
    {"Gungnir", 550},
    {"Mushroom Spear", 756},
    {"North Pole", 1947},
    {"Daybreak", 3543},
    {"BOOMERANGS", 0},
    {"Wooden Boomerang", 284},
    {"Enchanted Boomerang", 55},
    {"Shroomerang", 4764},
    {"Ice Boomerang", 670},
    {"Thorn Chakram", 191},
    {"Fruitcake Chakram", 1918},
    {"Bloody Machete", 1825},
    {"Flamarang", 119},
    {"Flying Knife", 3030},
    {"FLAILS", 0},
    {"Ball O' Hurt", 162},
    {"The Meatball", 801},
    {"Blue Moon", 163},
    {"Chain Knife", 1325},
    {"Sunfury", 220},
    {"Dao of Pow", 389},
    {"Anchor", 2424},
    {"Chain Guillotines", 3012},
    {"Flower Pow", 1259},
    {"Scourge of the Corruptor", 1571},
    {"Flairon", 2611},
    {"OTHER", 0},
    {"Vampire Knives", 1569},
    {"Ham Bat", 5096},
};
static const int kMeleeWeaponsCount = sizeof(kMeleeWeapons) / sizeof(SummonEntry);

static const SummonEntry kRangedWeapons[] = {
    {"BOWS", 0},
    {"Wooden Bow", 39},
    {"Boreal Wood Bow", 2747},
    {"Palm Wood Bow", 2515},
    {"Rich Mahogany Bow", 658},
    {"Ebonwood Bow", 655},
    {"Shadewood Bow", 923},
    {"Copper Bow", 3504},
    {"Tin Bow", 3498},
    {"Iron Bow", 99},
    {"Lead Bow", 3492},
    {"Silver Bow", 3510},
    {"Tungsten Bow", 3486},
    {"Gold Bow", 3516},
    {"Platinum Bow", 3480},
    {"Demon Bow", 44},
    {"Tendon Bow", 796},
    {"Blood Rain Bow", 4381},
    {"The Bee's Knees", 2888},
    {"Hellwing Bow", 3019},
    {"Molten Fury", 120},
    {"Daedalus Stormbow", 3029},
    {"Tsunami", 2624},
    {"Phantasm", 3540},
    {"REPEATERS", 0},
    {"Hallowed Repeater", 578},
    {"Cobalt Repeater", 435},
    {"Mythril Repeater", 436},
    {"Adamantite Repeater", 481},
    {"Titanium Repeater", 1201},
    {"Chlorophyte Shotbow", 1229},
    {"GUNS", 0},
    {"Musket", 96},
    {"Flintlock Pistol", 95},
    {"Boomstick", 964},
    {"The Undertaker", 800},
    {"Revolver", 2269},
    {"Minishark", 98},
    {"Handgun", 164},
    {"Phoenix Blaster", 219},
    {"Onyx Blaster", 3788},
    {"Clockwork Assault Rifle", 434},
    {"Megashark", 533},
    {"Shotgun", 534},
    {"Gatligator", 2270},
    {"Uzi", 1265},
    {"Venus Magnum", 1255},
    {"Tactical Shotgun", 679},
    {"Sniper Rifle", 1254},
    {"Chain Gun", 1929},
    {"Xenopopper", 2797},
    {"S.D.M.G.", 1553},
    {"LAUNCHERS + OTHER", 0},
    {"Blowpipe", 281},
    {"Dart Pistol", 3007},
    {"Dart Rifle", 3008},
    {"Grenade Launcher", 758},
    {"Rocket Launcher", 759},
    {"Proximity Mine Launcher", 760},
    {"Nail Gun", 3107},
    {"Flamethrower", 506},
    {"Elf Melter", 1910},
    {"Candy Corn Rifle", 1782},
    {"Super Star Shooter", 4060},
    {"Star Cannon", 197},
    {"Stake Launcher", 1835},
    {"Electrosphere Launcher", 2796},
    {"Snowman Cannon", 1946},
};
static const int kRangedWeaponsCount = sizeof(kRangedWeapons) / sizeof(SummonEntry);

static const SummonEntry kMagicWeapons[] = {
    {"Wand of Sparking", 3069},
    {"Amethyst Staff", 739},
    {"Topaz Staff", 740},
    {"Sapphire Staff", 741},
    {"Emerald Staff", 742},
    {"Ruby Staff", 743},
    {"Diamond Staff", 744},
    {"Vilethorn", 64},
    {"Magic Missile", 113},
    {"Aqua Scepter", 157},
    {"Water Bolt", 165},
    {"Demon Scythe", 272},
    {"Bee Gun", 1121},
    {"Space Gun", 127},
    {"Nettle Burst", 788},
    {"Flower of Fire", 112},
    {"Flower of Frost", 1264},
    {"Crystal Storm", 518},
    {"Cursed Flames", 519},
    {"Golden Shower", 1336},
    {"Crystal Serpent", 3209},
    {"Rainbow Rod", 495},
    {"Nimbus Rod", 1244},
    {"Magnet Sphere", 1266},
    {"Shadowbeam Staff", 1444},
    {"Inferno Fork", 1445},
    {"Unholy Trident", 683},
    {"Bat Scepter", 1801},
    {"Razorpine", 1930},
    {"Bubble Gun", 2623},
    {"Blizzard Staff", 1931},
    {"Spectre Staff", 1446},
    {"Crystal Vile Shard", 3051},
    {"Toxic Flask", 3105},
    {"Spirit Flame", 3779},
    {"Nebula Arcanum", 3476},
    {"Nebula Blaze", 3542},
    {"Lunar Flare", 3570},
    {"Last Prism", 3541},
};
static const int kMagicWeaponsCount = sizeof(kMagicWeapons) / sizeof(SummonEntry);

static const SummonEntry kMinionWeapons[] = {
    {"Slime Staff", 1309},
    {"Flinx Staff", 5069},
    {"Hornet Staff", 2364},
    {"Imp Staff", 2365},
    {"Spider Staff", 2551},
    {"Queen Spider Staff", 2366},
    {"Optic Staff", 2535},
    {"Pirate Staff", 2584},
    {"Pygmy Staff", 1157},
    {"Raven Staff", 1802},
    {"Deadly Sphere Staff", 3249},
    {"Xeno Staff", 2749},
    {"Staff of the Frost Hydra", 1572},
    {"Stardust Dragon Staff", 3531},
    {"Stardust Cell Staff", 3474},
    {"Rainbow Crystal Staff", 3571},
    {"Sanguine Staff", 4269},
};
static const int kMinionWeaponsCount = sizeof(kMinionWeapons) / sizeof(SummonEntry);


// v3.40: kiem tra kieu tham so cua method (Double/Int32/...) truoc khi goi, tranh
// goi nham overload khac signature -> spawn garbage / crash.
static bool ParamIs(void* m, unsigned int idx, const char* typeName) {
    if (!m || !il2::f_method_get_param || !il2::f_class_from_type || !il2::f_class_get_name) return false;
    const void* t = il2::f_method_get_param(m, idx);
    if (!t) return false;
    void* k = il2::f_class_from_type(t);
    if (!k) return false;
    const char* n = il2::f_class_get_name(k);
    return n && strcmp(n, typeName) == 0;
}

static bool EnsureSummonReady() {
    if (g_summon_init_tried && g_m_npc_newnpc) return true;
    g_summon_init_tried = true;
    if (!il2::init()) return false;
    if (!g_npc_class) return false;
    if (g_m_npc_newnpc) return true;
    if (!il2::f_class_get_methods || !il2::f_method_get_name) return false;

    void* iter = nullptr;
    void* m;
    void* best = nullptr;
    int bestParams = 0;
    while ((m = il2::f_class_get_methods(g_npc_class, &iter)) != nullptr) {
        const char* nm = il2::f_method_get_name(m);
        if (!nm || strcmp(nm, "NewNPC") != 0) continue;
        int pc = il2::f_method_get_param_count ? il2::f_method_get_param_count(m) : 0;
        if (pc > bestParams) { bestParams = pc; best = m; }
    }
    if (best) {
        g_m_npc_newnpc = best;
        LOGI("Summon: NewNPC method found, params=%d", bestParams);
    } else {
        LOGE("Summon: NPC.NewNPC NOT found");
        return false;
    }

    void* img = il2::game_image();
    if (!g_worldgen_class && img) g_worldgen_class = il2::f_class_from_name(img, "Terraria", "WorldGen");
    if (!g_worldgen_class) g_worldgen_class = il2::find_class_any_image("Terraria", "WorldGen");
    if (g_worldgen_class && !g_m_solidtile)
        g_m_solidtile = il2::f_method_from_name(g_worldgen_class, "SolidTile", 3);
    if (!g_m_src_town)    g_m_src_town    = il2::f_method_from_name(g_npc_class, "GetSpawnSourceForTownSpawn", 0);
    if (!g_m_src_natural) g_m_src_natural = il2::f_method_from_name(g_npc_class, "GetSpawnSourceForNaturalSpawn", 0);
    if (!g_m_src_boss)    g_m_src_boss    = il2::f_method_from_name(g_npc_class, "GetBossSpawnSource", 1);
    if (!g_m_updatehome)  g_m_updatehome  = il2::f_method_from_name(g_npc_class, "UpdateHomeTileState", 3);
    // v3.40: ham spawn vanilla cho boss kho (Queen Bee/Golem) + StartInvasion cho event martian
    // v3.41: dung signature THEO dump.cs cua APK nay:
    //   SpawnBoss(int X, int Y, int Type, int target, float ai0..ai3) = 8 tham so
    //   SpawnOnPlayer(int plr, int npcType, float ai0..ai3)          = 6 tham so
    // (v3.40 resolve 3/2 tham so -> khong bao gio khop -> duong vanilla chet)
    if (!g_m_npc_spawnboss) {
        void* iterSB = nullptr; void* mSB;
        while (il2::f_class_get_methods && (mSB = il2::f_class_get_methods(g_npc_class, &iterSB)) != nullptr) {
            const char* nmSB = il2::f_method_get_name(mSB);
            if (!nmSB || strcmp(nmSB, "SpawnBoss") != 0) continue;
            int pcSB = il2::f_method_get_param_count ? il2::f_method_get_param_count(mSB) : 0;
            if (pcSB == 8
                && ParamIs(mSB, 0, "Int32") && ParamIs(mSB, 1, "Int32")
                && ParamIs(mSB, 2, "Int32") && ParamIs(mSB, 3, "Int32")
                && ParamIs(mSB, 4, "Single") && ParamIs(mSB, 5, "Single")
                && ParamIs(mSB, 6, "Single") && ParamIs(mSB, 7, "Single")) {
                g_m_npc_spawnboss = mSB;
                break;
            }
        }
    }
    if (!g_m_npc_spawn_onplayer) {
        void* iterOP = nullptr; void* mOP;
        while (il2::f_class_get_methods && (mOP = il2::f_class_get_methods(g_npc_class, &iterOP)) != nullptr) {
            const char* nmOP = il2::f_method_get_name(mOP);
            if (!nmOP || strcmp(nmOP, "SpawnOnPlayer") != 0) continue;
            int pcOP = il2::f_method_get_param_count ? il2::f_method_get_param_count(mOP) : 0;
            if (pcOP == 6
                && ParamIs(mOP, 0, "Int32") && ParamIs(mOP, 1, "Int32")
                && ParamIs(mOP, 2, "Single") && ParamIs(mOP, 3, "Single")
                && ParamIs(mOP, 4, "Single") && ParamIs(mOP, 5, "Single")) {
                g_m_npc_spawn_onplayer = mOP;
                break;
            }
        }
    }
    LOGI("Summon: vanilla helpers | spawnBoss=%d spawnOP=%d",
         g_m_npc_spawnboss != nullptr, g_m_npc_spawn_onplayer != nullptr);
    if (!g_m_npc_setdefaults)  g_m_npc_setdefaults  = il2::f_method_from_name(g_npc_class, "SetDefaults", 2);
    if (!g_m_npc_setgivenname) g_m_npc_setgivenname = il2::f_method_from_name(g_npc_class, "set_GivenName", 1);
    if (!g_m_npc_townuniq)     g_m_npc_townuniq     = il2::f_method_from_name(g_npc_class, "GiveTownUniqueDataToNPCsThatNeedIt", 2);
    if (!g_f_npc_active)  g_f_npc_active  = Field(g_npc_class, "active");
    if (!g_f_npc_type)    g_f_npc_type    = Field(g_npc_class, "type");
    if (!g_f_npc_timeleft) g_f_npc_timeleft = Field(g_npc_class, "timeLeft");
    if (!g_f_pos)         g_f_pos         = Field(g_npc_class, "position");
    if (!g_f_pos)         g_f_pos         = il2::find_field_fuzzy(g_npc_class, "position");
    LOGI("Summon: helpers | solidTile=%d srcTown=%d srcNat=%d srcBoss=%d updHome=%d setDef=%d setGN=%d maxTiles=%d/%d",
         g_m_solidtile != nullptr, g_m_src_town != nullptr, g_m_src_natural != nullptr,
         g_m_src_boss != nullptr, g_m_updatehome != nullptr,
         g_m_npc_setdefaults != nullptr, g_m_npc_setgivenname != nullptr,
         (int)ReadStaticI32Field(g_main_maxtilesx_field, 0),
         (int)ReadStaticI32Field(g_main_maxtilesy_field, 0));
    return true;
}

// v3.32 UI: vuot de cuon menu thi KHONG tinh la bam nut (chan bam nham khi cuon)
// Y tuong: khi nha ra, neu tay da keo xa vi tri bam (>10px) -> do la hanh dong cuon
static const char* g_help_title = nullptr;
static const char* g_help_text = nullptr;
static const char* FindHelp(const char* label);
static void HelpIcon(ImDrawList* dl, ImVec2 c);
static bool g_ui_tap_cancel = false;   // cu cham nay la cuon, khong phai bam
static void UiTrackTap() {
    static ImVec2 start;
    ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsMouseClicked(0)) {
        start = io.MousePos;
        g_ui_tap_cancel = g_scroll_momentum;   // cham de dung da truot => khong bam
        if (g_help_text) { g_help_text = nullptr; g_ui_tap_cancel = true; }   // cham de dong ghi chu
    } else if (ImGui::IsMouseDown(0) || ImGui::IsMouseReleased(0)) {
        float dx = io.MousePos.x - start.x, dy = io.MousePos.y - start.y;
        if (dx * dx + dy * dy > 64.0f) g_ui_tap_cancel = true;
    }
}
static bool UiTapBlocked() {
    return g_ui_tap_cancel;
}

static bool StyledButton(const char* label, ImVec2 size, float fontSize = 20.0f) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;
    const ImGuiID id = window->GetID(label);
    const ImVec2 pos = window->DC.CursorPos;
    const ImRect bb(pos, ImVec2(pos.x + size.x, pos.y + size.y));
    ImGui::ItemSize(bb, 0.0f);
    if (!ImGui::ItemAdd(bb, id)) return false;
    bool hovered = false, held = false;
    bool pressed = ImGui::ButtonBehavior(bb, id, &hovered, &held);
    if (pressed && UiTapBlocked()) pressed = false;
    ImDrawList* dl = window->DrawList;
    // v3.33 UI: glass button bo tron 14
    ImU32 bg = held ? IM_COL32(255, 255, 255, 42) : hovered ? IM_COL32(255, 255, 255, 30) : IM_COL32(255, 255, 255, 16);
    ImU32 bd = (hovered || held) ? IM_COL32(255, 255, 255, 85) : IM_COL32(255, 255, 255, 45);
    dl->AddRectFilled(bb.Min, bb.Max, bg, 14.0f);
    dl->AddRect(bb.Min, bb.Max, bd, 14.0f, 0, hovered || held ? 1.5f : 1.0f);
    DrawCenterText(dl, bb.Min, size, fontSize, label, IM_COL32(255, 255, 255, 255));
    return pressed;
}

// ===== TIM CHUC NANG (o tren thanh tieu de) =====
static char g_squery[48] = "";
static bool g_find_open = false;
static const char* g_jump = nullptr;      // nhan can cuon toi
static const char* g_flash = nullptr;     // nhan dang nhay sang
static double g_flash_until = 0.0;

// goi ngay sau khi mot muc duoc dat: neu dung muc can tim thi cuon toi va to vien
static void JumpMark(const char* label, ImVec2 mn, ImVec2 mx) {
    if (g_jump && !strcmp(label, g_jump)) {
        ImGui::SetScrollFromPosY(mn.y - ImGui::GetWindowPos().y, 0.3f);
        g_flash = g_jump; g_flash_until = ImGui::GetTime() + 2.5;
        g_jump = nullptr;
    }
    if (g_flash && ImGui::GetTime() < g_flash_until && !strcmp(label, g_flash)) {
        int al = 150 + (int)(100.0f * sinf((float)ImGui::GetTime() * 9.0f));
        ImGui::GetForegroundDrawList()->AddRect(mn, mx, IM_COL32(255, 215, 80, al), 12.0f, 0, 2.5f);
    }
}

static bool SummonButton(const char* label, ImVec2 size, float fontSize, ImU32 base_col) {
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;
    const ImGuiID id = window->GetID(label);
    const ImVec2 pos = window->DC.CursorPos;
    const ImRect bb(pos, ImVec2(pos.x + size.x, pos.y + size.y));
    ImGui::ItemSize(bb, 0.0f);
    if (!ImGui::ItemAdd(bb, id)) return false;
    JumpMark(label, bb.Min, bb.Max);
    bool hovered = false, held = false;
    bool pressed = ImGui::ButtonBehavior(bb, id, &hovered, &held);
    if (pressed && UiTapBlocked()) pressed = false;
    ImDrawList* dl = window->DrawList;
    ImGuiStorage* st = ImGui::GetStateStorage();
    if (pressed) st->SetFloat(id + 7919u, (float)ImGui::GetTime());
    float age = (float)ImGui::GetTime() - st->GetFloat(id + 7919u, -1000.0f);
    float flash = (age >= 0.0f && age < 0.3f) ? 1.0f - age / 0.3f : 0.0f;
    bool down = held && !UiTapBlocked();
    float in = down ? 2.0f : 0.0f;
    ImVec2 a(bb.Min.x + in, bb.Min.y + in), b(bb.Max.x - in, bb.Max.y - in);
    const float r = 14.0f;
    // kinh trang sang, cung tong voi menu
    dl->AddRectFilled(a, b, IM_COL32(255, 255, 255, down ? 90 : 36), r);
    if (flash > 0.0f) dl->AddRectFilled(a, b, IM_COL32(255, 255, 255, (int)(90.0f * flash)), r);
    dl->AddRect(a, b, IM_COL32(255, 255, 255, down ? 230 : 150), r, 0, 1.4f);
    ImFont* f = g_font_bold ? g_font_bold : ImGui::GetFont();
    float room = (b.x - a.x) - 20.0f;
    ImVec2 ts = f->CalcTextSizeA(fontSize, 100000.0f, 0.0f, label);
    float fs = (ts.x > room && ts.x > 0.0f) ? fontSize * room / ts.x : fontSize;
    ts = f->CalcTextSizeA(fs, 100000.0f, 0.0f, label);
    AddTextShadowed(dl, f, fs, ImVec2((a.x + b.x - ts.x) * 0.5f, (a.y + b.y - ts.y) * 0.5f), UI_TEXT, label);
    return pressed;
}

// v3.31 UI: he panel card kieu ECSTACY (nen kinh + vien + tieu de chu co)
static ImVec2 g_panel_min; static float g_panel_w = 0.0f;
static void BeginPanel(const char* title, ImU32 accent) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* font = g_font_bold ? g_font_bold : ImGui::GetFont();
    dl->ChannelsSplit(2);
    dl->ChannelsSetCurrent(1);
    g_panel_min = ImGui::GetCursorScreenPos();
    g_panel_w = ImGui::GetContentRegionAvail().x;
    float fs = 16.0f;
    dl->AddCircleFilled(ImVec2(g_panel_min.x + 17, g_panel_min.y + 21), 4.5f, accent, 12);
    if (font) AddTextShadowed(dl, font, fs, ImVec2(g_panel_min.x + 29, g_panel_min.y + 12), UI_TEXT, title);
    if (const char* help = FindHelp(title)) {
        ImVec2 keep = ImGui::GetCursorScreenPos();
        ImVec2 c(g_panel_min.x + g_panel_w - 24.0f, g_panel_min.y + 21.0f);
        ImGui::SetCursorScreenPos(ImVec2(c.x - 18.0f, c.y - 18.0f));
        ImGui::PushID(title);
        if (ImGui::InvisibleButton("##help", ImVec2(36.0f, 36.0f)) && !UiTapBlocked()) {
            g_help_title = title;
            g_help_text = help;
        }
        ImGui::PopID();
        ImGui::SetCursorScreenPos(keep);
        HelpIcon(dl, c);
    }
    JumpMark(title, g_panel_min, ImVec2(g_panel_min.x + g_panel_w, g_panel_min.y + 42.0f));
    ImGui::Dummy(ImVec2(0, 33));
    ImGui::Indent(12);
}
static void EndPanel() {
    ImGui::Dummy(ImVec2(0, 2));
    ImGui::Unindent(12);
    float bottom = ImGui::GetCursorScreenPos().y - ImGui::GetStyle().ItemSpacing.y;
    ImVec2 pmax(g_panel_min.x + g_panel_w, bottom);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->ChannelsSetCurrent(0);
    dl->AddRectFilled(g_panel_min, pmax, UI_PANEL_BG, 18.0f);
    dl->AddRect(g_panel_min, pmax, UI_PANEL_BD, 18.0f, 0, 1.1f);
    dl->ChannelsMerge();
    ImGui::Dummy(ImVec2(0, 10));
}

static void DrawNavIcon(ImDrawList* dl, const ImVec2& c, int id, ImU32 col) {
    if (!dl) return;
    const ImU32 dark = IM_COL32(10, 13, 22, 255);  // mau "khoet" cho chi tiet
    switch (id) {
    case 0: { // ESP: mat
        ImVec2 e[6] = {
            ImVec2(c.x - 9.5f, c.y), ImVec2(c.x - 4.0f, c.y - 5.4f), ImVec2(c.x + 4.0f, c.y - 5.4f),
            ImVec2(c.x + 9.5f, c.y), ImVec2(c.x + 4.0f, c.y + 5.4f), ImVec2(c.x - 4.0f, c.y + 5.4f) };
        dl->AddConvexPolyFilled(e, 6, col, 0);
        dl->AddCircleFilled(c, 3.2f, dark, 12);
        dl->AddCircleFilled(ImVec2(c.x + 0.9f, c.y - 0.9f), 1.4f, col, 8);
        break; }
    case 1: { // Player: bung siu nguoi
        dl->AddCircleFilled(ImVec2(c.x, c.y - 4.2f), 3.6f, col, 14);
        dl->AddRectFilled(ImVec2(c.x - 7.6f, c.y + 0.4f), ImVec2(c.x + 7.6f, c.y + 8.6f), col, 4.5f);
        break; }
    case 2: { // Function: 3 thanh truot
        dl->AddRectFilled(ImVec2(c.x - 8.5f, c.y - 5.9f), ImVec2(c.x + 8.5f, c.y - 3.9f), col, 1.0f);
        dl->AddRectFilled(ImVec2(c.x - 8.5f, c.y - 1.0f), ImVec2(c.x + 8.5f, c.y + 1.0f), col, 1.0f);
        dl->AddRectFilled(ImVec2(c.x - 8.5f, c.y + 3.9f), ImVec2(c.x + 8.5f, c.y + 5.9f), col, 1.0f);
        dl->AddCircleFilled(ImVec2(c.x + 3.2f, c.y - 4.9f), 3.0f, dark, 10);
        dl->AddCircle(ImVec2(c.x + 3.2f, c.y - 4.9f), 3.0f, col, 10, 2.0f);
        dl->AddCircleFilled(ImVec2(c.x - 3.8f, c.y), 3.0f, dark, 10);
        dl->AddCircle(ImVec2(c.x - 3.8f, c.y), 3.0f, col, 10, 2.0f);
        dl->AddCircleFilled(ImVec2(c.x + 1.2f, c.y + 4.9f), 3.0f, dark, 10);
        dl->AddCircle(ImVec2(c.x + 1.2f, c.y + 4.9f), 3.0f, col, 10, 2.0f);
        break; }
    case 3: { // Item: ruong kho bau
        dl->AddRectFilled(ImVec2(c.x - 10.0f, c.y - 8.0f), ImVec2(c.x + 10.0f, c.y - 1.5f), col, 5.0f, ImDrawFlags_RoundCornersTop);
        dl->AddRectFilled(ImVec2(c.x - 10.0f, c.y + 0.5f), ImVec2(c.x + 10.0f, c.y + 8.5f), col, 2.0f);
        dl->AddRectFilled(ImVec2(c.x - 2.6f, c.y - 3.5f), ImVec2(c.x + 2.6f, c.y + 3.5f), col, 1.5f);
        dl->AddRect(ImVec2(c.x - 2.6f, c.y - 3.5f), ImVec2(c.x + 2.6f, c.y + 3.5f), dark, 1.5f, 0, 1.4f);
        break; }
    case 4: { // NPC: hai dan lang
        dl->AddCircleFilled(ImVec2(c.x + 5.0f, c.y - 4.5f), 3.0f, col, 14);
        dl->AddRectFilled(ImVec2(c.x + 1.0f, c.y - 0.5f), ImVec2(c.x + 10.5f, c.y + 7.0f), col, 4.0f);
        dl->AddCircleFilled(ImVec2(c.x - 3.0f, c.y - 3.5f), 5.2f, dark, 16);
        dl->AddRectFilled(ImVec2(c.x - 11.0f, c.y + 0.0f), ImVec2(c.x + 5.0f, c.y + 10.0f), dark, 6.0f);
        dl->AddCircleFilled(ImVec2(c.x - 3.0f, c.y - 3.5f), 4.0f, col, 16);
        dl->AddRectFilled(ImVec2(c.x - 9.5f, c.y + 1.5f), ImVec2(c.x + 3.5f, c.y + 9.0f), col, 5.0f);
        break; }
    case 5: { // Bound: o khoa
        dl->PathArcTo(ImVec2(c.x, c.y - 2.5f), 5.2f, 3.14159f, 6.28318f, 16);
        dl->PathStroke(col, 0, 2.4f);
        dl->AddRectFilled(ImVec2(c.x - 8.0f, c.y - 2.0f), ImVec2(c.x + 8.0f, c.y + 9.0f), col, 3.0f);
        dl->AddCircleFilled(ImVec2(c.x, c.y + 2.5f), 2.0f, dark, 10);
        dl->AddLine(ImVec2(c.x, c.y + 2.5f), ImVec2(c.x, c.y + 6.0f), dark, 1.8f);
        break; }
    case 6: { // Boss: quy co sung
        for (float s = -1.0f; s <= 1.0f; s += 2.0f) {
            dl->AddTriangleFilled(ImVec2(c.x + s * 3.0f, c.y - 4.0f), ImVec2(c.x + s * 11.0f, c.y - 10.5f), ImVec2(c.x + s * 8.0f, c.y + 1.0f), col);
        }
        dl->AddCircleFilled(ImVec2(c.x, c.y + 1.0f), 7.6f, col, 20);
        for (float s = -1.0f; s <= 1.0f; s += 2.0f)
            dl->AddTriangleFilled(ImVec2(c.x + s * 1.2f, c.y + 0.8f), ImVec2(c.x + s * 5.4f, c.y - 2.2f), ImVec2(c.x + s * 4.2f, c.y + 2.0f), dark);
        dl->AddLine(ImVec2(c.x - 3.5f, c.y + 5.0f), ImVec2(c.x + 3.5f, c.y + 5.0f), dark, 1.6f);
        break; }
    case 7: { // Enemies: dau lau
        dl->AddCircleFilled(ImVec2(c.x, c.y - 2.4f), 7.0f, col, 16);
        dl->AddRectFilled(ImVec2(c.x - 4.6f, c.y + 2.2f), ImVec2(c.x + 4.6f, c.y + 8.2f), col, 2.0f);
        dl->AddCircleFilled(ImVec2(c.x - 3.0f, c.y - 2.6f), 2.2f, dark, 10);
        dl->AddCircleFilled(ImVec2(c.x + 3.0f, c.y - 2.6f), 2.2f, dark, 10);
        dl->AddRectFilled(ImVec2(c.x - 1.5f, c.y + 3.4f), ImVec2(c.x - 0.3f, c.y + 6.8f), dark, 0.0f);
        dl->AddRectFilled(ImVec2(c.x + 0.3f, c.y + 3.4f), ImVec2(c.x + 1.5f, c.y + 6.8f), dark, 0.0f);
        break; }
    case 8: { // Melee: kiem
        dl->AddTriangleFilled(ImVec2(c.x + 10.0f, c.y - 10.0f), ImVec2(c.x + 2.5f, c.y - 7.5f), ImVec2(c.x + 7.5f, c.y - 2.5f), col);
        dl->AddQuadFilled(ImVec2(c.x + 2.5f, c.y - 7.5f), ImVec2(c.x + 7.5f, c.y - 2.5f),
                          ImVec2(c.x - 1.0f, c.y + 6.0f), ImVec2(c.x - 6.0f, c.y + 1.0f), col);
        dl->AddLine(ImVec2(c.x - 8.0f, c.y - 2.0f), ImVec2(c.x + 2.0f, c.y + 8.0f), col, 3.0f);
        dl->AddLine(ImVec2(c.x - 3.5f, c.y + 3.5f), ImVec2(c.x - 8.0f, c.y + 8.0f), col, 3.0f);
        dl->AddCircleFilled(ImVec2(c.x - 8.5f, c.y + 8.5f), 2.2f, col, 10);
        break; }
    case 9: { // Ranged: cay cung + mui ten
        dl->PathArcTo(ImVec2(c.x - 4.0f, c.y), 10.0f, -1.25f, 1.25f, 20);
        dl->PathStroke(col, 0, 2.6f);
        ImVec2 top(c.x - 0.8f, c.y - 9.5f), bot(c.x - 0.8f, c.y + 9.5f), nock(c.x - 6.0f, c.y);
        dl->AddLine(top, nock, col, 1.2f);
        dl->AddLine(nock, bot, col, 1.2f);
        dl->AddLine(nock, ImVec2(c.x + 7.0f, c.y), col, 1.8f);
        dl->AddTriangleFilled(ImVec2(c.x + 11.0f, c.y), ImVec2(c.x + 6.0f, c.y - 3.2f), ImVec2(c.x + 6.0f, c.y + 3.2f), col);
        dl->AddLine(nock, ImVec2(c.x - 9.5f, c.y - 3.0f), col, 1.6f);
        dl->AddLine(nock, ImVec2(c.x - 9.5f, c.y + 3.0f), col, 1.6f);
        break; }
    case 10: { // Magic: gay phep + sao
        dl->AddLine(ImVec2(c.x - 8.5f, c.y + 8.5f), ImVec2(c.x + 1.0f, c.y - 1.0f), col, 2.8f);
        ImVec2 s(c.x + 4.0f, c.y - 4.0f);
        dl->AddTriangleFilled(ImVec2(s.x, s.y - 6.5f), ImVec2(s.x - 2.2f, s.y), ImVec2(s.x + 2.2f, s.y), col);
        dl->AddTriangleFilled(ImVec2(s.x, s.y + 6.5f), ImVec2(s.x - 2.2f, s.y), ImVec2(s.x + 2.2f, s.y), col);
        dl->AddTriangleFilled(ImVec2(s.x - 6.5f, s.y), ImVec2(s.x, s.y - 2.2f), ImVec2(s.x, s.y + 2.2f), col);
        dl->AddTriangleFilled(ImVec2(s.x + 6.5f, s.y), ImVec2(s.x, s.y - 2.2f), ImVec2(s.x, s.y + 2.2f), col);
        dl->AddCircleFilled(ImVec2(c.x - 5.5f, c.y - 6.0f), 1.4f, col, 8);
        dl->AddCircleFilled(ImVec2(c.x + 7.0f, c.y + 5.0f), 1.4f, col, 8);
        break; }
    case 12: { // World: qua dia cau
        dl->AddCircle(c, 9.0f, col, 24, 2.0f);
        ImVec2 el[20];                          // kinh tuyen (ImGui cu khong co AddEllipse)
        for (int k = 0; k < 20; k++) el[k] = ImVec2(c.x + cosf(k * 0.314159f) * 4.2f, c.y + sinf(k * 0.314159f) * 9.0f);
        dl->AddPolyline(el, 20, col, ImDrawFlags_Closed, 1.5f);
        dl->AddLine(ImVec2(c.x - 9.0f, c.y), ImVec2(c.x + 9.0f, c.y), col, 1.5f);
        break; }
    case 13: { // Build: cai bua
        dl->AddLine(ImVec2(c.x - 7.0f, c.y + 9.0f), ImVec2(c.x + 2.0f, c.y - 1.0f), col, 3.0f);
        dl->AddQuadFilled(ImVec2(c.x - 3.0f, c.y - 6.0f), ImVec2(c.x + 2.0f, c.y - 10.0f),
                          ImVec2(c.x + 10.0f, c.y - 1.0f), ImVec2(c.x + 5.0f, c.y + 3.0f), col);
        break; }
    case 11: { // Minion: linh thu (ma nho)
        dl->AddCircleFilled(ImVec2(c.x, c.y - 1.5f), 8.0f, col, 20);
        dl->AddRectFilled(ImVec2(c.x - 8.0f, c.y - 1.5f), ImVec2(c.x + 8.0f, c.y + 6.0f), col, 0.0f);
        for (int k = -1; k <= 1; k++)
            dl->AddCircleFilled(ImVec2(c.x + 5.4f * k, c.y + 6.0f), 2.7f, col, 10);
        dl->AddCircleFilled(ImVec2(c.x - 2.8f, c.y - 2.0f), 1.9f, dark, 10);
        dl->AddCircleFilled(ImVec2(c.x + 2.8f, c.y - 2.0f), 1.9f, dark, 10);
        break; }
    }
}

static int32_t FieldOff(void* f, int32_t fb) {
    if (f && il2::f_field_get_offset) {
        int32_t o = il2::f_field_get_offset(f);
        if (o > 0 && o < 0x10000) return o;
    }
    return fb;
}
static void WriteU8Raw(void* obj, int32_t off, uint8_t v)  { if (obj && off > 0) *(uint8_t*)((char*)obj + off) = v; }
static void WriteI32Raw(void* obj, int32_t off, int32_t v) { if (obj && off > 0) *(int32_t*)((char*)obj + off) = v; }
static void WriteV2Raw(void* obj, int32_t off, float x, float y) {
    if (obj && off > 0) { float* p = (float*)((char*)obj + off); p[0] = x; p[1] = y; }
}
static void* GetNpcObjByIdx(int32_t idx) {
    if (idx < 0 || !g_main_npc_field || !il2::f_field_static_get) return nullptr;
    void* arr = nullptr;
    il2::f_field_static_get(g_main_npc_field, &arr);
    void* data = nullptr; int len = 0;
    if (!ReadArrayHeader(arr, nullptr, &data, &len) || idx >= len) return nullptr;
    return ((void**)data)[idx];
}

static bool TileSolidAt(int32_t tx, int32_t ty) {
    if (!g_m_solidtile || !il2::f_runtime_invoke) return false;
    int32_t i = tx, j = ty;
    uint8_t nod = 0;
    void* args[3] = { &i, &j, &nod };
    void* exc = nullptr;
    void* ret = il2::f_runtime_invoke(g_m_solidtile, nullptr, args, &exc);
    if (exc || !ret) return false;
#ifdef __LP64__
    return *(volatile uint8_t*)((char*)ret + 0x10) != 0;
#else
    return *(volatile uint8_t*)((char*)ret + 0x08) != 0;
#endif
}

static bool SpawnBoxFree(int32_t centerX, int32_t feetY, int halfW, int hUp,
                         int32_t mtx, int32_t mty) {
    int32_t cx = centerX / 16;
    int32_t fy = feetY / 16;
    if (cx < halfW + 2 || fy < hUp + 2 || cx > mtx - halfW - 3 || fy > mty - 3) return false;
    for (int j = fy - hUp; j <= fy - 1; j++)
        for (int i = cx - halfW; i <= cx + halfW; i++)
            if (TileSolidAt(i, j)) return false;
    return true;
}

// v3.30: tìm NPC hiện có theo type (dùng cho teleport)
static void* FindTownNpc(int32_t type, int32_t* outIdx) {
    if (!EspInitRuntime()) return nullptr;
    if (!g_main_npc_field || !il2::f_field_static_get) return nullptr;
    if (!g_f_npc_active) g_f_npc_active = Field(g_npc_class, "active");
    if (!g_f_npc_type)   g_f_npc_type   = Field(g_npc_class, "type");
    if (!g_f_npc_active || !g_f_npc_type) return nullptr;
    void* arr = nullptr;
    il2::f_field_static_get(g_main_npc_field, &arr);
    void* data = nullptr; int len = 0;
    if (!ReadArrayHeader(arr, nullptr, &data, &len)) return nullptr;
    int lim = (len < 200) ? len : 200;
    for (int i = 0; i < lim; i++) {
        void* o = ((void**)data)[i];
        if (!o) continue;
        uint8_t act = 0;
        if (!ReadU8(o, g_f_npc_active, &act) || !act) continue;
        int32_t t = 0;
        if (ReadI32(o, g_f_npc_type, &t) && t == type) {
            if (outIdx) *outIdx = i;
            return o;
        }
    }
    return nullptr;
}

// v3.30: teleport NPC hiện có về trước mặt player + update home
static bool TeleportExistingTownNpc(int32_t type) {
    int32_t existIdx = -1;
    void* existObj = FindTownNpc(type, &existIdx);
    if (!existObj || existIdx < 0) return false;

    float pcx = 0.0f, pcy = 0.0f;
    if (!GetPlayerCenter(&pcx, &pcy)) return false;

    int dir = 1;
    void* player = GetLocalPlayer();
    if (player && g_player_direction_field) {
        int32_t d = 1;
        if (ReadI32(player, g_player_direction_field, &d)) dir = (d >= 0) ? 1 : -1;
    }
    float phh = 21.0f;
    if (player && g_player_height_field) {
        int32_t ph = 42;
        if (ReadI32(player, g_player_height_field, &ph) && ph > 0 && ph < 1000)
            phh = ph * 0.5f;
    }
    float feetY = pcy + phh;

    int32_t targetX = (int32_t)(pcx + dir * 64);
    int32_t targetY = (int32_t)(feetY);

    int32_t wv = 20, hv = 42;
    if (!g_f_width)  g_f_width  = Field(g_npc_class, "width");
    if (!g_f_height) g_f_height = Field(g_npc_class, "height");
    if (g_f_width)  ReadI32(existObj, g_f_width, &wv);
    if (g_f_height) ReadI32(existObj, g_f_height, &hv);
    if (wv <= 0) wv = 20;
    if (hv <= 0) hv = 42;

    float nx = (float)targetX - (float)wv * 0.5f;
    float ny = (float)targetY - (float)hv;

    if (!g_off_pos) g_off_pos = FieldOff(g_f_pos, 0x14);
    WriteV2Raw(existObj, g_off_pos, nx, ny);

    // Update home tile về vị trí mới
    int32_t tx = targetX / 16;
    int32_t ty = (targetY + 4) / 16;
    if (g_m_updatehome) {
        uint8_t hless0 = 0;
        void* a2[3] = { &hless0, &tx, &ty };
        void* exc2 = nullptr;
        il2::f_runtime_invoke(g_m_updatehome, existObj, a2, &exc2);
    }
    if (!g_npc_homeless_field)    g_npc_homeless_field    = Field(g_npc_class, "homeless");
    if (!g_npc_homedespawn_field) g_npc_homedespawn_field = Field(g_npc_class, "homelessDespawn");
    if (!g_npc_hometilex_field)   g_npc_hometilex_field   = Field(g_npc_class, "homeTileX");
    if (!g_npc_hometiley_field)   g_npc_hometiley_field   = Field(g_npc_class, "homeTileY");
    if (!g_off_hl && g_npc_homeless_field)     g_off_hl  = FieldOff(g_npc_homeless_field, 0x248);
    if (!g_off_hdx && g_npc_hometilex_field)   g_off_hdx = FieldOff(g_npc_hometilex_field, 0x250);
    if (!g_off_hdy && g_npc_hometiley_field)   g_off_hdy = FieldOff(g_npc_hometiley_field, 0x254);
    if (!g_off_hdes && g_npc_homedespawn_field) g_off_hdes = FieldOff(g_npc_homedespawn_field, 0x249);
    WriteU8Raw(existObj, g_off_hl, 0);
    WriteI32Raw(existObj, g_off_hdx, tx);
    WriteI32Raw(existObj, g_off_hdy, ty);
    WriteU8Raw(existObj, g_off_hdes, 0);
    if (il2::f_field_set_value) {
        if (g_npc_homeless_field)    { uint8_t z=0; il2::f_field_set_value(existObj, g_npc_homeless_field, &z); }
        if (g_npc_homedespawn_field) { uint8_t z=0; il2::f_field_set_value(existObj, g_npc_homedespawn_field, &z); }
        if (g_npc_hometilex_field)   il2::f_field_set_value(existObj, g_npc_hometilex_field, &tx);
        if (g_npc_hometiley_field)   il2::f_field_set_value(existObj, g_npc_hometiley_field, &ty);
    }

    LOGI("Summon: TELEPORT existing #%d type=%d -> (%.0f,%.0f) home=(%d,%d)",
         existIdx, type, nx, ny, tx, ty);
    snprintf(g_summon_msg, sizeof(g_summon_msg), "Teleport #%d type=%d", existIdx, type);
    return true;
}
// v3.44: nếu Main.npc[] full 200/200 active, despawn critter/enemy thường
// để mở slot cho boss. Giữ town + boss.
static int FindOrFreeNpcSlot(void) {
    if (!g_main_npc_field || !il2::f_field_static_get) return -1;
    void* arr = nullptr;
    il2::f_field_static_get(g_main_npc_field, &arr);
    void* data = nullptr; int len = 0;
    if (!ReadArrayHeader(arr, g_npc_arr_class, &data, &len)) return -1;

    // Pass 1: slot free
    for (int i = 0; i < len; i++) {
        void* npc = ((void**)data)[i];
        if (!npc) return i;
        uint8_t act = 0;
        if (ReadU8(npc, g_f_active, &act) && !act) return i;
    }
    // Pass 2: despawn critter (ưu tiên) hoặc enemy thường
    int enemyCand = -1;
    for (int i = 0; i < len; i++) {
        void* npc = ((void**)data)[i];
        if (!npc) continue;
        uint8_t act = 0, town = 0, bossF = 0;
        if (!ReadU8(npc, g_f_active, &act) || !act) continue;
        ReadU8(npc, g_f_townnpc, &town);
        ReadU8(npc, g_f_boss, &bossF);
        if (town) continue;
        int32_t netID = 0;
        ReadI32(npc, g_f_netid, &netID);
        if (netID <= 0) { int32_t t = 0; ReadI32(npc, g_f_type, &t); netID = t; }
        bool isBoss = bossF != 0
            || GetSetBool(g_set_bossbest, netID)
            || InIdList(kBossIds, sizeof(kBossIds) / sizeof(int), netID);
        if (isBoss) continue;
        bool isCritter = GetSetBool(g_set_critter, netID)
            || InIdList(kCritterIds, sizeof(kCritterIds) / sizeof(int), netID);
        if (isCritter) {
            uint8_t z = 0;
            if (il2::f_field_set_value) {
                il2::f_field_set_value(npc, g_f_active, &z);
                return i;
            }
        } else if (enemyCand < 0) {
            enemyCand = i;
        }
    }
    if (enemyCand >= 0) {
        void* npc = ((void**)data)[enemyCand];
        uint8_t z = 0;
        if (npc && g_f_active && il2::f_field_set_value) {
            il2::f_field_set_value(npc, g_f_active, &z);
            return enemyCand;
        }
    }
    return -1;
}

static bool SummonNpc(int32_t type, bool is_town, bool is_boss) {
    static double s_last_fault_t = -999.0;
    if (g_esp_fault_count >= 5 && ImGui::GetTime() - s_last_fault_t < 5.0) return false;

    if (sigsetjmp(g_esp_jmp, 1) != 0) {
        g_in_esp_scan = 0;
        g_esp_fault_count++;
        s_last_fault_t = ImGui::GetTime();
        g_fault_sig = 0;
        LOGE("Summon: crash caught for type=%d (fault %d)", type, g_esp_fault_count);
        return false;
    }
    g_in_esp_scan = 1;

    if (!EspInitRuntime()) { g_in_esp_scan = 0; return false; }
    if (!g_thread_attached && il2::f_thread_attach && il2::f_domain_get) {
        void* th = il2::f_thread_attach(il2::f_domain_get());
        g_thread_attached = true;
        (void)th;
    }
    if (IsInGameMenu()) { g_in_esp_scan = 0; return false; }
    if (!EnsureSummonReady()) { g_in_esp_scan = 0; return false; }
    if (!il2::f_runtime_invoke) { g_in_esp_scan = 0; return false; }

    // v3.30: town NPC đã tồn tại → TELEPORT thay vì skip
    if (is_town) {
        int32_t chkIdx = -1;
        if (FindTownNpc(type, &chkIdx) != nullptr) {
            bool ok = TeleportExistingTownNpc(type);
            g_in_esp_scan = 0;
            return ok;
        }
    }

    float pcx = 0.0f, pcy = 0.0f;
    if (!GetPlayerCenter(&pcx, &pcy)) { g_in_esp_scan = 0; return false; }

    int dir = 1;
    void* player = GetLocalPlayer();
    if (player && g_player_direction_field) {
        int32_t d = 1;
        if (ReadI32(player, g_player_direction_field, &d)) dir = (d >= 0) ? 1 : -1;
    }

    float phh = 21.0f;
    if (player && g_player_height_field) {
        int32_t ph = 42;
        if (ReadI32(player, g_player_height_field, &ph) && ph > 0 && ph < 1000)
            phh = ph * 0.5f;
    }
    float feetY = pcy + phh;

    int32_t mtx = ReadStaticI32Field(g_main_maxtilesx_field, 8400);
    int32_t mty = ReadStaticI32Field(g_main_maxtilesy_field, 2400);

    int hw = is_town ? 1 : 2;
int hu = is_town ? 3 : (is_boss ? 5 : 4);
// v3.39: box spawn đủ lớn theo từng boss (King Slime 98x92, Queen Bee 132x104,
// Golem 120x150+dầu, Martian Saucer) — boss to mà box nhỏ sẽ spawn chui vào đất
// => đứng im / xuyên bản đồ / không hoạt động.
if (is_boss) BossSpawnBox(type, &hw, &hu);

    int32_t cand[12][2];   // v3.43: 12 o cho Golem (them 3 o troi cao 50 tiles)
    int32_t stag = (int32_t)(s_spawn_stagger % 5);
    if (is_town) {
        int32_t d0 = 64 + (int32_t)(s_spawn_stagger % 3) * 32;
        int32_t C[9][2] = {
            { d0, 0}, { d0 + 48, 0}, { -d0, 0},
            { d0, -48}, { d0 + 48, -48}, { -d0, -48},
            { 0, -96}, { d0, -160}, { 0, -192}
        };
        memcpy(cand, C, sizeof(C));
    } else if (is_boss) {
        int32_t d0 = 448 + stag * 64;
        int32_t C[9][2] = {
            { d0, -192}, { d0 + 128, -192}, { -d0, -160},
            { d0, -320}, { 0, -320}, { d0, -96},
            { -d0 - 128, -96}, { 0, -480}, { d0 + 256, -128}
        };
        memcpy(cand, C, sizeof(C));
        // v3.43: Golem can box 9x14 tiles — rat de khong tim du o quanh player.
        // Them 3 ung vien TROI CAO (50 tiles = 800px): tro troi tren troi roi xuong
        // dat dung cho, chan tron viec box search that bai => fallback cham dat =>
        // golem ket vao block (hien tuong wiki golem stuck).
        if (type == 245) {
            cand[9][0] = 0;     cand[9][1] = -800;
            cand[10][0] = d0;   cand[10][1] = -800;
            cand[11][0] = -d0;  cand[11][1] = -800;
        }
    } else {
        int32_t d0 = 160 + (stag % 5) * 32;
        int32_t C[9][2] = {
            { d0, -96}, { d0 + 96, -96}, { -d0, -80},
            { d0, -192}, { 0, -160}, { d0, -32},
            { -d0 - 96, -32}, { 0, -288}, { d0 + 192, -128}
        };
        memcpy(cand, C, sizeof(C));
    }

    int32_t X = 0, Y = 0;
    int used = -1;
    int nc = (is_boss && type == 245) ? 12 : 9;   // v3.43: golem co them 3 o troi cao
    for (int c = 0; c < nc; c++) {
        int32_t cx = (int32_t)(pcx + dir * cand[c][0]);
        int32_t fy = (int32_t)(feetY + cand[c][1]);
        if (SpawnBoxFree(cx, fy, hw, hu, mtx, mty)) { X = cx; Y = fy; used = c; break; }
    }
if (used < 0) {
    // v3.38: fallback đúng vị trí player feet (chỗ player đứng là chỗ trống chắc chắn)
    int32_t tcx = (int32_t)(pcx / 16);
    int32_t tfy = (int32_t)(feetY / 16);
    if (tcx < 2) tcx = 2;
    if (tcx > mtx - 3) tcx = mtx - 3;
    if (tfy < 3) tfy = 3;
    if (tfy > mty - 3) tfy = mty - 3;
    X = tcx * 16;
    Y = tfy * 16;
    LOGI("Summon: no space, fallback to player feet (%d,%d)", X, Y);
}
    s_spawn_stagger = (s_spawn_stagger + 1) % 25;


    int pc = il2::f_method_get_param_count ? il2::f_method_get_param_count(g_m_npc_newnpc) : 10;
    if (pc < 4 || pc > 16) { g_in_esp_scan = 0; return false; }

    int32_t startVal = 0;
    float aiVal = 0.0f;
    int32_t targetVal = 255;
    // v3.44: nếu full slot → free 1 slot cho boss
if (is_boss) {
    int freeSlot = FindOrFreeNpcSlot();
    if (freeSlot >= 0) {
        startVal = freeSlot;
        LOGI("Summon: free slot %d cho boss type=%d", freeSlot, type);
    }
}

    void* src = nullptr;
    void* sexc = nullptr;
    const char* src_name = "null";
    if (is_town) {
        if (g_m_src_town) {
            sexc = nullptr;
            src = il2::f_runtime_invoke(g_m_src_town, nullptr, nullptr, &sexc);
            if (!sexc && src) src_name = "town";
            else { src = nullptr; sexc = nullptr; }
        }
        if (!src && g_m_src_natural) {
            sexc = nullptr;
            src = il2::f_runtime_invoke(g_m_src_natural, nullptr, nullptr, &sexc);
            if (!sexc && src) src_name = "natural";
            else { src = nullptr; sexc = nullptr; }
        }
    } else {
        int32_t myIdx = ReadStaticI32Field(g_main_myplayer_field, 0);
        if (g_m_src_boss) {
            sexc = nullptr;
            void* sargs[1] = { &myIdx };
            src = il2::f_runtime_invoke(g_m_src_boss, nullptr, sargs, &sexc);
            if (!sexc && src) src_name = "boss";
            else { src = nullptr; sexc = nullptr; }
        }
        if (!src && g_m_src_natural) {
            sexc = nullptr;
            src = il2::f_runtime_invoke(g_m_src_natural, nullptr, nullptr, &sexc);
            if (!sexc && src) src_name = "natural";
            else { src = nullptr; sexc = nullptr; }
        }
    }

    // v3.39 FIX QUAN TRỌNG: NewNPC nhận TỌA ĐỘ PIXEL, không phải tile!
    // Trước đây code truyền X/16,Y/16 => NewNPC đặt boss ở gần gốc bản đồ (sky rìa thế giới),
    // phần write vị trí sau spawn mới kéo về trước mặt — vì vậy nhiều boss (King Slime,
    // Queen Bee, Golem, Martian Saucer) init/assemble sai chỗ, xuất hiện ngoài bản đồ
    // hoặc tự biến mất. Bây giờ NewNPC chạy đúng tại điểm trước mặt người chơi.
    int32_t PX = X;
    int32_t PY = Y - 24;   // NewNPC lấy tâm: hạ ~nửa chiều cao để chân boss nằm đúng Y
    if (PX < 64) PX = 64;
    if (PX > mtx * 16 - 64) PX = mtx * 16 - 64;
    if (PY < 64) PY = 64;
    if (PY > mty * 16 - 64) PY = mty * 16 - 64;

    // v3.43: chi Queen Bee (222) con di duong VANILLA (SpawnOnPlayer) — da chay dung.
    // GOLEM (245) TRO VE DUONG NewNPC: SpawnOnPlayer dat boss tai player.Center +- 60px
    // => than Golem 150px bi vui ~4 tiles DUOI DAT (wiki: "terrain ... cause Golem to
    // get stuck ... unable to jump around"). Bee song sot vi la boss BAY tu chui ra
    // khoi block; Golem la boss di bo => ket dat luon, ke nhu khong spawn. NewNPC +
    // box search 9x14 tiles da validate trong thoang => golem dung hoan toan tren mat
    // dat giong nhu dung tren altar.
    void* exc = nullptr;
    void* retobj = nullptr;
    int spawned_vanilla = 0;
    // LUU Y: SpawnOnPlayer tra VOID => runtime_invoke TRA nullptr; khong duoc dung
    // retobj de xet thanh cong, chi tin exc == null.
    if (is_boss && type == 222) {
        int32_t myIdx2 = ReadStaticI32Field(g_main_myplayer_field, 0);
        if (g_m_npc_spawn_onplayer) {
            float zai = 0.0f;
            void* sargs2[6] = { &myIdx2, &type, &zai, &zai, &zai, &zai };
            exc = nullptr;
            il2::f_runtime_invoke(g_m_npc_spawn_onplayer, nullptr, sargs2, &exc);
            if (!exc) {
                spawned_vanilla = 1;
                LOGI("Summon: SpawnOnPlayer vanilla OK (type=%d player=%d)", type, myIdx2);
            } else {
                LOGI("Summon: SpawnOnPlayer exception -> try SpawnBoss/NewNPC");
            }
        }
        if (!spawned_vanilla && g_m_npc_spawnboss) {
            float zai = 0.0f;
            void* sargs3[8] = { &PX, &PY, &type, &myIdx2, &zai, &zai, &zai, &zai };
            exc = nullptr;
            il2::f_runtime_invoke(g_m_npc_spawnboss, nullptr, sargs3, &exc);
            if (!exc) {
                spawned_vanilla = 1;
                LOGI("Summon: SpawnBoss vanilla OK (type=%d px=(%d,%d))", type, PX, PY);
            } else {
                LOGI("Summon: SpawnBoss exception -> NewNPC");
            }
        }
    }
    if (!spawned_vanilla) {
    void* args[16] = {nullptr};
    args[0] = &src;   // v3.40 FIX: runtime_invoke can POINTER-TO-STORAGE; truoc day truyen
                      // src (object) nen game doc nham object header lam spawnSource rac
    args[1] = &PX;
    args[2] = &PY;
    int32_t npcTypeForNew = is_town ? 1 : type;
    args[3] = &npcTypeForNew;
    if (pc >= 5)  args[4] = &startVal;
    if (pc >= 6)  args[5] = &aiVal;
    if (pc >= 7)  args[6] = &aiVal;
    if (pc >= 8)  args[7] = &aiVal;
    if (pc >= 9)  args[8] = &aiVal;
    if (pc >= 10) args[9] = &targetVal;
    for (int i = 10; i < pc; i++) args[i] = &aiVal;

    LOGI("Summon: calling NewNPC type=%d pos=(%d,%d)px src=%s",
         npcTypeForNew, PX, PY, src_name);
    retobj = il2::f_runtime_invoke(g_m_npc_newnpc, nullptr, args, &exc);
    }   // v3.40: het nhanh NewNPC (khi khong dung vanilla)

    int32_t idx = -1;
    if (exc) {
        const char* exc_cls = "?";
        if (il2::f_class_get_name) {
            void* ek = *(void**)exc;
            if (ek) { const char* en = il2::f_class_get_name(ek); if (en) exc_cls = en; }
        }
        LOGE("Summon: NewNPC exception type=%d exc=%s", type, exc_cls);
        snprintf(g_summon_msg, sizeof(g_summon_msg), "LOI NewNPC (%s)", exc_cls);
        g_in_esp_scan = 0;
        return false;
    }
    if (spawned_vanilla) {
        // v3.41: ham vanilla tra void — tim NPC vua spawn trong mang theo type
        int32_t fidx = -1;
        if (!FindTownNpc(type, &fidx)) {
            snprintf(g_summon_msg, sizeof(g_summon_msg), "Spawn OK nhung khong thay NPC");
            LOGE("Summon: vanilla spawn type=%d nhung khong tim thay NPC trong mang", type);
            g_in_esp_scan = 0;
            return false;
        }
        idx = fidx;
        LOGI("Summon: vanilla NPC tai slot %d", idx);
    } else {
#ifdef __LP64__
        const int kBoxedOff = 0x10;
#else
        const int kBoxedOff = 0x08;
#endif
        idx = retobj ? *(volatile int32_t*)((char*)retobj + kBoxedOff) : -1;
        if (idx < 0 || idx >= 200) {
            LOGE("Summon: het slot NPC (idx=%d)", idx);
            snprintf(g_summon_msg, sizeof(g_summon_msg), "HET SLOT NPC (idx=%d)", idx);
            if (idx >= 0 && idx < 200) {
                void* nbo = GetNpcObjByIdx(idx);
                if (nbo) {
                    if (!g_f_life) g_f_life = Field(g_npc_class, "life");
                    if (!g_f_npc_active) g_f_npc_active = Field(g_npc_class, "active");
                    if (g_f_life && il2::f_field_set_value) { int32_t z=0; il2::f_field_set_value(nbo, g_f_life, &z); }
                    if (g_f_npc_active && il2::f_field_set_value) { uint8_t z=0; il2::f_field_set_value(nbo, g_f_npc_active, &z); }
                }
            }
            g_in_esp_scan = 0;
            return false;
        }
    }
    void* npcObj = GetNpcObjByIdx(idx);
    if (!npcObj) {
        LOGE("Summon: khong doc duoc NPC #%d", idx);
        g_in_esp_scan = 0;
        return false;
    }

    if (!g_f_npc_active) g_f_npc_active = Field(g_npc_class, "active");
    if (!g_f_npc_type)   g_f_npc_type   = Field(g_npc_class, "type");
    if (!g_f_life)       g_f_life       = Field(g_npc_class, "life");
    if (!g_f_pos)        g_f_pos        = Field(g_npc_class, "position");
    if (!g_f_pos)        g_f_pos        = il2::find_field_fuzzy(g_npc_class, "position");
    if (is_town) {
        if (!g_npc_homeless_field)    g_npc_homeless_field    = Field(g_npc_class, "homeless");
        if (!g_npc_homedespawn_field) g_npc_homedespawn_field = Field(g_npc_class, "homelessDespawn");
        if (!g_npc_hometilex_field)   g_npc_hometilex_field   = Field(g_npc_class, "homeTileX");
        if (!g_npc_hometiley_field)   g_npc_hometiley_field   = Field(g_npc_class, "homeTileY");
        if (!g_f_npc_whoami)          g_f_npc_whoami          = Field(g_npc_class, "whoAmI");
        if (!g_f_npc_variation)       g_f_npc_variation       = Field(g_npc_class, "townNpcVariationIndex");
        if (!g_f_npc_givenname)       g_f_npc_givenname       = Field(g_npc_class, "GivenName");
        if (!g_f_npc_shop)            g_f_npc_shop            = Field(g_npc_class, "shop");
    }
    if (!g_off_pos) {
        g_off_pos  = FieldOff(g_f_pos, 0x14);
        g_off_act  = FieldOff(g_f_npc_active, 0x49);
        g_off_typ  = FieldOff(g_f_npc_type, 0x164);
        g_off_hl   = FieldOff(g_npc_homeless_field, 0x248);
        g_off_hdx  = FieldOff(g_npc_hometilex_field, 0x250);
        g_off_hdy  = FieldOff(g_npc_hometiley_field, 0x254);
        g_off_hdes = FieldOff(g_npc_homedespawn_field, 0x249);
    }
    if (!g_off_whoami && g_f_npc_whoami) g_off_whoami = FieldOff(g_f_npc_whoami, 0x4C);
    if (!g_off_variation && g_f_npc_variation) g_off_variation = FieldOff(g_f_npc_variation, 0xAC);

    if (is_town) {
        if (!g_m_npc_setdefaults)
            g_m_npc_setdefaults = il2::f_method_from_name(g_npc_class, "SetDefaults", 2);
        if (g_m_npc_setdefaults) {
            static uint8_t s_spawnparams[32];
            memset(s_spawnparams, 0, sizeof(s_spawnparams));
            void* sargs[2] = { &type, s_spawnparams };
            void* sd_exc = nullptr;
            il2::f_runtime_invoke(g_m_npc_setdefaults, npcObj, sargs, &sd_exc);
            if (sd_exc) {
                const char* exc_cls = "?";
                if (il2::f_class_get_name) {
                    void* ek = *(void**)sd_exc;
                    if (ek) { const char* en = il2::f_class_get_name(ek); if (en) exc_cls = en; }
                }
                LOGE("Summon: SetDefaults(%d) exception %s", type, exc_cls);
                snprintf(g_summon_msg, sizeof(g_summon_msg), "SetDefaults loi (%s)", exc_cls);
                if (g_f_life && il2::f_field_set_value) { int32_t z=0; il2::f_field_set_value(npcObj, g_f_life, &z); }
                if (g_f_npc_active && il2::f_field_set_value) { uint8_t z=0; il2::f_field_set_value(npcObj, g_f_npc_active, &z); }
                if (g_off_pos > 0) WriteV2Raw(npcObj, g_off_pos, -99999.0f, -99999.0f);
                g_in_esp_scan = 0;
                return false;
            }
            LOGI("Summon: SetDefaults OK seed slime -> type=%d slot=%d", type, idx);

            // 1) whoAmI = idx
            {
                int32_t cur_who = -1;
                if (g_f_npc_whoami) ReadI32(npcObj, g_f_npc_whoami, &cur_who);
                if (g_f_npc_whoami && il2::f_field_set_value) {
                    int32_t widx = idx;
                    il2::f_field_set_value(npcObj, g_f_npc_whoami, &widx);
                }
                if (g_off_whoami > 0) WriteI32Raw(npcObj, g_off_whoami, idx);
                LOGI("Summon: whoAmI %d -> %d", cur_who, idx);
            }
            // 2) active = 1
            if (g_f_npc_active && il2::f_field_set_value) { uint8_t one = 1; il2::f_field_set_value(npcObj, g_f_npc_active, &one); }
            if (g_off_act > 0) WriteU8Raw(npcObj, g_off_act, 1);
            // 3) GivenName deterministic
            if (g_f_npc_givenname && il2::f_string_new && il2::f_field_set_value) {
                const char* nm = "NPC";
                for (int i = 0; i < kSummonTownCount; i++)
                    if (kSummonTown[i].id == type) { nm = kSummonTown[i].name; break; }
                if (type == 441) nm = "Eldric";
                void* strobj = il2::f_string_new(nm);
                if (strobj) {
                    il2::f_field_set_value(npcObj, g_f_npc_givenname, &strobj);
                    LOGI("Summon: GivenName='%s'", nm);
                }
            }
            // 4) variation = 0
            if (g_f_npc_variation && il2::f_field_set_value) { int32_t v = 0; il2::f_field_set_value(npcObj, g_f_npc_variation, &v); }
            if (g_off_variation > 0) WriteI32Raw(npcObj, g_off_variation, 0);
        } else {
            LOGE("Summon: khong tim thay SetDefaults");
        }
    }

    // v3.42 FIX GOLEM: duong VANILLA (SpawnOnPlayer/SpawnBoss) — game tu dat boss
    // dung cho giong het summon bang item that => KHONG teleport nua. Teleport chi
    // keo THAN Golem di xa khoi dau/2 tay dang assemble (AI sinh phan than o frame
    // keo theo) => Golem bi ro rieng, im lung. Bee song sot vi la boss don the.
    // Duong NewNPC van giu teleport (spawn tai box da tinh, can gan ve dung cho).
    float px = (float)X, py = (float)Y;
    if (!spawned_vanilla) {
        int32_t wv = 0, hv = 0;
        if (!g_f_width)  g_f_width  = Field(g_npc_class, "width");
        if (!g_f_height) g_f_height = Field(g_npc_class, "height");
        if (g_f_width)  ReadI32(npcObj, g_f_width, &wv);
        if (g_f_height) ReadI32(npcObj, g_f_height, &hv);
        if (wv <= 0) wv = 20;
        if (hv <= 0) hv = 42;
        float txp = (float)X - (float)wv * 0.5f;
        float typ = (float)Y - (float)hv;
        if (g_f_pos && g_off_pos > 0) {
            WriteV2Raw(npcObj, g_off_pos, txp, typ);
            px = txp; py = typ;
        }
    } else {
        V2 cv; cv.x = 0.0f; cv.y = 0.0f;
        if (g_f_pos && il2::f_field_get_value) {
            il2::f_field_get_value(npcObj, g_f_pos, &cv);
            px = cv.x; py = cv.y;
        }
    }

    int32_t ntype = 0;
    if (g_f_npc_type) ReadI32(npcObj, g_f_npc_type, &ntype);

    if (is_town) {
        int32_t tx = X / 16;
        int32_t ty = (Y + 4) / 16;
        uint8_t zero = 0;
        if (g_m_updatehome) {
            uint8_t hless0 = 0;
            void* a2[3] = { &hless0, &tx, &ty };
            void* exc2 = nullptr;
            il2::f_runtime_invoke(g_m_updatehome, npcObj, a2, &exc2);
        }
        WriteU8Raw(npcObj, g_off_hl, 0);
        WriteI32Raw(npcObj, g_off_hdx, tx);
        WriteI32Raw(npcObj, g_off_hdy, ty);
        WriteU8Raw(npcObj, g_off_hdes, 0);
        if (il2::f_field_set_value) {
            if (g_npc_homeless_field)    il2::f_field_set_value(npcObj, g_npc_homeless_field, &zero);
            if (g_npc_homedespawn_field) il2::f_field_set_value(npcObj, g_npc_homedespawn_field, &zero);
            if (g_npc_hometilex_field)   il2::f_field_set_value(npcObj, g_npc_hometilex_field, &tx);
            if (g_npc_hometiley_field)   il2::f_field_set_value(npcObj, g_npc_hometiley_field, &ty);
        }
        g_pin_idx = idx; g_pin_type = (ntype != 0) ? ntype : type;
    g_pin_px = px; g_pin_py = py;
    g_pin_until = ImGui::GetTime() + 2.0;
    g_pin_active = 1;
    LOGI("Summon: town #%d pos=(%.0f,%.0f) home=(%d,%d)", idx, px, py, tx, ty);
} else if (is_boss) {
    // v3.38: pin boss 5s + set target=myPlayer (fix King Slime teleport, Martian Saucer fly, Christmas đứng im)
    g_pin_idx = idx; g_pin_type = (ntype != 0) ? ntype : type;
    g_pin_px = px; g_pin_py = py;
    g_pin_until = ImGui::GetTime() + 2.0;   // v3.42: chi 2s target-assert, khong yank
    g_pin_active = 1;
    if (!g_f_npc_target) g_f_npc_target = Field(g_npc_class, "target");
    if (g_f_npc_target && il2::f_field_set_value) {
        int32_t myIdx = ReadStaticI32Field(g_main_myplayer_field, 0);
        il2::f_field_set_value(npcObj, g_f_npc_target, &myIdx);
    }
    // v3.41: timeLeft cao — boss su kien khong co event van khong despawn khi xa
    if (g_f_npc_timeleft && il2::f_field_set_value) {
        int32_t tl = 72000;
        il2::f_field_set_value(npcObj, g_f_npc_timeleft, &tl);
        LOGI("Summon: timeLeft -> 72000 (chong despawn boss-only)");
    }
    LOGI("Summon: boss #%d pinned 2s target-only (no yank)", idx);
} else {
    g_pin_active = 0; g_pin_idx = -1;
}
    snprintf(g_summon_msg, sizeof(g_summon_msg), "OK #%d type=%d box=%d @%d,%d",
             idx, type, used, X, Y);
    snprintf(g_dbg_line, sizeof(g_dbg_line), "#%d pos=(%.0f,%.0f)", idx, px, py);
    g_skip_esp_frames = 10;  // v3.39: skip ESP ~10 frame sau spawn (giảm race khi boss tự assemble)
    g_in_esp_scan = 0;
    return true;
}

static void SummonTick(void) {
    if (!g_pin_active || g_pin_idx < 0) return;
    if (sigsetjmp(g_esp_jmp, 1) != 0) {
        g_in_esp_scan = 0;
        g_esp_fault_count++;
        g_fault_sig = 0;
        g_pin_active = 0;
        return;
    }
    g_in_esp_scan = 1;
    do {
        void* npcObj = GetNpcObjByIdx(g_pin_idx);
        if (!npcObj) break;
        uint8_t act = 1;
        if (g_f_npc_active) { ReadU8(npcObj, g_f_npc_active, &act); if (!act) break; }
        int32_t ty = 0;
        if (g_f_npc_type) { ReadI32(npcObj, g_f_npc_type, &ty); if (ty != 0 && ty != g_pin_type) break; }
        V2 pv; pv.x = 0.0f; pv.y = 0.0f;
        if (g_f_pos && il2::f_field_get_value) il2::f_field_get_value(npcObj, g_f_pos, &pv);
double now = ImGui::GetTime();
(void)pv;
// v3.42 FIX GIAT GIAT: BO hoan toan viec keo boss ve diem pin (yank). Truoc day moi
// tick deu ghi position tu render thread — dua voi physics/AI cua game main thread
// => boss bi rubber-band (giat giat) ngay sau khi spawn. Gio chi dam bao target =
// myPlayer trong 2 giay dau (ghi it lan, chi khi target doi), sau do game tu chay AI
// binh thuong. Chong bien mat da du timeLeft=72000 set 1 lan khi spawn.
if (now < g_pin_until) {
    if (!g_f_npc_target) g_f_npc_target = Field(g_npc_class, "target");
    if (g_f_npc_target && il2::f_field_set_value) {
        int32_t myIdx = ReadStaticI32Field(g_main_myplayer_field, 0);
        int32_t curT = -1;
        if (ReadI32(npcObj, g_f_npc_target, &curT) && curT != myIdx)
            il2::f_field_set_value(npcObj, g_f_npc_target, &myIdx);
    }
} else {
    g_pin_active = 0;
}
    } while (0);
    g_in_esp_scan = 0;
}

static void RescueStuckTownNpcs(void) {
    if (sigsetjmp(g_esp_jmp, 1) != 0) {
        g_in_esp_scan = 0;
        g_esp_fault_count++;
        g_fault_sig = 0;
        return;
    }
    g_in_esp_scan = 1;
    do {
        if (!EspInitRuntime() || !g_npc_class || !g_main_npc_field) break;
        if (!g_f_pos || !il2::f_field_get_value) break;
        if (!g_f_npc_active) g_f_npc_active = Field(g_npc_class, "active");
        if (!g_f_npc_type)   g_f_npc_type   = Field(g_npc_class, "type");
        if (!g_f_width)      g_f_width      = Field(g_npc_class, "width");
        if (!g_f_height)     g_f_height     = Field(g_npc_class, "height");
        void* f_town     = Field(g_npc_class, "townNPC");
        void* f_homeless = g_npc_homeless_field    ? g_npc_homeless_field    : Field(g_npc_class, "homeless");
        void* f_htx      = g_npc_hometilex_field   ? g_npc_hometilex_field   : Field(g_npc_class, "homeTileX");
        void* f_hty      = g_npc_hometiley_field   ? g_npc_hometiley_field   : Field(g_npc_class, "homeTileY");
        if (!f_town || !f_homeless || !f_htx || !f_hty) break;
        if (!g_off_pos) g_off_pos = FieldOff(g_f_pos, 0x14);
        if (!g_off_hl)  g_off_hl  = FieldOff(f_homeless, 0x248);
        if (!g_off_hdx) g_off_hdx = FieldOff(f_htx, 0x250);
        if (!g_off_hdy) g_off_hdy = FieldOff(f_hty, 0x254);

        float pcx = 0.0f, pcy = 0.0f;
        if (!GetPlayerCenter(&pcx, &pcy)) break;
        int32_t mtx = ReadStaticI32Field(g_main_maxtilesx_field, 8400);
        int32_t mty = ReadStaticI32Field(g_main_maxtilesy_field, 2400);
        float worldW = (float)mtx * 16.0f;
        float worldH = (float)mty * 16.0f;

        void* arr = nullptr;
        il2::f_field_static_get(g_main_npc_field, &arr);
        void* data = nullptr; int len = 0;
        if (!ReadArrayHeader(arr, nullptr, &data, &len)) break;
        int lim = (len < 200) ? len : 200;
        for (int i = 0; i < lim; i++) {
            void* o = ((void**)data)[i];
            if (!o) continue;
            uint8_t act = 0;
            if (!ReadU8(o, g_f_npc_active, &act) || !act) continue;
            uint8_t town = 0;
            if (!ReadU8(o, f_town, &town) || !town) continue;
            V2 pv; pv.x = 0.0f; pv.y = 0.0f;
            ReadF2(o, g_f_pos, &pv);
            bool outside = (pv.x < 0.0f || pv.y < 0.0f || pv.x > worldW || pv.y > worldH);
            if (!outside) continue;
            int32_t wv = 0, hv = 0;
            if (g_f_width)  ReadI32(o, g_f_width, &wv);
            if (g_f_height) ReadI32(o, g_f_height, &hv);
            if (wv <= 0) wv = 20;
            if (hv <= 0) hv = 42;
            float nx = pcx - (float)wv * 0.5f;
            float ny = pcy - (float)hv * 0.5f;
            WriteV2Raw(o, g_off_pos, nx, ny);
            int32_t ptx = (int32_t)(pcx / 16.0f);
            int32_t pty = (int32_t)(pcy / 16.0f);
            uint8_t zero = 0;
            WriteU8Raw(o, g_off_hl, 0);
            WriteI32Raw(o, g_off_hdx, ptx);
            WriteI32Raw(o, g_off_hdy, pty);
            if (il2::f_field_set_value) {
                il2::f_field_set_value(o, f_homeless, &zero);
                il2::f_field_set_value(o, f_htx, &ptx);
                il2::f_field_set_value(o, f_hty, &pty);
            }
        }
    } while (0);
    g_in_esp_scan = 0;
}

// v3.58: luoi nut vu khi — id = 0 la dong TIEU DE NHOM (SWORDS/YOYOS/...),
// bam nut tra item vao slot trong dau tien cua inventory. Moi tab 1 mau trang.
static void DrawWeaponTab(const SummonEntry* entries, int count, ImU32 col) {
    float spacing = 6.0f;
    float col_w = (ImGui::GetContentRegionAvail().x - spacing) * 0.5f;
    if (col_w < 100.0f) col_w = 100.0f;
    bool pair_open = false;
    for (int i = 0; i < count; i++) {
        if (entries[i].id == 0) {  // tieu de nhom
            ImDrawList* dlt = ImGui::GetWindowDrawList();
            ImFont* bf = g_font_bold ? g_font_bold : ImGui::GetFont();
            ImVec2 tp = ImGui::GetCursorScreenPos();
            AddTextCrisp(dlt, bf, 19.0f, ImVec2(tp.x + 4.0f, tp.y + 3.0f),
                         IM_COL32(224, 232, 246, 240), entries[i].name, true);
            ImGui::Dummy(ImVec2(col_w * 2.0f + spacing, 27.0f));
            pair_open = false;
            continue;
        }
        ImGui::PushID(i);
        bool clicked = SummonButton(entries[i].name, ImVec2(col_w, 58), 22.0f, col);
        if (clicked && !UiTapBlocked()) {
            bool ok = GiveItemToInventory(entries[i].id);
            snprintf(g_summon_msg, sizeof(g_summon_msg),
                     ok ? "Give %s" : "GIVE FAIL %s", entries[i].name);
            LOGI("Give: %s id=%d %s", entries[i].name, entries[i].id, ok ? "OK" : "FAIL");
        }
        ImGui::PopID();
        if (!pair_open && i + 1 < count && entries[i + 1].id != 0) {
            ImGui::SameLine(0, spacing);
            pair_open = true;
        } else {
            pair_open = false;
        }
    }
}

static void DrawSummonTab(int which) {
    static double s_rescue_last = 0.0;
    if (which == 0 && g_rescue_enabled && ImGui::GetTime() - s_rescue_last >= 0.4) {
        s_rescue_last = ImGui::GetTime();
        RescueStuckTownNpcs();
    }

    struct HoldState { ImGuiID id; double next_t; bool fired; };
    static HoldState s_holds[96];
    static int s_hold_n = 0;
    auto Grid = [](const SummonEntry* entries, int count, bool is_town, bool is_boss, ImU32 theme) {
    float spacing = 6.0f;
    float col_w = (ImGui::GetContentRegionAvail().x - spacing) * 0.5f;
    if (col_w < 100.0f) col_w = 100.0f;
    for (int i = 0; i < count; i++) {
        ImGui::PushID(i);
        bool clicked = SummonButton(entries[i].name, ImVec2(col_w, 58), 22.0f, theme);
        bool held = ImGui::IsItemActive();
        ImGuiID bid = ImGui::GetItemID();
        HoldState* hs = nullptr;
        for (int h = 0; h < s_hold_n; h++)
            if (s_holds[h].id == bid) { hs = &s_holds[h]; break; }
        if (!hs && s_hold_n < 96) {
            hs = &s_holds[s_hold_n++];
            hs->id = bid; hs->next_t = 0.0; hs->fired = false;
        }
        // v3.38: special boss spawn (Twins + Moon Lord full)
        auto DoSummon = [&]() {
            if (is_boss && entries[i].id == 125) {
                // The Twins — spawn cả 2 mắt
                if (!FindTownNpc(125, nullptr)) SummonNpc(125, false, true);
                if (!FindTownNpc(126, nullptr)) SummonNpc(126, false, true);
            } else if (is_boss && entries[i].id == 396) {
                // Moon Lord — head + core + 2 hands
                SummonNpc(396, false, true);
                if (!FindTownNpc(397, nullptr)) SummonNpc(397, false, true);
                if (!FindTownNpc(398, nullptr)) SummonNpc(398, false, true);
                if (!FindTownNpc(399, nullptr)) SummonNpc(399, false, true);
            } else {
                SummonNpc(entries[i].id, is_town, is_boss);
                if (entries[i].id == 368) g_world_action = 25;   // tao hang moi cho ong ban dao
            }
        };
        if (hs) {
            double now = ImGui::GetTime();
            if (held) {
                if (hs->next_t <= 0.0) hs->next_t = now + 0.50;
                if (now >= hs->next_t) {
                    hs->fired = true;
                    // v3.38: boss spam chậm hơn (400ms vs 120ms) → giảm race với game main thread
                    hs->next_t = now + (is_boss ? 0.40 : 0.12);
                    if (!UiTapBlocked()) DoSummon();
                }
            } else if (!clicked) {
                hs->next_t = 0.0;
                hs->fired = false;
            }
        }
        if (clicked) {
            if (hs && hs->fired) hs->fired = false;
            else DoSummon();
        }
        ImGui::PopID();
        if (i % 2 == 0 && i + 1 < count) ImGui::SameLine(0, spacing);
    }
};
    // v3.58: moi tab chi 1 nhom, cung mau trang UI_SUMMON_BTN
    if (which == 0) {
        BeginPanel("TOWN NPC", UI_SUMMON_BTN);
        Grid(kSummonTown, kSummonTownCount, true, false, UI_SUMMON_BTN);
        EndPanel();
    } else if (which == 1) {
        BeginPanel("BOUND NPC", UI_SUMMON_BTN);
        Grid(kSummonBound, kSummonBoundCount, false, false, UI_SUMMON_BTN);
        EndPanel();
    } else if (which == 2) {
        BeginPanel("BOSS", UI_SUMMON_BTN);
        Grid(kSummonBoss, kSummonBossCount, false, true, UI_SUMMON_BTN);
        EndPanel();
    } else if (which == 3) {
        BeginPanel("ENEMIES", UI_SUMMON_BTN);
        Grid(kSummonEnemy, kSummonEnemyCount, false, false, UI_SUMMON_BTN);
        EndPanel();
    }
}

// ===== AUTO DODGE + FAST HEAL (chay trong tick game) =====
static void *g_sv_projs = nullptr, *g_sv_proj_cls = nullptr, *g_sv_proj_arr = nullptr;
static void *g_sv_p_active, *g_sv_p_pos, *g_sv_p_vel, *g_sv_p_w, *g_sv_p_h, *g_sv_p_host, *g_sv_p_fri, *g_sv_p_dmg;
static void *g_sv_n_vel, *g_sv_n_dmg;
static void *g_sv_p_extra, *g_sv_p_ai, *g_sv_pl_god;
static void *g_sv_pl_mana, *g_sv_pl_manamax, *g_sv_pl_def, *g_sv_pl_imtime, *g_sv_pl_noblink, *g_sv_pl_hurtcd;
static void *g_sv_pl_vel, *g_sv_pl_life, *g_sv_pl_max, *g_sv_pl_immune, *g_sv_pl_dead;
static volatile bool g_sv_ready = false;

// goi tu luong ve: tim field 1 lan
static void SurvivalInit() {
    if (g_sv_ready || (!g_dodge_enabled && !g_heal_enabled && !g_god_enabled && !g_mana_enabled && !g_def_enabled)) return;
    if (!EspInitRuntime() || !g_main_class || !g_player_class || !g_npc_class) return;
    g_sv_proj_cls = il2::find_class_any_image("Terraria", "Projectile");
    if (!g_sv_proj_cls || !il2::f_array_class_get) return;
    g_sv_proj_arr = il2::f_array_class_get(g_sv_proj_cls, 1);
    g_sv_projs    = Field(g_main_class, "projectile");
    g_sv_p_active = Field(g_sv_proj_cls, "active");
    g_sv_p_pos    = Field(g_sv_proj_cls, "position");
    g_sv_p_vel    = Field(g_sv_proj_cls, "velocity");
    g_sv_p_w      = Field(g_sv_proj_cls, "width");
    g_sv_p_h      = Field(g_sv_proj_cls, "height");
    g_sv_p_host   = Field(g_sv_proj_cls, "hostile");
    g_sv_p_fri    = Field(g_sv_proj_cls, "friendly");
    g_sv_p_dmg    = Field(g_sv_proj_cls, "damage");
    if (!g_f_friendly) g_f_friendly = Field(g_npc_class, "friendly");
    g_sv_n_vel    = Field(g_npc_class, "velocity");
    g_sv_n_dmg    = Field(g_npc_class, "damage");
    g_sv_p_extra  = Field(g_sv_proj_cls, "extraUpdates");
    g_sv_p_ai     = Field(g_sv_proj_cls, "aiStyle");
    g_sv_pl_god   = Field(g_player_class, "creativeGodMode");
    g_sv_pl_mana    = Field(g_player_class, "statMana");
    g_sv_pl_manamax = Field(g_player_class, "statManaMax2");
    g_sv_pl_def     = Field(g_player_class, "statDefense");
    g_sv_pl_imtime  = Field(g_player_class, "immuneTime");
    g_sv_pl_noblink = Field(g_player_class, "immuneNoBlink");
    g_sv_pl_hurtcd  = Field(g_player_class, "hurtCooldowns");
    g_sv_pl_vel    = Field(g_player_class, "velocity");
    g_sv_pl_life   = Field(g_player_class, "statLife");
    g_sv_pl_max    = Field(g_player_class, "statLifeMax2");
    g_sv_pl_immune = Field(g_player_class, "immune");
    g_sv_pl_dead   = Field(g_player_class, "dead");
    EnsureSummonReady();
    g_sv_ready = g_sv_projs && g_sv_p_active && g_sv_p_pos && g_sv_p_vel && g_sv_p_w && g_sv_p_h &&
                 g_sv_p_host && g_sv_p_fri && g_sv_p_dmg && g_sv_n_vel && g_sv_n_dmg &&
                 g_sv_pl_vel && g_sv_pl_life && g_sv_pl_max && g_sv_pl_immune && g_sv_pl_dead;
}

struct SvThreat { float x, y, vx, vy, hw, hh, lx, ly; };   // lx,ly != 0: tia laser

static const float SV_HORIZON = 30.0f;   // nhin truoc 30 tick

// tick som nhat bi cham neu dung tai (x,y); khong bi cham tra ve SV_HORIZON
static float SvHitTime(const SvThreat* th, int n, float x, float y, float hw, float hh) {
    float best = SV_HORIZON;
    for (int i = 0; i < n; i++) {
        const SvThreat& s = th[i];
        if (s.lx != 0.0f || s.ly != 0.0f) {   // khoang cach toi doan thang
            float px = x - s.x, py = y - s.y;
            float u = fminf(2400.0f, fmaxf(0.0f, px * s.lx + py * s.ly));
            float dx = px - s.lx * u, dy = py - s.ly * u;
            float r = s.hw + fmaxf(hw, hh) + 24.0f;
            if (dx * dx + dy * dy < r * r) return 0.0f;
            continue;
        }
        // quet lien tuc (slab) nen dan nhanh khong lot qua giua 2 tick
        float p[2] = {s.x - x, s.y - y}, v[2] = {s.vx, s.vy};
        float e[2] = {hw + s.hw + 6.0f, hh + s.hh + 6.0f};
        float t0 = 0.0f, t1 = best;
        for (int a = 0; a < 2 && t0 <= t1; a++) {
            if (fabsf(v[a]) < 0.001f) {
                if (fabsf(p[a]) >= e[a]) t1 = -1.0f;
                continue;
            }
            float ta = (-e[a] - p[a]) / v[a], tb = (e[a] - p[a]) / v[a];
            t0 = fmaxf(t0, fminf(ta, tb));
            t1 = fminf(t1, fmaxf(ta, tb));
        }
        if (t0 <= t1) best = t0;
    }
    return best;
}

// khoang trong toi moi de doa gan nhat (cang lon cang thoang)
static float SvRoom(const SvThreat* th, int n, float x, float y) {
    float best = 300.0f;
    for (int i = 0; i < n; i++) {
        if (th[i].lx != 0.0f || th[i].ly != 0.0f) continue;
        float dx = th[i].x + th[i].vx * 8.0f - x, dy = th[i].y + th[i].vy * 8.0f - y;
        best = fminf(best, sqrtf(dx * dx + dy * dy) - fmaxf(th[i].hw, th[i].hh));
    }
    return best;
}

static bool SvBlocked(float x, float y, float hw, float hh) {
    for (int a = -1; a <= 1; a++)
        for (int b = -1; b <= 1; b++)
            if (TileSolidAt((int32_t)((x + a * (hw - 1.0f)) / 16.0f), (int32_t)((y + b * (hh - 1.0f)) / 16.0f)))
                return true;
    return false;
}

static void SvCollect(void* arrField, void* arrCls, bool isProj, float cx, float cy, SvThreat* th, int* n) {
    void* arr = nullptr;
    il2::f_field_static_get(arrField, &arr);
    void* data = nullptr; int len = 0;
    if (!arr || !ReadArrayHeader(arr, arrCls, &data, &len)) return;
    for (int i = 0; i < len && i < 1001 && *n < 256; i++) {
        void* o = ((void**)data)[i];
        if (!o) continue;
        uint8_t act = 0, fri = 0, host = 1;
        if (!ReadU8(o, isProj ? g_sv_p_active : g_f_active, &act) || !act) continue;
        ReadU8(o, isProj ? g_sv_p_fri : g_f_friendly, &fri);
        if (isProj) ReadU8(o, g_sv_p_host, &host);
        int32_t dmg = 0, w = 0, h = 0, extra = 0, ai = 0;
        ReadI32(o, isProj ? g_sv_p_dmg : g_sv_n_dmg, &dmg);
        if (fri || !host || dmg <= 0) continue;
        V2 pos = {0.0f, 0.0f}, vel = {0.0f, 0.0f};
        if (!ReadF2(o, isProj ? g_sv_p_pos : g_f_pos, &pos)) continue;
        ReadF2(o, isProj ? g_sv_p_vel : g_sv_n_vel, &vel);
        ReadI32(o, isProj ? g_sv_p_w : g_f_width, &w);
        ReadI32(o, isProj ? g_sv_p_h : g_f_height, &h);
        if (isProj) { ReadI32(o, g_sv_p_extra, &extra); ReadI32(o, g_sv_p_ai, &ai); }
        float x = pos.x + w * 0.5f, y = pos.y + h * 0.5f, hw = w * 0.5f, hh = h * 0.5f;
        float lx = 0.0f, ly = 0.0f;
        float vlen = sqrtf(vel.x * vel.x + vel.y * vel.y);
        if (ai == 84 && vlen > 0.01f) {          // tia laser dai (deathray)
            lx = vel.x / vlen; ly = vel.y / vlen;
        } else {
            if (fabsf(x - cx) > 900.0f || fabsf(y - cy) > 900.0f) continue;
            if (extra > 0 && extra < 10) { vel.x *= 1 + extra; vel.y *= 1 + extra; }
            if (ai == 64) { hw = fmaxf(hw, 80.0f); hh += 100.0f; }   // loc xoay
        }
        th[(*n)++] = { x, y, vel.x, vel.y, hw, hh, lx, ly };
    }
}

static void SurvivalTick(void* self) {
    if (!g_sv_ready || (!g_dodge_enabled && !g_heal_enabled)) return;
    if (!self || self != GetLocalPlayer() || IsInGameMenu()) return;

    uint8_t dead = 0, immune = 0;
    ReadU8(self, g_sv_pl_dead, &dead);
    int32_t life = 0, maxl = 0;
    ReadI32(self, g_sv_pl_life, &life);
    ReadI32(self, g_sv_pl_max, &maxl);
    if (dead || life <= 0) return;

    static float heal_acc = 0.0f;
    if (g_heal_enabled && life < maxl) {
        heal_acc += 100.0f / 60.0f;          // 100 mau/giay
        int32_t add = (int32_t)heal_acc;
        heal_acc -= (float)add;
        int32_t nl = life + add;
        if (nl > maxl) nl = maxl;
        il2::f_field_set_value(self, g_sv_pl_life, &nl);
    }

    static int cooldown = 0;
    if (cooldown > 0) { cooldown--; return; }
    ReadU8(self, g_sv_pl_immune, &immune);
    if (!g_dodge_enabled || g_god_enabled || g_noclip_enabled || immune) return;

    V2 pos = {0.0f, 0.0f}, vel = {0.0f, 0.0f};
    int32_t w = 20, h = 42;
    if (!ReadF2(self, g_player_pos_field, &pos)) return;
    ReadF2(self, g_sv_pl_vel, &vel);
    if (g_player_width_field)  ReadI32(self, g_player_width_field, &w);
    if (g_player_height_field) ReadI32(self, g_player_height_field, &h);
    float hw = w * 0.5f, hh = h * 0.5f, cx = pos.x + hw, cy = pos.y + hh;

    static SvThreat th[256]; int n = 0;
    SvCollect(g_sv_projs, g_sv_proj_arr, true, cx, cy, th, &n);
    SvCollect(g_main_npc_field, g_npc_arr_class, false, cx, cy, th, &n);
    float now = n ? SvHitTime(th, n, cx, cy, hw, hh) : SV_HORIZON;
    if (now >= 20.0f) return;                // chua nguy hiem

    // cham diem 16 huong x 5 khoang cach, chon cho an toan va thoang nhat
    float best = now * 100.0f, bx = cx, by = cy, bdy = 0.0f;
    for (float dist = 48.0f; dist <= 240.0f; dist += 48.0f) {
        for (int k = 0; k < 16; k++) {
            float ang = k * 0.392699f, dx = cosf(ang), dy = sinf(ang);
            float nx = cx + dx * dist, ny = cy + dy * dist;
            float score = SvHitTime(th, n, nx, ny, hw, hh) * 100.0f
                        + SvRoom(th, n, nx, ny)
                        - dist * 0.4f
                        - (dy < 0.0f ? -dy * 90.0f : 0.0f)   // bot bay len
                        + fabsf(dx) * 30.0f;                 // uu tien trai/phai
            if (score <= best) continue;
            if (SvBlocked(nx, ny, hw, hh) || SvBlocked((cx + nx) * 0.5f, (cy + ny) * 0.5f, hw, hh)) continue;
            best = score; bx = nx; by = ny; bdy = dy;
        }
    }
    if (bx == cx && by == cy) return;
    V2 np = {bx - hw, by - hh};
    il2::f_field_set_value(self, g_player_pos_field, &np);
    if (bdy <= 0.1f && vel.y > 0.0f) { vel.y = 0.0f; il2::f_field_set_value(self, g_sv_pl_vel, &vel); }
    cooldown = 3;
}

// chay sau Player.Update: ResetEffects da xong nen gia tri giu den luot sau
static void SurvivalPost(void* self) {
    if (!g_sv_ready || (!g_god_enabled && !g_mana_enabled && !g_def_enabled)) return;
    if (!self || self != GetLocalPlayer() || IsInGameMenu()) return;
    uint8_t dead = 0;
    ReadU8(self, g_sv_pl_dead, &dead);
    if (dead) return;
    if (g_god_enabled) {
        uint8_t on = 1;
        int32_t ticks = 60, maxl = 0;
        if (g_sv_pl_god)     il2::f_field_set_value(self, g_sv_pl_god, &on);
        il2::f_field_set_value(self, g_sv_pl_immune, &on);
        if (g_sv_pl_imtime)  il2::f_field_set_value(self, g_sv_pl_imtime, &ticks);
        if (g_sv_pl_noblink) il2::f_field_set_value(self, g_sv_pl_noblink, &on);
        void* cds = nullptr;                       // int[] hurtCooldowns (boss dung rieng)
        if (g_sv_pl_hurtcd && ReadRef(self, g_sv_pl_hurtcd, &cds)) {
            int32_t len = *(int32_t*)((char*)cds + 0x18);
            int32_t* v = (int32_t*)((char*)cds + 0x20);
            for (int k = 0; k < len && k < 16; k++) v[k] = ticks;
        }
        ReadI32(self, g_sv_pl_max, &maxl);         // bu ca mat mau do debuff
        if (maxl > 0) il2::f_field_set_value(self, g_sv_pl_life, &maxl);
    }
    if (g_mana_enabled && g_sv_pl_mana && g_sv_pl_manamax) {
        int32_t m = 0;
        ReadI32(self, g_sv_pl_manamax, &m);
        if (m > 0) il2::f_field_set_value(self, g_sv_pl_mana, &m);
    }
    if (g_def_enabled && g_sv_pl_def) {
        int32_t d = 9999;
        il2::f_field_set_value(self, g_sv_pl_def, &d);
    }
}

// ===== POWER: chay trong tick game =====
static void *g_pw_wing, *g_pw_wingmax, *g_pw_rocket, *g_pw_rocketmax, *g_pw_left, *g_pw_right, *g_pw_up,
    *g_pw_down, *g_pw_jump, *g_pw_fall, *g_pw_vel, *g_pw_pos, *g_pw_potion, *g_pw_btype, *g_pw_btime,
    *g_pw_dead, *g_pw_debuff, *g_pw_items, *g_pw_item_arr, *g_pw_item_pos, *g_pw_item_active,
    *g_pw_n_life, *g_pw_n_dmg, *g_pw_n_boss, *g_pw_n_friend;
static volatile bool g_pw_ready = false;

static bool ItemEspOn();
static bool PowerAny() {
    return g_onehit_enabled || g_fly_enabled || g_speed_enabled || g_noclip_enabled ||
           g_craft_enabled || g_minion_enabled || g_nocd_enabled || g_mine_enabled ||
           g_buff_enabled || g_invis_enabled || g_gravi_enabled || g_calm_enabled || g_battle_enabled ||
           g_luck_enabled || g_range_enabled || g_tp_enabled || g_tp_pending || ItemEspOn() ||
           g_light_enabled || g_reveal_enabled || g_freeze_enabled || g_vein_enabled || g_fish_enabled || g_homing_enabled ||
           g_fastatk_enabled || g_nokb_enabled || g_jump_enabled || g_dash_enabled || g_steal_enabled ||
           g_pierce_enabled || g_split_enabled || g_ignore_enabled || g_crit_enabled || g_nofall_enabled ||
           g_world_action || g_build_cmd || g_build_preview || g_freeze_time || g_sleep_enabled || g_stop_corrupt || g_stop_crimson || g_stop_hallow ||
           g_freefly_enabled;
}

// goi tu luong ve; field nao thieu thi chi chuc nang do khong chay
static void PowerInit() {
    if (g_pw_ready || !PowerAny()) return;
    if (!EspInitRuntime() || !g_main_class || !g_player_class || !g_npc_class) return;
    void* pc = g_player_class;
    g_pw_blockrange = Field(pc, "blockRange");
    g_pw_maxminion = Field(pc, "maxMinions");  g_pw_maxturret = Field(pc, "maxTurrets");
    g_pw_pick = Field(pc, "pickSpeed");        g_pw_tile = Field(pc, "tileSpeed");
    g_pw_wall = Field(pc, "wallSpeed");
    g_pw_wing = Field(pc, "wingTime");         g_pw_wingmax = Field(pc, "wingTimeMax");
    g_pw_rocket = Field(pc, "rocketTime");     g_pw_rocketmax = Field(pc, "rocketTimeMax");
    g_pw_left = Field(pc, "controlLeft");      g_pw_right = Field(pc, "controlRight");
    g_pw_up = Field(pc, "controlUp");          g_pw_down = Field(pc, "controlDown");
    g_pw_jump = Field(pc, "controlJump");      g_pw_fall = Field(pc, "fallStart");
    g_pw_vel = Field(pc, "velocity");          g_pw_pos = Field(pc, "position");
    g_pw_potion = Field(pc, "potionDelay");    g_pw_dead = Field(pc, "dead");
    g_pw_btype = Field(pc, "buffType");        g_pw_btime = Field(pc, "buffTime");
    g_pw_debuff = Field(g_main_class, "debuff");
    g_pw_n_life = Field(g_npc_class, "life");  g_pw_n_dmg = Field(g_npc_class, "damage");
    g_pw_n_boss = Field(g_npc_class, "boss");  g_pw_n_friend = Field(g_npc_class, "friendly");
    if (!g_sv_proj_cls) g_sv_proj_cls = il2::find_class_any_image("Terraria", "Projectile");
    if (g_sv_proj_cls && il2::f_array_class_get) {
        g_sv_proj_arr = il2::f_array_class_get(g_sv_proj_cls, 1);
        g_sv_projs = Field(g_main_class, "projectile");
    }
    void* wi = il2::find_class_any_image("Terraria", "WorldItem");
    if (wi && il2::f_array_class_get) {
        g_pw_item_arr = il2::f_array_class_get(wi, 1);
        g_pw_items = Field(g_main_class, "item");
        g_pw_item_pos = Field(wi, "position");
        g_pw_item_active = Field(wi, "active");
    }
    EnsureSummonReady();
    g_pw_ready = true;
}

static bool PwFlag(void* self, void* f) {
    uint8_t v = 0;
    if (f) ReadU8(self, f, &v);
    return v != 0;
}

static bool PowerPrePos(void* self, float* x, float* y) {
    if (!g_pw_ready || !(g_noclip_enabled || g_freefly_enabled) || !g_pw_pos || self != GetLocalPlayer()) return false;
    V2 p = {0.0f, 0.0f};
    if (!ReadF2(self, g_pw_pos, &p)) return false;
    *x = p.x; *y = p.y;
    return true;
}

// ===== ESP ITEM =====
struct TileMark { float x, y, w, h; int kind; };
static TileMark g_marks[200];
static volatile int g_mark_count = 0;

static bool ItemEspOn() {
    for (int k = 0; k < item_count; k++) if (item_toggles[k]) return true;
    return false;
}

// goi tu tick game, 1 lan moi giay, quanh nhan vat
static void ItemEspScan(void* self) {
    static int tick = 0;
    if (!ItemEspOn()) { g_mark_count = 0; return; }
    if (++tick < 60 || !g_il2_base || !g_pw_pos) return;
    tick = 0;
    V2 me = {0.0f, 0.0f};
    if (!ReadF2(self, g_pw_pos, &me)) return;
    auto getTile = (int32_t (*)(int32_t, int32_t, void*))(g_il2_base + 0x15EDEE8ULL);   // TileData.GetTileSafely
    auto active  = (uint8_t (*)(int32_t*, void*))(g_il2_base + 0x16DB5B8ULL);
    auto type    = (uint16_t (*)(int32_t*, void*))(g_il2_base + 0x16D8604ULL);
    auto frameX  = (int16_t (*)(int32_t*, void*))(g_il2_base + 0x16D8B60ULL);
    auto frameY  = (int16_t (*)(int32_t*, void*))(g_il2_base + 0x16D8D50ULL);
    int cx = (int)(me.x / 16.0f), cy = (int)(me.y / 16.0f), n = 0;
    int mx = ReadStaticI32Field(g_main_maxtilesx_field, 8400), my = ReadStaticI32Field(g_main_maxtilesy_field, 2400);
    g_mark_count = 0;
    for (int x = cx - 120; x <= cx + 120 && n < 200; x++) {
        if (x < 1 || x >= mx - 1) continue;
        for (int y = cy - 80; y <= cy + 80 && n < 200; y++) {
            if (y < 1 || y >= my - 1) continue;
            int32_t h = getTile(x, y, nullptr);
            if (!active(&h, nullptr)) continue;
            int ty = type(&h, nullptr), kind = -1, size = 2;
            if (ty == 12) kind = 0;
            else if (ty == 236) kind = 1;
            else if (ty == 21 || ty == 467) kind = 2;
            else if (ty == 187) { kind = 3; size = 3; }
            else if (ty == 219) { kind = 4; size = 3; }
            else if (ty == 238) kind = 5;
            else if (ty == 752) kind = 6;   // Huge Dragon Egg (item 6142), 2x2
            if (kind < 0 || !item_toggles[kind]) continue;
            int fx = frameX(&h, nullptr), fy = frameY(&h, nullptr);
            // chi lay o goc tren trai cua vat
            if (kind == 3) { if (fx != 918 || fy != 0) continue; }
            else if (fx % (18 * size) != 0 || fy % (18 * size) != 0) continue;
            float tw = (kind == 3 || kind == 4) ? 3.0f : 2.0f, th = (kind == 4) ? 3.0f : 2.0f;
            g_marks[n++] = { x * 16.0f, y * 16.0f, tw * 16.0f, th * 16.0f, kind };
        }
    }
    g_mark_count = n;
}

// ===== HAO QUANG BAY (ve o luong ve): dai lua cong mem + khoi tim =====
static float FxRand(int n) {   // so gia ngau nhien 0..1 on dinh theo n
    float v = sinf((float)n * 12.9898f) * 43758.5453f;
    return v - floorf(v);
}

static ImU32 FxAlpha(ImU32 col, float a) {
    int al = (int)(((col >> IM_COL32_A_SHIFT) & 0xFF) * fminf(1.0f, fmaxf(0.0f, a)));
    return (col & ~IM_COL32_A_MASK) | ((ImU32)al << IM_COL32_A_SHIFT);
}

// dai mau doc theo duong cong: giua dam, hai mep trong suot, hai dau thu tron
static void FxRibbon(ImDrawList* dl, const ImVec2* pts, int n, float width, ImU32 col, bool comet = false) {
    ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    ImVec2 pc, pl, pr;
    ImU32 pcol = 0;
    for (int i = 0; i < n; i++) {
        float u = (float)i / (float)(n - 1);
        ImVec2 a = pts[i > 0 ? i - 1 : i], b = pts[i < n - 1 ? i + 1 : i];
        float dx = b.x - a.x, dy = b.y - a.y, l = sqrtf(dx * dx + dy * dy);
        if (l < 0.001f) l = 1.0f;
        float w = width * (comet ? powf(1.0f - u, 0.7f) * fminf(1.0f, 0.55f + u * 5.0f)   // vet: dau to, duoi nhon
                                 : powf(fmaxf(0.0f, sinf(3.14159f * (0.08f + u * 0.92f))), 0.8f));
        ImVec2 c = pts[i], left(c.x - dy / l * w, c.y + dx / l * w), right(c.x + dy / l * w, c.y - dx / l * w);
        ImU32 cc = FxAlpha(col, comet ? powf(1.0f - u, 1.25f) * fminf(1.0f, 0.5f + u * 12.0f) : 1.0f - u * u), clear = col & ~IM_COL32_A_MASK;
        if (i) {
            dl->PrimReserve(12, 12);
            dl->PrimVtx(pc, uv, pcol); dl->PrimVtx(pl, uv, clear); dl->PrimVtx(left, uv, clear);
            dl->PrimVtx(pc, uv, pcol); dl->PrimVtx(left, uv, clear); dl->PrimVtx(c, uv, cc);
            dl->PrimVtx(pc, uv, pcol); dl->PrimVtx(c, uv, cc);       dl->PrimVtx(right, uv, clear);
            dl->PrimVtx(pc, uv, pcol); dl->PrimVtx(right, uv, clear); dl->PrimVtx(pr, uv, clear);
        }
        pc = c; pl = left; pr = right; pcol = cc;
    }
}

// cum khoi tron mem (tam dam, vien trong)
static void FxPuff(ImDrawList* dl, ImVec2 c, float r, ImU32 col) {
    ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    const int n = 14;
    ImU32 clear = col & ~IM_COL32_A_MASK;
    dl->PrimReserve(n * 3, n * 3);
    for (int i = 0; i < n; i++) {
        float a = i * 6.28318f / n, b = (i + 1) * 6.28318f / n;
        dl->PrimVtx(c, uv, col);
        dl->PrimVtx(ImVec2(c.x + cosf(a) * r, c.y + sinf(a) * r), uv, clear);
        dl->PrimVtx(ImVec2(c.x + cosf(b) * r, c.y + sinf(b) * r), uv, clear);
    }
}

static void FxStar(ImDrawList* dl, ImVec2 c, float r, ImU32 col) {
    float w = r * 0.18f;
    FxPuff(dl, c, r * 0.6f, FxAlpha(col, 0.5f));
    dl->AddQuadFilled(ImVec2(c.x, c.y - r), ImVec2(c.x + w, c.y), ImVec2(c.x, c.y + r), ImVec2(c.x - w, c.y), col);
    dl->AddQuadFilled(ImVec2(c.x - r, c.y), ImVec2(c.x, c.y - w), ImVec2(c.x + r, c.y), ImVec2(c.x, c.y + w), col);
}

struct FxSmoke { float x, y, vx, vy, age, life, size; };

static void DrawFlyAura() {
    static float dirx = 1.0f, diry = 0.0f, power = 0.0f, ring = -1.0f, spawn = 0.0f;
    static ImVec2 ring_at;
    static bool was_fast = false;
    static FxSmoke smoke[48];
    static int next = 0;
    if (g_fx_frames <= 0 || !g_freefly_enabled || !g_aura_enabled) {
        power = 0.0f; ring = -1.0f; was_fast = false;
        for (auto& s : smoke) s.life = 0.0f;
        return;
    }
    float dt = fminf(0.05f, ImGui::GetIO().DeltaTime);
    g_fx_frames = g_fx_frames - 1;
    V2 cam = GetCam(), z = GetZoom();
    float k = z.x > 0.01f ? z.x : 1.0f;
    ImVec2 c((g_fx_x - cam.x) * k, (g_fx_y - cam.y) * k);
    float vx = g_fly_vx, vy = g_fly_vy, speed = sqrtf(vx * vx + vy * vy);
    if (speed > 1.2f) {
        float nx = vx / speed, ny = vy / speed;
        if (nx * dirx + ny * diry < 0.2f) {      // quay dau / be gat: doi ngay, vet moc lai tu ngan
            dirx = nx; diry = ny; power *= 0.35f;
        } else {
            dirx += (nx - dirx) * fminf(1.0f, dt * 12.0f);
            diry += (ny - diry) * fminf(1.0f, dt * 12.0f);
            float l = sqrtf(dirx * dirx + diry * diry);
            if (l > 0.01f) { dirx /= l; diry /= l; }
        }
    }
    power += (fminf(1.0f, speed / 14.0f) - power) * fminf(1.0f, dt * 5.0f);
    float tm = (float)ImGui::GetTime();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    ImVec2 back(-dirx, -diry), side(diry, -dirx);
    auto at = [&](float along, float off) {
        return ImVec2(c.x + (back.x * along + side.x * off) * k, c.y + (back.y * along + side.y * off) * k);
    };

    // ===== vet gia toc: bam theo duong da bay, thuon nho va mo dan =====
    {
        const int H = 90;
        static ImVec2 hp[H];          // toa do the gioi, hp[0] moi nhat
        static float ht[H];
        static int hn = 0;
        static float glow = 0.0f;
        ImVec2 now(g_fx_x, g_fx_y);
        if (hn > 2) {                 // quay dau gap hoac dich chuyen: bo vet cu de khong bi gap khuc
            float ax = hp[0].x - hp[2].x, ay = hp[0].y - hp[2].y, bx = now.x - hp[0].x, by = now.y - hp[0].y;
            float al = sqrtf(ax * ax + ay * ay), bl = sqrtf(bx * bx + by * by);
            if (bl > 400.0f || (al > 4.0f && bl > 4.0f && (ax * bx + ay * by) / (al * bl) < -0.3f)) hn = 0;
        }
        if (!hn || fabsf(now.x - hp[0].x) + fabsf(now.y - hp[0].y) > 2.0f) {
            for (int i = (hn < H - 1 ? hn : H - 1); i > 0; i--) { hp[i] = hp[i - 1]; ht[i] = ht[i - 1]; }
            hp[0] = now; ht[0] = tm;
            if (hn < H) hn++;
        }
        while (hn > 0 && tm - ht[hn - 1] > 0.75f) hn--;          // diem qua cu tu bien mat
        float fastness = fminf(1.0f, fmaxf(0.0f, (speed - 3.0f) / 9.0f));
        glow += (fastness - glow) * fminf(1.0f, dt * 5.0f);       // hien va tat tu tu
        if (hn > 3 && glow > 0.02f) {
            const int S = 36;
            ImVec2 path[S], smooth[S];
            float total = 0.0f, seg[H];
            for (int i = 1; i < hn; i++) {
                float dx = hp[i].x - hp[i - 1].x, dy = hp[i].y - hp[i - 1].y;
                seg[i] = sqrtf(dx * dx + dy * dy);
                total += seg[i];
            }
            // goc vet nam trong lua duoi (qua khoi ban chan), de lien voi hao quang
            float skip = 36.0f + (42.0f + 30.0f * power) * 0.7f;    // bat dau trong lua duoi
            float ax = back.x * power, ay = back.y * power - (1.0f - power);   // truc duoi hao quang
            float al = sqrtf(ax * ax + ay * ay);
            if (al < 0.01f) { ax = 0.0f; ay = -1.0f; al = 1.0f; }
            ax /= al; ay /= al;
            float usable = total - skip;
            int j = 1;
            float walked = 0.0f;
            for (int i = 0; i < S; i++) {               // lay diem cach deu doc duong bay
                float want = skip + fmaxf(0.0f, usable) * i / (S - 1);
                while (j < hn - 1 && walked + seg[j] < want) walked += seg[j++];
                float u = seg[j] > 0.001f ? fminf(1.0f, (want - walked) / seg[j]) : 0.0f;
                path[i] = ImVec2((hp[j - 1].x + (hp[j].x - hp[j - 1].x) * u - cam.x) * k,
                                 (hp[j - 1].y + (hp[j].y - hp[j - 1].y) * u - cam.y) * k);
                // doan gan goc di theo truc hao quang, xa dan moi uon theo duong da bay
                float w = fminf(1.0f, fmaxf(0.0f, (want - skip) / 170.0f));
                w = w * w * (3.0f - 2.0f * w);
                ImVec2 axis(c.x + ax * want * k, c.y + ay * want * k);
                path[i] = ImVec2(axis.x + (path[i].x - axis.x) * w, axis.y + (path[i].y - axis.y) * w);
            }
            for (int pass = 0; pass < 3 && usable > 12.0f; pass++) {      // lam muot cho khong co goc canh
                for (int i = 0; i < S; i++) {
                    ImVec2 l = path[i > 0 ? i - 1 : i], r = path[i < S - 1 ? i + 1 : i];
                    smooth[i] = ImVec2((l.x + path[i].x * 2.0f + r.x) * 0.25f, (l.y + path[i].y * 2.0f + r.y) * 0.25f);
                }
                for (int i = 0; i < S; i++) path[i] = smooth[i];
            }
            if (usable > 12.0f) {
                FxRibbon(dl, path, S, 24.0f * k, IM_COL32(70, 15, 170, (int)(160 * glow)), true);
                FxRibbon(dl, path, S, 15.0f * k, IM_COL32(140, 60, 255, (int)(230 * glow)), true);
                FxRibbon(dl, path, S, 7.5f * k, IM_COL32(200, 160, 255, (int)(255 * glow)), true);
                FxRibbon(dl, path, S, 2.8f * k, IM_COL32(255, 250, 255, (int)(255 * glow)), true);
            }
        }
    }

    // khoi tim: sinh sau ban chan, troi lai va no to
    spawn += dt * (speed > 1.2f ? 0.0f : 6.0f);      // bay thi khong de lai chuoi cham
    while (spawn >= 1.0f) {
        spawn -= 1.0f;
        int s = next;
        next = (next + 1) % 48;
        float r = FxRand(s + (int)(tm * 60.0f));
        float along = speed > 1.2f ? 22.0f : 0.0f, off = (r - 0.5f) * 26.0f;
        smoke[s] = { g_fx_x + back.x * along + side.x * off, g_fx_y + (speed > 1.2f ? back.y * along + side.y * off : 24.0f),
                     speed > 1.2f ? back.x * 40.0f : (r - 0.5f) * 30.0f,
                     speed > 1.2f ? back.y * 40.0f : -16.0f - 20.0f * r,
                     0.0f, 0.45f + 0.35f * r, 7.0f + 9.0f * r };
    }
    for (auto& s : smoke) {
        if (s.life <= 0.0f) continue;
        s.age += dt;
        if (s.age >= s.life) { s.life = 0.0f; continue; }
        s.x += s.vx * dt; s.y += s.vy * dt;
        float u = s.age / s.life, r = s.size * (0.6f + 1.3f * u) * k;
        ImVec2 q((s.x - cam.x) * k, (s.y - cam.y) * k);
        FxPuff(dl, q, r * 1.5f, IM_COL32(70, 20, 150, (int)(150 * (1.0f - u))));
        FxPuff(dl, ImVec2(q.x, q.y - r * 0.15f), r * 0.85f, IM_COL32(190, 160, 255, (int)(170 * (1.0f - u))));
    }

    // cat canh: vung sang det va vong tron mem
    bool fast = speed > 4.0f;
    if (fast && !was_fast) { ring = 0.0f; ring_at = ImVec2(g_fx_x, g_fx_y + 18.0f); }
    was_fast = fast;
    if (ring >= 0.0f) {
        ring += dt * 2.4f;
        if (ring >= 1.0f) ring = -1.0f;
        else {
            ImVec2 rc((ring_at.x - cam.x) * k, (ring_at.y - cam.y) * k);
            float a = 1.0f - ring;
            for (int i = 0; i < 9; i++) {
                float sx = ((float)i - 4.0f) / 4.0f;
                ImVec2 p[8];
                for (int q = 0; q < 8; q++) {
                    float u = q / 7.0f;
                    p[q] = ImVec2(rc.x + sx * (12.0f + 85.0f * ring) * u * k,
                                  rc.y - sinf(u * 2.2f) * (34.0f - 22.0f * fabsf(sx)) * a * k);
                }
                FxRibbon(dl, p, 8, 7.0f * a * k, IM_COL32(180, 120, 255, (int)(235 * a)));
            }
            ImVec2 ov[25];
            for (int q = 0; q < 25; q++)
                ov[q] = ImVec2(rc.x + cosf(q * 0.2618f) * (20.0f + 90.0f * ring) * k,
                               rc.y + sinf(q * 0.2618f) * (6.0f + 22.0f * ring) * k);
            dl->AddPolyline(ov, 25, IM_COL32(215, 190, 255, (int)(200 * a)), 0, 3.0f * a * k);
        }
    }
    // ===== lop lua om quanh nguoi =====
    const int N = 10;
    ImVec2 p[24];
    // huong lua troi: dung yen thi boc len, bay thi cuon ra sau
    float fx = back.x * power, fy = back.y * power - (1.0f - power) * 1.0f;
    float fl = sqrtf(fx * fx + fy * fy);
    if (fl < 0.01f) { fx = 0.0f; fy = -1.0f; fl = 1.0f; }
    fx /= fl; fy /= fl;
    float ra = 42.0f + 10.0f * power, rb = 41.0f;          // ban truc doc va ngang huong bay
    auto shell = [&](float th, float grow) {               // diem tren elip quanh nguoi
        float u = cosf(th) * (ra + grow), v = sinf(th) * (rb + grow);
        return ImVec2(c.x + (dirx * u + side.x * v) * k, c.y + (diry * u + side.y * v) * k);
    };
    // ===== vo lua kieu Super Saiyan: ngon lua nhon chay doc than ve phia dinh =====
    ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    ImVec2 up(fx, fy), lat(-fy, fx);                       // truc ngon lua va truc ngang
    float pulse = 1.0f + 0.05f * sinf(tm * 17.0f);
    struct Coat { float size, tongues, speed, phase; ImU32 col; };
    const Coat coats[] = {
        {1.30f, 9.0f,  3.6f, 0.00f, IM_COL32(60, 10, 150, 165)},
        {1.04f, 11.0f, 4.8f, 0.37f, IM_COL32(145, 65, 255, 215)},
        {0.80f, 8.0f,  5.9f, 0.71f, IM_COL32(230, 205, 255, 190)},
    };
    const int M = 96;
    float height = 42.0f + 30.0f * power;                  // dinh lua vuon bao xa
    for (const auto& co : coats) {
        ImVec2 in[M + 1], mid[M + 1], out[M + 1];
        for (int i = 0; i <= M; i++) {
            float th = -3.14159f + 6.28318f * (i % M) / M;  // 0 = huong dinh lua
            float cs = cosf(th), sn = sinf(th), top = fmaxf(0.0f, cs);
            float side01 = fabsf(th) / 3.14159f;            // 0 o dinh, 1 o day
            // rang cua di chuyen tu day len dinh
            float s = side01 * co.tongues + tm * co.speed + co.phase + (th > 0.0f ? 0.43f : 0.0f);
            float saw = s - floorf(s);
            float tooth = powf(saw < 0.75f ? saw / 0.75f : (1.0f - saw) / 0.25f, 2.2f);
            float amp = (7.0f + 24.0f * (1.0f - side01)) * (0.75f + 0.5f * FxRand((int)floorf(s) * 7 + (th > 0.0f)));
            float along = cs * (36.0f + height * top * top * top);
            float across = sn * 34.0f * (1.0f - 0.25f * top);
            float ex = (up.x * along + lat.x * across) * co.size * pulse;
            float ey = (up.y * along + lat.y * across) * co.size * pulse;
            float ol = sqrtf(ex * ex + ey * ey);
            if (ol < 0.01f) ol = 1.0f;
            float nx = ex / ol, ny = ey / ol;
            float tx = (nx * 0.45f + up.x * 0.9f) * tooth * amp * co.size;   // mui lua beo ve phia dinh
            float ty = (ny * 0.45f + up.y * 0.9f) * tooth * amp * co.size;
            in[i]  = ImVec2(c.x + ex * 0.62f * k, c.y + ey * 0.62f * k);
            mid[i] = ImVec2(c.x + (ex + tx * 0.35f) * k, c.y + (ey + ty * 0.35f) * k);
            out[i] = ImVec2(c.x + (ex + tx + nx * 4.0f) * k, c.y + (ey + ty + ny * 4.0f) * k);
        }
        ImU32 clear = co.col & ~IM_COL32_A_MASK, soft = FxAlpha(co.col, 0.55f);
        for (int i = 0; i < M; i++) {                      // trong suot o giua, dam o vien
            dl->PrimReserve(12, 12);
            dl->PrimVtx(in[i], uv, clear); dl->PrimVtx(mid[i], uv, co.col); dl->PrimVtx(mid[i + 1], uv, co.col);
            dl->PrimVtx(in[i], uv, clear); dl->PrimVtx(mid[i + 1], uv, co.col); dl->PrimVtx(in[i + 1], uv, clear);
            dl->PrimVtx(mid[i], uv, co.col); dl->PrimVtx(out[i], uv, soft); dl->PrimVtx(out[i + 1], uv, soft);
            dl->PrimVtx(mid[i], uv, co.col); dl->PrimVtx(out[i + 1], uv, soft); dl->PrimVtx(mid[i + 1], uv, co.col);
        }
        if (co.size > 0.9f && co.size < 1.2f)
            dl->AddPolyline(out, M, IM_COL32(215, 180, 255, 190), ImDrawFlags_Closed, 1.6f * k);
    }
    // vet khi boc nhanh ben trong vo lua
    for (int i = 0; i < 8; i++) {
        float ph = fmodf(tm * (1.8f + FxRand(i + 30)) + FxRand(i), 1.0f);
        float off = (i < 4 ? -1.0f : 1.0f) * (22.0f + 16.0f * FxRand(i + 7)) * (1.0f - ph * 0.5f);
        float from = -20.0f + ph * (50.0f + height);
        for (int q = 0; q < N; q++) {
            float d = from + q * 2.6f;
            p[q] = ImVec2(c.x + (up.x * d + lat.x * off) * k, c.y + (up.y * d + lat.y * off) * k);
        }
        FxRibbon(dl, p, N, 2.4f * k, IM_COL32(240, 225, 255, (int)(230 * sinf(ph * 3.14159f))));
    }

    // tia set: thinh thoang moi loe len o mot cho ngau nhien quanh nguoi
    static float bolt_wait = 1.0f, bolt_left = 0.0f;
    static int bolt_seed = 1;
    if (bolt_left > 0.0f) bolt_left -= dt;
    else if ((bolt_wait -= dt) <= 0.0f) {
        bolt_seed = (bolt_seed * 73 + 41 + (int)(tm * 100.0f)) % 9973;
        bolt_left = 0.14f;
        bolt_wait = 0.5f + 1.8f * FxRand(bolt_seed + 5);
    }
    if (bolt_left > 0.0f) {
        int count = FxRand(bolt_seed + 9) > 0.6f ? 2 : 1;
        for (int b = 0; b < count; b++) {
            int s = bolt_seed + b * 137;
            float th = FxRand(s) * 6.28318f, turn = (FxRand(s + 1) - 0.5f) * 1.6f;
            ImVec2 z2[6];
            for (int j = 0; j < 6; j++)
                z2[j] = shell(th + turn * j / 5.0f, -4.0f + j * 6.0f + (j ? (FxRand(s + 10 + j) - 0.5f) * 14.0f : 0.0f));
            dl->AddPolyline(z2, 6, IM_COL32(150, 70, 255, 110), 0, 7.0f * k);
            dl->AddPolyline(z2, 6, IM_COL32(215, 180, 255, 235), 0, 2.6f * k);
            dl->AddPolyline(z2, 6, IM_COL32(255, 255, 255, 255), 0, 1.0f * k);
        }
    }

    // tia sao
    for (int i = 0; i < 7; i++) {
        float ph = fmodf(tm * (0.8f + FxRand(i + 60)) + FxRand(i + 80), 1.0f);
        ImVec2 q = shell(FxRand(i + 100) * 6.28318f, 6.0f);
        q.x += fx * ph * 60.0f * k; q.y += fy * ph * 60.0f * k;
        FxStar(dl, q, (3.0f + 6.0f * FxRand(i)) * k * sinf(ph * 3.14159f), IM_COL32(225, 205, 255, 255));
    }
}

// goi tu luong ve: ve danh dau + bat thao tac giu tren ban do
static void ItemEspAndMapInput() {
    ImGuiIO& io = ImGui::GetIO();
    DrawFlyAura();
    if (g_buff_enabled && !IsInGameMenu()) {   // canh duoi, giua man hinh: khong vuong nut bam
        const char* s = "Full buff: activity";
        ImVec2 ts = ImGui::CalcTextSize(s);
        float k = 0.75f, fs = ImGui::GetFontSize() * k;
        ImVec2 pos(io.DisplaySize.x * 0.5f - ts.x * k * 0.5f, io.DisplaySize.y - fs - 8.0f);
        ImDrawList* bg = ImGui::GetBackgroundDrawList();
        bg->AddText(ImGui::GetFont(), fs, ImVec2(pos.x + 1.5f, pos.y + 1.5f), IM_COL32(0, 0, 0, 200), s);
        bg->AddText(ImGui::GetFont(), fs, pos, IM_COL32(70, 255, 110, 255), s);
    }
    if (g_mark_count > 0) {
        V2 cam = GetCam(), z = GetZoom();
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        const ImU32 col = IM_COL32(60, 255, 140, 255);   // mau rieng cho moi vat pham
        const ImVec2 from(io.DisplaySize.x * 0.5f, 0.0f);
        for (int i = 0; i < g_mark_count; i++) {
            const TileMark m = g_marks[i];
            if (!item_toggles[m.kind]) continue;
            ImVec2 a((m.x - cam.x) * z.x - 8.0f, (m.y - cam.y) * z.y - 8.0f);
            ImVec2 b((m.x + m.w - cam.x) * z.x + 8.0f, (m.y + m.h - cam.y) * z.y + 8.0f);
            ImVec2 top((a.x + b.x) * 0.5f, a.y);
            dl->AddLine(from, top, IM_COL32(60, 255, 140, 170), 1.6f);
            dl->AddRect(a, b, IM_COL32(0, 0, 0, 160), 5.0f, 0, 5.0f);
            dl->AddRect(a, b, col, 5.0f, 0, 2.5f);
            ImVec2 ts = ImGui::CalcTextSize(item_names[m.kind]);
            ImVec2 tp(top.x - ts.x * 0.5f, a.y - ts.y - 4.0f);
            dl->AddText(ImVec2(tp.x + 1.5f, tp.y + 1.5f), IM_COL32(0, 0, 0, 220), item_names[m.kind]);
            dl->AddText(tp, col, item_names[m.kind]);
        }
    }
}

// dong ban do trong tick game (trang thai ban do la ThreadStatic)
static void MapTeleport(void* self) {
    (void)self;
    if (!g_tp_pending || !g_il2_base) return;
    g_tp_pending = false;
    ((void (*)(uint8_t, void*))(g_il2_base + 0x100C32CULL))(0, nullptr);              // set_mapFullscreen(false)
}

// (tx, ty) = o gach game tinh tu dung diem cham tren ban do
static void TeleportToTile(float tx, float ty) {
    void* self = GetLocalPlayer();
    if (!self || !g_pw_pos || !g_pw_vel || !(tx == tx) || !(ty == ty)) return;
    float maxX = ReadStaticI32Field(g_main_maxtilesx_field, 8400) * 16.0f - 700.0f;
    float maxY = ReadStaticI32Field(g_main_maxtilesy_field, 2400) * 16.0f - 700.0f;
    float cx = fminf(maxX, fmaxf(700.0f, tx * 16.0f)), cy = fminf(maxY, fmaxf(700.0f, ty * 16.0f));
    // trung tuong: tim cho trong gan nhat theo vong tron lon dan
    if (SvBlocked(cx, cy, 10.0f, 21.0f)) {
        bool found = false;
        for (float r = 16.0f; r <= 960.0f && !found; r += 16.0f) {
            int steps = (int)(r * 6.28318f / 16.0f) + 8;
            for (int k = 0; k < steps; k++) {
                float a = k * 6.28318f / steps;
                float x = cx + cosf(a) * r, y = cy + sinf(a) * r;
                if (x < 700.0f || y < 700.0f || x > maxX || y > maxY || SvBlocked(x, y, 10.0f, 21.0f)) continue;
                cx = x; cy = y; found = true;
                break;
            }
        }
    }
    V2 to = {cx - 10.0f, cy - 21.0f}, zero = {0.0f, 0.0f};
    int32_t fall = (int32_t)(to.y / 16.0f);
    il2::f_field_set_value(self, g_pw_pos, &to);
    il2::f_field_set_value(self, g_pw_vel, &zero);
    if (g_pw_fall) il2::f_field_set_value(self, g_pw_fall, &fall);
}

// ===== DONG BANG QUAI =====
static bool FreezeNpc(void* npc) {
    static void *f_who = nullptr, *f_type = nullptr, *f_vel = nullptr;
    static V2 held[201];
    static int32_t held_type[201];
    if (!g_pw_ready || !g_pw_n_friend || !g_pw_n_dmg || !g_f_pos) return false;
    if (!f_who) {
        f_who = Field(g_npc_class, "whoAmI"); f_type = Field(g_npc_class, "type");
        f_vel = Field(g_npc_class, "velocity");
    }
    if (!f_who || !f_type || !f_vel) return false;
    uint8_t fri = 0, boss = 0;
    int32_t dmg = 0, who = -1, type = 0;
    ReadU8(npc, g_pw_n_friend, &fri);
    if (g_pw_n_boss) ReadU8(npc, g_pw_n_boss, &boss);
    ReadI32(npc, g_pw_n_dmg, &dmg);
    if (fri || (dmg <= 0 && !boss)) return false;      // khong dong bang dan lang, thu vat
    ReadI32(npc, f_who, &who);
    ReadI32(npc, f_type, &type);
    V2 pos = {0.0f, 0.0f}, zero = {0.0f, 0.0f};
    if (who < 0 || who > 200 || !ReadF2(npc, g_f_pos, &pos)) return false;
    // slot moi hoac quai khac: ghi lai vi tri dung yen
    if (held_type[who] != type || fabsf(held[who].x - pos.x) > 48.0f || fabsf(held[who].y - pos.y) > 48.0f) {
        held_type[who] = type;
        held[who] = pos;
    }
    il2::f_field_set_value(npc, g_f_pos, &held[who]);
    il2::f_field_set_value(npc, f_vel, &zero);
    return true;
}

// ===== QUAI KHONG DE Y =====
// cho AI thuong (khong phai boss) chay khi nguoi choi "tam thoi da chet" => khong duoi theo
static bool IgnoredAI(void* npc, void* method) {
    if (!g_pw_ready || !g_pw_dead || !g_pw_n_friend || !g_pw_n_boss || !g_orig_npcai) return false;
    uint8_t fri = 0, boss = 0, dead = 0, on = 1;
    ReadU8(npc, g_pw_n_friend, &fri);
    ReadU8(npc, g_pw_n_boss, &boss);
    void* me = GetLocalPlayer();
    if (fri || boss || !me || !ReadU8(me, g_pw_dead, &dead) || dead) return false;
    il2::f_field_set_value(me, g_pw_dead, &on);
    g_orig_npcai(npc, method);
    il2::f_field_set_value(me, g_pw_dead, &dead);
    return true;
}

// ===== BUILD: nha NPC 33 x 24, 8 phong, 1 mai lon =====
static const char* const kHouseTiles[] = {
    "..............HRRRH..............",
    "............HRRE.ERRH............",
    "..........HRRE.....ERRH..........",
    "........HRRE.........ERRH........",
    "......HRRE.............ERRH......",
    "....HRRE.................ERRH....",
    "..HRRE.....................ERRH..",
    "HRRE.........................ERRH",
    "EEEEEEEEEEEEEEEEEEEEEEEEEEEEEEEEE",
    "..T......T......T......T......T..",
    "..T......T......T......T......T..",
    "..T......T......T......T......T..",
    ".................................",
    ".................................",
    ".................................",
    "..EEEEFFEEEEEFFEEEEEFFEEEEEFFEE..",
    "..T......T......T......T......T..",
    "..T......T......T......T......T..",
    "..T......T......T......T......T..",
    ".......F......F......F......F....",
    ".................................",
    ".................................",
    "..GGGGGGGGGGGGGGGGGGGGGGGGGGGGG..",
    ".GGGGGGGGGGGGGGGGGGGGGGGGGGGGGGG.",
};
static const char* const kHouseWalls[] = {
    ".................................",
    "................O................",
    "..............OOOOO..............",
    "............OOSSSSSOO............",
    "..........OOOOSNNNSOOOO..........",
    "........OOOOOOSNNNSOOOOOO........",
    "......OOOOOOOOSSSSSOOOOOOOO......",
    "....OOOOOOOOOOOOOOOOOOOOOOOOO....",
    ".................................",
    "..SOOOOOOSOOOOOOSOOOOOOSOOOOOOS..",
    "..SOOONNOSOOONNOSOOONNOSOOONNOS..",
    "..SOOONNOSOOONNOSOOONNOSOOONNOS..",
    "..SOOOOOOSOOOOOOSOOOOOOSOOOOOOS..",
    "..SSSSSSSSSSSSSSSSSSSSSSSSSSSSS..",
    "..SSSSSSSSSSSSSSSSSSSSSSSSSSSSS..",
    "......OO.....OO.....OO.....OO....",
    "..SOOOOOOSOOOOOOSOOOOOOSOOOOOOS..",
    "..SOOONNOSOOONNOSOOONNOSOOONNOS..",
    "..SOOONNOSOOONNOSOOONNOSOOONNOS..",
    "..SOOOOOOSOOOOOOSOOOOOOSOOOOOOS..",
    "..SSSSSSSSSSSSSSSSSSSSSSSSSSSSS..",
    "..SSSSSSSSSSSSSSSSSSSSSSSSSSSSS..",
    ".................................",
    ".................................",
};
struct HouseItem { short item; signed char x, y, w, h, dir; };   // x, y = goc tren trai cua khung do vat
static const HouseItem kHouseItems[] = {
    {25, 2, 12, 1, 3, -1},   // WoodenDoor
    {25, 9, 12, 1, 3, -1},   // WoodenDoor
    {25, 16, 12, 1, 3, -1},   // WoodenDoor
    {25, 23, 12, 1, 3, -1},   // WoodenDoor
    {25, 30, 12, 1, 3, -1},   // WoodenDoor
    {136, 5, 9, 1, 2, -1},   // ChainLantern
    {337, 3, 9, 1, 3, -1},   // RedBanner
    {34, 4, 13, 1, 2, 1},   // WoodenChair
    {36, 5, 14, 2, 1, -1},   // WorkBench
    {136, 12, 9, 1, 2, -1},   // ChainLantern
    {337, 10, 9, 1, 3, -1},   // RedBanner
    {34, 11, 13, 1, 2, 1},   // WoodenChair
    {36, 12, 14, 2, 1, -1},   // WorkBench
    {136, 19, 9, 1, 2, -1},   // ChainLantern
    {337, 17, 9, 1, 3, -1},   // RedBanner
    {34, 18, 13, 1, 2, 1},   // WoodenChair
    {36, 19, 14, 2, 1, -1},   // WorkBench
    {136, 26, 9, 1, 2, -1},   // ChainLantern
    {337, 24, 9, 1, 3, -1},   // RedBanner
    {34, 25, 13, 1, 2, 1},   // WoodenChair
    {36, 26, 14, 2, 1, -1},   // WorkBench
    {25, 2, 19, 1, 3, -1},   // WoodenDoor
    {25, 9, 19, 1, 3, -1},   // WoodenDoor
    {25, 16, 19, 1, 3, -1},   // WoodenDoor
    {25, 23, 19, 1, 3, -1},   // WoodenDoor
    {25, 30, 19, 1, 3, -1},   // WoodenDoor
    {136, 5, 16, 1, 2, -1},   // ChainLantern
    {337, 3, 16, 1, 3, -1},   // RedBanner
    {34, 4, 20, 1, 2, 1},   // WoodenChair
    {36, 5, 21, 2, 1, -1},   // WorkBench
    {136, 12, 16, 1, 2, -1},   // ChainLantern
    {337, 10, 16, 1, 3, -1},   // RedBanner
    {34, 11, 20, 1, 2, 1},   // WoodenChair
    {36, 12, 21, 2, 1, -1},   // WorkBench
    {136, 19, 16, 1, 2, -1},   // ChainLantern
    {337, 17, 16, 1, 3, -1},   // RedBanner
    {34, 18, 20, 1, 2, 1},   // WoodenChair
    {36, 19, 21, 2, 1, -1},   // WorkBench
    {136, 26, 16, 1, 2, -1},   // ChainLantern
    {337, 24, 16, 1, 3, -1},   // RedBanner
    {34, 25, 20, 1, 2, 1},   // WoodenChair
    {36, 26, 21, 2, 1, -1},   // WorkBench
    {136, 0, 9, 1, 2, -1},   // ChainLantern
    {136, 32, 9, 1, 2, -1},   // ChainLantern
};
static const int HOUSE_W = 33, HOUSE_H = 24;
static const int HOUSE_ITEMS = (int)(sizeof(kHouseItems) / sizeof(kHouseItems[0]));
static uint8_t g_house_blocked[HOUSE_H][HOUSE_W];    // 1: cho do dang bi vuong
static uint8_t g_house_placed[HOUSE_H][HOUSE_W];     // 1 khoi, 2 tuong, 4 do vat
static int g_placed_x = 0, g_placed_y = 0;

static int HouseTileId(char c) {
    switch (c) { case 'H': return 312;                           // nua khoi mep mai
    case 'G': return 38;  case 'T': return 30;  case 'Y': return 45;    // gach xam, go, gach vang
    case 'M': return 357; case 'E': return 311;                          // cam thach, go Dynasty
    case 'R': case '<': case '>': return 312;                            // ngoi do ('<' '>' vat)
    case 'F': return 19;  default: return -1;
    }
}
static int HouseWallId(char c) {
    switch (c) { case 'S': return 5; case 'K': return 179; case 'Y': return 10; case 'O': return 27;
                 case 'N': return 21;  case 'E': return 106; default: return 0; }
}
static int TileTypeAt(int32_t x, int32_t y);
static int WallAt(int32_t x, int32_t y) {
    if (!g_il2_base || x < 5 || y < 5) return 0;
    int32_t h = ((int32_t (*)(int32_t, int32_t, void*))(g_il2_base + 0x15EDEE8ULL))(x, y, nullptr);
    return ((uint16_t (*)(int32_t*, void*))(g_il2_base + 0x16D8758ULL))(&h, nullptr);
}
// co cay, hoa, day leo, chum nho: duoc don tu dong truoc khi xay
static bool IsSmallPlant(int ty) {
    static const int plants[] = {3, 20, 24, 52, 61, 62, 71, 73, 74, 82, 83, 84, 110, 113, 115, 185, 186, 187, 201, 205, 233, 324, 637};
    for (int v : plants) if (v == ty) return true;
    return false;
}
static bool CellWanted(int i, int j) {
    if (kHouseTiles[j][i] != '.') return true;
    for (const HouseItem& it : kHouseItems)
        if (i >= it.x && i < it.x + it.w && j >= it.y && j < it.y + it.h) return true;
    return false;
}

// o gach (createTile) va kieu dang (placeStyle) cua mot vat pham, doc tu ContentSamples
static bool ItemPlaceInfo(int32_t id, int32_t* tile, int32_t* style) {
    static void *f_dict = nullptr, *f_tile = nullptr, *f_style = nullptr;
    if (!g_item_class) return false;
    if (!f_dict) {
        void* cs = il2::find_class_any_image("Terraria.ID", "ContentSamples");
        if (!cs) cs = il2::find_class_any_image("Terraria", "ContentSamples");
        if (!cs) return false;
        f_tile = Field(g_item_class, "createTile"); f_style = Field(g_item_class, "placeStyle");
        f_dict = Field(cs, "ItemsByType");
    }
    if (!f_dict || !f_tile || !f_style) return false;
    uint8_t* dict = nullptr;
    il2::f_field_static_get(f_dict, &dict);
    if (!dict) return false;
    uint8_t* entries = *(uint8_t**)(dict + 0x18);
    int32_t count = *(int32_t*)(dict + 0x20);
    if (!entries || count <= 0 || count > *(int32_t*)(entries + 0x18)) return false;
    for (int i = 0; i < count; i++) {
        uint8_t* e = entries + 0x20 + i * 24;
        void* item = *(void**)(e + 16);
        if (*(int32_t*)(e + 8) != id || !item) continue;
        return ReadI32(item, f_tile, tile) && ReadI32(item, f_style, style) && *tile >= 0;
    }
    return false;
}

// do vat nam dung het khung cua no chua
// Item mau trong ContentSamples theo id
static void* SampleItem(int32_t id) {
    static void* f_dict = nullptr;
    if (!f_dict) {
        void* cs = il2::find_class_any_image("Terraria.ID", "ContentSamples");
        if (!cs) cs = il2::find_class_any_image("Terraria", "ContentSamples");
        if (!cs) return nullptr;
        f_dict = Field(cs, "ItemsByType");
    }
    if (!f_dict) return nullptr;
    uint8_t* dict = nullptr;
    il2::f_field_static_get(f_dict, &dict);
    if (!dict) return nullptr;
    uint8_t* entries = *(uint8_t**)(dict + 0x18);
    int32_t count = *(int32_t*)(dict + 0x20);
    if (!entries || count <= 0 || count > *(int32_t*)(entries + 0x18)) return nullptr;
    for (int i = 0; i < count; i++) {
        uint8_t* e = entries + 0x20 + i * 24;
        if (*(int32_t*)(e + 8) == id) return *(void**)(e + 16);
    }
    return nullptr;
}

// ve anh vat pham bang chinh game (ItemSlot.DrawItemIcon), ngay truoc con tro, nam duoi lop menu kinh
static void hook_DrawCursor(void* method) {
    const int n = g_icon_slot_n;
    if (n > 0 && g_il2_base && g_main_class && g_disp_w > 100.0f) {
        static void* f_batch = nullptr;
        if (!f_batch) f_batch = Field(g_main_class, "spriteBatch");
        void* batch = nullptr;
        if (f_batch) il2::f_field_static_get(f_batch, &batch);
        int32_t sw = ReadStaticI32Field(g_main_screenwidth_field, 0);
        if (batch && sw > 100) {
            const float k = (float)sw / g_disp_w;
            // do tu anh chup man hinh 1600x720: diem game ve ra = 1.933 * toa do truyen vao / k + (59, 0)
            const float zoom = 1.933f * g_disp_h / 720.0f, left = 59.0f * g_disp_w / 1600.0f;
            auto draw = (float (*)(void*, int32_t, void*, V2, float, float, uint32_t, float, uint8_t, void*))
                        (g_il2_base + 0x8B64E8ULL);
            static int32_t ids[32];
            static void* items[32];
            for (int i = 0; i < n && i < 32; i++) {
                const IconSlot s = g_icon_slots[i];
                if (ids[i] != s.id || !items[i]) { ids[i] = s.id; items[i] = SampleItem(s.id); }
                if (!items[i]) continue;
                V2 at = {(s.x - left) / zoom * k, s.y / zoom * k};
                draw(items[i], 31, batch, at, 1.0f, s.size / zoom * k, 0xFFFFFFFFu, 1.0f, 0, nullptr);
            }
        }
    }
    if (g_orig_cursor) g_orig_cursor(method);
}

static bool ItemExact(const HouseItem& it, int tile) {
    for (int j = 0; j < it.h; j++)
        for (int i = 0; i < it.w; i++) {
            int ty = TileTypeAt(g_placed_x + it.x + i, g_placed_y + it.y + j);
            if (ty != tile && !(tile == 10 && ty == 11)) return false;   // 11 = cua dang mo
        }
    return true;
}

// thu tung diem neo; dat lech thi go ra va thu diem khac
// dat DUNG 1 LAN tai diem neo cua tung loai; khong dat thu roi pha (do vat bi pha se rot ra)
static bool PlaceHouseItem(const HouseItem& it) {
    int32_t tile = -1, style = 0;
    if (!ItemPlaceInfo(it.item, &tile, &style)) return false;
    if (ItemExact(it, tile)) return true;
    int x = g_placed_x + it.x, top = g_placed_y + it.y;
    for (int j = 0; j < it.h; j++)                         // khung da co gi do => khong dat them
        for (int i = 0; i < it.w; i++)
            if (TileTypeAt(x + i, top + j) >= 0) return false;
    auto object = (uint8_t (*)(int32_t, int32_t, int32_t, uint8_t, int32_t, int32_t, int32_t, int32_t, void*))(g_il2_base + 0x184517CULL);
    auto single = (uint8_t (*)(int32_t, int32_t, int32_t, uint8_t, uint8_t, int32_t, int32_t, void*))(g_il2_base + 0x1718364ULL);
    if (tile == 10)                                                                       // cua: WorldGen.PlaceDoor, o giua
        ((uint8_t (*)(int32_t, int32_t, uint16_t, int32_t, void*))(g_il2_base + 0x17C7244ULL))(x, top + 1, 10, style, nullptr);
    else if (tile == 15) object(x, top + it.h - 1, tile, 1, style, 0, -1, it.dir, nullptr);   // ghe: o duoi
    else object(x, top, tile, 1, style, 0, -1, it.dir, nullptr);          // den, rem, ban che tao: o tren trai
    return ItemExact(it, tile);
}

// goi moi tick game
static void BuildTickRun();
static void BuildTick() {
    BuildTickRun();
    g_no_drops = false;
}
// ===== DAU TRUONG: 1-5 tang san gach dai =====
static const int ARENA_GAP_MIN = 6, ARENA_GAP_MAX = 18, ARENA_MAX = 300;
static int ArenaGap() {
    return g_arena_gap < ARENA_GAP_MIN ? ARENA_GAP_MIN : (g_arena_gap > ARENA_GAP_MAX ? ARENA_GAP_MAX : g_arena_gap);
}
static int ArenaH(int gap) { return (g_arena_floors - 1) * gap + 1; }
static void ArenaTick(void* me, int cmd) {
    static uint8_t placed[5][ARENA_MAX];
    static int cursor = 0, len = 0, gap = 10, floors = 3, ax = 0, ay = 0, missing = 0;
    static bool building = false;
    int mx = ReadStaticI32Field(g_main_maxtilesx_field, 8400), my = ReadStaticI32Field(g_main_maxtilesy_field, 2400);
    auto inside = [&](int x, int y) { return x >= 10 && y >= 10 && x < mx - 10 && y < my - 10; };
    if (cmd == 1 && !building) {
        V2 pos = {0.0f, 0.0f};
        if (g_player_pos_field && ReadF2(me, g_player_pos_field, &pos)) {
            g_build_x = (int)(pos.x / 16.0f) - g_arena_len / 2;
            g_build_y = (int)((pos.y + 42.0f) / 16.0f) - ArenaH(ArenaGap()) - 2;    // tang duoi cach dat 3 o
            g_build_preview = true;
            g_build_can_undo = false;
        }
    } else if (cmd == 2 && g_build_preview && !building) {
        building = true; cursor = missing = 0;
        len = g_arena_len < 50 ? 50 : (g_arena_len > ARENA_MAX ? ARENA_MAX : g_arena_len);
        gap = ArenaGap();
        floors = g_arena_floors < 1 ? 1 : (g_arena_floors > 5 ? 5 : g_arena_floors);
        ax = g_build_x; ay = g_build_y;
        memset(placed, 0, sizeof(placed));
        g_build_preview = false;
        g_build_can_undo = false;
    } else if (cmd == 3 && g_build_can_undo && !building) {
        auto kill = (void (*)(int32_t, int32_t, uint8_t, uint8_t, uint8_t, void*))(g_il2_base + 0x1733398ULL);
        for (int r = 0; r < 5; r++)
            for (int i = 0; i < ARENA_MAX; i++)
                if (placed[r][i]) kill(ax + i, ay + r * gap, 0, 0, 1, nullptr);
        g_build_can_undo = false;
    }
    g_build_blocked = 0;                                // o da co gach thi bo qua, khong chan viec xay
    if (building) {
        int32_t tile = 19, style = 0;
        if (!ItemPlaceInfo(g_arena_item, &tile, &style)) { tile = 19; style = 0; }
        auto place = (uint8_t (*)(int32_t, int32_t, int32_t, uint8_t, uint8_t, int32_t, int32_t, void*))(g_il2_base + 0x1718364ULL);
        for (int budget = 30; budget > 0 && cursor < floors * len; budget--, cursor++) {
            int r = cursor / len, i = cursor % len, x = ax + i, y = ay + r * gap;
            if (!inside(x, y) || TileTypeAt(x, y) >= 0) { missing++; continue; }
            place(x, y, tile, 1, 0, -1, style, nullptr);
            if (TileTypeAt(x, y) == tile) placed[r][i] = 1;
            else missing++;
        }
        if (cursor >= floors * len) { building = false; g_build_missing = missing; g_build_can_undo = true; }
    }
    g_build_left = building ? 1 : 0;
}

static void BuildTickRun() {
    static int stage = 0, cursor = 0, round_no = 0, mask_wait = 0, missing = 0;
    static bool building = false;
    void* me = GetLocalPlayer();
    if (!me || !g_il2_base || IsInGameMenu()) { building = false; g_build_left = 0; g_build_preview = false; return; }
    int mx = ReadStaticI32Field(g_main_maxtilesx_field, 8400), my = ReadStaticI32Field(g_main_maxtilesy_field, 2400);
    auto killTile = (void (*)(int32_t, int32_t, uint8_t, uint8_t, uint8_t, void*))(g_il2_base + 0x1733398ULL);
    auto killWall = (void (*)(int32_t, int32_t, uint8_t, void*))(g_il2_base + 0x1888040ULL);
    int cmd = g_build_cmd;
    g_build_cmd = 0;
    g_no_drops = building || cmd == 2 || cmd == 3;   // xay va go khong sinh do roi
    if (g_build_mode == 1) {
        if (cmd == 2 || cmd == 3 || g_build_left) g_no_drops = true;
        ArenaTick(me, cmd);
        return;
    }
    if (cmd == 1 && !building) {                       // day nha nam ngay TREN mat dat, ben phai nhan vat
        V2 pos = {0.0f, 0.0f};
        if (g_player_pos_field && ReadF2(me, g_player_pos_field, &pos)) {
            g_build_x = (int)(pos.x / 16.0f) + 3;
            g_build_y = (int)((pos.y + 42.0f) / 16.0f) - HOUSE_H;
            g_build_preview = true;
            g_build_can_undo = false;
            mask_wait = 0;
        }
    } else if (cmd == 2 && g_build_preview && !building && g_build_blocked == 0) {
        building = true; stage = cursor = round_no = missing = 0;
        g_placed_x = g_build_x; g_placed_y = g_build_y;
        memset(g_house_placed, 0, sizeof(g_house_placed));
        g_build_preview = false;
        g_build_can_undo = false;
        for (int j = 0; j < HOUSE_H; j++)              // don co cay
            for (int i = 0; i < HOUSE_W; i++)
                if (CellWanted(i, j) && IsSmallPlant(TileTypeAt(g_placed_x + i, g_placed_y + j)))
                    killTile(g_placed_x + i, g_placed_y + j, 0, 0, 1, nullptr);
    } else if (cmd == 3 && g_build_can_undo && !building) {   // go do vat truoc, roi khoi, roi tuong
        for (int want : {4, 1})
            for (int j = 0; j < HOUSE_H; j++)
                for (int i = 0; i < HOUSE_W; i++)
                    if (g_house_placed[j][i] & want) killTile(g_placed_x + i, g_placed_y + j, 0, 0, 1, nullptr);
        for (int j = 0; j < HOUSE_H; j++)
            for (int i = 0; i < HOUSE_W; i++)
                if (g_house_placed[j][i] & 2) killWall(g_placed_x + i, g_placed_y + j, 0, nullptr);
        g_build_can_undo = false;
    }

    if (g_build_preview && --mask_wait <= 0) {         // danh dau o bi vuong
        mask_wait = 8;
        int count = 0;
        for (int j = 0; j < HOUSE_H; j++)
            for (int i = 0; i < HOUSE_W; i++) {
                int x = g_build_x + i, y = g_build_y + j;
                uint8_t b = 0;
                bool wanted = CellWanted(i, j), wall = kHouseWalls[j][i] != '.';
                if (x < 10 || y < 10 || x >= mx - 10 || y >= my - 10) b = wanted || wall;
                else {
                    int ty = TileTypeAt(x, y);
                    if (wanted && ty >= 0 && !IsSmallPlant(ty)) b = 1;
                    if (wall && WallAt(x, y) != 0) b = 1;
                }
                g_house_blocked[j][i] = b;
                count += b;
            }
        g_build_blocked = count;
    }
    if (!building) return;

    // moi vong: 0 tuong, 1 khoi dac, 2 san go, 3 do vat. Lam 3 vong de bu cho nao con thieu
    auto placeTile = (uint8_t (*)(int32_t, int32_t, int32_t, uint8_t, uint8_t, int32_t, int32_t, void*))(g_il2_base + 0x1718364ULL);
    auto placeWall = (void (*)(int32_t, int32_t, int32_t, uint8_t, void*))(g_il2_base + 0x18D5E58ULL);
    if (stage < 3) {
        for (int budget = 45; budget > 0 && cursor < HOUSE_W * HOUSE_H; cursor++) {
            int i = cursor % HOUSE_W, j = HOUSE_H - 1 - cursor / HOUSE_W;   // tu duoi len
            char c = kHouseTiles[j][i], wc = kHouseWalls[j][i];
            int x = g_placed_x + i, y = g_placed_y + j;
            if (stage == 0 && wc != '.' && WallAt(x, y) != HouseWallId(wc)) {
                placeWall(x, y, HouseWallId(wc), 1, nullptr);
                if (WallAt(x, y) == HouseWallId(wc)) g_house_placed[j][i] |= 2;
                else if (round_no == 2) missing++;
                budget--;
            }
            bool turn = (stage == 1 && c != '.' && c != 'F') || (stage == 2 && c == 'F');
            if (turn && TileTypeAt(x, y) != HouseTileId(c)) {
                if (TileTypeAt(x, y) < 0) placeTile(x, y, HouseTileId(c), 1, 0, -1, 0, nullptr);
                if (TileTypeAt(x, y) == HouseTileId(c)) {
                    g_house_placed[j][i] |= 1;
                    if (c == 'H') ((uint8_t (*)(int32_t, int32_t, void*))(g_il2_base + 0x18FAC98ULL))(x, y, nullptr);   // PoundTile
                    if (c == '<' || c == '>')                        // vat mep mai
                        ((uint8_t (*)(int32_t, int32_t, int32_t, uint8_t, uint8_t, void*))(g_il2_base + 0x17447E8ULL))
                            (x, y, c == '<' ? 2 : 1, 1, 1, nullptr);
                }
                else if (round_no == 2) missing++;
                budget--;
            }
        }
        if (cursor >= HOUSE_W * HOUSE_H) { cursor = 0; stage++; }
    } else if (cursor < HOUSE_ITEMS) {                 // moi tick 1 mon
        const HouseItem& it = kHouseItems[cursor++];
        if (PlaceHouseItem(it)) {
            for (int j = 0; j < it.h; j++)
                for (int i = 0; i < it.w; i++) g_house_placed[it.y + j][it.x + i] |= 4;
        } else if (round_no == 2) missing++;
    } else {
        cursor = 0; stage = 0;
        if (++round_no >= 3) {
            building = false;
            g_build_missing = missing;
            g_build_can_undo = true;
        }
    }
    g_build_left = building ? 1 : 0;
}

// ===== DOC GACH =====
static int TileTypeAt(int32_t x, int32_t y) {
    if (!g_il2_base) return -1;
    if (x < 5 || y < 5 || x >= ReadStaticI32Field(g_main_maxtilesx_field, 8400) - 5 ||
        y >= ReadStaticI32Field(g_main_maxtilesy_field, 2400) - 5) return -1;
    int32_t h = ((int32_t (*)(int32_t, int32_t, void*))(g_il2_base + 0x15EDEE8ULL))(x, y, nullptr);
    if (!((uint8_t (*)(int32_t*, void*))(g_il2_base + 0x16DB5B8ULL))(&h, nullptr)) return -1;
    return ((uint16_t (*)(int32_t*, void*))(g_il2_base + 0x16D8604ULL))(&h, nullptr);
}

static int VeinOreAt(int32_t x, int32_t y) {
    static const int ores[] = {6,7,8,9,22,37,56,58,63,64,65,66,67,68,107,108,111,166,167,168,169,
                               204,211,221,222,223,408,
                               123,224,404};   // silt, slush, hoa thach (56 = hac dien thach)
    int ty = TileTypeAt(x, y);
    for (int o : ores) if (o == ty) return ty;
    return -1;
}

// pha ca mach lien ke (8 huong), toi da 200 o
static void VeinMine(int32_t x, int32_t y, int ore) {
    int32_t qx[201], qy[201];
    int head = 0, tail = 1;
    qx[0] = x; qy[0] = y;
    auto kill = (void (*)(int32_t, int32_t, uint8_t, uint8_t, uint8_t, void*))(g_il2_base + 0x1733398ULL);  // WorldGen.KillTile
    while (head < tail) {
        int32_t cx = qx[head], cy = qy[head++];
        for (int dx = -1; dx <= 1; dx++)
            for (int dy = -1; dy <= 1; dy++) {
                int32_t nx = cx + dx, ny = cy + dy;
                if (tail >= 201 || TileTypeAt(nx, ny) != ore) continue;
                kill(nx, ny, 0, 0, 0, nullptr);
                if (TileTypeAt(nx, ny) == ore) continue;   // game khong cho pha (vd. do quang duoi ruong)
                qx[tail] = nx; qy[tail++] = ny;
            }
    }
}

// ===== TU CAU CA =====
static void AutoFish(void* self) {
    static void *f_pole, *f_rel, *f_use, *f_bob, *f_owner, *f_ai, *f_who, *f_pactive;
    static int wait = 0, recast = 0;
    static bool fishing = false;
    if (!g_pw_ready || !g_il2_base || !g_sv_projs || !g_sv_proj_arr) return;
    if (!f_ai) {
        f_pole = Field(g_item_class, "fishingPole");
        f_rel = Field(g_player_class, "releaseUseItem");  f_use = Field(g_player_class, "controlUseItem");
        f_who = Field(g_player_class, "whoAmI");
        f_bob = Field(g_sv_proj_cls, "bobber");           f_owner = Field(g_sv_proj_cls, "owner");
        f_pactive = Field(g_sv_proj_cls, "active");       f_ai = Field(g_sv_proj_cls, "ai");
    }
    if (!f_pole || !f_rel || !f_use || !f_who || !f_bob || !f_owner || !f_pactive || !f_ai) return;
    void* held = ((void* (*)(void*, void*))(g_il2_base + 0x13198A0ULL))(self, nullptr);
    int32_t pole = 0, me = 0;
    if (held) ReadI32(held, f_pole, &pole);
    if (pole <= 0) { fishing = false; return; }        // doi do = dung cau
    ReadI32(self, f_who, &me);
    void* arr = nullptr; void* data = nullptr; int len = 0;
    il2::f_field_static_get(g_sv_projs, &arr);
    if (!arr || !ReadArrayHeader(arr, g_sv_proj_arr, &data, &len)) return;
    bool have = false, bite = false;
    for (int i = 0; i < len && i < 1001; i++) {
        void* o = ((void**)data)[i];
        uint8_t act = 0, bob = 0;
        int32_t owner = -1;
        if (!o || !ReadU8(o, f_pactive, &act) || !act) continue;
        if (!ReadU8(o, f_bob, &bob) || !bob || !ReadI32(o, f_owner, &owner) || owner != me) continue;
        float ai[3] = {0.0f, 0.0f, 0.0f};
        il2::f_field_get_value(o, f_ai, ai);
        have = true;
        if (ai[0] == 0.0f && ai[1] < 0.0f) bite = true;
    }
    if (have) { fishing = true; recast = 45; }         // nguoi choi tu quang lan dau
    if (wait > 0) { wait--; return; }
    bool press = false;
    if (have && bite) { press = true; wait = 10; }
    else if (!have && fishing) {
        if (recast > 0) recast--;
        else { press = true; wait = 30; }
    }
    if (press) {
        uint8_t on = 1;
        il2::f_field_set_value(self, f_use, &on);
        il2::f_field_set_value(self, f_rel, &on);
    }
}

// ===== TU DANH =====
// chi duoc goi khi aimbot dang co muc tieu (nhin thay duoc) va da xoay chuot toi do
static void AutoAttack(void* self) {
    static void *f_dmg, *f_pick, *f_axe, *f_ham, *f_pole, *f_use, *f_rel;
    if (!g_il2_base || !g_item_class || !g_player_class || self != GetLocalPlayer()) return;
    if (!f_rel) {
        f_dmg = Field(g_item_class, "damage");     f_pick = Field(g_item_class, "pick");
        f_axe = Field(g_item_class, "axe");        f_ham = Field(g_item_class, "hammer");
        f_pole = Field(g_item_class, "fishingPole");
        f_use = Field(g_player_class, "controlUseItem");
        f_rel = Field(g_player_class, "releaseUseItem");
    }
    if (!f_dmg || !f_pick || !f_axe || !f_ham || !f_pole || !f_use || !f_rel) return;
    void* held = ((void* (*)(void*, void*))(g_il2_base + 0x13198A0ULL))(self, nullptr);
    if (!held) return;
    int32_t dmg = 0, pick = 0, axe = 0, ham = 0, pole = 0, w = 20, h = 42;
    ReadI32(held, f_dmg, &dmg);  ReadI32(held, f_pick, &pick);  ReadI32(held, f_axe, &axe);
    ReadI32(held, f_ham, &ham);  ReadI32(held, f_pole, &pole);
    if (dmg <= 0 || pick > 0 || axe > 0 || ham > 0 || pole > 0) return;   // chi vu khi
    V2 me = {0.0f, 0.0f};
    if (!ReadF2(self, g_player_pos_field, &me)) return;
    if (g_player_width_field)  ReadI32(self, g_player_width_field, &w);
    if (g_player_height_field) ReadI32(self, g_player_height_field, &h);
    AimVec2 tg = AimTargetGet();
    float dx = tg.x - (me.x + w * 0.5f), dy = tg.y - (me.y + h * 0.5f), r = g_attack_range * 16.0f;
    if (dx * dx + dy * dy > r * r) return;
    uint8_t on = 1;
    il2::f_field_set_value(self, f_use, &on);
    il2::f_field_set_value(self, f_rel, &on);
}

// ===== DAO DIEN RONG =====
// moi o duoc dao lien tiep toi khi vo, khong phu thuoc bo dem sat thuong cua game
static void AreaMine(void* self, int32_t x, int32_t y, int32_t power, int32_t dmg, void* method) {
    if (!g_orig_pick) return;
    int n = g_area_size < 2 ? 2 : (g_area_size > 10 ? 10 : g_area_size);
    int lo = -(n - 1) / 2;
    for (int dx = lo; dx < lo + n; dx++)
        for (int dy = lo; dy < lo + n; dy++) {
            int32_t ax = x + dx, ay = y + dy;
            for (int k = 0; k < 12 && TileTypeAt(ax, ay) >= 0; k++)
                g_orig_pick(self, ax, ay, power, dmg, method);
        }
}

// o giua da vo (dao nhanh) thi game khong goi PickTile nua: tu dao vung quanh con tro
static void AreaAtCursor(void* self) {
    static void *f_pick = nullptr, *f_use = nullptr;
    static int wait = 0;
    if (wait > 0) { wait--; return; }
    if (!g_il2_base || !g_item_class || !g_player_class) return;
    if (!f_pick) f_pick = Field(g_item_class, "pick");
    if (!f_use) f_use = Field(g_player_class, "controlUseItem");
    if (!f_pick || !f_use) return;
    uint8_t use = 0;
    ReadU8(self, f_use, &use);
    if (!use) return;
    void* held = ((void* (*)(void*, void*))(g_il2_base + 0x13198A0ULL))(self, nullptr);
    int32_t pick = 0;
    if (!held || !ReadI32(held, f_pick, &pick) || pick <= 0) return;
    int32_t x = ((int32_t (*)(void*))(g_il2_base + 0x1317EB0ULL))(nullptr);
    int32_t y = ((int32_t (*)(void*))(g_il2_base + 0x1317F5CULL))(nullptr);
    V2 me = {0.0f, 0.0f};
    if (TileTypeAt(x, y) >= 0 || !ReadF2(self, g_player_pos_field, &me)) return;
    int reach = g_range_enabled ? 34 : 8;
    if (abs(x - (int)(me.x / 16.0f)) > reach || abs(y - (int)(me.y / 16.0f)) > reach) return;
    wait = 6;
    AreaMine(self, x, y, pick, -1, nullptr);
}

// ===== ITEM =====
// lam cac nut trong tab Item (tren luong game) va giu so luong do tieu hao
static void BuildWeaponNames() {
    static void* f_dict = nullptr;
    if (!g_il2_base || !g_item_class) return;
    if (!f_dict) {
        void* cs = il2::find_class_any_image("Terraria.ID", "ContentSamples");
        if (!cs) cs = il2::find_class_any_image("Terraria", "ContentSamples");
        if (!cs) return;
        f_dict = Field(cs, "ItemsByType");
    }
    if (!f_dict) return;
    uint8_t* dict = nullptr;
    il2::f_field_static_get(f_dict, &dict);
    if (!dict) return;
    uint8_t* entries = *(uint8_t**)(dict + 0x18);
    int32_t count = *(int32_t*)(dict + 0x20);
    if (!entries || count <= 0 || count > *(int32_t*)(entries + 0x18)) return;
    auto name = (uint8_t* (*)(int32_t, void*))(g_il2_base + 0x1603F0CULL);   // Lang.GetItemNameValue
    int n = 0;
    for (int i = 0; i < count && n < 7000; i++) {
        uint8_t* e = entries + 0x20 + i * 24;             // hash, next, key, value
        int32_t id = *(int32_t*)(e + 8);
        void* item = *(void**)(e + 16);
        if (!item || id <= 0) continue;
        uint8_t* s = name(id, nullptr);                   // il2cpp string: dai o 0x10, UTF-16 o 0x14
        if (!s) continue;
        int32_t len = *(int32_t*)(s + 0x10);
        const uint16_t* c = (const uint16_t*)(s + 0x14);
        int w = 0;
        for (int k = 0; k < len && w < 47; k++)
            if (c[k] >= 32 && c[k] < 127) g_wname[n][w++] = (char)c[k];
        g_wname[n][w] = 0;
        if (!w) continue;
        static void* f_tile = nullptr;
        if (!f_tile) f_tile = Field(g_item_class, "createTile");
        int32_t tile = -1;
        ReadI32(item, f_tile, &tile);
        g_wplat[n] = tile == 19 || tile == 427 || (tile >= 435 && tile <= 439);
        g_wid[n++] = id;
    }
    g_wcount = n;
}

// prefix xin nhat theo loai vu khi; phu kien khong dong vao
static void BestReforge(void* held) {
    static void *f_acc, *f_melee, *f_ranged, *f_magic, *f_summon, *f_nomelee;
    if (!f_acc) {
        f_melee = Field(g_item_class, "melee");   f_ranged = Field(g_item_class, "ranged");
        f_magic = Field(g_item_class, "magic");   f_summon = Field(g_item_class, "summon");
        f_nomelee = Field(g_item_class, "noMelee"); f_acc = Field(g_item_class, "accessory");
    }
    if (!f_acc || !f_melee || !f_ranged || !f_magic || !f_summon || !f_nomelee) return;
    uint8_t acc = 0, melee = 0, ranged = 0, magic = 0, summon = 0, nomelee = 0;
    ReadU8(held, f_acc, &acc);     ReadU8(held, f_melee, &melee);   ReadU8(held, f_ranged, &ranged);
    ReadU8(held, f_magic, &magic); ReadU8(held, f_summon, &summon); ReadU8(held, f_nomelee, &nomelee);
    if (acc) return;
    int best = 59;                                   // Godly
    if (melee && !nomelee) best = 81;                // Legendary
    else if (ranged) best = 82;                      // Unreal
    else if (magic) best = 83;                       // Mythical
    else if (summon) best = 57;                      // Ruthless
    auto reset = (void (*)(void*, void*))(g_il2_base + 0xF59794ULL);
    auto prefix = (uint8_t (*)(void*, int32_t, void*))(g_il2_base + 0xF54A48ULL);
    reset(held, nullptr);
    if (!prefix(held, best, nullptr)) { reset(held, nullptr); prefix(held, 59, nullptr); }
}

// ban phim dien thoai qua UnityEngine.TouchScreenKeyboard (chi goi tren luong game)
static void KeyboardTick() {
    static void* kb = nullptr;
    static intptr_t handle = 0;
    static char last[48] = "";
    static intptr_t (*gc_new)(void*, int) = nullptr;
    static void (*gc_free)(intptr_t) = nullptr;
    if (!g_il2_base || !il2::f_string_new || !il2::f_string_len || !il2::f_string_chars) return;
    if (!gc_new) {
        void* lib = dlopen("libil2cpp.so", RTLD_LAZY);
        if (!lib) return;
        gc_free = (void (*)(intptr_t))dlsym(lib, "il2cpp_gchandle_free");
        gc_new = (intptr_t (*)(void*, int))dlsym(lib, "il2cpp_gchandle_new");
        if (!gc_new || !gc_free) return;
    }
    char* typed = g_kb_find ? g_squery : (g_kb_plat ? g_pquery : g_query);
    if (g_kb_open) {
        g_kb_open = false;
        if (!kb) {
            auto open = (void* (*)(void*, int32_t, uint8_t, uint8_t, uint8_t, uint8_t, void*, int32_t, void*))
                        (g_il2_base + 0x27786E4ULL);
            kb = open(il2::f_string_new(typed), 0, 0, 0, 0, 0, il2::f_string_new("Item name"), 40, nullptr);
            if (kb) handle = gc_new(kb, 0);               // giu doi tuong khoi bi GC
            snprintf(last, sizeof(last), "%s", typed);
        }
    }
    if (!kb) { g_kb_close = false; return; }
    void* str = ((void* (*)(void*, void*))(g_il2_base + 0x27787A4ULL))(kb, nullptr);   // get_text
    if (str) {
        int len = il2::f_string_len(str);
        const char16_t* c = il2::f_string_chars(str);
        char now[48];
        int w = 0;
        for (int i = 0; i < len && w < 40; i++)
            if (c[i] >= 32 && c[i] < 127) now[w++] = (char)c[i];
        now[w] = 0;
        if (!g_kb_close && strcmp(now, last)) {           // nguoi choi vua go
            strcpy(last, now);
            strcpy(typed, now);
            if (!g_kb_plat && !g_kb_find) g_query_id = 0;
        }
    }
    int status = ((int32_t (*)(void*, void*))(g_il2_base + 0x27788E0ULL))(kb, nullptr);   // 0 = dang hien
    if (g_kb_close || status != 0) {
        if (status == 0) ((void (*)(void*, uint8_t, void*))(g_il2_base + 0x277889CULL))(kb, 0, nullptr);
        gc_free(handle);
        kb = nullptr;
        g_kb_close = false;
    }
}

// ban moi thu o o 10..49 (giu hang nhanh, do da khoa sao, tien) bang ham ban cua game
static void SellInventory(void* self) {
    static void *f_type, *f_value, *f_fav;
    if (!g_il2_base || !g_item_class || !g_player_inventory_field) return;
    if (!f_type) {
        f_value = Field(g_item_class, "value"); f_fav = Field(g_item_class, "favorited");
        f_type = Field(g_item_class, "type");
    }
    void* arr = nullptr; void* data = nullptr; int len = 0;
    il2::f_field_get_value(self, g_player_inventory_field, &arr);
    if (!f_type || !f_value || !f_fav || !arr || !ReadArrayHeader(arr, g_item_arr_class, &data, &len)) return;
    auto sell = (uint8_t (*)(void*, void*, int32_t, void*))(g_il2_base + 0x139DC00ULL);   // Player.SellItem
    auto air = (void (*)(void*, void*))(g_il2_base + 0xF58238ULL);                        // Item.TurnToAir
    for (int i = 10; i < 50 && i < len; i++) {
        void* item = ((void**)data)[i];
        int32_t type = 0, value = 0;
        uint8_t fav = 0;
        if (!item) continue;
        ReadI32(item, f_type, &type); ReadI32(item, f_value, &value); ReadU8(item, f_fav, &fav);
        if (type <= 0 || fav || value <= 0 || (type >= 71 && type <= 74)) continue;
        if (sell(self, item, -1, nullptr)) air(item, nullptr);
    }
}

// Player.UpdateEquips: ap chi so cho phu kien dat o o trang tri (13..19)
typedef void (*EquipFn)(void*, int32_t, void*);
static EquipFn g_orig_equips = nullptr;
static void** EquipsOrigSlot() { return (void**)&g_orig_equips; }
static void hook_UpdateEquips(void* self, int32_t i, void* method) {
    if (g_orig_equips) g_orig_equips(self, i, method);
    if (!g_vanity_enabled || self != GetLocalPlayer() || !g_il2_base || !g_item_class || !g_player_class) return;
    static void *f_armor, *f_type, *f_acc, *f_def, *f_stat;
    if (!f_armor) {
        f_type = Field(g_item_class, "type");       f_acc = Field(g_item_class, "accessory");
        f_def = Field(g_item_class, "defense");     f_stat = Field(g_player_class, "statDefense");
        f_armor = Field(g_player_class, "armor");
    }
    void* arr = nullptr; void* data = nullptr; int len = 0;
    if (!f_armor || !f_type || !f_acc) return;
    il2::f_field_get_value(self, f_armor, &arr);
    if (!arr || !ReadArrayHeader(arr, g_item_arr_class, &data, &len)) return;
    for (int s = 13; s < 20 && s < len; s++) {
        void* item = ((void**)data)[s];
        int32_t type = 0, def = 0, total = 0;
        uint8_t acc = 0;
        if (!item || !ReadI32(item, f_type, &type) || type <= 0 || !ReadU8(item, f_acc, &acc) || !acc) continue;
        ((void (*)(void*, void*, void*))(g_il2_base + 0x133E5F8ULL))(self, item, nullptr);                    // GrantPrefixBenefits
        ((void (*)(void*, int32_t, void*, void*))(g_il2_base + 0x13405D4ULL))(self, s - 10, item, nullptr);   // ApplyEquipFunctional
        if (f_def && f_stat && ReadI32(item, f_def, &def) && def > 0 && ReadI32(self, f_stat, &total)) {
            total += def;
            il2::f_field_set_value(self, f_stat, &total);
        }
    }
}

static void* ItemBeforeUse(void* self, int32_t* stack) {
    KeyboardTick();
    if (g_sell_req) { g_sell_req = false; SellInventory(self); }
    static void *f_stack, *f_cons, *f_dmg, *f_kb, *f_crit;
    if (g_want_names) { g_want_names = false; BuildWeaponNames(); }
    if ((!g_item_action && !g_keep_enabled) || !g_il2_base || !g_item_class) return nullptr;
    if (!f_stack) {
        f_cons = Field(g_item_class, "consumable"); f_dmg = Field(g_item_class, "damage");
        f_kb = Field(g_item_class, "knockBack");    f_crit = Field(g_item_class, "crit");
        f_stack = Field(g_item_class, "stack");
    }
    if (!f_stack || !f_cons || !f_dmg || !f_kb || !f_crit) return nullptr;
    void* held = ((void* (*)(void*, void*))(g_il2_base + 0x13198A0ULL))(self, nullptr);
    int32_t have = 0;
    if (!held || !ReadI32(held, f_stack, &have) || have <= 0) return nullptr;

    int action = g_item_action;
    g_item_action = 0;
    if (action == 1) {
        have = 9999;
        il2::f_field_set_value(held, f_stack, &have);
    } else if (action == 2) {
        static void* f_isacc = nullptr;
        uint8_t acc = 0;
        if (!f_isacc) f_isacc = Field(g_item_class, "accessory");
        if (f_isacc) ReadU8(held, f_isacc, &acc);
        if (!acc) return nullptr;                                 // Warding... chi cho phu kien
        ((void (*)(void*, void*))(g_il2_base + 0xF59794ULL))(held, nullptr);                       // ResetPrefix
        ((uint8_t (*)(void*, int32_t, void*))(g_il2_base + 0xF54A48ULL))(held, g_item_arg, nullptr);  // Prefix
    } else if (action == 6) {
        BestReforge(held);
    } else if (action == 3) {
        int32_t d = 0;
        if (ReadI32(held, f_dmg, &d) && d > 0 && d < 100000) { d *= 2; il2::f_field_set_value(held, f_dmg, &d); }
    } else if (action == 4) {
        float kb = 0.0f;
        il2::f_field_get_value(held, f_kb, &kb);
        kb = fminf(20.0f, kb + 3.0f);
        il2::f_field_set_value(held, f_kb, &kb);
    } else if (action == 5) {
        int32_t c = 0;
        if (ReadI32(held, f_crit, &c)) { c = c + 25 > 100 ? 100 : c + 25; il2::f_field_set_value(held, f_crit, &c); }
    }

    uint8_t cons = 0;
    ReadU8(held, f_cons, &cons);
    if (!g_keep_enabled || !cons) return nullptr;
    *stack = have;
    int32_t spare = have + 1;          // du 1 cai de mon cuoi khong bi xoa
    il2::f_field_set_value(held, f_stack, &spare);
    return held;
}

static void ItemAfterUse(void* item, int32_t stack) {
    static void* f_stack = nullptr;
    if (!f_stack) f_stack = Field(g_item_class, "stack");
    if (f_stack) il2::f_field_set_value(item, f_stack, &stack);
}

// ===== DANH SIEU NHANH: rut ngan thoi gian vung / ban =====
static void FastAttack(void* self) {
    static void *f_anim, *f_time, *f_dmg, *f_pick, *f_axe, *f_ham;
    static float acc = 0.0f;
    if (!g_il2_base || !g_item_class || !g_player_class) return;
    if (!f_anim) {
        f_time = Field(g_player_class, "itemTime");
        f_dmg = Field(g_item_class, "damage");   f_pick = Field(g_item_class, "pick");
        f_axe = Field(g_item_class, "axe");      f_ham = Field(g_item_class, "hammer");
        f_anim = Field(g_player_class, "itemAnimation");
    }
    if (!f_anim || !f_time || !f_dmg || !f_pick || !f_axe || !f_ham) return;
    void* held = ((void* (*)(void*, void*))(g_il2_base + 0x13198A0ULL))(self, nullptr);
    int32_t dmg = 0, pick = 0, axe = 0, ham = 0;
    if (!held) return;
    ReadI32(held, f_dmg, &dmg); ReadI32(held, f_pick, &pick); ReadI32(held, f_axe, &axe); ReadI32(held, f_ham, &ham);
    if (dmg <= 0 || pick > 0 || axe > 0 || ham > 0) return;
    acc += g_atk_speed - 1.0f;
    int32_t cut = (int32_t)acc;
    acc -= (float)cut;
    void* fields[2] = {f_anim, f_time};
    for (void* f : fields) {
        int32_t v = 0;
        if (cut > 0 && ReadI32(self, f, &v) && v > 1) {
            v = v - cut < 1 ? 1 : v - cut;
            il2::f_field_set_value(self, f, &v);
        }
    }
}

// loai dan bay binh thuong (khong phai minion, moc, giao, yoyo, phao cau, vu khi cam tay)
static bool SpecialAi(int ai) {
    return ai == 7 || ai == 15 || ai == 19 || ai == 20 || ai == 26 || ai == 61 || ai == 62 || ai == 66 ||
           ai == 67 || ai == 75 || ai == 99;
}

static bool ProjIsNormal(int idx) {
    static void *f_ai, *f_minion, *f_sentry;
    if (!g_sv_projs || !g_sv_proj_arr || !g_sv_proj_cls || idx < 0) return false;
    if (!f_ai) {
        f_minion = Field(g_sv_proj_cls, "minion"); f_sentry = Field(g_sv_proj_cls, "sentry");
        f_ai = Field(g_sv_proj_cls, "aiStyle");
    }
    void* arr = nullptr; void* data = nullptr; int len = 0;
    il2::f_field_static_get(g_sv_projs, &arr);
    if (!f_ai || !f_minion || !f_sentry || !arr || !ReadArrayHeader(arr, g_sv_proj_arr, &data, &len)) return false;
    if (idx >= len - 1) return false;
    void* o = ((void**)data)[idx];
    int32_t ai = 0;
    uint8_t minion = 0, sentry = 0;
    if (!o) return false;
    ReadI32(o, f_ai, &ai); ReadU8(o, f_minion, &minion); ReadU8(o, f_sentry, &sentry);
    return !minion && !sentry && !SpecialAi(ai);
}

// ===== NHAY / LUOT VO HAN, BAN XUYEN TUONG, HUT MAU =====
static void ExtraTick(void* self) {
    static void *f_jump, *f_left, *f_right, *f_vel, *f_life, *f_max, *f_who;
    static void *f_pact, *f_pfri, *f_pown, *f_collide, *f_nlife, *f_last, *f_ntype;
    if (!g_jump_enabled && !g_dash_enabled && !g_pierce_enabled && !g_steal_enabled) return;
    if (!f_who) {
        f_jump = Field(g_player_class, "controlJump");   f_left = Field(g_player_class, "controlLeft");
        f_right = Field(g_player_class, "controlRight"); f_vel = Field(g_player_class, "velocity");
        f_life = Field(g_player_class, "statLife");      f_max = Field(g_player_class, "statLifeMax2");
        f_nlife = Field(g_npc_class, "life");            f_last = Field(g_npc_class, "lastInteraction");
        f_ntype = Field(g_npc_class, "type");
        f_who = Field(g_player_class, "whoAmI");
    }
    if (!f_jump || !f_left || !f_right || !f_vel || !f_who) return;

    static bool pj = false, pl = false, pr = false;
    static int since_l = 99, since_r = 99;
    uint8_t jump = 0, left = 0, right = 0;
    ReadU8(self, f_jump, &jump); ReadU8(self, f_left, &left); ReadU8(self, f_right, &right);
    V2 vel = {0.0f, 0.0f};
    if (ReadF2(self, f_vel, &vel)) {
        bool change = false;
        // bam nhay giua khong trung = nhay tiep
        if (g_jump_enabled && jump && !pj && fabsf(vel.y) > 0.05f) { vel.y = -8.5f; change = true; }
        // gat nhanh 2 lan sang trai / phai = luot
        if (since_l < 99) since_l++;
        if (since_r < 99) since_r++;
        if (left && !pl) { if (g_dash_enabled && since_l < 18) { vel.x = -18.0f; change = true; } since_l = 0; }
        if (right && !pr) { if (g_dash_enabled && since_r < 18) { vel.x = 18.0f; change = true; } since_r = 0; }
        if (change) il2::f_field_set_value(self, f_vel, &vel);
    }
    pj = jump; pl = left; pr = right;

    int32_t me = 0;
    ReadI32(self, f_who, &me);
    void* arr = nullptr; void* data = nullptr; int len = 0;
    if (g_pierce_enabled && g_sv_projs && g_sv_proj_cls) {
        if (!f_collide) {
            f_pact = Field(g_sv_proj_cls, "active"); f_pfri = Field(g_sv_proj_cls, "friendly");
            f_pown = Field(g_sv_proj_cls, "owner");  f_collide = Field(g_sv_proj_cls, "tileCollide");
        }
        il2::f_field_static_get(g_sv_projs, &arr);
        if (f_collide && f_pact && f_pfri && f_pown && arr && ReadArrayHeader(arr, g_sv_proj_arr, &data, &len)) {
            for (int i = 0; i < len && i < 1000; i++) {
                void* o = ((void**)data)[i];
                uint8_t act = 0, fri = 0, off = 0;
                int32_t own = -1;
                if (!o || !ReadU8(o, f_pact, &act) || !act) continue;
                ReadU8(o, f_pfri, &fri); ReadI32(o, f_pown, &own);
                if (fri && own == me && ProjIsNormal(i)) il2::f_field_set_value(o, f_collide, &off);
            }
        }
    }

    // hut mau: hoi 5% luong mau quai bi mat do minh danh
    static int32_t prev_life[201], prev_type[201];
    static float heal = 0.0f;
    arr = nullptr;
    if (!g_steal_enabled || !f_life || !f_max || !f_nlife || !f_last || !f_ntype || !g_pw_n_friend) return;
    il2::f_field_static_get(g_main_npc_field, &arr);
    if (!arr || !ReadArrayHeader(arr, g_npc_arr_class, &data, &len)) return;
    for (int i = 0; i < len && i < 200; i++) {
        void* npc = ((void**)data)[i];
        uint8_t act = 0, fri = 0;
        int32_t life = 0, type = 0, last = 255;
        if (!npc || !ReadU8(npc, g_f_active, &act) || !act) { prev_type[i] = 0; continue; }
        ReadU8(npc, g_pw_n_friend, &fri);
        ReadI32(npc, f_nlife, &life); ReadI32(npc, f_ntype, &type); ReadI32(npc, f_last, &last);
        if (!fri && type == prev_type[i] && life < prev_life[i] && last == me)
            heal += (float)(prev_life[i] - (life > 0 ? life : 0)) * 0.05f;
        prev_type[i] = type; prev_life[i] = life;
    }
    if (heal >= 1.0f) {
        int32_t cur = 0, mx = 0, add = (int32_t)heal;
        heal -= (float)add;
        if (add > 25) add = 25;
        ReadI32(self, f_life, &cur); ReadI32(self, f_max, &mx);
        if (cur > 0 && cur < mx) {
            cur = cur + add > mx ? mx : cur + add;
            il2::f_field_set_value(self, f_life, &cur);
        }
    }
}

// ===== DAN TU DUOI =====
static void HomingTick(void* self) {
    static void *f_act, *f_pos, *f_vel, *f_fri, *f_own, *f_ai, *f_dmg, *f_minion, *f_sentry, *f_bob, *f_w, *f_h, *f_who;
    if (!g_homing_enabled || !g_sv_projs || !g_sv_proj_arr || !g_pw_n_friend || !g_pw_n_dmg) return;
    if (!f_act) {
        f_pos = Field(g_sv_proj_cls, "position");   f_vel = Field(g_sv_proj_cls, "velocity");
        f_fri = Field(g_sv_proj_cls, "friendly");   f_own = Field(g_sv_proj_cls, "owner");
        f_ai = Field(g_sv_proj_cls, "aiStyle");     f_dmg = Field(g_sv_proj_cls, "damage");
        f_minion = Field(g_sv_proj_cls, "minion");  f_sentry = Field(g_sv_proj_cls, "sentry");
        f_bob = Field(g_sv_proj_cls, "bobber");     f_w = Field(g_sv_proj_cls, "width");
        f_h = Field(g_sv_proj_cls, "height");       f_who = Field(g_player_class, "whoAmI");
        f_act = Field(g_sv_proj_cls, "active");
    }
    if (!f_act || !f_pos || !f_vel || !f_fri || !f_own || !f_ai || !f_dmg || !f_minion || !f_sentry ||
        !f_bob || !f_w || !f_h || !f_who) return;

    // gom quai co the ban
    static float ex[200], ey[200];
    int ne = 0;
    void* arr = nullptr; void* data = nullptr; int len = 0;
    il2::f_field_static_get(g_main_npc_field, &arr);
    if (!arr || !ReadArrayHeader(arr, g_npc_arr_class, &data, &len)) return;
    for (int i = 0; i < len && i < 200; i++) {
        void* npc = ((void**)data)[i];
        uint8_t act = 0, fri = 0, boss = 0;
        int32_t dmg = 0, w = 0, h = 0;
        V2 p = {0.0f, 0.0f};
        if (!npc || !ReadU8(npc, g_f_active, &act) || !act) continue;
        ReadU8(npc, g_pw_n_friend, &fri);
        if (g_pw_n_boss) ReadU8(npc, g_pw_n_boss, &boss);
        ReadI32(npc, g_pw_n_dmg, &dmg);
        if (fri || (dmg <= 0 && !boss) || AimImmune(npc) || !ReadF2(npc, g_f_pos, &p)) continue;
        ReadI32(npc, g_f_width, &w); ReadI32(npc, g_f_height, &h);
        ex[ne] = p.x + w * 0.5f; ey[ne] = p.y + h * 0.5f; ne++;
    }
    if (!ne) return;

    int32_t me = 0;
    ReadI32(self, f_who, &me);
    arr = nullptr;
    il2::f_field_static_get(g_sv_projs, &arr);
    if (!arr || !ReadArrayHeader(arr, g_sv_proj_arr, &data, &len)) return;
    for (int i = 0; i < len && i < 1001; i++) {
        void* o = ((void**)data)[i];
        uint8_t act = 0, fri = 0, minion = 0, sentry = 0, bob = 0;
        int32_t own = -1, ai = 0, dmg = 0, w = 0, h = 0;
        if (!o || !ReadU8(o, f_act, &act) || !act) continue;
        ReadU8(o, f_fri, &fri); ReadI32(o, f_own, &own);
        if (!fri || own != me) continue;
        ReadU8(o, f_minion, &minion); ReadU8(o, f_sentry, &sentry); ReadU8(o, f_bob, &bob);
        ReadI32(o, f_ai, &ai); ReadI32(o, f_dmg, &dmg);
        // bo minion, phao, phao cau, moc, giao, yoyo, xich, vu khi cam tay
        if (minion || sentry || bob || dmg <= 0 || ai == 7 || ai == 15 || ai == 19 || ai == 20 || ai == 26 ||
            ai == 62 || ai == 66 || ai == 67 || ai == 75 || ai == 99) continue;
        V2 pos = {0.0f, 0.0f}, vel = {0.0f, 0.0f};
        if (!ReadF2(o, f_pos, &pos) || !ReadF2(o, f_vel, &vel)) continue;
        float sp = sqrtf(vel.x * vel.x + vel.y * vel.y);
        if (sp < 2.0f) continue;
        ReadI32(o, f_w, &w); ReadI32(o, f_h, &h);
        float cx = pos.x + w * 0.5f, cy = pos.y + h * 0.5f, best = 700.0f * 700.0f;
        int pick = -1;
        for (int k = 0; k < ne; k++) {
            float d2 = (ex[k] - cx) * (ex[k] - cx) + (ey[k] - cy) * (ey[k] - cy);
            if (d2 < best) { best = d2; pick = k; }
        }
        if (pick < 0 || (!g_aim_wall && !g_pierce_enabled && !AimRayClear(cx, cy, ex[pick], ey[pick]))) continue;
        float dx = ex[pick] - cx, dy = ey[pick] - cy, d = sqrtf(dx * dx + dy * dy);
        if (d < 1.0f) continue;
        float k = d < 160.0f ? 0.6f : 0.25f;          // cang gan be lai cang gat
        float vx = vel.x / sp * (1.0f - k) + dx / d * k, vy = vel.y / sp * (1.0f - k) + dy / d * k;
        float vl = sqrtf(vx * vx + vy * vy);
        if (vl < 0.001f) { vx = dx / d; vy = dy / d; vl = 1.0f; }
        V2 nv = {vx / vl * sp, vy / vl * sp};
        il2::f_field_set_value(o, f_vel, &nv);
    }
}

// ===== CHAT CA CAY: tim goc roi pha, game tu do phan tren =====
static void FellTree(void* self) {
    static void *f_axe = nullptr, *f_use = nullptr;
    if (!g_il2_base || !g_item_class || !g_player_class) return;
    if (!f_axe) f_axe = Field(g_item_class, "axe");
    if (!f_use) f_use = Field(g_player_class, "controlUseItem");
    if (!f_axe || !f_use) return;
    uint8_t use = 0;
    ReadU8(self, f_use, &use);
    if (!use) return;
    void* held = ((void* (*)(void*, void*))(g_il2_base + 0x13198A0ULL))(self, nullptr);
    int32_t axe = 0;
    if (!held || !ReadI32(held, f_axe, &axe) || axe <= 0) return;
    int32_t x = ((int32_t (*)(void*))(g_il2_base + 0x1317EB0ULL))(nullptr);   // Player.tileTargetX
    int32_t y = ((int32_t (*)(void*))(g_il2_base + 0x1317F5CULL))(nullptr);
    V2 me = {0.0f, 0.0f};
    if (!ReadF2(self, g_player_pos_field, &me)) return;
    int reach = g_range_enabled ? 34 : 8;
    if (abs(x - (int)(me.x / 16.0f)) > reach || abs(y - (int)(me.y / 16.0f)) > reach) return;
    int ty = TileTypeAt(x, y);
    bool tree = ty == 5 || ty == 72 || ty == 80 || ty == 323 || ty == 571 || (ty >= 583 && ty <= 589) ||
                ty == 596 || ty == 616 || ty == 634;
    if (!tree) return;
    for (int k = 0; k < 80 && TileTypeAt(x, y + 1) == ty; k++) y++;            // xuong goc
    ((void (*)(int32_t, int32_t, uint8_t, uint8_t, uint8_t, void*))(g_il2_base + 0x1733398ULL))(x, y, 0, 0, 0, nullptr);
}

// ===== SOI SANG + MO BAN DO =====
static void LightAndMap(void* self) {
    if (!g_il2_base || !g_pw_pos) return;
    int mx = ReadStaticI32Field(g_main_maxtilesx_field, 8400), my = ReadStaticI32Field(g_main_maxtilesy_field, 2400);
    if (g_light_enabled) {
        V2 me = {0.0f, 0.0f};
        if (ReadF2(self, g_pw_pos, &me)) {
            auto light = (void (*)(int32_t, int32_t, float, float, float, void*))(g_il2_base + 0x1141B10ULL);  // Lighting.AddLight
            // nguon sang dat co dinh theo luoi the gioi (4 o) nen khong nhay khi di chuyen;
            // danh sach tinh lai moi 10 tick, anh sang duoc them moi tick
            static int32_t lx[200], ly[200];
            static int count = 0, age = 10;
            if (++age >= 10) {
                age = 0;
                count = 0;
                float px = me.x + 10.0f, py = me.y + 21.0f;
                int cx = (int)(px / 16.0f) & ~3, cy = (int)(py / 16.0f) & ~3;
                for (int x = cx - 32; x <= cx + 32 && count < 200; x += 4)
                    for (int y = cy - 24; y <= cy + 24 && count < 200; y += 4) {
                        float ex = (x * 16.0f - px) / 520.0f, ey = (y * 16.0f - py) / 390.0f;
                        if (ex * ex + ey * ey > 1.0f || x <= 5 || y <= 5 || x >= mx - 5 || y >= my - 5) continue;
                        if (TileSolidAt(x, y) || !AimRayClear(px, py, x * 16.0f + 8.0f, y * 16.0f + 8.0f)) continue;
                        lx[count] = x; ly[count++] = y;
                    }
            }
            for (int k = 0; k < count; k++) light(lx[k], ly[k], 0.85f, 0.82f, 0.75f, nullptr);
        }
    }
    static int col = 40;
    if (!g_reveal_enabled) { col = 40; return; }
    if (col >= mx - 40) return;                        // da mo xong
    void* map = ((void* (*)(void*))(g_il2_base + 0x100E1CCULL))(nullptr);     // Main.get_Map
    if (!map) return;
    auto reveal = (uint8_t (*)(void*, int32_t, int32_t, uint8_t, void*))(g_il2_base + 0x886BE0ULL);  // WorldMap.UpdateLighting
    int end = col + 12;                                // chia nho de khong giat
    for (; col < end && col < mx - 40; col++)
        for (int y = 40; y < my - 40; y++) reveal(map, col, y, 255, nullptr);
    if (col % 240 < 12 || col >= mx - 40)
        ((void (*)(uint8_t, void*))(g_il2_base + 0x100AE9CULL))(1, nullptr);  // Main.refreshMap = true
}

// ===== DANG BAY kieu sieu nhan: tay vuon ve truoc, than nam theo van toc =====
static void SetFrame(void* self, void* f, int index) {   // Rectangle {x, y, w, h}
    int32_t rect[4] = {0, 0, 0, 0};
    if (!f) return;
    il2::f_field_get_value(self, f, rect);
    rect[1] = (rect[3] > 0 ? rect[3] : 56) * index;
    il2::f_field_set_value(self, f, rect);
}

static void FlyPose(void* self) {
    static void *f_rot, *f_org, *f_leg, *f_body, *f_wing, *f_dir, *f_anim;
    static float rot = 0.0f, phase = 0.0f;
    static bool posed = false;
    static int tick = 0;
    if (!g_freefly_enabled && !posed) return;
    if (!f_rot) {
        f_org = Field(g_player_class, "fullRotationOrigin"); f_leg = Field(g_player_class, "legFrame");
        f_body = Field(g_player_class, "bodyFrame");         f_wing = Field(g_player_class, "wingFrame");
        f_dir = Field(g_player_class, "direction");          f_anim = Field(g_player_class, "itemAnimation");
        f_rot = Field(g_player_class, "fullRotation");
    }
    if (!f_rot || !f_org) return;
    if (!g_freefly_enabled) {
        rot = g_fly_vx = g_fly_vy = 0.0f;
        il2::f_field_set_value(self, f_rot, &rot);
        posed = false;
        return;
    }
    tick++;
    float speed = sqrtf(g_fly_vx * g_fly_vx + g_fly_vy * g_fly_vy);
    bool fast = speed > 2.5f;
    V2 center = {0.0f, 0.0f};
    if (ReadF2(self, g_pw_pos, &center)) g_fx_frames = 20;
    // goc than: ngang = gan nam, len = gan thang, xuong = chuc dau
    float target = 0.0f;
    if (fast && fabsf(g_fly_vx) > 0.6f) {
        float ang = atan2f(fabsf(g_fly_vx), -g_fly_vy);        // 0 = bay thang len, 1.57 = ngang
        target = (g_fly_vx > 0.0f ? 1.0f : -1.0f) * fminf(2.2f, ang * 0.92f);
    }
    rot += (target - rot) * 0.12f;
    V2 org = {10.0f, 21.0f};
    il2::f_field_set_value(self, f_org, &org);
    il2::f_field_set_value(self, f_rot, &rot);
    posed = true;
    if (f_dir && fabsf(g_fly_vx) > 0.6f) { int32_t d = g_fly_vx > 0.0f ? 1 : -1; il2::f_field_set_value(self, f_dir, &d); }
    int32_t anim = 0;
    if (f_anim) ReadI32(self, f_anim, &anim);
    if (anim <= 0) SetFrame(self, f_body, 0);              // tay buong doc than; dang danh thi giu dong tac
    SetFrame(self, f_leg, fast ? 0 : 5);                   // bay nhanh duoi thang chan, dung yen co chan
    phase += 0.10f + speed * 0.012f;
    if (f_wing) { int32_t wf = (int32_t)phase % 4; il2::f_field_set_value(self, f_wing, &wf); }

    if (fast && (tick % 2) == 0 && g_il2_base) {           // hai luong sang xanh - vang phia sau
        V2 pos = {0.0f, 0.0f};
        if (ReadF2(self, g_pw_pos, &pos)) {
            V2 at = {pos.x + 10.0f - g_fly_vx / speed * 18.0f - 4.0f, pos.y + 21.0f - g_fly_vy / speed * 18.0f - 4.0f};
            auto dust = (int32_t (*)(V2, int32_t, int32_t, int32_t, float, float, int32_t, uint32_t, float, void*))
                        (g_il2_base + 0xF0B81CULL);
            dust(at, 8, 8, 27, -g_fly_vx * 0.12f, -g_fly_vy * 0.12f, 80, 0u, 1.25f, nullptr);
        }
    }
}

static void PowerPost(void* self, bool havePre, float ox, float oy) {
    if (!g_pw_ready || !PowerAny() || !self || self != GetLocalPlayer() || IsInGameMenu()) return;
    if (PwFlag(self, g_pw_dead)) return;
    ItemEspScan(self);
    MapTeleport(self);
    FlyPose(self);
    LightAndMap(self);
    HomingTick(self);
    ExtraTick(self);

    if (g_fly_enabled) {
        int32_t wm = 0, rm = 0;
        if (g_pw_wing && g_pw_wingmax && ReadI32(self, g_pw_wingmax, &wm) && wm > 0) {
            float wt = (float)wm;
            il2::f_field_set_value(self, g_pw_wing, &wt);
        }
        if (g_pw_rocket && g_pw_rocketmax && ReadI32(self, g_pw_rocketmax, &rm) && rm > 0)
            il2::f_field_set_value(self, g_pw_rocket, &rm);
    }

    if (g_pw_pos && g_pw_vel) {
        V2 pos = {0.0f, 0.0f}, vel = {0.0f, 0.0f};
        int32_t w = 20, h = 42;
        if (g_player_width_field)  ReadI32(self, g_player_width_field, &w);
        if (g_player_height_field) ReadI32(self, g_player_height_field, &h);
        if (ReadF2(self, g_pw_pos, &pos) && ReadF2(self, g_pw_vel, &vel)) {
            if (g_freefly_enabled && havePre) {
                // gia toc muot: van toc tien dan ve huong can dieu khien
                float tx = (float)(PwFlag(self, g_pw_right) - PwFlag(self, g_pw_left));
                float ty = (float)(PwFlag(self, g_pw_down) - (PwFlag(self, g_pw_up) || PwFlag(self, g_pw_jump)));
                float norm = (tx != 0.0f && ty != 0.0f) ? 0.7071f : 1.0f;
                tx *= g_fly_speed * norm; ty *= g_fly_speed * norm;
                float ease = (tx != 0.0f || ty != 0.0f) ? 0.14f : 0.09f;     // tha tay thi luot them mot chut
                g_fly_vx += (tx - g_fly_vx) * ease;
                g_fly_vy += (ty - g_fly_vy) * ease;
                if (fabsf(g_fly_vx) < 0.05f) g_fly_vx = 0.0f;
                if (fabsf(g_fly_vy) < 0.05f) g_fly_vy = 0.0f;
                float hw = w * 0.5f, hh = h * 0.5f, x = ox, y = oy;
                int steps = 1 + (int)(sqrtf(g_fly_vx * g_fly_vx + g_fly_vy * g_fly_vy) / 3.0f);
                for (int k = 0; k < steps; k++) {
                    float sx = g_fly_vx / steps, sy = g_fly_vy / steps;
                    if (g_noclip_enabled || !SvBlocked(x + hw + sx, y + hh, hw, hh)) x += sx;
                    else g_fly_vx = 0.0f;
                    if (g_noclip_enabled || !SvBlocked(x + hw, y + hh + sy, hw, hh)) y += sy;
                    else g_fly_vy = 0.0f;
                }
                x = fminf(ReadStaticI32Field(g_main_maxtilesx_field, 8400) * 16.0f - 700.0f, fmaxf(700.0f, x));
                y = fminf(ReadStaticI32Field(g_main_maxtilesy_field, 2400) * 16.0f - 700.0f, fmaxf(700.0f, y));
                V2 np = {x, y}, v = {g_fly_vx, g_fly_vy};
                il2::f_field_set_value(self, g_pw_pos, &np);
                il2::f_field_set_value(self, g_pw_vel, &v);     // game biet minh dang di chuyen
                g_fx_x = x + hw; g_fx_y = y + hh;               // hao quang lay vi tri sau khi di chuyen
                int32_t fall = (int32_t)(y / 16.0f);
                if (g_pw_fall) il2::f_field_set_value(self, g_pw_fall, &fall);
            } else if (g_noclip_enabled && havePre) {
                float sp = 8.0f * (g_speed_enabled ? g_speed_mult : 1.0f);
                V2 np = {ox, oy}, zero = {0.0f, 0.0f};
                if (PwFlag(self, g_pw_left))  np.x -= sp;
                if (PwFlag(self, g_pw_right)) np.x += sp;
                if (PwFlag(self, g_pw_up) || PwFlag(self, g_pw_jump)) np.y -= sp;
                if (PwFlag(self, g_pw_down))  np.y += sp;
                float maxX = ReadStaticI32Field(g_main_maxtilesx_field, 8400) * 16.0f - 700.0f;
                float maxY = ReadStaticI32Field(g_main_maxtilesy_field, 2400) * 16.0f - 700.0f;
                np.x = fminf(maxX, fmaxf(700.0f, np.x));
                np.y = fminf(maxY, fmaxf(700.0f, np.y));
                il2::f_field_set_value(self, g_pw_pos, &np);
                il2::f_field_set_value(self, g_pw_vel, &zero);
                int32_t fall = (int32_t)(np.y / 16.0f);
                if (g_pw_fall) il2::f_field_set_value(self, g_pw_fall, &fall);
            } else if (g_speed_enabled && g_speed_mult > 1.0f) {
                // cong them quang duong, chia nho de khong xuyen gach
                float ex = vel.x * (g_speed_mult - 1.0f), ey = vel.y * (g_speed_mult - 1.0f);
                float hw = w * 0.5f, hh = h * 0.5f;
                int steps = 1 + (int)(sqrtf(ex * ex + ey * ey) / 8.0f);
                for (int k = 0; k < steps; k++) {
                    if (!SvBlocked(pos.x + hw + ex / steps, pos.y + hh, hw, hh)) pos.x += ex / steps;
                    if (!SvBlocked(pos.x + hw, pos.y + hh + ey / steps, hw, hh)) pos.y += ey / steps;
                }
                il2::f_field_set_value(self, g_pw_pos, &pos);
            }
        }
    }

    if (g_nocd_enabled) {
        int32_t zero = 0;
        if (g_pw_potion) il2::f_field_set_value(self, g_pw_potion, &zero);
        void *types = nullptr, *times = nullptr, *deb = nullptr;
        if (g_pw_debuff) il2::f_field_static_get(g_pw_debuff, &deb);
        if (deb && g_pw_btype && g_pw_btime && ReadRef(self, g_pw_btype, &types) && ReadRef(self, g_pw_btime, &times)) {
            int32_t n = *(int32_t*)((char*)types + 0x18), m = *(int32_t*)((char*)times + 0x18);
            int32_t dn = *(int32_t*)((char*)deb + 0x18);
            const int32_t* ty = (const int32_t*)((char*)types + 0x20);
            int32_t* tm = (int32_t*)((char*)times + 0x20);
            const uint8_t* dv = (const uint8_t*)deb + 0x20;
            for (int k = 0; k < n && k < m && k < 64; k++)
                if (ty[k] > 0 && ty[k] < dn && dv[ty[k]]) tm[k] = 0;
        }
    }

    if (g_onehit_enabled && g_pw_n_life && g_pw_n_dmg && g_pw_n_friend) {
        void* arr = nullptr; void* data = nullptr; int len = 0;
        il2::f_field_static_get(g_main_npc_field, &arr);
        if (arr && ReadArrayHeader(arr, g_npc_arr_class, &data, &len)) {
            for (int i = 0; i < len && i < 256; i++) {
                void* npc = ((void**)data)[i];
                uint8_t act = 0, fri = 0, boss = 0;
                int32_t life = 0, dmg = 0, one = 1;
                if (!npc || !ReadU8(npc, g_f_active, &act) || !act) continue;
                ReadU8(npc, g_pw_n_friend, &fri);
                if (g_pw_n_boss) ReadU8(npc, g_pw_n_boss, &boss);
                ReadI32(npc, g_pw_n_life, &life);
                ReadI32(npc, g_pw_n_dmg, &dmg);
                if (fri || (dmg <= 0 && !boss) || life <= 1 || AimImmune(npc)) continue;
                il2::f_field_set_value(npc, g_pw_n_life, &one);
            }
        }
    }

    if (g_il2_base) {
        static int buff_tick = 0;
        if (++buff_tick >= 30) {
            buff_tick = 0;
            auto add = (void (*)(void*, int32_t, int32_t, uint8_t, void*))(g_il2_base + 0x131FBBCULL);   // Player.AddBuff
            if (g_buff_enabled) {
                static const int good[] = {1,2,3,4,5,6,7,8,9,11,12,14,15,16,17,29,48,93,104,105,107,108,109,
                                           110,111,112,113,114,115,116,117,124,150,159,192,207,257};
                for (int id : good) add(self, id, 600, 0, nullptr);
            }
            if (g_invis_enabled)  add(self, 10, 600, 0, nullptr);
            if (g_gravi_enabled)  add(self, 18, 600, 0, nullptr);
            if (g_calm_enabled)   add(self, 106, 600, 0, nullptr);
            if (g_battle_enabled) add(self, 13, 600, 0, nullptr);
        }
    }
    if (g_luck_enabled) {
        static void* f_luck = nullptr;
        if (!f_luck) f_luck = Field(g_player_class, "luck");
        float luck = 1.0f;
        if (f_luck) il2::f_field_set_value(self, f_luck, &luck);
    }

    // danh sach cong thuc phai tinh lai khi bat/tat Free Craft
    static bool was_craft = false;
    if (was_craft != g_craft_enabled && g_il2_base) {
        was_craft = g_craft_enabled;
        ((void (*)(uint8_t, void*))(g_il2_base + 0x16A051CULL))(0, nullptr);   // Recipe.FindRecipes
    }

    // cong cu / khoi: rut ngan thoi gian dung, giu nguyen hoat anh vung tay
    if (g_mine_enabled && g_il2_base && g_item_class) {
        static void *f_time = nullptr, *f_tool, *f_pick, *f_axe, *f_hammer, *f_tile, *f_wall;
        if (!f_time) {
            f_tool = Field(g_player_class, "toolTime");
            f_pick = Field(g_item_class, "pick");        f_axe = Field(g_item_class, "axe");
            f_hammer = Field(g_item_class, "hammer");    f_tile = Field(g_item_class, "createTile");
            f_wall = Field(g_item_class, "createWall");
            f_time = Field(g_player_class, "itemTime");
        }
        void* held = ((void* (*)(void*, void*))(g_il2_base + 0x13198A0ULL))(self, nullptr);   // get_HeldItem
        if (held && f_time && f_tool && f_pick && f_axe && f_hammer && f_tile && f_wall) {
            int32_t pick = 0, axe = 0, ham = 0, tile = -1, wall = -1;
            ReadI32(held, f_pick, &pick);  ReadI32(held, f_axe, &axe);  ReadI32(held, f_hammer, &ham);
            ReadI32(held, f_tile, &tile);  ReadI32(held, f_wall, &wall);
            if (pick > 0 || axe > 0 || ham > 0 || tile >= 0 || wall > 0) {
                int32_t cap = 3, v = 0;
                if (ReadI32(self, f_time, &v) && v > cap) il2::f_field_set_value(self, f_time, &cap);
                if (ReadI32(self, f_tool, &v) && v > cap) il2::f_field_set_value(self, f_tool, &cap);
            }
        }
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

    ScanESP(sw, sh);
    ImVec2 origin(sw * 0.5f, sh);
    if (esp_line_origin == 0) origin = ImVec2(sw * 0.5f, 0.0f);
    else if (esp_line_origin == 1) origin = ImVec2(sw * 0.5f, sh * 0.5f);

    for (size_t i = 0; i < g_esp_targets.size(); i++) {
        EspTarget& e = g_esp_targets[i];
        if (e.skip) continue;   // v3.39: phan than phu da gop vao khung dai dien
        bool offscr = (e.cx + e.w * 0.5f < 0.0f || e.cx - e.w * 0.5f > sw ||
               e.cy + e.h * 0.5f < 0.0f || e.cy - e.h * 0.5f > sh);

ImU32 line_col = e.is_boss ? COL_LINE_BOSS : (e.is_npc ? COL_LINE_NPC : COL_LINE);
bool want_arrow = e.is_boss;

if (offscr) {
    ImVec2 anchor = DrawOffscreenArrow(dl, sw, sh, origin.x, origin.y, e.cx, e.cy, e.color, want_arrow);
    if (esp_settings[0]) dl->AddLine(origin, anchor, line_col, 1.3f);
    continue;
}

float bx = e.cx - e.w * 0.5f; float by = e.cy - e.h * 0.5f;

if (esp_settings[0]) dl->AddLine(origin, ImVec2(e.cx, by), line_col, 1.3f);
        if (esp_settings[1]) EspDrawCornerBox(dl, bx, by, e.w, e.h, e.color);
        if (esp_settings[3]) EspDrawHPBar(dl, bx + e.w + 3.0f, by, e.h, e.hp, e.maxhp);
        float below_y = by + e.h + 4.0f;
        if (esp_settings[5]) EspTextClamped(dl, font, 20.0f, by - 26.0f, e.cx, IM_COL32(240, 245, 255, 255), e.name, sw, sh);
        if (esp_settings[4]) {
            char hbuf[32]; snprintf(hbuf, sizeof(hbuf), "%d/%d", (int)e.hp, (int)e.maxhp);
            EspTextClamped(dl, font, 18.0f, below_y, e.cx, COL_HP_TEXT, hbuf, sw, sh);
            below_y += 21.0f;
        }
        if (esp_settings[6]) {
            char dbuf[32]; snprintf(dbuf, sizeof(dbuf), "%.0fm", e.dist_tiles);
            EspTextClamped(dl, font, 19.0f, below_y, e.cx, COL_DIST, dbuf, sw, sh);
        }
    }

    // v3.45: Aimbot — ve target hien tai (khung do corner + duong ngam tu player)
    if (g_aim_enabled && g_aim_draw && g_aim_scr_valid && !IsInGameMenu()) {
        ImDrawList* adl = ImGui::GetBackgroundDrawList();
        if (adl) {
            ImU32 red = IM_COL32(255, 55, 55, 255);
            float hw = g_aim_scr_w * 0.5f, hh = g_aim_scr_h * 0.5f;
            float x0 = g_aim_scr_x - hw, y0 = g_aim_scr_y - hh;
            float x1 = g_aim_scr_x + hw, y1 = g_aim_scr_y + hh;
            float L = fminf(14.0f, fminf(hw * 0.6f, hh * 0.6f));
            if (L < 4.0f) L = 4.0f;
            adl->AddLine(ImVec2(x0, y0), ImVec2(x0 + L, y0), red, 2.0f);
            adl->AddLine(ImVec2(x0, y0), ImVec2(x0, y0 + L), red, 2.0f);
            adl->AddLine(ImVec2(x1, y0), ImVec2(x1 - L, y0), red, 2.0f);
            adl->AddLine(ImVec2(x1, y0), ImVec2(x1, y0 + L), red, 2.0f);
            adl->AddLine(ImVec2(x0, y1), ImVec2(x0 + L, y1), red, 2.0f);
            adl->AddLine(ImVec2(x0, y1), ImVec2(x0, y1 - L), red, 2.0f);
            adl->AddLine(ImVec2(x1, y1), ImVec2(x1 - L, y1), red, 2.0f);
            adl->AddLine(ImVec2(x1, y1), ImVec2(x1, y1 - L), red, 2.0f);
            adl->AddLine(ImVec2(g_aim_pscr_x, g_aim_pscr_y), ImVec2(g_aim_scr_x, g_aim_scr_y),
                         IM_COL32(255, 55, 55, 170), 1.6f);
            // v3.55: vong ngam cam tro vao DIEM DU DOAN (dich se den) — thay
            // bang do do neu lead = 0 (khong du doan) thi ve tai vi tri that
            float vx2 = g_aim_pred_scr_x, vy2 = g_aim_pred_scr_y;
            if (vx2 == 0.0f && vy2 == 0.0f) { vx2 = g_aim_scr_x; vy2 = g_aim_scr_y; }
            adl->AddLine(ImVec2(g_aim_scr_x, g_aim_scr_y), ImVec2(vx2, vy2),
                         IM_COL32(255, 140, 60, 200), 1.4f);
            adl->AddCircle(ImVec2(vx2, vy2), 7.0f, IM_COL32(255, 140, 60, 230), 24, 1.6f);
            adl->AddCircleFilled(ImVec2(vx2, vy2), 2.2f, IM_COL32(255, 170, 90, 240), 12);
        }
    }

    // v3.39: dem Enemies chi tinh target that (bo phan than da gop, bo NPC lang),
    // chi hien KHI VAO GAME (khong ve tren man hinh chinh/loading nua),
    // bo vien den khung ngoai chu — chi giu bong chu mem cho de doc.
    if (esp_enemy_count && esp_enabled && !IsInGameMenu()) {
        int cnt = 0;
        for (size_t i = 0; i < g_esp_targets.size(); i++)
            if (!g_esp_targets[i].skip && !g_esp_targets[i].is_town) cnt++;
        char count_str[64];
        snprintf(count_str, sizeof(count_str), "Enemies: %d", cnt);
        float ts = 28.0f;
        ImVec2 t_size = font->CalcTextSizeA(ts, 100000.0f, 0.0f, count_str);
        ImVec2 t_pos(sw * 0.5f - t_size.x * 0.5f, 50.0f);
        dl->AddText(font, ts, ImVec2(t_pos.x + 1.5f, t_pos.y + 1.5f), IM_COL32(0, 0, 0, 150), count_str);
        dl->AddText(font, ts, t_pos, COL_ENEMY_COUNT, count_str);
    }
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

// v3.33 UI: font dam cho title/nav/button — uu tien RobotoStatic-Bold / Roboto-Bold (Android),
// roi NotoSans-Bold / Roboto-Black / Roboto-Medium; o may test (Linux) dung Liberation/DejaVu Bold
static bool LoadBoldFont() {
    if (!g_font_bold_data.empty()) return true;
    const char* paths[] = {
        "/system/fonts/RobotoStatic-Bold.ttf",
        "/system/fonts/Roboto-Bold.ttf",
        "/system/fonts/NotoSans-Bold.ttf",
        "/system/fonts/Roboto-Black.ttf",
        "/system/fonts/Roboto-Medium.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
    };
    for (const char* p : paths) {
        FILE* f = fopen(p, "rb");
        if (!f) continue;
        fseek(f, 0, SEEK_END); long size = ftell(f); fseek(f, 0, SEEK_SET);
        if (size <= 1000) { fclose(f); continue; }
        g_font_bold_data.resize(size);
        bool ok = fread(g_font_bold_data.data(), 1, size, f) == (size_t)size;
        fclose(f);
        if (ok) return true;
        g_font_bold_data.clear();
    }
    return false;
}

static void init_imgui() {
    if (imgui_ready) return;
    if (ImGui::GetCurrentContext() == nullptr) {
        IMGUI_CHECKVERSION(); ImGui::CreateContext(); ImGuiIO& io = ImGui::GetIO(); io.IniFilename = nullptr;
        // v3.30: tang drag threshold 6->5 (truoc day default 6) — giam click nham
        // khi scroll: can di chuyen >5px moi tinh la drag (scroll), <5px la tap button
        io.MouseDragThreshold = 5.0f;
        ImFontConfig font_config;
        font_config.OversampleH = 3; font_config.OversampleV = 3;
        font_config.PixelSnapH = true; font_config.RasterizerMultiply = 1.15f; font_config.FontDataOwnedByAtlas = false;
        LoadSystemFont();
        if (!g_font_data.empty()) {
            ImFont* f = io.Fonts->AddFontFromMemoryTTF(g_font_data.data(), g_font_data.size(), 32.0f, &font_config,
                                                       io.Fonts->GetGlyphRangesVietnamese());
            if (!f) io.Fonts->AddFontDefault();
            io.FontGlobalScale = 1.0f;
        } else {
            io.Fonts->AddFontDefault(); io.FontGlobalScale = 1.3f;
        }
        // v3.33 UI: nap font dam (that bai thi toan bo UI tu dung font thuong)
        LoadBoldFont();
        if (!g_font_bold_data.empty())
            g_font_bold = io.Fonts->AddFontFromMemoryTTF(g_font_bold_data.data(), g_font_bold_data.size(), 32.0f, &font_config,
                                                       io.Fonts->GetGlyphRangesVietnamese());
        if (g_font_bold) io.FontDefault = g_font_bold;
        ImGuiStyle& style = ImGui::GetStyle();
        // v3.33: ECSTACY glass theme — bo tron lon hon
        style.WindowRounding = 24.0f; style.ChildRounding = 18.0f; style.FrameRounding = 12.0f;
        style.ScrollbarRounding = 6.0f; style.GrabRounding = 8.0f; style.PopupRounding = 16.0f;
        style.AntiAliasedLines = true; style.AntiAliasedFill = true;
        style.WindowBorderSize = 0.0f; style.FrameBorderSize = 0.0f; style.PopupBorderSize = 1.0f;
        style.WindowPadding = ImVec2(0, 0); style.FramePadding = ImVec2(10, 6); style.ItemSpacing = ImVec2(8, 8);
        style.ScrollbarSize = 10.0f;
        ImVec4* colors = style.Colors;
        colors[ImGuiCol_WindowBg] = ImVec4(0.05f, 0.055f, 0.10f, 0.97f);
        colors[ImGuiCol_ChildBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
        colors[ImGuiCol_PopupBg] = ImVec4(0.055f, 0.06f, 0.105f, 0.97f);
        colors[ImGuiCol_Text] = ImVec4(0.957f, 0.957f, 0.984f, 1.00f);
        colors[ImGuiCol_TextDisabled] = ImVec4(0.957f, 0.957f, 0.984f, 0.50f);
        colors[ImGuiCol_Border] = ImVec4(1.00f, 1.00f, 1.00f, 0.16f);
        colors[ImGuiCol_FrameBg] = ImVec4(1.00f, 1.00f, 1.00f, 0.06f);
        colors[ImGuiCol_FrameBgHovered] = ImVec4(1.00f, 1.00f, 1.00f, 0.10f);
        colors[ImGuiCol_FrameBgActive] = ImVec4(1.00f, 1.00f, 1.00f, 0.14f);
        colors[ImGuiCol_CheckMark] = ImVec4(1.00f, 1.00f, 1.00f, 1.00f);
        colors[ImGuiCol_Header] = ImVec4(1.00f, 1.00f, 1.00f, 0.10f);
        colors[ImGuiCol_HeaderHovered] = ImVec4(1.00f, 1.00f, 1.00f, 0.16f);
        colors[ImGuiCol_HeaderActive] = ImVec4(1.00f, 1.00f, 1.00f, 0.20f);
        colors[ImGuiCol_Separator] = ImVec4(1.00f, 1.00f, 1.00f, 0.07f);
        colors[ImGuiCol_ScrollbarBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);
        colors[ImGuiCol_ScrollbarGrab] = ImVec4(1.00f, 1.00f, 1.00f, 0.22f);
        colors[ImGuiCol_ScrollbarGrabHovered] = ImVec4(1.00f, 1.00f, 1.00f, 0.38f);
        colors[ImGuiCol_ScrollbarGrabActive] = ImVec4(1.00f, 1.00f, 1.00f, 0.50f);
        colors[ImGuiCol_Button] = ImVec4(1.00f, 1.00f, 1.00f, 0.12f);
        colors[ImGuiCol_ButtonHovered] = ImVec4(1.00f, 1.00f, 1.00f, 0.20f);
        colors[ImGuiCol_ButtonActive] = ImVec4(1.00f, 1.00f, 1.00f, 0.28f);
        colors[ImGuiCol_ModalWindowDimBg] = ImVec4(0.00f, 0.00f, 0.00f, 0.55f);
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

// ===== GHI CHU CHO CHUC NANG (bam dau cham than) =====
static const char* FindHelp(const char* label) {
    static const char* const kHelp[][2] = {
        {"Aimbot", "Turns your attacks toward the nearest enemy you can see."},
        {"Auto Attack", "Attacks enemies in the chosen range while you hold a weapon."},
        {"Homing Shots", "Your bullets, arrows and spells curve toward enemies."},
        {"Shoot Through Walls", "Your shots fly through blocks."},
        {"Split Shots", "One shot becomes several in a fan."},
        {"Life Steal", "Heals 5% of the damage you deal."},
        {"Draw Target", "Draws lines and a box on the enemy being aimed at."},
        {"Aim Through Walls", "Lets aim pick enemies hidden behind walls."},
        {"One Hit Kill", "Enemies are left with 1 HP, so any hit kills."},
        {"Freeze Enemies", "Enemies and bosses stand still. Touching them still hurts."},
        {"Unlimited Minions", "Allows up to 100 minions and sentries."},
        {"God Mode", "You take no damage."},
        {"Enemies Ignore Me", "Normal enemies do not chase or hurt you. Bosses are not affected."},
        {"No Knockback / Control", "No knockback, freeze, stone or slow effects."},
        {"Auto Dodge", "Teleports you away from shots and enemies about to hit."},
        {"No Cooldown / Debuff / Ammo", "No potion cooldown, removes debuffs, ammo is not used up."},
        {"Free Fly", "Fly freely with the joystick. Blocks still stop you."},
        {"Fly Aura", "Aura and light trail while flying."},
        {"Infinite Flight", "Wings and rocket boots never run out."},
        {"Infinite Dash (double tap)", "Flick left or right twice to dash."},
        {"Noclip", "Fly through any block."},
        {"Teleport (double-tap map)", "Open the full map and double-tap where you want to go."},
        {"Fast Mine & Build", "Mine and place blocks faster."},
        {"Long Reach", "Longer mining and building range."},
        {"Area Mining", "Mining one tile breaks an area. A hammer also clears walls."},
        {"Vein & Tree Mining", "One ore tile breaks the whole vein. One chop fells the tree."},
        {"Free Craft", "Craft anything with no station and no materials used."},
        {"Auto Fishing", "Cast once, then it reels in and recasts for you."},
        {"Light Aura", "A glow around you, like holding a torch."},
        {"Reveal Map", "Reveals the whole map. This is saved to your map file."},
        {"Infinite Consumables", "Blocks, bombs and potions are not used up."},
        {"Vanity Slots Give Stats", "Accessories in vanity slots also give their stats."},
        {"Mobs", "Shows how many enemies are around."},
        {"Fewer Enemies", "Calming effect: fewer enemies spawn."},
        {"More Enemies", "Battle effect: more enemies spawn."},
        {"Fast Sleep", "Speeds up time, only while sleeping in a bed."},
        {"Stop Corruption spread", "Stops Corruption spreading. Does not remove what already spread."},
        {"Stop Crimson spread", "Stops Crimson spreading. Does not remove what already spread."},
        {"Stop Hallow spread", "Stops Hallow spreading. Does not remove what already spread."},
        {"Fast Growth", "Plants grow faster. Biomes not blocked also spread faster."},
        {"HELD ITEM", "Best Reforge gives the best prefix. Stack sets the amount to 9999. Damage, knockback and crit are temporary and reset when you rejoin."},
        {"INVENTORY", "Sells your bag. Keeps hotbar, favorited items and coins. Tap twice. Cannot be undone."},
        {"ACCESSORY", "Applies a prefix to the accessory you are holding."},
        {"EVENTS", "Starts events instantly. Lunar Pillars cannot be stopped."},
    };
    for (const auto& e : kHelp)
        if (!strcmp(e[0], label)) return e[1];
    return nullptr;
}
static void HelpIcon(ImDrawList* dl, ImVec2 c) {   // vong tron + dau hoi, trang trong nhu menu
    ImU32 col = IM_COL32(255, 255, 255, 190);
    dl->AddCircle(c, 10.5f, col, 28, 1.8f);
    dl->PathArcTo(ImVec2(c.x, c.y - 2.4f), 3.4f, 3.14159f, 6.9f, 14);       // phan cong phia tren
    dl->PathBezierCubicCurveTo(ImVec2(c.x + 1.2f, c.y + 1.2f), ImVec2(c.x, c.y + 1.2f), ImVec2(c.x, c.y + 3.0f), 8);
    dl->PathStroke(col, 0, 1.8f);
    dl->AddCircleFilled(ImVec2(c.x, c.y + 6.0f), 1.3f, col, 8);
}
// hop ghi chu giua menu; cham bat ky dau de dong
static void DrawHelpBox() {
    if (!g_help_text) return;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    ImFont* font = g_font_bold ? g_font_bold : ImGui::GetFont();
    float w = fminf(430.0f, g_menu_rect[2] - g_menu_rect[0] - 30.0f), fs = 20.0f;
    ImVec2 body = font->CalcTextSizeA(fs, 100000.0f, w - 32.0f, g_help_text);
    float h = body.y + 66.0f;
    ImVec2 a((g_menu_rect[0] + g_menu_rect[2] - w) * 0.5f, (g_menu_rect[1] + g_menu_rect[3] - h) * 0.5f), b(a.x + w, a.y + h);
    dl->AddRectFilled(a, b, IM_COL32(16, 20, 34, 248), 14.0f);
    dl->AddRect(a, b, IM_COL32(255, 255, 255, 150), 14.0f, 0, 1.4f);
    HelpIcon(dl, ImVec2(a.x + 27.0f, a.y + 27.0f));
    dl->AddText(font, fs, ImVec2(a.x + 46.0f, a.y + 17.0f), IM_COL32(255, 255, 255, 255), g_help_title);
    dl->AddText(font, fs, ImVec2(a.x + 16.0f, a.y + 50.0f), IM_COL32(255, 255, 255, 255), g_help_text, nullptr, w - 32.0f);
}

static bool CustomCheckbox(const char* label, bool* v) {
    // v3.31 UI: ECSTACY row — label ben trai, toggle pill ben phai (nguyen logic bool giu nhu cu)
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    if (window->SkipItems) return false;
    ImGuiContext& g = *GImGui; const ImGuiStyle& style = g.Style;
    const ImGuiID id = window->GetID(label);
    const float frame_h = ImGui::GetFrameHeight();
    const float avail = ImGui::GetContentRegionAvail().x;
    const ImVec2 pos = window->DC.CursorPos;
    const ImRect total_bb(pos, ImVec2(pos.x + avail, pos.y + frame_h));
    ImGui::ItemSize(total_bb, style.FramePadding.y);
    if (!ImGui::ItemAdd(total_bb, id)) return false;
    JumpMark(label, total_bb.Min, total_bb.Max);
    bool hovered, held;
    bool pressed = ImGui::ButtonBehavior(total_bb, id, &hovered, &held);
    if (pressed && UiTapBlocked()) pressed = false;
    // dau cham than nam ngay sau ten chuc nang
    const char* help = label ? FindHelp(label) : nullptr;
    ImVec2 help_c(total_bb.Min.x + ImGui::CalcTextSize(label, nullptr, true).x + 26.0f, total_bb.Min.y + frame_h * 0.5f);
    if (pressed && help) {
        ImVec2 mp = ImGui::GetIO().MousePos;
        if (fabsf(mp.x - help_c.x) < 22.0f && fabsf(mp.y - help_c.y) < 22.0f) {
            g_help_title = label;
            g_help_text = help;
            pressed = false;
        }
    }
    if (pressed) { *v = !(*v); ImGui::MarkItemEdited(id); }
    ImDrawList* dl = window->DrawList;
    if (help) HelpIcon(dl, help_c);
    ImFont* font = ImGui::GetFont();
    if (hovered) dl->AddRectFilled(total_bb.Min, total_bb.Max, IM_COL32(255, 255, 255, 12), 12.0f);
    if (label && label[0] && label[0] != '#') {
        float fs = ImGui::GetFontSize();
        float ty = total_bb.Min.y + (frame_h - ImGui::CalcTextSize(label).y) * 0.5f - fs * 0.08f;
        // v3.37: chu o chuc nang = font DAM + bong mem de ro tren nen sang
        ImFont* bfont = g_font_bold ? g_font_bold : font;
        AddTextShadowed(dl, bfont, fs, ImVec2(total_bb.Min.x + 2.0f, ty), UI_TEXT, label);
    }
    // toggle track (pill) — v3.32: cach mep phai 16px, khong dam vao goc
    const float tw = 50.0f, th = 26.0f, pad = 3.5f;
    ImVec2 tp(total_bb.Max.x - tw - 16.0f, total_bb.Min.y + (frame_h - th) * 0.5f);
    ImVec2 tb(tp.x + tw, tp.y + th);
    ImGuiStorage* st = ImGui::GetStateStorage();
    float t = st->GetFloat(id, *v ? 1.0f : 0.0f);
    float target = *v ? 1.0f : 0.0f;
    t += (target - t) * ImMin(1.0f, ImGui::GetIO().DeltaTime * 14.0f);
    if (ImFabs(t - target) < 0.01f) t = target;
    st->SetFloat(id, t);
    ImU32 off_fill = IM_COL32(255, 255, 255, 22);
    ImU32 on_fill  = UI_TRACK_ON; // v3.33: ON = trang-xanh sang (chu xam nhat lam theo demo)
    ImU32 track = LerpCol(off_fill, on_fill, t);
    dl->AddRectFilled(tp, tb, track, th * 0.5f);
    // v3.32: hap kinh phia tren khi ON (giong switch cua demo)
    if (t > 0.5f)
        dl->AddRectFilled(ImVec2(tp.x, tp.y), ImVec2(tb.x, tp.y + th * 0.45f),
                          IM_COL32(255, 255, 255, (int)(30.0f * t)), th * 0.5f, ImDrawFlags_RoundCornersTop);
    if (t < 0.95f) {
        ImU32 bd = LerpCol(IM_COL32(255, 255, 255, 55), IM_COL32(255, 255, 255, 0), t);
        dl->AddRect(tp, tb, bd, th * 0.5f, 0, 1.2f);
    }
    float kd = th - pad * 2.0f;
    float kx = tp.x + pad + t * (tw - pad * 2.0f - kd);
    ImVec2 kc(kx + kd * 0.5f, tp.y + th * 0.5f);
    dl->AddCircleFilled(kc, kd * 0.5f, IM_COL32(0, 0, 0, 70), 20);
    dl->AddCircleFilled(ImVec2(kc.x, kc.y - 1.0f), kd * 0.5f, IM_COL32(255, 255, 255, 245), 20);
    return pressed;
}

// v3.34 UI: DA BO HOAN TOAN orb mau (vong hao quang xanh-do-trang) theo yeu cau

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
    if (pressed && UiTapBlocked()) pressed = false;
    if (pressed) { ImGui::OpenPopup(label); }
    // v3.31 UI: glass select — nen sang min, chevron phai
    ImU32 bg_col = hovered ? IM_COL32(255, 255, 255, 28) : IM_COL32(255, 255, 255, 18);
    ImU32 bd_col = hovered ? IM_COL32(255, 255, 255, 80) : IM_COL32(255, 255, 255, 48);
    ImDrawList* dl = window->DrawList;
    dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), bg_col, 12.0f);
    dl->AddRect(pos, ImVec2(pos.x + size.x, pos.y + size.y), bd_col, 12.0f, 0, 1.1f);
    ImVec2 txtSize = ImGui::CalcTextSize(items[*current_item]);
    float textX = pos.x + (size.x - 30 - txtSize.x) * 0.5f;
    ImGui::RenderText(ImVec2(textX, pos.y + style.FramePadding.y), items[*current_item]);
    float arrow_x = pos.x + size.x - 15; float arrow_y = pos.y + size.y * 0.5f;
    dl->AddLine(ImVec2(arrow_x - 6, arrow_y - 3), ImVec2(arrow_x, arrow_y + 3), UI_ACCENT, 2.0f);
    dl->AddLine(ImVec2(arrow_x, arrow_y + 3), ImVec2(arrow_x + 6, arrow_y - 3), UI_ACCENT, 2.0f);
    bool value_changed = false;
    if (ImGui::BeginPopup(label)) {
        ImGui::SetWindowPos(ImVec2(pos.x, pos.y + size.y + 2.0f)); ImGui::SetWindowSize(ImVec2(width, 0));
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
        // v3.44: chi hien dung anh Jerry nguyen ven — bo vong tron trang bao quanh + khong crop anh thanh tron/vuong
        ImVec2 icon_p1(wp.x, wp.y); ImVec2 icon_p2(wp.x + base_size, wp.y + base_size);
        dl->AddImage((ImTextureID)(intptr_t)g_icon_texture, icon_p1, icon_p2, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE);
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

// v3.35: trang thai keo thanh tieu de (file-scope de test build gian static van on dinh)
static ImVec2 g_title_drag_offset(0, 0);

// ===== TAB ITEM =====
static bool ItemButton(const char* label) {
    ImGui::PushID(label);
    bool hit = SummonButton(label, ImVec2(ImGui::GetContentRegionAvail().x, 52), 21.0f, UI_SUMMON_BTN) && !UiTapBlocked();
    ImGui::PopID();
    return hit;
}

static bool GiveStack(int32_t id, int32_t count) {
    if (!GiveItemToInventory(id)) return false;
    void* player = GetLocalPlayer();
    void* arr = nullptr; void* data = nullptr; int len = 0;
    static void* f_type = nullptr;
    if (!f_type) f_type = Field(g_item_class, "type");
    if (count <= 1 || !player || !f_type || !g_item_stack_field) return true;
    il2::f_field_get_value(player, g_player_inventory_field, &arr);
    if (!arr || !ReadArrayHeader(arr, g_item_arr_class, &data, &len)) return true;
    for (int i = 0; i < 50 && i < len; i++) {
        void* item = ((void**)data)[i];
        int32_t type = 0, stack = 0;
        if (!item || !ReadI32(item, f_type, &type) || type != id) continue;
        if (!ReadI32(item, g_item_stack_field, &stack) || stack != 1) continue;
        il2::f_field_set_value(item, g_item_stack_field, &count);
        break;
    }
    return true;
}

// cong thang vao 4 o tien (slot 50..53)
static void AddPlatinum(int32_t amount) {
    void* player = GetLocalPlayer();
    void* arr = nullptr; void* data = nullptr; int len = 0;
    static void* f_type = nullptr;
    if (!f_type && g_item_class) f_type = Field(g_item_class, "type");
    if (!player || !f_type || !g_item_stack_field || !g_player_inventory_field) return;
    il2::f_field_get_value(player, g_player_inventory_field, &arr);
    if (!arr || !ReadArrayHeader(arr, g_item_arr_class, &data, &len) || len < 54) return;
    void* empty = nullptr;
    for (int i = 50; i < 54; i++) {
        void* item = ((void**)data)[i];
        int32_t type = 0, stack = 0;
        if (!item) continue;
        ReadI32(item, f_type, &type); ReadI32(item, g_item_stack_field, &stack);
        if (type == 74 && stack > 0) {                 // da co Platinum: cong them
            int32_t sum = stack + amount > 9999 ? 9999 : stack + amount;
            il2::f_field_set_value(item, g_item_stack_field, &sum);
            return;
        }
        if ((type == 0 || stack <= 0) && !empty) empty = item;
    }
    if (!empty) { GiveStack(74, amount); return; }     // o tien day: de vao tui
    int32_t id = 74;
    void* exc = nullptr;
    if (g_m_item_netdefaults) {
        void* args[1] = { &id };
        il2::f_runtime_invoke(g_m_item_netdefaults, empty, args, &exc);
    } else if (g_m_item_setdefs2) {
        void* none = nullptr;
        void* args[2] = { &id, &none };
        il2::f_runtime_invoke(g_m_item_setdefs2, empty, args, &exc);
    }
    if (!exc) il2::f_field_set_value(empty, g_item_stack_field, &amount);
}

static bool HasText(const char* name, const char* q, bool prefixOnly) {
    size_t n = strlen(q);
    for (const char* p = name; *p; p++) {
        size_t k = 0;
        while (k < n && p[k] && toupper((unsigned char)p[k]) == toupper((unsigned char)q[k])) k++;
        if (k == n) return true;
        if (prefixOnly) break;
    }
    return false;
}

// nut o luoi: col = vi tri trong hang, cols = so nut moi hang
static bool GridButton(const char* label, int col, int cols) {
    if (col) ImGui::SameLine(0.0f, 8.0f);
    float w = (ImGui::GetContentRegionAvail().x - 8.0f * (cols - 1 - col)) / (float)(cols - col);
    ImGui::PushID(label);
    bool hit = SummonButton(label, ImVec2(w, 48.0f), 19.0f, UI_SUMMON_BTN) && !UiTapBlocked();
    ImGui::PopID();
    return hit;
}

// ===== danh sach vuot duoc (dung cho o tim kiem) =====
static int g_list_frame = -10;
static float g_list_rect[4] = {0, 0, 0, 0};
// tra ve chi so (trong g_wname) vua duoc cham, -1 neu chua
static int DragList(const char* id, const std::vector<int>& rows, ImVec2 size) {
    struct State { float press_y, vel, target; bool press, drag; };
    static State st_item = {}, st_plat = {};
    State& s = id[2] == 'i' ? st_item : st_plat;
    ImGuiIO& io = ImGui::GetIO();
    int picked = -1;
    ImGui::BeginChild(id, size, true, ImGuiWindowFlags_NoScrollbar);
    ImVec2 a = ImGui::GetWindowPos(), ws = ImGui::GetWindowSize();
    g_list_frame = ImGui::GetFrameCount();
    g_list_rect[0] = a.x; g_list_rect[1] = a.y; g_list_rect[2] = a.x + ws.x; g_list_rect[3] = a.y + ws.y;
    bool inside = io.MousePos.x >= a.x && io.MousePos.x < a.x + ws.x && io.MousePos.y >= a.y && io.MousePos.y < a.y + ws.y;
    const float max_y = ImGui::GetScrollMaxY();
    if (ImGui::IsMouseClicked(0)) {
        s.press = inside; s.drag = false; s.press_y = io.MousePos.y; s.vel = 0.0f; s.target = ImGui::GetScrollY();
    }
    if (ImGui::IsMouseDown(0) && s.press) {
        if (!s.drag && ImFabs(io.MousePos.y - s.press_y) > 8.0f) s.drag = true;
        if (s.drag) {
            s.target = ImClamp(s.target - io.MouseDelta.y, 0.0f, max_y);
            s.vel = io.MouseDelta.y * 0.5f + s.vel * 0.5f;
            ImGui::SetScrollY(s.target);
        }
    } else if (ImFabs(s.vel) > 0.4f) {                       // truot theo quan tinh
        s.target = ImClamp(s.target - s.vel, 0.0f, max_y);
        s.vel *= expf(-io.DeltaTime * 4.0f);
        ImGui::SetScrollY(s.target);
    }
    ImGuiListClipper clip;
    clip.Begin((int)rows.size(), 34.0f + ImGui::GetStyle().ItemSpacing.y);
    while (clip.Step())
        for (int r = clip.DisplayStart; r < clip.DisplayEnd; r++) {
            ImGui::PushID(g_wid[rows[r]]);
            ImVec2 row = ImGui::GetCursorScreenPos();
            if (ImGui::Selectable("##row", false, 0, ImVec2(0.0f, 34.0f)) && !s.drag) picked = rows[r];
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddText(ImVec2(row.x + 46.0f, row.y + (34.0f - ImGui::GetFontSize()) * 0.5f), UI_TEXT, g_wname[rows[r]]);
            // chi ve anh khi dong nam gon trong khung
            if (row.y >= a.y - 2.0f && row.y + 34.0f <= a.y + ws.y + 2.0f && g_icon_next_n < 32)
                g_icon_next[g_icon_next_n++] = { g_wid[rows[r]], row.x + 20.0f, row.y + 17.0f, 32.0f };
            ImGui::PopID();
        }
    if (rows.empty()) ImGui::TextDisabled("No item found");
    ImGui::EndChild();
    return picked;
}
// loc theo chu go: ten bat dau bang chu do dung truoc
static void FilterNames(const char* q, bool platforms, std::vector<int>& out) {
    out.clear();
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < g_wcount; i++) {
            if (platforms && !g_wplat[i]) continue;
            bool starts = !q[0] || HasText(g_wname[i], q, true);
            if (pass == 0 ? starts : (!starts && HasText(g_wname[i], q, false))) out.push_back(i);
        }
}

// anh vat pham nam duoi lop kinh nen bi toi: nhan sang lai dung o anh (ket qua = nen * (1 + mau))
static void IconBlendBright(const ImDrawList*, const ImDrawCmd*) { glBlendFunc(GL_DST_COLOR, GL_ONE); }
static void BrightenIcons() {
    if (!g_icon_next_n) return;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    dl->AddCallback(IconBlendBright, nullptr);
    for (int i = 0; i < g_icon_next_n; i++) {
        const IconSlot& s = g_icon_next[i];
        const float h = s.size * 0.5f + 1.0f;
        dl->AddRectFilled(ImVec2(s.x - h, s.y - h), ImVec2(s.x + h, s.y + h), IM_COL32(170, 170, 170, 255), 8.0f);
    }
    dl->AddCallback(ImDrawCallback_ResetRenderState, nullptr);
}

struct Feature { const char* label; const char* anchor; int tab; const char* where; };
static void BuildFeatureList(std::vector<Feature>& v) {
    auto many = [&](int tab, const char* where, std::initializer_list<const char*> names) {
        for (const char* n : names) v.push_back({n, n, tab, where});
    };
    many(0, "ESP", {"ESP Enabled", "Line", "Box", "Mobs", "HP Bar", "HP Text", "Names", "Distance", "Enemies", "Boss ESP"});
    for (int i = 0; i < npc_count; i++) v.push_back({npc_names[i], npc_names[i], 0, "ESP > NPC"});
    for (int i = 0; i < item_count; i++) v.push_back({item_names[i], item_names[i], 0, "ESP > Items"});
    many(1, "Player > Combat", {"Aimbot", "Auto Attack", "Homing Shots", "Shoot Through Walls", "Split Shots", "Fast Attack",
         "Life Steal", "Draw Target", "Aim Through Walls", "One Hit Kill", "100% Critical", "Freeze Enemies", "Unlimited Minions"});
    many(1, "Player > Survival", {"God Mode", "Enemies Ignore Me", "No Knockback / Control", "Auto Dodge", "Fast Heal",
         "Infinite Mana", "Max Defense", "No Cooldown / Debuff / Ammo"});
    many(1, "Player > Movement", {"Infinite Flight", "Free Fly", "No Fall Damage", "Infinite Jump", "Infinite Dash (double tap)",
         "Super Speed", "Noclip", "Teleport (double-tap map)"});
    many(1, "Player > Mine & Build", {"Fast Mine & Build", "Long Reach", "Area Mining", "Vein & Tree Mining", "Free Craft"});
    many(1, "Player > Utility", {"Auto Fishing", "Light Aura", "Reveal Map", "Max Luck"});
    many(1, "Player > Buff", {"Full Buff", "Invisibility", "Gravity Flip", "Fewer Enemies", "More Enemies"});
    v.push_back({"Give item", "GIVE ITEM", 3, "Item"});
    v.push_back({"+100 Platinum", "+100 Platinum", 3, "Item"});
    v.push_back({"Favorites", "FAVORITES", 3, "Item"});
    v.push_back({"Sell bag", "INVENTORY", 3, "Item > Inventory"});
    many(3, "Item > Held item", {"Infinite Consumables", "Best Reforge", "Stack x9999", "Damage x2", "Knock +3", "Crit +25"});
    many(3, "Item > Accessory", {"Vanity Slots Give Stats", "Menacing", "Warding", "Lucky"});
    v.push_back({"Fast Sleep", "Fast Sleep", 12, "World > Time"});
    many(12, "World > Weather", {"Rain", "Stop rain", "Sandstorm", "Stop sand", "Calm wind", "Windy"});
    many(12, "World > Events", {"Blood Moon", "Eclipse", "Pumpkin Moon", "Frost Moon", "Goblins", "Frost Legion", "Pirates",
         "Martians", "Slime Rain", "Meteor", "Lunar Pillars", "Party", "Lantern Night", "Stop all events"});
    many(12, "World > Biome & Spawn", {"Stop Corruption spread", "Stop Crimson spread", "Stop Hallow spread",
         "No Enemy Spawn", "Fast Growth"});
    v.push_back({"NPC House", "Preview: NPC House", 13, "Build"});
    v.push_back({"Arena (platform)", "Preview: Arena", 13, "Build"});
    for (int i = 0; i < kSummonTownCount; i++) v.push_back({kSummonTown[i].name, kSummonTown[i].name, 4, "Spawn NPC"});
    for (int i = 0; i < kSummonBoundCount; i++) v.push_back({kSummonBound[i].name, kSummonBound[i].name, 5, "Spawn Bound"});
    for (int i = 0; i < kSummonBossCount; i++) v.push_back({kSummonBoss[i].name, kSummonBoss[i].name, 6, "Spawn Boss"});
    for (int i = 0; i < kSummonEnemyCount; i++) v.push_back({kSummonEnemy[i].name, kSummonEnemy[i].name, 7, "Spawn Enemies"});
}

// bang ket qua noi len tren menu; box = o tim kiem tren thanh tieu de
static void DrawFindResults(ImVec2 box_min, ImVec2 box_max) {
    if (!g_find_open) return;
    static std::vector<Feature> all;
    if (all.empty()) BuildFeatureList(all);
    static std::vector<int> rows;
    rows.clear();
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < (int)all.size(); i++) {
            bool starts = !g_squery[0] || HasText(all[i].label, g_squery, true);
            if (pass == 0 ? starts : (!starts && HasText(all[i].label, g_squery, false))) rows.push_back(i);
        }

    ImGuiIO& io = ImGui::GetIO();
    const float w = 380.0f, row_h = 50.0f;
    float h = fminf(5.5f, fmaxf(1.0f, (float)rows.size())) * row_h + 16.0f;
    ImVec2 at(fminf(box_min.x, io.DisplaySize.x - w - 6.0f), box_max.y + 8.0f);
    ImGui::SetNextWindowPos(at);
    ImGui::SetNextWindowSize(ImVec2(w, h));
    ImGui::SetNextWindowFocus();
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(16, 20, 34, 244));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 8.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
    ImGui::Begin("##find", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings |
                                    ImGuiWindowFlags_NoScrollWithMouse);
    g_list_frame = ImGui::GetFrameCount();          // de noi dung ben duoi khong cuon theo
    g_list_rect[0] = at.x; g_list_rect[1] = at.y; g_list_rect[2] = at.x + w; g_list_rect[3] = at.y + h;
    bool inside = io.MousePos.x >= at.x && io.MousePos.x < at.x + w && io.MousePos.y >= at.y && io.MousePos.y < at.y + h;

    static float press_y = 0.0f, last_y = 0.0f, vel = 0.0f, target = 0.0f;
    static bool press = false, drag = false;
    const float max_y = ImGui::GetScrollMaxY();
    if (ImGui::IsMouseClicked(0)) {
        press = inside; drag = false; press_y = last_y = io.MousePos.y; vel = 0.0f; target = ImGui::GetScrollY();
    }
    if (ImGui::IsMouseDown(0) && press) {
        if (!drag && ImFabs(io.MousePos.y - press_y) > 8.0f) drag = true;
        if (drag) {
            float dy = io.MousePos.y - last_y;
            target = ImClamp(target - dy, 0.0f, max_y);
            vel = dy * 0.5f + vel * 0.5f;
            ImGui::SetScrollY(target);
        }
        last_y = io.MousePos.y;
    } else if (ImFabs(vel) > 0.4f) {
        target = ImClamp(target - vel, 0.0f, max_y);
        vel *= expf(-io.DeltaTime * 4.0f);
        ImGui::SetScrollY(target);
    }

    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImFont* bf = g_font_bold ? g_font_bold : ImGui::GetFont();
    const Feature* picked = nullptr;
    for (int r : rows) {
        const Feature& f = all[r];
        ImVec2 p = ImGui::GetCursorScreenPos();
        ImGui::PushID(r);
        if (ImGui::InvisibleButton("##hit", ImVec2(w - 16.0f, row_h)) && !drag) picked = &f;
        ImGui::PopID();
        if (ImGui::IsItemActive() && !drag) dl->AddRectFilled(p, ImVec2(p.x + w - 16.0f, p.y + row_h), IM_COL32(255, 255, 255, 40), 12.0f);
        dl->AddText(bf, 20.0f, ImVec2(p.x + 10.0f, p.y + 5.0f), UI_TEXT, f.label);
        dl->AddText(bf, 15.0f, ImVec2(p.x + 10.0f, p.y + 29.0f), IM_COL32(150, 205, 255, 255), f.where);
    }
    if (rows.empty()) ImGui::TextDisabled("Nothing found");
    bool tapped_out = ImGui::IsMouseClicked(0) && !inside &&
                      !(io.MousePos.x >= box_min.x && io.MousePos.x <= box_max.x && io.MousePos.y >= box_min.y && io.MousePos.y <= box_max.y);
    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor();

    if (picked) {
        current_tab = picked->tab;
        g_jump = picked->anchor;
        g_scroll_vel = 0.0f; g_scroll_momentum = false;
    }
    if (picked || tapped_out) { g_find_open = false; g_kb_close = true; }
}

static void DrawItemTab() {
    if (g_wcount == 0) g_want_names = true;
    BeginPanel("GIVE ITEM", IM_COL32(255, 200, 80, 255));
    // o nhap: cham vao de mo ban phim dien thoai
    char box[80];
    snprintf(box, sizeof(box), "%s##box", g_query[0] ? g_query : "Tap to type...");
    if (ImGui::Button(box, ImVec2(ImGui::GetContentRegionAvail().x, 48.0f)) && !UiTapBlocked()) { g_kb_find = false; g_kb_plat = false; g_kb_open = true; }

    if (g_wcount == 0) ImGui::TextDisabled("Loading list... (enter a world)");
    else if (g_query[0] && !g_query_id) {
        static std::vector<int> rows;
        FilterNames(g_query, false, rows);
        int got = DragList("##ilist", rows, ImVec2(ImGui::GetContentRegionAvail().x - 12.0f, 210.0f));
        if (got >= 0) {
            snprintf(g_query, sizeof(g_query), "%s", g_wname[got]);
            g_query_id = g_wid[got];
            g_kb_close = true;
        }
    }
    static const int amounts[] = {1, 30, 999, 9999};
    for (int i = 0; i < 4; i++) {
        char lab[16];
        snprintf(lab, sizeof(lab), g_give_stack == amounts[i] ? "[x%d]" : "x%d", amounts[i]);
        if (GridButton(lab, i, 4)) g_give_stack = amounts[i];
    }
    if (GridButton("Give", 0, 2) && g_query_id) GiveStack(g_query_id, g_give_stack);
    if (GridButton("+100 Platinum", 1, 2)) AddPlatinum(100);
    if (g_query_id) {
        int at = -1, free_at = -1;
        for (int k = 0; k < 12; k++) {
            if (g_fav[k] == g_query_id) at = k;
            if (!g_fav[k] && free_at < 0) free_at = k;
        }
        if (GridButton(at >= 0 ? "Remove favorite" : "Add favorite", 0, 1)) {
            if (at >= 0) g_fav[at] = 0;
            else if (free_at >= 0) g_fav[free_at] = g_query_id;
        }
    }
    EndPanel();

    BeginPanel("FAVORITES", IM_COL32(255, 220, 90, 255));
    int col = 0;
    for (int k = 0; k < 12; k++) {
        if (!g_fav[k]) continue;
        const char* name = nullptr;
        for (int i = 0; i < g_wcount; i++)
            if (g_wid[i] == g_fav[k]) { name = g_wname[i]; break; }
        if (!name) continue;
        ImGui::PushID(k);
        char lab[64];
        snprintf(lab, sizeof(lab), g_fav_delete ? "X  %s" : "%s", name);
        if (GridButton(lab, col, 2)) {
            if (g_fav_delete) g_fav[k] = 0;
            else GiveStack(g_fav[k], g_give_stack);
        }
        ImGui::PopID();
        col ^= 1;
    }
    bool any = false;
    for (int k = 0; k < 12; k++) any |= g_fav[k] != 0;
    if (!any) { ImGui::TextDisabled("Search an item, then Add favorite"); g_fav_delete = false; }
    else if (GridButton(g_fav_delete ? "Done deleting" : "Delete...", 0, 1)) g_fav_delete = !g_fav_delete;
    EndPanel();

    BeginPanel("INVENTORY", IM_COL32(255, 120, 110, 255));
    static double confirm_until = 0.0;       // bam 2 lan moi ban, tranh mat do
    bool asking = ImGui::GetTime() < confirm_until;
    if (GridButton(asking ? "Tap again to SELL" : "Sell bag (keeps hotbar)", 0, 1)) {
        if (asking) { g_sell_req = true; confirm_until = 0.0; }
        else confirm_until = ImGui::GetTime() + 3.0;
    }
    EndPanel();

    BeginPanel("HELD ITEM", IM_COL32(130, 160, 255, 255));
    CustomCheckbox("Infinite Consumables", &g_keep_enabled);
    if (GridButton("Best Reforge", 0, 2)) g_item_action = 6;
    if (GridButton("Stack x9999", 1, 2)) g_item_action = 1;
    if (GridButton("Damage x2", 0, 3)) g_item_action = 3;
    if (GridButton("Knock +3", 1, 3)) g_item_action = 4;
    if (GridButton("Crit +25", 2, 3)) g_item_action = 5;
    EndPanel();

    BeginPanel("ACCESSORY", IM_COL32(120, 230, 170, 255));
    CustomCheckbox("Vanity Slots Give Stats", &g_vanity_enabled);
    if (GridButton("Menacing", 0, 3)) { g_item_arg = 72; g_item_action = 2; }
    if (GridButton("Warding", 1, 3))  { g_item_arg = 65; g_item_action = 2; }
    if (GridButton("Lucky", 2, 3))    { g_item_arg = 68; g_item_action = 2; }
    EndPanel();
}

// ===== BUILD: xem truoc mau xanh + bang dieu khien rieng =====
static void DrawBuildUI() {
    const float last_panel[4] = {g_build_panel[0], g_build_panel[1], g_build_panel[2], g_build_panel[3]};
    g_build_box[2] = 0.0f;
    g_build_panel[2] = 0.0f;
    if (!g_build_preview && !g_build_can_undo && g_build_left <= 0) return;
    ImGuiIO& io = ImGui::GetIO();
    if (g_build_preview) {
        V2 cam = GetCam(), z = GetZoom();
        float zx = z.x > 0.01f ? z.x : 1.0f, zy = z.y > 0.01f ? z.y : 1.0f;
        static bool drag = false;                       // keo ngoi nha
        static float ax = 0.0f, ay = 0.0f;
        static int sx = 0, sy = 0;
        float x0 = (g_build_x * 16.0f - cam.x) * zx, y0 = (g_build_y * 16.0f - cam.y) * zy;
        float cw = 16.0f * zx, ch = 16.0f * zy;
        ImVec2 mp = io.MousePos;
        const bool arena = g_build_mode == 1;
        const int bw = arena ? g_arena_len : HOUSE_W, bh = arena ? ArenaH(ArenaGap()) : HOUSE_H;
        bool on_panel = last_panel[2] > 0.0f && mp.x >= last_panel[0] && mp.x <= last_panel[2] &&
                        mp.y >= last_panel[1] && mp.y <= last_panel[3];
        if (ImGui::IsMouseClicked(0) && !io.WantCaptureMouse && !on_panel && mp.x >= x0 && mp.y >= y0 &&
            mp.x <= x0 + cw * bw && mp.y <= y0 + ch * bh) {
            drag = true; ax = mp.x; ay = mp.y; sx = g_build_x; sy = g_build_y;
        }
        if (!ImGui::IsMouseDown(0)) drag = false;
        if (drag) {
            g_build_x = sx + (int)floorf((mp.x - ax) / cw + 0.5f);
            g_build_y = sy + (int)floorf((mp.y - ay) / ch + 0.5f);
            x0 = (g_build_x * 16.0f - cam.x) * zx; y0 = (g_build_y * 16.0f - cam.y) * zy;
        }
        g_build_box[0] = x0; g_build_box[1] = y0; g_build_box[2] = x0 + cw * bw; g_build_box[3] = y0 + ch * bh;
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        if (arena)
            for (int r = 0; r < g_arena_floors; r++) {
                ImVec2 a(x0, y0 + r * ArenaGap() * ch), b(x0 + bw * cw, a.y + ch * 0.45f);
                dl->AddRectFilled(a, b, IM_COL32(70, 170, 255, 190));
                dl->AddRect(a, b, IM_COL32(190, 230, 255, 220), 0.0f, 0, 1.5f);
            }
        for (int j = 0; !arena && j < HOUSE_H; j++)
            for (int i = 0; i < HOUSE_W; i++) {
                char c = kHouseTiles[j][i], wc = kHouseWalls[j][i];
                ImVec2 a(x0 + i * cw, y0 + j * ch), b(a.x + cw, a.y + ch);
                if (g_house_blocked[j][i]) { dl->AddRectFilled(a, b, IM_COL32(255, 60, 60, 170)); continue; }
                if (wc != '.') dl->AddRectFilled(a, b, wc == 'N' ? IM_COL32(150, 230, 255, 100) : IM_COL32(60, 140, 255, 65));
                if (c == '.') continue;
                if (c == 'F') b.y = a.y + ch * 0.35f;
                if (c == 'H') a.y += ch * 0.5f;
                dl->AddRectFilled(a, b, IM_COL32(70, 170, 255, 175));
                dl->AddRect(a, b, IM_COL32(190, 230, 255, 140));
            }
        for (const HouseItem& it : kHouseItems) {
            if (arena) break;
            ImVec2 a(x0 + it.x * cw, y0 + it.y * ch), b(a.x + it.w * cw, a.y + it.h * ch);
            dl->AddRectFilled(a, b, IM_COL32(255, 205, 70, 65), 3.0f);
            dl->AddRect(a, b, IM_COL32(255, 215, 90, 220), 3.0f, 0, 1.5f);
        }
    }

    // bang rieng: kinh mo giong menu chinh, thap va rong
    static ImVec2 where(-1.0f, -1.0f), grab(0.0f, 0.0f), last_size(420.0f, 300.0f);
    static bool moving = false, picking = false;
    if (!menu_open) UiTrackTap();                            // menu dong thi van phai theo doi cham / keo
    if (where.x < 0.0f) where = ImVec2(io.DisplaySize.x - 440.0f, io.DisplaySize.y * 0.24f);
    if (ImGui::IsMouseClicked(0) && io.MousePos.x >= where.x && io.MousePos.x <= where.x + last_size.x &&
        io.MousePos.y >= where.y && io.MousePos.y <= where.y + 46.0f) {
        moving = true;
        grab = ImVec2(io.MousePos.x - where.x, io.MousePos.y - where.y);
    }
    if (!ImGui::IsMouseDown(0)) moving = false;
    if (moving) {
        where.x = fminf(io.DisplaySize.x - last_size.x, fmaxf(0.0f, io.MousePos.x - grab.x));
        where.y = fminf(io.DisplaySize.y - last_size.y, fmaxf(0.0f, io.MousePos.y - grab.y));
    }
    ImGui::SetNextWindowPos(where, ImGuiCond_Always);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Border, UI_PANEL_BD);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f, 12.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 8.0f));
    ImGui::Begin("##build", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImDrawList* wd = ImGui::GetWindowDrawList();
    ImVec2 pos = ImGui::GetWindowPos(), size = ImGui::GetWindowSize(), end(pos.x + size.x, pos.y + size.y);
    last_size = size;
    wd->AddRectFilled(pos, end, IM_COL32(16, 20, 34, picking ? 70 : 150), 24.0f);
    wd->AddRectFilled(ImVec2(pos.x + 1.5f, pos.y + 1.5f), ImVec2(end.x - 1.5f, pos.y + 44.0f),
                      IM_COL32(14, 17, 28, moving ? 120 : 60), 22.0f, ImDrawFlags_RoundCornersTop);
    wd->AddRect(pos, end, UI_BORDER, 24.0f, 0, 1.2f);
    ImFont* bf = g_font_bold ? g_font_bold : ImGui::GetFont();
    const bool arena = g_build_mode == 1;
    const float full = 392.0f;
    ImVec2 at = ImGui::GetCursorScreenPos();
    AddTextShadowed(wd, bf, 22.0f, ImVec2(at.x + 6.0f, at.y), UI_TEXT, "BUILD");
    AddTextShadowed(wd, bf, 22.0f, ImVec2(at.x + 78.0f, at.y), UI_ACCENT, arena ? "ARENA" : "NPC HOUSE");
    ImGui::Dummy(ImVec2(full, 28.0f));

    // nut mui ten kieu nut kinh cua menu; dir: 0 len, 1 xuong, 2 trai, 3 phai
    auto arrow = [&](const char* id, int dir, ImVec2 sz) {
        ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + sz.x, a.y + sz.y);
        bool hit = ImGui::InvisibleButton(id, sz) && !UiTapBlocked();
        bool down = ImGui::IsItemActive();
        wd->AddRectFilled(a, b, IM_COL32(255, 255, 255, down ? 90 : 36), 12.0f);
        wd->AddRect(a, b, IM_COL32(255, 255, 255, down ? 230 : 150), 12.0f, 0, 1.4f);
        ImVec2 c((a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f);
        ImU32 white = IM_COL32(255, 255, 255, 245);
        if (dir == 0) wd->AddTriangleFilled(ImVec2(c.x, c.y - 8), ImVec2(c.x + 9, c.y + 6), ImVec2(c.x - 9, c.y + 6), white);
        if (dir == 1) wd->AddTriangleFilled(ImVec2(c.x, c.y + 8), ImVec2(c.x - 9, c.y - 6), ImVec2(c.x + 9, c.y - 6), white);
        if (dir == 2) wd->AddTriangleFilled(ImVec2(c.x - 8, c.y), ImVec2(c.x + 6, c.y - 9), ImVec2(c.x + 6, c.y + 9), white);
        if (dir == 3) wd->AddTriangleFilled(ImVec2(c.x + 8, c.y), ImVec2(c.x - 6, c.y + 9), ImVec2(c.x - 6, c.y - 9), white);
        return hit;
    };
    auto button = [&](const char* text, float w, bool) {
        return SummonButton(text, ImVec2(w, 44.0f), 20.0f, UI_SUMMON_BTN) && !UiTapBlocked();
    };

    if (g_build_preview) {
        if (arena && g_wcount == 0) g_want_names = true;
        const char* name = "Wood Platform";
        for (int i = 0; i < g_wcount; i++)
            if (g_wplat[i] && g_wid[i] == g_arena_item) { name = g_wname[i]; break; }
        if (arena && picking) {                              // bang chon san go: thay cho phan dieu khien
            char box[64];
            snprintf(box, sizeof(box), "%s##pbox", g_pquery[0] ? g_pquery : "Tap to search...");
            if (ImGui::Button(box, ImVec2(full - 108.0f, 40.0f)) && !UiTapBlocked()) { g_kb_find = false; g_kb_plat = true; g_kb_open = true; }
            ImGui::SameLine();
            if (ImGui::Button("Back", ImVec2(100.0f, 40.0f)) && !UiTapBlocked()) { picking = false; g_kb_close = true; }
            static std::vector<int> rows;
            FilterNames(g_pquery, true, rows);
            int got = DragList("##plist", rows, ImVec2(full, 190.0f));
            if (got >= 0) { g_arena_item = g_wid[got]; picking = false; g_kb_close = true; }
        } else {
            // hang tren: mui ten ben trai, 3 thanh keo ben phai
            const ImVec2 key(46.0f, 38.0f);
            ImGui::BeginGroup();
            ImGui::Dummy(ImVec2(key.x, key.y)); ImGui::SameLine();
            if (arrow("##up", 0, key)) g_build_y = g_build_y - 1;
            if (arrow("##left", 2, key)) g_build_x = g_build_x - 1;
            ImGui::SameLine();
            if (arrow("##down", 1, key)) g_build_y = g_build_y + 1;
            ImGui::SameLine();
            if (arrow("##right", 3, key)) g_build_x = g_build_x + 1;
            ImGui::EndGroup();
            if (arena) {
                ImGui::SameLine(0.0f, 14.0f);
                int prev_gap = ArenaGap(), prev_floors = g_arena_floors;
                ImGui::BeginGroup();
                ImGui::PushItemWidth(full - (key.x * 3.0f + 16.0f) - 14.0f);
                ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(10.0f, 4.0f));
                ImGui::SliderInt("##alen", &g_arena_len, 50, 300, "Length %d");
                ImGui::SliderInt("##agap", &g_arena_gap, ARENA_GAP_MIN, ARENA_GAP_MAX, "Width %d");
                ImGui::SliderInt("##afloors", &g_arena_floors, 1, 5, "Floors %d");
                ImGui::PopStyleVar();
                ImGui::PopItemWidth();
                ImGui::EndGroup();
                if (g_arena_floors != prev_floors || ArenaGap() != prev_gap)     // giu nguyen tang duoi cung
                    g_build_y = g_build_y + (prev_floors - 1) * prev_gap - (g_arena_floors - 1) * ArenaGap();
                char box[80];
                snprintf(box, sizeof(box), "%s##psel", name);
                if (ImGui::Button(box, ImVec2(full, 40.0f)) && !UiTapBlocked()) { picking = true; g_pquery[0] = 0; }
            }
            bool clear = g_build_blocked == 0;
            const float half = (full - 8.0f) * 0.5f;
            if (button(clear ? "Build" : "Blocked", half, clear) && clear) g_build_cmd = 2;
            ImGui::SameLine();
            if (button("Cancel", half, false)) { g_build_preview = false; g_kb_close = true; }
        }
    } else if (g_build_left > 0) {
        picking = false;
        button("Building...", full, false);
    } else {
        char done[32];
        snprintf(done, sizeof(done), g_build_missing ? (g_build_mode ? "Skipped %d" : "Missing %d") : "Complete", (int)g_build_missing);
        ImVec2 s = bf->CalcTextSizeA(19.0f, 100000.0f, 0.0f, done), here = ImGui::GetCursorScreenPos();
        wd->AddText(bf, 19.0f, ImVec2(here.x + (full - s.x) * 0.5f, here.y),
                    g_build_missing ? IM_COL32(255, 190, 90, 255) : IM_COL32(110, 255, 150, 255), done);
        ImGui::Dummy(ImVec2(full, 22.0f));
        const float half = (full - 8.0f) * 0.5f;
        if (button("Undo", half, false)) g_build_cmd = 3;
        ImGui::SameLine();
        if (button("Close", half, false)) g_build_can_undo = false;
    }
    g_build_panel[0] = pos.x; g_build_panel[1] = pos.y; g_build_panel[2] = end.x; g_build_panel[3] = end.y;
    ImGui::End();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(2);
}

static void DrawMenu() {
    ImGui::SetNextWindowSize(ImVec2(680, 540), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowPos(ImVec2(60, 110), ImGuiCond_FirstUseEver);
    // v3.35: NoMove — menu CO DINH tuyet doi; chi di chuyen khi keo thanh tieu de
    // (truoc day keo vuot vao vung trong cung lam ImGui tu di chuyen menu)
    static bool s_title_moving = false;
    if (s_title_moving && ImGui::IsMouseDown(0))
        ImGui::SetNextWindowPos(ImVec2(ImGui::GetIO().MousePos.x - g_title_drag_offset.x,
                                       ImGui::GetIO().MousePos.y - g_title_drag_offset.y));
    ImGui::Begin("##MainMenu", &menu_open, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoMove);
    {
        ImVec2 mp = ImGui::GetWindowPos(), ms = ImGui::GetWindowSize();
        g_menu_rect[0] = mp.x; g_menu_rect[1] = mp.y; g_menu_rect[2] = mp.x + ms.x; g_menu_rect[3] = mp.y + ms.y;
    }
    ImVec2 p = ImGui::GetWindowPos(); ImVec2 sz = ImGui::GetWindowSize();
    ImDrawList* dl = ImGui::GetWindowDrawList(); ImFont* font = ImGui::GetFont();
    if (!font) { ImGui::End(); return; }
    UiTrackTap();

    // ---- v3.34 UI: kinh TRONG SUOT thuc su, khong orb, goc sach se khong trung net ----
    const float RND = 24.0f;
    // v3.36: bong do CHI QUANH MEP (4 dai ngoai cua so) — khong con lop den
    // phu duoi toan bo cua so nhu truoc (nguyen nhan lam menu qua toi)
    dl->AddRectFilled(ImVec2(p.x - 8, p.y - 8), ImVec2(p.x + sz.x + 8, p.y), IM_COL32(0, 0, 0, 42), 10.0f);
    dl->AddRectFilled(ImVec2(p.x - 8, p.y + sz.y), ImVec2(p.x + sz.x + 8, p.y + sz.y + 8), IM_COL32(0, 0, 0, 42), 10.0f);
    dl->AddRectFilled(ImVec2(p.x - 8, p.y - 4), ImVec2(p.x, p.y + sz.y + 4), IM_COL32(0, 0, 0, 42), 8.0f);
    dl->AddRectFilled(ImVec2(p.x + sz.x, p.y - 4), ImVec2(p.x + sz.x + 8, p.y + sz.y + 4), IM_COL32(0, 0, 0, 42), 8.0f);
    const int NSEG = 12; const float seg_h = sz.y / (float)NSEG;
    for (int i = 0; i < NSEG; i++) {
        ImU32 c = LerpCol(UI_GLASS_TOP, UI_GLASS_BOT, (float)i / (float)(NSEG - 1));
        float y0 = p.y + seg_h * (float)i; float y1 = p.y + seg_h * (float)(i + 1) + 0.5f;
        ImDrawFlags fl = (i == 0) ? ImDrawFlags_RoundCornersTop : ((i == NSEG - 1) ? ImDrawFlags_RoundCornersBottom : 0);
        dl->AddRectFilled(ImVec2(p.x, y0), ImVec2(p.x + sz.x, y1), c, (i == 0 || i == NSEG - 1) ? RND : 0.0f, fl);
    }
    // thanh tieu de: lat kinh toi rat mong (62) — gan trong suot
    dl->AddRectFilled(ImVec2(p.x + 1.5f, p.y + 1.5f), ImVec2(p.x + sz.x - 1.5f, p.y + 58.0f),
                      IM_COL32(14, 17, 28, 46), RND - 1.5f, ImDrawFlags_RoundCornersTop);
    dl->AddRect(p, ImVec2(p.x + sz.x, p.y + sz.y), UI_BORDER, RND, 0, 1.2f);

    // ---- top bar: badge logo + chu dam gia-bold + 2 nut to de bam ----
    // (chi keo menu tu thanh tieu de nay, hanh vi giu nhu cu)
    const float HDR_H = 58.0f;
    ImGui::SetCursorPos(ImVec2(0, 0)); ImGui::InvisibleButton("##title_drag", ImVec2(250.0f, HDR_H));
    if (ImGui::IsItemActivated()) g_title_drag_offset = ImVec2(ImGui::GetIO().MousePos.x - p.x, ImGui::GetIO().MousePos.y - p.y);
    s_title_moving = ImGui::IsItemActive();
    {
        // v3.33 UI: chu logo FONT DAM THAT (Roboto-Bold) — bo het cham tron xam canh chu
        ImFont* bfont = g_font_bold ? g_font_bold : font;
        float logo_fs = 26.0f;
        const char* t1 = "TERRARIA"; const char* t2 = "MOD MENU";
        ImVec2 s1 = bfont->CalcTextSizeA(logo_fs, 100000.0f, 0.0f, t1);
        float logo_y = p.y + (HDR_H - s1.y) * 0.5f;
        float tx = p.x + 24.0f;
        AddTextShadowed(dl, bfont, logo_fs, ImVec2(tx, logo_y), UI_TEXT, t1);
        AddTextShadowed(dl, bfont, logo_fs, ImVec2(tx + s1.x + 9.0f, logo_y), UI_ACCENT, t2);
    }
    // nut X (tat): o kinh 44x36, hover/held san sang mau hong
    // o tim chuc nang: nam giua ten menu va hai nut thu nho / dong
    ImVec2 find_min(p.x + 262.0f, p.y + 11.0f), find_max(p.x + sz.x - 118.0f, p.y + 47.0f);
    ImGui::SetCursorPos(ImVec2(find_min.x - p.x, find_min.y - p.y));
    if (ImGui::InvisibleButton("##findbox", ImVec2(fmaxf(40.0f, find_max.x - find_min.x), 36.0f)) && !UiTapBlocked()) {
        g_find_open = true; g_squery[0] = 0;
        g_kb_find = true; g_kb_plat = false; g_kb_open = true;
    }
    dl->AddRectFilled(find_min, find_max, IM_COL32(255, 255, 255, g_find_open ? 40 : 18), 14.0f);
    dl->AddRect(find_min, find_max, IM_COL32(255, 255, 255, g_find_open ? 160 : 60), 14.0f, 0, 1.2f);
    dl->AddCircle(ImVec2(find_min.x + 18.0f, find_min.y + 16.0f), 6.0f, UI_TEXT_DIM, 20, 2.0f);
    dl->AddLine(ImVec2(find_min.x + 22.5f, find_min.y + 20.5f), ImVec2(find_min.x + 27.0f, find_min.y + 25.0f), UI_TEXT_DIM, 2.4f);
    dl->PushClipRect(find_min, ImVec2(find_max.x - 8.0f, find_max.y), true);
    dl->AddText(g_font_bold ? g_font_bold : font, 19.0f, ImVec2(find_min.x + 36.0f, find_min.y + 8.0f),
                g_squery[0] && g_find_open ? UI_TEXT : IM_COL32(255, 255, 255, 130),
                g_squery[0] && g_find_open ? g_squery : "Search feature...");
    dl->PopClipRect();
    ImGui::SetCursorPos(ImVec2(sz.x - 58.0f, 11.0f)); if (ImGui::InvisibleButton("##close", ImVec2(44, 36))) show_exit_confirm = true;
    {
        ImVec2 bmin = ImGui::GetItemRectMin(), bmax = ImGui::GetItemRectMax();
        ImVec2 cc((bmin.x + bmax.x) * 0.5f, (bmin.y + bmax.y) * 0.5f);
        bool hov = ImGui::IsItemHovered(); bool act = ImGui::IsItemActive();
        ImU32 bgc = act ? IM_COL32(255, 79, 154, 70) : hov ? IM_COL32(255, 79, 154, 40) : IM_COL32(255, 255, 255, 16);
        ImU32 bdc = hov ? IM_COL32(255, 110, 170, 210) : IM_COL32(255, 255, 255, 55);
        ImU32 xc  = hov ? IM_COL32(255, 150, 190, 255) : UI_TEXT;
        dl->AddRectFilled(bmin, bmax, bgc, 14.0f);
        dl->AddRect(bmin, bmax, bdc, 14.0f, 0, 1.2f);
        float xr = 6.5f;
        dl->AddLine(ImVec2(cc.x - xr, cc.y - xr), ImVec2(cc.x + xr, cc.y + xr), xc, 2.8f);
        dl->AddLine(ImVec2(cc.x + xr, cc.y - xr), ImVec2(cc.x - xr, cc.y + xr), xc, 2.8f);
    }
    // nut - (an menu): o kinh 44x36
    ImGui::SetCursorPos(ImVec2(sz.x - 58.0f - 48.0f, 11.0f)); if (ImGui::InvisibleButton("##minimize", ImVec2(44, 36))) menu_open = false;
    {
        ImVec2 bmin = ImGui::GetItemRectMin(), bmax = ImGui::GetItemRectMax();
        ImVec2 mc((bmin.x + bmax.x) * 0.5f, (bmin.y + bmax.y) * 0.5f);
        bool hov = ImGui::IsItemHovered(); bool act = ImGui::IsItemActive();
        ImU32 bgc = act ? IM_COL32(255, 255, 255, 44) : hov ? IM_COL32(255, 255, 255, 30) : IM_COL32(255, 255, 255, 16);
        ImU32 bdc = hov ? IM_COL32(255, 255, 255, 90) : IM_COL32(255, 255, 255, 55);
        dl->AddRectFilled(bmin, bmax, bgc, 14.0f);
        dl->AddRect(bmin, bmax, bdc, 14.0f, 0, 1.2f);
        dl->AddLine(ImVec2(mc.x - 7.0f, mc.y), ImVec2(mc.x + 7.0f, mc.y), UI_TEXT, 2.8f);
    }

    // ---- sidebar (glass card + nav co icon, giong ECSTACY) ----
    const float pad = 10.0f;
    const float body_top = HDR_H + 4.0f;
    const float sidebar_w = 168.0f;
    ImVec2 sb_min(p.x + pad, p.y + body_top);
    ImVec2 sb_max(p.x + pad + sidebar_w, p.y + sz.y - pad);
    dl->AddRectFilled(sb_min, sb_max, IM_COL32(14, 17, 28, 56), 16.0f);
    dl->AddRect(sb_min, sb_max, UI_BORDER, 16.0f, 0, 1.0f);
    // v3.59: thanh tab doc CUON DUOC — keo vao vung trong sidebar de cuon
    static float s_nav_scroll = 0.0f, s_nav_total = 0.0f, s_nav_y0 = 0.0f, s_nav_last = 0.0f;
    static bool s_nav_press = false, s_nav_moved = false;
    static float s_nav_vel = 0.0f;
    {
        // cuon danh sach tab: tinh theo vi tri ngon tay, quan tinh theo thoi gian, chan bien TRUOC khi ve
        ImGuiIO& nio = ImGui::GetIO();
        const float fps = nio.DeltaTime > 0.0f ? nio.DeltaTime * 60.0f : 1.0f;
        const float nav_max = fmaxf(0.0f, s_nav_total - (sb_max.y - sb_min.y));
        if (ImGui::IsMouseClicked(0)) {
            s_nav_press = !g_find_open && ImGui::IsMouseHoveringRect(sb_min, sb_max, false) && !ImGui::GetTopMostPopupModal();
            s_nav_moved = s_nav_press && fabsf(s_nav_vel) > 1.0f;   // cham de dung lai thi khong doi tab
            s_nav_y0 = s_nav_last = nio.MousePos.y;
            s_nav_vel = 0.0f;
        }
        if (ImGui::IsMouseDown(0)) {
            if (s_nav_press) {
                if (!s_nav_moved && ImFabs(nio.MousePos.y - s_nav_y0) > 6.0f) { s_nav_moved = true; s_nav_last = nio.MousePos.y; }
                if (s_nav_moved) {
                    float dy = nio.MousePos.y - s_nav_last;
                    s_nav_last = nio.MousePos.y;
                    s_nav_scroll -= dy;
                    s_nav_vel = (dy / fps) * 0.6f + s_nav_vel * 0.4f;
                }
            }
        } else {
            s_nav_press = false;
            s_nav_scroll -= s_nav_vel * fps;
            s_nav_vel *= expf(-nio.DeltaTime * 5.0f);
            if (fabsf(s_nav_vel) < 0.3f) s_nav_vel = 0.0f;
        }
        if (s_nav_scroll <= 0.0f) { s_nav_scroll = 0.0f; if (!ImGui::IsMouseDown(0)) s_nav_vel = 0.0f; }
        if (s_nav_scroll >= nav_max) { s_nav_scroll = nav_max; if (!ImGui::IsMouseDown(0)) s_nav_vel = 0.0f; }
    }
    // cat ca vung ve lan vung cham, tab cuon khuat khong an len thanh tieu de
    ImGui::PushClipRect(sb_min, sb_max, true);
    dl->PushClipRect(sb_min, sb_max, true);
    float nav_y = sb_min.y + 10.0f - s_nav_scroll;
    ImFont* bfont = g_font_bold ? g_font_bold : font;
        auto NavItem = [&](const char* label, int id, const char* group) {
        if (group && group[0]) {
            AddTextCrisp(dl, bfont, 15.0f, ImVec2(sb_min.x + 15, nav_y + 2), IM_COL32(205, 224, 255, 235), group, true);
            nav_y += 23.0f;
        }
        ImVec2 bmin(sb_min.x + 8.0f, nav_y), bmax(sb_min.x + sidebar_w - 8.0f, nav_y + 44.0f);
        ImGui::SetCursorPos(ImVec2(bmin.x - p.x, bmin.y - p.y));
        ImGui::PushID(1000 + id);
        bool pressed = ImGui::InvisibleButton(label, ImVec2(bmax.x - bmin.x, 44.0f));
        ImGui::PopID();
        bool hov = ImGui::IsItemHovered();
        bool on = (current_tab == id);
        if (on) {
            dl->AddRectFilled(bmin, bmax, IM_COL32(255, 255, 255, 48), 12.0f);
            dl->AddRect(bmin, bmax, IM_COL32(255, 255, 255, 85), 12.0f, 0, 1.1f);
            dl->AddRectFilled(ImVec2(bmin.x + 2.0f, bmin.y + 8.0f), ImVec2(bmin.x + 5.5f, bmax.y - 8.0f), UI_TRACK_ON, 3.0f);
        } else if (hov) {
            dl->AddRectFilled(bmin, bmax, IM_COL32(255, 255, 255, 20), 12.0f);
        }
        ImU32 icon_col = on ? IM_COL32(255, 255, 255, 255) : IM_COL32(232, 240, 255, 235);
        ImU32 text_col = on ? IM_COL32(255, 255, 255, 255) : IM_COL32(242, 247, 255, 242);
        DrawNavIcon(dl, ImVec2(bmin.x + 23.0f, (bmin.y + bmax.y) * 0.5f), id, icon_col);
        float fs2 = 21.5f;
        ImVec2 tsz2 = bfont->CalcTextSizeA(fs2, 100000.0f, 0.0f, label);
        AddTextCrisp(dl, bfont, fs2, ImVec2(bmin.x + 42.0f, (bmin.y + bmax.y - tsz2.y) * 0.5f), text_col, label, true);
        nav_y = bmax.y + 5.0f;
        if (pressed && !s_nav_moved) current_tab = id;
    };
    NavItem("ESP", 0, "VISUALS");
    NavItem("Player", 1, "Players");
    NavItem("Item", 3, "MISC");
    NavItem("World", 12, nullptr);
    NavItem("Build", 13, nullptr);
    NavItem("NPC", 4, "SPAWN");
    NavItem("Bound", 5, nullptr);
    NavItem("Boss", 6, nullptr);
    NavItem("Enemies", 7, nullptr);
    // v3.59: clamp cuon theo tong cao nav (sau khi da layout xong)
    s_nav_total = (nav_y + s_nav_scroll) - sb_min.y - 6.0f;
    dl->PopClipRect();
    ImGui::PopClipRect();
    // footer chip giong ECSTACY: ICON MENU (3 gach ngang — giong icon cua qua bong)
    {
        float fy = sb_max.y - 52.0f;
        if (nav_y < fy - 6.0f) {
            ImVec2 ac(sb_min.x + 26.0f, fy + 18.0f);
            dl->AddRectFilled(ImVec2(ac.x - 16.0f, ac.y - 16.0f), ImVec2(ac.x + 16.0f, ac.y + 16.0f), IM_COL32(255, 255, 255, 24), 11.0f);
            dl->AddRect(ImVec2(ac.x - 16.0f, ac.y - 16.0f), ImVec2(ac.x + 16.0f, ac.y + 16.0f), IM_COL32(255, 255, 255, 75), 11.0f, 0, 1.1f);
            float bw = 8.0f;
            for (int i = 0; i < 3; i++) {
                float ly = ac.y - 5.5f + i * 5.5f;
                dl->AddRectFilled(ImVec2(ac.x - bw * 0.5f, ly - 1.5f), ImVec2(ac.x + bw * 0.5f, ly + 1.5f),
                                  IM_COL32(235, 240, 255, 235), 1.5f);
            }
            AddTextShadowed(dl, bfont, 16.0f, ImVec2(sb_min.x + 52.0f, fy + 4.0f), UI_TEXT, "Terraria");
            AddTextShadowed(dl, font, 13.0f, ImVec2(sb_min.x + 52.0f, fy + 25.0f), UI_TEXT_DIM, "Mod v3.59");
        }
    }

    // ---- content (giu nguyen logic scroll cu) ----
    const float content_x = pad + sidebar_w + 10.0f;
    ImGui::SetCursorPos(ImVec2(content_x, body_top)); ImGui::BeginChild("RightContent", ImVec2(sz.x - content_x - pad, sz.y - body_top - pad), false);
    {
        bool menu_reopened = !s_menu_was_open;
        s_menu_was_open = true;
        if (g_need_restore_scroll) {
            ImGui::SetScrollY(g_saved_scroll_y > 0.0f ? g_saved_scroll_y : s_tab_scroll[current_tab]);
            s_scroll_tab = current_tab;
            g_need_restore_scroll = false;
        } else if (menu_reopened || current_tab != s_scroll_tab) {
            ImGui::SetScrollY(s_tab_scroll[current_tab]);
            s_scroll_tab = current_tab;
            g_scroll_vel = 0.0f; g_scroll_momentum = false;
        } else {
            s_tab_scroll[current_tab] = ImGui::GetScrollY();
            g_saved_scroll_y = s_tab_scroll[current_tab];
        }
        g_dbg_scroll_y = ImGui::GetScrollY();
        g_dbg_scroll_max = ImGui::GetScrollMaxY();
        // v3.34: VUOT DE CUON THAT — keo tay len/xuong trong vung noi dung de cuon
        // menu (ke ca khi bat dau tay tren 1 dong toggle); tap nhe <6px van la bam.
        // v3.34 fix: DUNG rect test thay IsWindowHovered — khi bat dau vuot tren 1
        // dong toggle, item do giu ActiveId lam IsWindowHovered() = false (day chinh
        // la ly do menu KHONG CUON DUOC o cac ban truoc)
        {
            ImGuiIO& io_s = ImGui::GetIO();
            ImVec2 cmin = ImGui::GetWindowPos();
            ImVec2 csz = ImGui::GetWindowSize();
            bool in_child = io_s.MousePos.x >= cmin.x && io_s.MousePos.x < cmin.x + csz.x &&
                io_s.MousePos.y >= cmin.y && io_s.MousePos.y < cmin.y + csz.y;
bool modal_open = ImGui::GetTopMostPopupModal() != nullptr;
bool down = ImGui::IsMouseDown(0);
bool was_down = (s_swipe_was_down != 0.0f);
float sdt = io_s.DeltaTime;
if (sdt <= 0.0f || sdt > 0.1f) sdt = 1.0f / 60.0f;
static bool s_press_in_child = false;
if (down && !was_down) {
    s_swipe = false; s_swipe_y0 = io_s.MousePos.y; s_swipe_last = io_s.MousePos.y;
    s_press_in_child = in_child && io_s.MousePos.x < cmin.x + csz.x - ImGui::GetStyle().ScrollbarSize &&
        !(g_list_frame >= ImGui::GetFrameCount() - 1 && io_s.MousePos.x >= g_list_rect[0] && io_s.MousePos.x < g_list_rect[2] &&
          io_s.MousePos.y >= g_list_rect[1] && io_s.MousePos.y < g_list_rect[3]);
    s_scroll_target = ImGui::GetScrollY();
    g_scroll_vel = 0.0f; g_scroll_momentum = false;
}
s_swipe_was_down = down ? 1.0f : 0.0f;
float scroll_max = ImGui::GetScrollMaxY();
if (down && s_press_in_child && !modal_open) {
    if (!s_swipe && ImFabs(io_s.MousePos.y - s_swipe_y0) > 8.0f) {
        s_swipe = true;
        s_swipe_last = io_s.MousePos.y;   // khong bi giat luc bat dau
        s_scroll_target = ImGui::GetScrollY();
    }
    if (s_swipe) {
        float dy = io_s.MousePos.y - s_swipe_last;
        s_swipe_last = io_s.MousePos.y;
        s_scroll_target = ImClamp(s_scroll_target - dy, 0.0f, scroll_max);
        ImGui::SetScrollY(s_scroll_target);   // bam sat ngon tay
        g_scroll_vel = (dy / (sdt * 60.0f)) * 0.5f + g_scroll_vel * 0.5f;
    }
}
if (!down) {
    if (was_down && s_swipe && ImFabs(g_scroll_vel) > 2.0f) g_scroll_momentum = true;
    s_swipe = false;
    if (g_scroll_momentum) {
        s_scroll_target -= g_scroll_vel * (sdt * 60.0f);
        g_scroll_vel *= expf(-sdt * 4.0f);
        if (s_scroll_target <= 0.0f || s_scroll_target >= scroll_max || ImFabs(g_scroll_vel) < 0.3f) {
            g_scroll_momentum = false;
            g_scroll_vel = 0.0f;
        }
        s_scroll_target = ImClamp(s_scroll_target, 0.0f, scroll_max);
        ImGui::SetScrollY(s_scroll_target);
    }
}
            if (g_dbg_swipe_dump) {
                ImGuiContext& gc = *GImGui;
                ImGuiWindow* dw = ImGui::GetCurrentWindow();
                fprintf(stderr, "[swipe] in_child=%d modal=%d down=%d pos=%.0f y0=%.0f last=%.0f scroll=%.1f max=%.1f swipe=%d\n",
                        (int)in_child, (int)modal_open, (int)down, io_s.MousePos.y, s_swipe_y0, s_swipe_last,
                        dw->Scroll.y, dw->ScrollMax.y, (int)s_swipe);
            }
        }
        ImGui::Indent(4); ImGui::Dummy(ImVec2(0, 2));
        if (current_tab == 0) {
            BeginPanel("ESP", IM_COL32(235, 240, 255, 255)); // v3.33: cham trang thay cham xam
            CustomCheckbox("ESP Enabled", &esp_enabled);
            ImGui::Dummy(ImVec2(0, 2));
            CustomCheckbox("Line", &esp_settings[0]);
            CustomCheckbox("Box", &esp_settings[1]);
            CustomCheckbox("Mobs", &esp_enemy_count);
            CustomCheckbox("HP Bar", &esp_settings[3]);
            CustomCheckbox("HP Text", &esp_settings[4]);
            CustomCheckbox("Names", &esp_settings[5]);
            CustomCheckbox("Distance", &esp_settings[6]);
            const char* line_pos_items[] = { "Top", "Center", "Bottom" };
            ImGui::Dummy(ImVec2(0, 2));
            ImGui::AlignTextToFramePadding();
            ImGui::Text("Line Position");
            ImGui::SameLine(0, 0);
            {
                float after_x = ImGui::GetCursorPosX();
                float avail_w = ImGui::GetContentRegionAvail().x;
                ImGui::SetCursorPosX(after_x + avail_w - 170.0f);
                CustomComboBox("##LinePos", &esp_line_origin, line_pos_items, 3, 170.0f);
            }
            EndPanel();
            BeginPanel("ENEMIES", IM_COL32(255, 165, 70, 255));
            CustomCheckbox("Enemies", &esp_enemies);
            EndPanel();
            BeginPanel("NPC", IM_COL32(0, 220, 170, 255));
            for (int i = 0; i < npc_count; i++) CustomCheckbox(npc_names[i], &npc_toggles[i]);
            EndPanel();
            BeginPanel("BOSSES", IM_COL32(255, 100, 150, 255));
            CustomCheckbox("Boss ESP", &esp_boss);
            EndPanel();
            BeginPanel("ITEMS", IM_COL32(255, 200, 80, 255));
            for (int i = 0; i < item_count; i++) CustomCheckbox(item_names[i], &item_toggles[i]);
            EndPanel();
        } else if (current_tab == 1) {
            BeginPanel("COMBAT", IM_COL32(130, 160, 255, 255));
            CustomCheckbox("Aimbot", &g_aim_enabled);
            CustomCheckbox("Auto Attack", &g_attack_enabled);
            if (g_attack_enabled) ImGui::SliderInt("##atk", &g_attack_range, 5, 60, "Range %d");
            CustomCheckbox("Homing Shots", &g_homing_enabled);
            CustomCheckbox("Shoot Through Walls", &g_pierce_enabled);
            CustomCheckbox("Split Shots", &g_split_enabled);
            if (g_split_enabled) ImGui::SliderInt("##split", &g_split_count, 2, 9, "%d shots");
            CustomCheckbox("Fast Attack", &g_fastatk_enabled);
            if (g_fastatk_enabled) ImGui::SliderFloat("##aspd", &g_atk_speed, 1.5f, 4.0f, "x%.1f");
            CustomCheckbox("Life Steal", &g_steal_enabled);
            CustomCheckbox("Draw Target", &g_aim_draw);
            CustomCheckbox("Aim Through Walls", &g_aim_wall);
            CustomCheckbox("One Hit Kill", &g_onehit_enabled);
            CustomCheckbox("100% Critical", &g_crit_enabled);
            CustomCheckbox("Freeze Enemies", &g_freeze_enabled);
            CustomCheckbox("Unlimited Minions", &g_minion_enabled);
            EndPanel();
            BeginPanel("SURVIVAL", IM_COL32(255, 140, 120, 255));
            CustomCheckbox("God Mode", &g_god_enabled);
            CustomCheckbox("Enemies Ignore Me", &g_ignore_enabled);
            CustomCheckbox("No Knockback / Control", &g_nokb_enabled);
            CustomCheckbox("Auto Dodge", &g_dodge_enabled);
            CustomCheckbox("Fast Heal", &g_heal_enabled);
            CustomCheckbox("Infinite Mana", &g_mana_enabled);
            CustomCheckbox("Max Defense", &g_def_enabled);
            CustomCheckbox("No Cooldown / Debuff / Ammo", &g_nocd_enabled);
            EndPanel();
            BeginPanel("MOVEMENT", IM_COL32(100, 210, 255, 255));
            CustomCheckbox("Infinite Flight", &g_fly_enabled);
            CustomCheckbox("Free Fly", &g_freefly_enabled);
            if (g_freefly_enabled) CustomCheckbox("Fly Aura", &g_aura_enabled);
            if (g_freefly_enabled) ImGui::SliderFloat("##fly", &g_fly_speed, 4.0f, 30.0f, "Fly %.0f");
            CustomCheckbox("No Fall Damage", &g_nofall_enabled);
            CustomCheckbox("Infinite Jump", &g_jump_enabled);
            CustomCheckbox("Infinite Dash (double tap)", &g_dash_enabled);
            CustomCheckbox("Super Speed", &g_speed_enabled);
            if (g_speed_enabled) ImGui::SliderFloat("##spd", &g_speed_mult, 1.2f, 4.0f, "x%.1f");
            CustomCheckbox("Noclip", &g_noclip_enabled);
            CustomCheckbox("Teleport (double-tap map)", &g_tp_enabled);
            EndPanel();
            BeginPanel("MINE & BUILD", IM_COL32(255, 200, 90, 255));
            CustomCheckbox("Fast Mine & Build", &g_mine_enabled);
            CustomCheckbox("Long Reach", &g_range_enabled);
            CustomCheckbox("Area Mining", &g_area_enabled);
            if (g_area_enabled) ImGui::SliderInt("##area", &g_area_size, 2, 10, "Size %d");
            CustomCheckbox("Vein & Tree Mining", &g_vein_enabled);
            CustomCheckbox("Free Craft", &g_craft_enabled);
            EndPanel();
            BeginPanel("UTILITY", IM_COL32(190, 150, 255, 255));
            CustomCheckbox("Auto Fishing", &g_fish_enabled);
            CustomCheckbox("Light Aura", &g_light_enabled);
            CustomCheckbox("Reveal Map", &g_reveal_enabled);
            CustomCheckbox("Max Luck", &g_luck_enabled);
            EndPanel();
            BeginPanel("BUFF", IM_COL32(120, 230, 170, 255));
            CustomCheckbox("Full Buff", &g_buff_enabled);
            CustomCheckbox("Invisibility", &g_invis_enabled);
            CustomCheckbox("Gravity Flip", &g_gravi_enabled);
            bool was_calm = g_calm_enabled, was_battle = g_battle_enabled;
            CustomCheckbox("Fewer Enemies", &g_calm_enabled);
            CustomCheckbox("More Enemies", &g_battle_enabled);
            if (g_calm_enabled && !was_calm) g_battle_enabled = false;
            if (g_battle_enabled && !was_battle) g_calm_enabled = false;
            EndPanel();
        }
        else if (current_tab == 2) {
            BeginPanel("FUNCTION", UI_ACCENT);
            ImGui::TextDisabled("Function Settings - Coming soon");
            EndPanel();
        }
        else if (current_tab == 3) {
            DrawItemTab();
        }
        else if (current_tab == 13) {
            BeginPanel("BUILD", IM_COL32(90, 170, 255, 255));
            if (GridButton("Preview: NPC House", 0, 1)) { g_build_mode = 0; g_build_cmd = 1; menu_open = false; }
            EndPanel();
            BeginPanel("ARENA", IM_COL32(255, 140, 110, 255));
            if (GridButton("Preview: Arena", 0, 1)) { g_build_mode = 1; g_build_cmd = 1; menu_open = false; }
            EndPanel();
        }
        else if (current_tab == 12) {
            BeginPanel("TIME", IM_COL32(120, 200, 255, 255));
            CustomCheckbox("Fast Sleep", &g_sleep_enabled);
            if (g_sleep_enabled) ImGui::SliderInt("##sleep", &g_sleep_rate, 5, 200, "Time x%d");
            EndPanel();
            BeginPanel("WEATHER", IM_COL32(150, 180, 255, 255));
            if (GridButton("Rain", 0, 2)) g_world_action = 5;
            if (GridButton("Stop rain", 1, 2)) g_world_action = 6;
            if (GridButton("Sandstorm", 0, 2)) g_world_action = 7;
            if (GridButton("Stop sand", 1, 2)) g_world_action = 8;
            if (GridButton("Calm wind", 0, 2)) g_world_action = 9;
            if (GridButton("Windy", 1, 2)) g_world_action = 10;
            EndPanel();
            BeginPanel("EVENTS", IM_COL32(255, 130, 120, 255));
            static const char* ev[] = {"Blood Moon", "Eclipse", "Pumpkin Moon", "Frost Moon", "Goblins",
                                       "Frost Legion", "Pirates", "Martians", "Slime Rain", "Meteor",
                                       "Lunar Pillars", "Party", "Lantern Night"};
            for (int k = 0; k < 13; k++)
                if (GridButton(ev[k], k % 2, 2)) g_world_action = 11 + k;
            if (GridButton("Stop all events", 0, 1)) g_world_action = 24;
            EndPanel();
            BeginPanel("BIOME & SPAWN", IM_COL32(150, 230, 130, 255));
            CustomCheckbox("Stop Corruption spread", &g_stop_corrupt);
            CustomCheckbox("Stop Crimson spread", &g_stop_crimson);
            CustomCheckbox("Stop Hallow spread", &g_stop_hallow);
            CustomCheckbox("No Enemy Spawn", &g_nospawn_enabled);
            CustomCheckbox("Fast Growth", &g_grow_enabled);
            if (g_grow_enabled) ImGui::SliderInt("##grow", &g_grow_rate, 2, 20, "Growth x%d");
            EndPanel();
        }
        else if (current_tab == 4) { DrawSummonTab(0); }
        else if (current_tab == 5) { DrawSummonTab(1); }
        else if (current_tab == 6) { DrawSummonTab(2); }
        else if (current_tab == 7) { DrawSummonTab(3); }
        else if (current_tab == 8) {
            BeginPanel("MELEE", UI_SUMMON_BTN);
            DrawWeaponTab(kMeleeWeapons, kMeleeWeaponsCount, UI_SUMMON_BTN);
            EndPanel();
        }
        else if (current_tab == 9) {
            BeginPanel("RANGED", UI_SUMMON_BTN);
            DrawWeaponTab(kRangedWeapons, kRangedWeaponsCount, UI_SUMMON_BTN);
            EndPanel();
        }
        else if (current_tab == 10) {
            BeginPanel("MAGIC", UI_SUMMON_BTN);
            DrawWeaponTab(kMagicWeapons, kMagicWeaponsCount, UI_SUMMON_BTN);
            EndPanel();
        }
        else if (current_tab == 11) {
            BeginPanel("MINION", UI_SUMMON_BTN);
            DrawWeaponTab(kMinionWeapons, kMinionWeaponsCount, UI_SUMMON_BTN);
            EndPanel();
        }
        ImGui::Unindent(4);
    } ImGui::EndChild(); ImGui::End();
    DrawFindResults(find_min, find_max);
    DrawHelpBox();

    if (show_exit_confirm) { ImGui::OpenPopup("Close Confirmation"); show_exit_confirm = false; }
    ImVec2 viewport_center = ImVec2(ImGui::GetIO().DisplaySize.x * 0.5f, ImGui::GetIO().DisplaySize.y * 0.5f);
    ImGui::SetNextWindowPos(viewport_center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(300, 150));
    if (ImGui::BeginPopupModal("Close Confirmation", NULL, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize)) {
        ImVec2 wp = ImGui::GetWindowPos(); ImVec2 ws = ImGui::GetWindowSize();
        ImGui::GetWindowDrawList()->AddRect(wp, ImVec2(wp.x + ws.x, wp.y + ws.y), UI_BORDER, 14.0f, 0, 1.2f);
        float win_w = ImGui::GetWindowWidth(); const char* text = "Close Menu?"; float tw = ImGui::CalcTextSize(text).x;
        ImGui::Dummy(ImVec2(0, 20)); ImGui::SetCursorPosX((win_w - tw) * 0.5f);
        ImGui::TextColored(ImVec4(1,1,1,1), "%s", text); ImGui::Dummy(ImVec2(0, 25));
        float bw = 90.0f; float spacing = 20.0f;
        float start_x = (win_w - (bw * 2 + spacing)) * 0.5f; ImGui::SetCursorPosX(start_x);
        auto CenterButton = [](const char* label, ImVec2 size, bool primary) {
            ImVec2 pos = ImGui::GetCursorScreenPos();
            bool pressed = ImGui::InvisibleButton(label, size); bool hovered = ImGui::IsItemHovered();
            ImU32 bg;
            if (primary) bg = (hovered || pressed) ? IM_COL32(236, 240, 248, 255) : IM_COL32(206, 212, 224, 255);
            else bg = pressed ? IM_COL32(255, 255, 255, 40) : (hovered ? IM_COL32(255, 255, 255, 28) : IM_COL32(255, 255, 255, 16));
            ImGui::GetWindowDrawList()->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), bg, 10.0f);
            ImU32 txt = primary ? IM_COL32(18, 17, 31, 255) : IM_COL32(244, 244, 251, 255);
            ImVec2 textSize = ImGui::CalcTextSize(label);
            ImVec2 textPos = ImVec2(pos.x + (size.x - textSize.x) * 0.5f, pos.y + (size.y - textSize.y) * 0.5f - 1.0f);
            ImGui::GetWindowDrawList()->AddText(textPos, txt, label);
            return pressed;
        };
        if (CenterButton("Yes", ImVec2(bw, 35), true)) { menu_open = false; show_ball = false; ImGui::CloseCurrentPopup(); }
        ImGui::SameLine(0, spacing); if (CenterButton("No", ImVec2(bw, 35), false)) { ImGui::CloseCurrentPopup(); }
        ImGui::EndPopup();
    }
}

// ===== LUU CAI DAT (an, tu dong) =====
#define CFG_DIR "/sdcard/Android/data/com.and.games505.TerrariaPaid/files/"
static const char* kCfgFile = CFG_DIR "modmenu.cfg";
static const char* kCfgGuard = CFG_DIR "modmenu.loading";   // con lai = lan truoc vang game luc khoi phuc

struct CfgBool { const char* key; bool* v; int n; };
struct CfgNum { const char* key; int* i; float* f; };
static CfgBool kCfgBools[] = {
    {"esp_enabled", &esp_enabled, 1},
    {"esp_enemy_count", &esp_enemy_count, 1},
    {"esp_enemies", &esp_enemies, 1},
    {"esp_boss", &esp_boss, 1},
    {"g_aim_enabled", &g_aim_enabled, 1},
    {"g_attack_enabled", &g_attack_enabled, 1},
    {"g_aim_draw", &g_aim_draw, 1},
    {"g_aim_wall", &g_aim_wall, 1},
    {"g_dodge_enabled", &g_dodge_enabled, 1},
    {"g_heal_enabled", &g_heal_enabled, 1},
    {"g_god_enabled", &g_god_enabled, 1},
    {"g_mana_enabled", &g_mana_enabled, 1},
    {"g_def_enabled", &g_def_enabled, 1},
    {"g_onehit_enabled", &g_onehit_enabled, 1},
    {"g_fly_enabled", &g_fly_enabled, 1},
    {"g_speed_enabled", &g_speed_enabled, 1},
    {"g_noclip_enabled", &g_noclip_enabled, 1},
    {"g_craft_enabled", &g_craft_enabled, 1},
    {"g_minion_enabled", &g_minion_enabled, 1},
    {"g_nocd_enabled", &g_nocd_enabled, 1},
    {"g_mine_enabled", &g_mine_enabled, 1},
    {"g_range_enabled", &g_range_enabled, 1},
    {"g_vein_enabled", &g_vein_enabled, 1},
    {"g_homing_enabled", &g_homing_enabled, 1},
    {"g_sleep_enabled", &g_sleep_enabled, 1},
    {"g_nospawn_enabled", &g_nospawn_enabled, 1},
    {"g_stop_corrupt", &g_stop_corrupt, 1},
    {"g_stop_crimson", &g_stop_crimson, 1},
    {"g_stop_hallow", &g_stop_hallow, 1},
    {"g_grow_enabled", &g_grow_enabled, 1},
    {"g_aura_enabled", &g_aura_enabled, 1},
    {"g_nofall_enabled", &g_nofall_enabled, 1},
    {"g_freefly_enabled", &g_freefly_enabled, 1},
    {"g_vanity_enabled", &g_vanity_enabled, 1},
    {"g_crit_enabled", &g_crit_enabled, 1},
    {"g_keep_enabled", &g_keep_enabled, 1},
    {"g_ignore_enabled", &g_ignore_enabled, 1},
    {"g_fastatk_enabled", &g_fastatk_enabled, 1},
    {"g_nokb_enabled", &g_nokb_enabled, 1},
    {"g_jump_enabled", &g_jump_enabled, 1},
    {"g_dash_enabled", &g_dash_enabled, 1},
    {"g_steal_enabled", &g_steal_enabled, 1},
    {"g_pierce_enabled", &g_pierce_enabled, 1},
    {"g_split_enabled", &g_split_enabled, 1},
    {"g_freeze_enabled", &g_freeze_enabled, 1},
    {"g_fish_enabled", &g_fish_enabled, 1},
    {"g_light_enabled", &g_light_enabled, 1},
    {"g_reveal_enabled", &g_reveal_enabled, 1},
    {"g_area_enabled", &g_area_enabled, 1},
    {"g_luck_enabled", &g_luck_enabled, 1},
    {"g_tp_enabled", &g_tp_enabled, 1},
    {"g_buff_enabled", &g_buff_enabled, 1},
    {"g_invis_enabled", &g_invis_enabled, 1},
    {"g_gravi_enabled", &g_gravi_enabled, 1},
    {"g_calm_enabled", &g_calm_enabled, 1},
    {"g_battle_enabled", &g_battle_enabled, 1},
    {"esp_settings", esp_settings, (int)(sizeof(esp_settings) / sizeof(bool))},
    {"npc_toggles", npc_toggles, (int)(sizeof(npc_toggles) / sizeof(bool))},
    {"item_toggles", item_toggles, (int)(sizeof(item_toggles) / sizeof(bool))},
};
static CfgNum kCfgNums[] = {
    {"attack_range", &g_attack_range, nullptr},
    {"area_size", &g_area_size, nullptr},
    {"speed_mult", nullptr, &g_speed_mult},
    {"fly_speed", nullptr, &g_fly_speed},
    {"sleep_rate", &g_sleep_rate, nullptr},
    {"grow_rate", &g_grow_rate, nullptr},
    {"atk_speed", nullptr, &g_atk_speed},
    {"split_count", &g_split_count, nullptr},
    {"arena_len", &g_arena_len, nullptr},
    {"arena_gap", &g_arena_gap, nullptr},
    {"arena_floors", &g_arena_floors, nullptr},
    {"arena_item", &g_arena_item, nullptr},
};

// moi dong: ten chi_so gia_tri
static int ConfigSerialize(char* out, int cap) {
    int len = 0;
    for (const auto& c : kCfgBools)
        for (int k = 0; k < c.n && len < cap - 64; k++)
            len += snprintf(out + len, cap - len, "%s %d %d\n", c.key, k, c.v[k] ? 1 : 0);
    for (const auto& c : kCfgNums)
        if (len < cap - 64)
            len += snprintf(out + len, cap - len, "%s 0 %.2f\n", c.key, c.i ? (float)*c.i : *c.f);
    for (int k = 0; k < 12; k++)
        if (len < cap - 64) len += snprintf(out + len, cap - len, "fav %d %d\n", k, g_fav[k]);
    return len;
}

static void ConfigLoad() {
    FILE* fp = fopen(kCfgFile, "r");
    if (!fp) return;
    char key[64];
    int idx = 0;
    float val = 0.0f;
    while (fscanf(fp, "%63s %d %f", key, &idx, &val) == 3) {
        if (!strcmp(key, "fav")) { if (idx >= 0 && idx < 12 && val > 0.0f && val < 7000.0f) g_fav[idx] = (int)val; continue; }
        for (auto& c : kCfgBools)
            if (!strcmp(key, c.key) && idx >= 0 && idx < c.n) c.v[idx] = val > 0.5f;
        if (!strcmp(key, "sleep_rate")) g_sleep_rate = (int)fminf(200.0f, fmaxf(5.0f, val));
        if (!strcmp(key, "fly_speed")) g_fly_speed = fminf(30.0f, fmaxf(4.0f, val));
        if (!strncmp(key, "arena_", 6)) {
            if (!strcmp(key, "arena_len"))    g_arena_len    = (int)fminf(300.0f, fmaxf(50.0f, val));
            if (!strcmp(key, "arena_gap"))    g_arena_gap    = (int)fminf(18.0f, fmaxf(6.0f, val));
            if (!strcmp(key, "arena_floors")) g_arena_floors = (int)fminf(5.0f, fmaxf(1.0f, val));
            if (!strcmp(key, "arena_item"))   g_arena_item   = (int)fminf(7000.0f, fmaxf(1.0f, val));
            continue;
        }
        for (auto& c : kCfgNums) {
            if (!strcmp(c.key, "fly_speed") || !strcmp(c.key, "sleep_rate")) continue;
            if (strcmp(key, c.key)) continue;
            if (c.i) *c.i = (int)fminf(60.0f, fmaxf(2.0f, val));
            else *c.f = fminf(4.0f, fmaxf(1.2f, val));
        }
    }
    fclose(fp);
}

// goi moi khung hinh
static void ConfigTick() {
    static char last[16384], now_buf[16384];
    static bool started = false, guarded = false;
    static double start_t = 0.0, check_t = 0.0;
    double now = ImGui::GetTime();
    if (!started) {
        started = true;
        start_t = now;
        FILE* g = fopen(kCfgGuard, "r");
        if (g) {                      // lan truoc vang game: khong bat lai, tranh vang lien tuc
            fclose(g);
            remove(kCfgGuard);
        } else {
            g = fopen(kCfgGuard, "w");
            if (g) { fclose(g); guarded = true; }
            ConfigLoad();
        }
        ConfigSerialize(last, sizeof(last));
        return;
    }
    if (guarded && now - start_t > 30.0) { remove(kCfgGuard); guarded = false; }
    if (now - check_t < 1.0) return;
    check_t = now;
    ConfigSerialize(now_buf, sizeof(now_buf));
    if (!strcmp(now_buf, last)) return;
    FILE* fp = fopen(kCfgFile, "w");
    if (!fp) return;
    fputs(now_buf, fp);
    fclose(fp);
    strcpy(last, now_buf);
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
                AimEnsureHooks();   // v3.45: cai hook MouseWorld 1 lan
                SurvivalInit();
                PowerInit();
                ItemEspAndMapInput();
                AimScan();          // v3.45: tim dich gan nhat moi frame
                RunESP();
                SummonTick();
                ConfigTick();
                g_icon_next_n = 0;
                g_disp_w = (float)width; g_disp_h = (float)height;
                DrawBuildUI();
                if (menu_open) DrawMenu();
                else if (show_ball) DrawBall((float)width, (float)height);
                BrightenIcons();
                g_icon_slot_n = 0;
                memcpy(g_icon_slots, g_icon_next, sizeof(IconSlot) * g_icon_next_n);
                g_icon_slot_n = g_icon_next_n;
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
    LOGI("=== native-lib v3.59 ballistic-aim nav-scroll new-icons (2026-12-23) ===");
    return JNI_VERSION_1_6;
}

// quyet dinh 1 lan luc cham xuong, giu nguyen toi khi nhac tay (tranh ket nut attack)
static bool TouchIsOurs(int action, float x, float y) {
    static bool ours = false;
    ImGuiIO& io = ImGui::GetIO();
    if (action == 0) {
        bool in_menu = menu_open && x >= g_menu_rect[0] && y >= g_menu_rect[1] &&
                       x <= g_menu_rect[2] && y <= g_menu_rect[3];
        bool in_build = g_build_panel[2] > 0.0f && x >= g_build_panel[0] && y >= g_build_panel[1] &&
                        x <= g_build_panel[2] && y <= g_build_panel[3];
        bool in_house = g_build_box[2] > 0.0f && x >= g_build_box[0] && y >= g_build_box[1] &&
                        x <= g_build_box[2] && y <= g_build_box[3];
        ours = in_menu || in_build || in_house || io.WantCaptureMouse || show_exit_confirm;
    }
    return ours;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_unity3d_player_UnityPlayerActivity_nativeOnTouch(JNIEnv*, jobject, jint action, jfloat x, jfloat y) {
    if (menu_disabled || !imgui_ready) return JNI_FALSE;
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(x, y);
    if (action == 0) io.AddMouseButtonEvent(0, true);
    else if (action == 1 || action == 3) io.AddMouseButtonEvent(0, false);
    return TouchIsOurs(action, x, y) ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL Java_com_andreo_terraria_MainActivity_startHook(JNIEnv*, jobject) {}
extern "C" JNIEXPORT jboolean JNICALL Java_com_andreo_terraria_MainActivity_nativeOnTouch(JNIEnv*, jobject, jint action, jfloat x, jfloat y) {
    if (menu_disabled || !imgui_ready) return JNI_FALSE;
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(x, y);
    if (action == 0) io.AddMouseButtonEvent(0, true);
    else if (action == 1 || action == 3) io.AddMouseButtonEvent(0, false);
    return TouchIsOurs(action, x, y) ? JNI_TRUE : JNI_FALSE;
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
