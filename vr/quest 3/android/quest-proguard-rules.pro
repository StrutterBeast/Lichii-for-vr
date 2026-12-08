# Native code looks this callback up by name (GetStaticMethodID), which R8 cannot see.
# Add this file to the app's proguardFiles, or paste it into proguard-rules.pro.
-keep class dev.lichii.quest.QuestBridge {
    static void onHostTerminated();
}
