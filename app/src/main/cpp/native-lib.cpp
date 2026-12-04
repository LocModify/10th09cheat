#include <jni.h>
#include <android/log.h>
#include <jni.h>
#include <android/log.h>
#include <string>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "TerrariaMod", __VA_ARGS__)

__attribute__((constructor))
void on_library_load() {
    LOGI("=== LIB TERRARIA IMGUI DA DUOC NAP ===");
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_andreo_terraria_MainActivity_stringFromJNI(
        JNIEnv* env,
        jobject /* this */) {
    std::string hello = "Hello from C++";
    return env->NewStringUTF(hello.c_str());
}
