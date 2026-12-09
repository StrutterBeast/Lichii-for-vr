// SPDX-License-Identifier: GPL-3.0-or-later
// JNI for io.github.zortos293.lichii.quest.QuestBridge (compiled only with -DLICHII_QUEST=ON).
#include <jni.h>
#include <memory>
#include <mutex>
#include <thread>

#include "xr_app.h"

namespace {
std::mutex g_mutex;
std::unique_ptr<lq::XrApp> g_app;
std::thread g_thread;
jobject g_activity = nullptr;
lq::JavaCallbacks g_cb;
}  // namespace

extern "C" {

JNIEXPORT jboolean JNICALL Java_io_github_zortos293_lichii_quest_QuestBridge_nativeStart(
    JNIEnv* env, jclass clazz, jobject activity, jint start_preset, jint max_preset) {
    std::lock_guard lock(g_mutex);
    if (g_app) return JNI_TRUE;

    env->GetJavaVM(&g_cb.vm);
    // Look the class/methods up here, on a Java thread: FindClass from the XR thread would
    // use the system class loader and miss app classes.
    g_cb.bridge_class = static_cast<jclass>(env->NewGlobalRef(clazz));
    g_cb.on_surface = env->GetStaticMethodID(clazz, "onXrSurface", "(Landroid/view/Surface;)V");
    g_cb.on_exit = env->GetStaticMethodID(clazz, "onExitRequested", "()V");
    g_cb.on_mode = env->GetStaticMethodID(clazz, "onModeChanged", "(I)V");
    g_cb.on_failed = env->GetStaticMethodID(clazz, "onXrInitFailed", "()V");
    g_cb.on_exiting = env->GetStaticMethodID(clazz, "onXrHostExiting", "()V");
    if (!g_cb.on_surface || !g_cb.on_exit || !g_cb.on_mode || !g_cb.on_failed ||
        !g_cb.on_exiting) {
        // Almost always R8 stripping the callbacks (see @Keep on QuestBridge).
        env->DeleteGlobalRef(g_cb.bridge_class);
        g_cb = {};
        return JNI_FALSE;
    }

    g_activity = env->NewGlobalRef(activity);
    g_app = std::make_unique<lq::XrApp>(g_activity, g_cb, lq::GetLichiiBridge(),
                                        static_cast<lq::PresetId>(start_preset),
                                        static_cast<lq::PresetId>(max_preset));
    g_thread = std::thread([] { g_app->Run(); });
    return JNI_TRUE;
}

JNIEXPORT jint JNICALL Java_io_github_zortos293_lichii_quest_QuestBridge_nativeStop(JNIEnv* env,
                                                                                 jclass) {
    std::lock_guard lock(g_mutex);
    if (!g_app) return -1;
    g_app->RequestExit();
    if (g_thread.joinable()) g_thread.join();
    const jint preset = g_app->CurrentPreset();
    g_app.reset();
    env->DeleteGlobalRef(g_activity);
    env->DeleteGlobalRef(g_cb.bridge_class);
    g_activity = nullptr;
    g_cb = {};
    return preset;  // Kotlin saves it so the next game boots at the level that worked
}

JNIEXPORT void JNICALL Java_io_github_zortos293_lichii_quest_QuestBridge_nativeApplyBootPreset(
    JNIEnv*, jclass) {
    std::lock_guard lock(g_mutex);  // keeps g_app alive; nativeStop holds it while tearing down
    if (g_app) g_app->ApplyBootPreset();
}

JNIEXPORT void JNICALL Java_io_github_zortos293_lichii_quest_QuestBridge_nativeSurfaceReleased(
    JNIEnv*, jclass) {
    if (g_app) g_app->NotifySurfaceReleased();
}

JNIEXPORT void JNICALL Java_io_github_zortos293_lichii_quest_QuestBridge_nativeSetGamepadConnected(
    JNIEnv*, jclass, jboolean connected) {
    if (g_app) g_app->SetGamepadConnected(connected == JNI_TRUE);
}

JNIEXPORT void JNICALL Java_io_github_zortos293_lichii_quest_QuestBridge_nativeGamepadActivity(
    JNIEnv*, jclass) {
    if (g_app) g_app->NotifyGamepadActivity();
}

JNIEXPORT void JNICALL Java_io_github_zortos293_lichii_quest_QuestBridge_nativeSetModeLock(
    JNIEnv*, jclass, jint lock) {
    if (g_app) g_app->SetModeLock(lock);
}

JNIEXPORT jint JNICALL Java_io_github_zortos293_lichii_quest_QuestBridge_nativeDefaultPreset(
    JNIEnv* env, jclass, jstring model) {
    const char* m = env->GetStringUTFChars(model, nullptr);
    const jint p = static_cast<jint>(lq::DefaultPresetForModel(m ? m : ""));
    if (m) env->ReleaseStringUTFChars(model, m);
    return p;
}

}  // extern "C"
