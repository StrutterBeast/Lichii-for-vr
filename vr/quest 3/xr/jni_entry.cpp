// JNI entry points for dev.lichii.quest.QuestBridge (rename to match Lichii's package if needed).
#include <jni.h>
#include <memory>
#include <thread>
#include "xr_app.h"

namespace {
JavaVM* g_vm = nullptr;
jobject g_activity = nullptr;
std::unique_ptr<lq::XrApp> g_app;
std::thread g_thread;
}  // namespace

extern "C" {

JNIEXPORT jboolean JNICALL Java_dev_lichii_quest_QuestBridge_nativeStart(JNIEnv* env, jclass,
                                                                       jobject activity,
                                                                       jint preset) {
    if (g_app) return JNI_TRUE;
    env->GetJavaVM(&g_vm);
    g_activity = env->NewGlobalRef(activity);
    g_app = std::make_unique<lq::XrApp>(g_vm, g_activity, lq::GetLichiiBridge(),
                                        static_cast<lq::PresetId>(preset));
    if (!g_app->Init()) {
        g_app.reset();
        env->DeleteGlobalRef(g_activity);
        g_activity = nullptr;
        return JNI_FALSE;
    }
    g_thread = std::thread([] {
        JNIEnv* tenv = nullptr;
        g_vm->AttachCurrentThread(&tenv, nullptr);  // the XR runtime calls back into Java
        g_app->Run();
        g_vm->DetachCurrentThread();
    });
    return JNI_TRUE;
}

JNIEXPORT void JNICALL Java_dev_lichii_quest_QuestBridge_nativeStop(JNIEnv* env, jclass) {
    if (!g_app) return;
    g_app->RequestExit();
    if (g_thread.joinable()) g_thread.join();
    g_app.reset();
    env->DeleteGlobalRef(g_activity);
    g_activity = nullptr;
}

JNIEXPORT void JNICALL Java_dev_lichii_quest_QuestBridge_nativeSetGamepadConnected(JNIEnv*, jclass,
                                                                                  jboolean c) {
    if (g_app) g_app->SetGamepadConnected(c == JNI_TRUE);
}

JNIEXPORT void JNICALL Java_dev_lichii_quest_QuestBridge_nativeGamepadActivity(JNIEnv*, jclass) {
    if (g_app) g_app->NotifyGamepadActivity();
}

JNIEXPORT void JNICALL Java_dev_lichii_quest_QuestBridge_nativeSetMaxPreset(JNIEnv*, jclass,
                                                                           jint p) {
    if (g_app) g_app->SetUserMaxPreset(static_cast<lq::PresetId>(p));
}

// -1 = automatic, 0 = always flat, 1 = always VR
JNIEXPORT void JNICALL Java_dev_lichii_quest_QuestBridge_nativeSetModeLock(JNIEnv*, jclass,
                                                                          jint lock) {
    if (g_app) g_app->SetModeLock(lock);
}

JNIEXPORT jint JNICALL Java_dev_lichii_quest_QuestBridge_nativeDefaultPreset(JNIEnv* env, jclass,
                                                                            jstring model) {
    const char* m = env->GetStringUTFChars(model, nullptr);
    const int p = static_cast<int>(lq::DefaultPresetForModel(m));
    env->ReleaseStringUTFChars(model, m);
    return p;
}

}  // extern "C"
