/*
 * The Android app's door to main(): v3's platform_android_jni.c for v4's own Activity
 * (app/src/main/java/com/torirs/v4/MainActivity.java), and no more than a measurement needs.
 *
 * All is read from the app's own files directory: args.txt, or the file that StartActivity names,
 * one argument a line; env.txt, one NAME=VALUE a line. What the client prints goes to the log (adb
 * logcat -s torirs4) and to v4.log there.
 */
#include "platform/platform_android.h"
#include "platform/platform_android_jni.h"
#include <android/log.h>
#include <android/native_window_jni.h>

#include <assert.h>
#include <jni.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define TAG "torirs4"
#define ARGS_MOST 32
/* Android gives a thread 1 MB, a desktop's main one 8. */
#define STACK_BYTES (8u << 20)

int
main(
    int argc,
    char** argv);

static pthread_t g_thread;
static int g_runs;
static JavaVM* g_vm;
static jobject g_activity;
static int g_pipe[2];
static char g_lines[ARGS_MOST][512];
static char* g_args[ARGS_MOST + 1];
static int g_arg_count;

/* ---- what is printed ---- */

static void*
copy_output_to_log(void* file)
{
    FILE* const from = fdopen(g_pipe[0], "r");
    char line[1024];

    assert(from);
    while( fgets(line, sizeof(line), from) )
    {
        __android_log_write(ANDROID_LOG_INFO, TAG, line);
        if( file )
            fputs(line, file);
        if( file )
            fflush(file);
    }
    return NULL;
}

static void
redirect_output_to_log(void)
{
    static int done;
    pthread_t thread;

    if( done )
        return;
    done = 1;
    if( pipe(g_pipe) != 0 )
        return;
    dup2(g_pipe[1], STDOUT_FILENO);
    dup2(g_pipe[1], STDERR_FILENO);
    pthread_create(&thread, NULL, copy_output_to_log, fopen("v4.log", "w"));
    pthread_detach(thread);
}

/* ---- the run ---- */

/* The file's lines without their ends, and not the empty ones or those that begin with '#'. */
static int
read_lines(
    char const* path,
    char lines[ARGS_MOST][512])
{
    FILE* const file = fopen(path, "r");
    int count = 0;

    while( file && count < ARGS_MOST && fgets(lines[count], 512, file) )
    {
        lines[count][strcspn(lines[count], "\r\n")] = '\0';
        count += lines[count][0] != '\0' && lines[count][0] != '#';
    }
    if( file )
        fclose(file);
    return count;
}

static void
read_environment(void)
{
    static char lines[ARGS_MOST][512];
    int const count = read_lines("env.txt", lines);

    for( int i = 0; i < count; i++ )
    {
        char* const value = strchr(lines[i], '=');

        if( !value )
            continue;
        *value = '\0';
        setenv(lines[i], value + 1, 1);
    }
}

static void*
run_client_thread(void* unused)
{
    int const code = main(g_arg_count, g_args);

    JNIEnv* env = NULL;

    __android_log_print(ANDROID_LOG_INFO, TAG, "main() returned %d", code);
    /* The app goes with the run: a measurement needs no key, which could reach another app. */
    if( (*g_vm)->AttachCurrentThread(g_vm, &env, NULL) != JNI_OK )
        return NULL;
    (*env)->CallVoidMethod(
        env,
        g_activity,
        (*env)->GetMethodID(env, (*env)->GetObjectClass(env, g_activity), "over", "()V"));
    (*g_vm)->DetachCurrentThread(g_vm);
    return NULL;
}

JNIEXPORT void JNICALL
Java_com_torirs_v4_MainActivity_nativeStart(
    JNIEnv* env,
    jobject self,
    jstring directory,
    jstring arguments_file)
{
    char const* const path = (*env)->GetStringUTFChars(env, directory, NULL);
    char const* arguments;
    pthread_attr_t attributes;

    assert(path);
    if( chdir(path) != 0 )
        __android_log_print(ANDROID_LOG_ERROR, TAG, "no directory %s", path);
    setenv("HOME", path, 1);
    (*env)->ReleaseStringUTFChars(env, directory, path);
    if( g_runs )
        return;
    redirect_output_to_log();
    read_environment();
    (*env)->GetJavaVM(env, &g_vm);
    g_activity = (*env)->NewGlobalRef(env, self); /* for good: a process has one run */
    arguments = (*env)->GetStringUTFChars(env, arguments_file, NULL);
    assert(arguments);
    g_arg_count = read_lines(arguments, g_lines) + 1;
    (*env)->ReleaseStringUTFChars(env, arguments_file, arguments);
    g_args[0] = TAG;
    for( int i = 1; i < g_arg_count; i++ )
        g_args[i] = g_lines[i - 1];
    PlatformAndroid_ResetForStart();
    pthread_attr_init(&attributes);
    pthread_attr_setstacksize(&attributes, STACK_BYTES);
    g_runs = pthread_create(&g_thread, &attributes, run_client_thread, NULL) == 0;
    pthread_attr_destroy(&attributes);
}

