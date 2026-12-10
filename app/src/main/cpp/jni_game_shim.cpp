// jni_game_shim.cpp
//
// Khi mod menu duoc patch vao game Terraria (com.and.games505.TerrariaPaid),
// khai bao native method se nam ngay trong activity co san cua game:
//   com.unity3d.player.UnityPlayerActivity
//   -> JNI can symbol: Java_com_unity3d_player_UnityPlayerActivity_*
//
// Ban test APK doc lap van dung symbol cu:
//   Java_com_andreo_terraria_MainActivity_*  (dinh nghia trong native-lib.cpp)
//
// File nay chi khai bao lai 2 ham goc (cung thu vien .so) va goi thong qua
// -> linker tu giai quyet, khong can sua native-lib.cpp.

#include <jni.h>

// Ham goc trong native-lib.cpp (cung thu vien libterraria_imgui.so)
extern "C" void
Java_com_andreo_terraria_MainActivity_startHook(JNIEnv*, jobject);

extern "C" jboolean
Java_com_andreo_terraria_MainActivity_nativeOnTouch(JNIEnv*, jobject, jint, jfloat, jfloat);

// --- Symbol cho ban patch vao game (com.unity3d.player.UnityPlayerActivity) ---
extern "C" JNIEXPORT void JNICALL
Java_com_unity3d_player_UnityPlayerActivity_startHook(JNIEnv* env, jobject thiz) {
    Java_com_andreo_terraria_MainActivity_startHook(env, thiz);
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_unity3d_player_UnityPlayerActivity_nativeOnTouch(JNIEnv* env, jobject thiz,
                                                          jint action, jfloat x, jfloat y) {
    return Java_com_andreo_terraria_MainActivity_nativeOnTouch(env, thiz, action, x, y);
}
