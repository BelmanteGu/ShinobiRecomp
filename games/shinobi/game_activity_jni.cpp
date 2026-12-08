// JNI side of games/shinobi/java/.../GameActivity.java (Android only):
//   nativeAchievementPoll()  the next "achievement unlocked" notice for the overlay, else null (achievements.cpp)
#if defined(__ANDROID__)
#include <jni.h>

#include <string>

namespace nx {
std::string shinobi_achievement_poll();  // achievements.cpp
}  // namespace nx

extern "C" JNIEXPORT jstring JNICALL Java_io_github_belmantegu_shinobirecomp_GameActivity_nativeAchievementPoll(JNIEnv* env,
                                                                                                                   jclass) {
    const std::string n = nx::shinobi_achievement_poll();
    return n.empty() ? nullptr : env->NewStringUTF(n.c_str());
}
#endif