/* The thread must be gone before the activity is. */
JNIEXPORT void JNICALL
Java_com_torirs_v4_MainActivity_nativeStop(
    JNIEnv* env,
    jobject self)
{
    PlatformAndroid_RequestQuit();
    if( g_runs )
        pthread_join(g_thread, NULL);
    g_runs = 0;
}

JNIEXPORT void JNICALL
Java_com_torirs_v4_MainActivity_nativeSurface(
    JNIEnv* env,
    jobject self,
    jobject surface,
    jint width,
    jint height)
{
    static ANativeWindow* held;
    ANativeWindow* const next = surface ? ANativeWindow_fromSurface(env, surface) : NULL;

    PlatformAndroid_SetWindow(next, width, height);
    if( held )
        ANativeWindow_release(held);
    held = next;
}

JNIEXPORT void JNICALL
Java_com_torirs_v4_MainActivity_nativeDensity(
    JNIEnv* env,
    jobject self,
    jint density)
{
    PlatformAndroid_SetDensity(density);
}

JNIEXPORT void JNICALL
Java_com_torirs_v4_MainActivity_nativeForeground(
    JNIEnv* env,
    jobject self,
    jboolean is)
{
    PlatformAndroid_SetForeground(is);
}

/* What a finger, a key and a level are is v3's window's to say (platform_android.c), which is asked
 * by the game's thread. */
JNIEXPORT void JNICALL
Java_com_torirs_v4_MainActivity_nativeTouch(
    JNIEnv* env,
    jobject self,
    jint action,
    jint finger,
    jint x,
    jint y)
{
    PlatformAndroid_PostTouch(action, finger, x, y);
}

JNIEXPORT void JNICALL
Java_com_torirs_v4_MainActivity_nativeKey(
    JNIEnv* env,
    jobject self,
    jint code,
    jboolean down,
    jint character)
{
    PlatformAndroid_PostKey(code, down, character);
}

JNIEXPORT void JNICALL
Java_com_torirs_v4_MainActivity_nativeCovered(
    JNIEnv* env,
    jobject self,
    jint rows)
{
    PlatformAndroid_SetKeyboardInset(rows);
}

JNIEXPORT void JNICALL
Java_com_torirs_v4_MainActivity_nativeStatus(
    JNIEnv* env,
    jobject self,
    jint battery_percent,
    jboolean charging,
    jint network)
{
    PlatformAndroid_SetDeviceStatus(battery_percent, charging, network);
}

/* ---- what v3's window calls of the activity, from the game's thread ---- */

/* It is Java's for as long as it runs: attached once. */
static JNIEnv*
get_jni_env(void)
{
    JNIEnv* env = NULL;

    (void)(*g_vm)->AttachCurrentThread(g_vm, &env, NULL);
    assert(env);
    return env;
}

static jmethodID
find_method(
    JNIEnv* env,
    char const* name,
    char const* takes)
{
    jclass const of = (*env)->GetObjectClass(env, g_activity);
    jmethodID const id = (*env)->GetMethodID(env, of, name, takes);

    assert(id);
    (*env)->DeleteLocalRef(env, of); /* the thread never ends a Java call, which would do it */
    return id;
}

/* The plugins' window is drawn by Java (v3's platform_android_chrome.c). */
JNIEnv*
PlatformAndroidJni_FrameEnv(void)
{
    return get_jni_env();
}

jobject
PlatformAndroidJni_Activity(void)
{
    return g_activity;
}

void
PlatformAndroidJni_SetSoftKeyboard(int on)
{
    JNIEnv* const env = get_jni_env();

    (*env)->CallVoidMethod(
        env, g_activity, find_method(env, "showKeyboard", "(Z)V"), (jboolean)(on != 0));
}

void
PlatformAndroidJni_OpenUrl(char const* url)
{
    JNIEnv* const env = get_jni_env();
    jstring const text = (*env)->NewStringUTF(env, url);

    (*env)->CallVoidMethod(
        env, g_activity, find_method(env, "openPage", "(Ljava/lang/String;)V"), text);
    (*env)->DeleteLocalRef(env, text);
}

/* The tab of v3's older apps: here the plugins' window has a handle of its own. */
void
PlatformAndroidJni_ShowPluginTab(void)
{}

int
PlatformAndroidJni_RequestRestart(
    char const* const* args,
    int count)
{
    return 0;
}
