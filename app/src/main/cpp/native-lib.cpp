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
#include <atomic>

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
EGLBoolean (*orig_eglSwapBuffersWithDamageKHR)(EGLDisplay, EGLSurface, EGLint*, EGLint) = nullptr;

static bool imgui_ready = false;
static bool menu_open = true;
static int current_tab = 0;
static bool is_hooked = false;

// Cờ chống vẽ đè 2 lần trong 1 frame (fix lỗi khung đỏ)
static std::atomic<bool> frame_rendered(false);

static pthread_mutex_t g_input_mutex = PTHREAD_MUTEX_INITIALIZER;
static float g_touch_x = 0.0f, g_touch_y = 0.0f;
static bool  g_touch_down = false;

static void init_imgui() {
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.Fonts->AddFontDefault();

    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding    = 4.0f;
    style.FrameRounding     = 2.0f;
    style.WindowBorderSize  = 1.0f;
    style.WindowPadding     = ImVec2(8, 8);
    ImVec4* colors = style.Colors;
    colors[ImGuiCol_WindowBg]              = ImVec4(0.08f, 0.10f, 0.14f, 0.95f);
    colors[ImGuiCol_Text]                  = ImVec4(0.95f, 0.96f, 0.98f, 1.00f);
    colors[ImGuiCol_CheckMark]             = ImVec4(0.30f, 0.65f, 1.00f, 1.00f);

    ImGui_ImplOpenGL3_Init("#version 300 es");
    imgui_ready = true;
    LOGI("=== IMGUI READY ===");
}

static void render_menu() {
    ImGuiIO& io = ImGui::GetIO();
    
    pthread_mutex_lock(&g_input_mutex);
    io.MousePos = ImVec2(g_touch_x, g_touch_y);
    io.MouseDown[0] = g_touch_down; // true khi đang chạm, false khi nhả
    pthread_mutex_unlock(&g_input_mutex);

    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();

    if (menu_open) {
        // Ghim vị trí menu ở góc trên trái (cách lề 50px)
        ImGui::SetNextWindowPos(ImVec2(50, 100), ImGuiCond_FirstUseEver);
        ImGui::SetNextWindowSize(ImVec2(500, 350), ImGuiCond_FirstUseEver);
        
        ImGui::Begin("Terraria Mod Menu", &menu_open, ImGuiWindowFlags_NoCollapse);
        
        ImGui::BeginChild("Tabs", ImVec2(100, 0), true);
        if (ImGui::Button("ESP", ImVec2(-1, 40))) current_tab = 0;
        if (ImGui::Button("Aim", ImVec2(-1, 40))) current_tab = 1;
        ImGui::EndChild();
        
        ImGui::SameLine();
        
        ImGui::BeginChild("Content", ImVec2(0, 0), true);
        if (current_tab == 0) {
            ImGui::Text("ESP Settings");
            ImGui::Separator();
            static bool esp_enabled = false;
            ImGui::Checkbox("ESP Enabled", &esp_enabled);
        } else {
            ImGui::Text("Coming soon...");
        }
        ImGui::EndChild();
        ImGui::End();
    }

    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

static EGLBoolean hook_eglSwapBuffers(EGLDisplay dpy, EGLSurface surf) {
    if (!orig_eglSwapBuffers) return EGL_FALSE;

    // Nếu hàm WithDamage đã vẽ rồi thì bỏ qua, tránh vẽ đè
    if (frame_rendered.exchange(true)) {
        return orig_eglSwapBuffers(dpy, surf);
    }

    if (!imgui_ready) init_imgui();
    
    if (imgui_ready && surf != EGL_NO_SURFACE) {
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
    
    frame_rendered = false; // Reset cờ cho frame tiếp theo
    return orig_eglSwapBuffers(dpy, surf);
}

static EGLBoolean hook_eglSwapBuffersWithDamageKHR(EGLDisplay dpy, EGLSurface surf, EGLint* rects, EGLint n_rects) {
    if (!orig_eglSwapBuffersWithDamageKHR) return EGL_FALSE;

    if (frame_rendered.exchange(true)) {
        return orig_eglSwapBuffersWithDamageKHR(dpy, surf, rects, n_rects);
    }

    if (!imgui_ready) init_imgui();
    
    if (imgui_ready && surf != EGL_NO_SURFACE) {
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
    
    frame_rendered = false;
    return orig_eglSwapBuffersWithDamageKHR(dpy, surf, rects, n_rects);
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
    shadowhook_hook_sym_name("libEGL.so", "eglSwapBuffersWithDamageKHR", (void*)hook_eglSwapBuffersWithDamageKHR, (void**)&orig_eglSwapBuffersWithDamageKHR);

    is_hooked = true;
    LOGI("=== DA CAI HOOK XONG ===");
}

extern "C" JNIEXPORT void JNICALL
Java_com_terraria_mod_MainActivity_nativeOnTouch(JNIEnv*, jobject, jint action, jfloat x, jfloat y) {
    pthread_mutex_lock(&g_input_mutex);
    g_touch_x = x;
    g_touch_y = y;
    if (action == 0) { // ACTION_DOWN
        g_touch_down = true;
    } else if (action == 1 || action == 3) { // ACTION_UP hoặc CANCEL
        g_touch_down = false; // SỬA LỖI: Nhả chuột ngay lập tức
    }
    pthread_mutex_unlock(&g_input_mutex);
}
