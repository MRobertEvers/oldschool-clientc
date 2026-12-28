#ifndef SRC_PLATFORM_PLATFORM_ANDROID_JNI_H
#define SRC_PLATFORM_PLATFORM_ANDROID_JNI_H

#include <jni.h>

/** The frame thread's JNIEnv, attached now if it was not. NULL before the
 *  activity started the client. */
JNIEnv*
PlatformAndroidJni_FrameEnv(void);

/** The activity, or NULL. The global ref is platform_android_jni.c's. */
jobject
PlatformAndroidJni_Activity(void);

#endif
