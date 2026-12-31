/*
 * The Android executor of the chrome protocol (docs/CHROME_PROTOCOL.md), C
 * side. The surfaces are Views, made and painted by ChromeSurfaces.java on the
 * UI thread; this file carries the messages.
 *
 *   to Java     a JNI call from the frame thread, its arguments copied into
 *               Java arrays. Java posts them on and returns.
 *   from Java   the UI thread appends to the queue below and the frame thread
 *               takes from it, both under the one lock, held for a copy.
 *
 * An app older than this library has no ChromeSurfaces. That is asked for by
 * name, and its absence answers as a platform that can open nothing.
 */


#include "platform/platform_android_jni.h"
#include "platform/platform_window.h"
#include "ui/torirs_chrome_bake.h"
#include "ui/torirs_chrome_picture.h"
#include "ui/uitree_debug_overlay.h"

#include <assert.h>
#include <pthread.h>
#include <string.h>

#define CHROME_QUEUE_MAX 128
#define CHROME_WANT_WORDS 7

/** A report without the text: nothing here types yet. */
struct ChromeQueued
{
    int message;
    int kind;
    uint32_t id;
    int x;
    int y;
    int window_x;
    int window_y;
    int w;
    int h;
    uint32_t time_ms;
};

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static struct ChromeQueued g_queue[CHROME_QUEUE_MAX];
static int g_queue_count;
static struct ToriRSChromeFacts g_facts;
static int g_facts_new;

/* The frame thread's: the ChromeSurfaces object and its methods. */
static struct
{
    jobject object;
    jmethodID open;
    jmethodID face;
    jmethodID surfaces;
    jmethodID picture;
    jmethodID image;
    jmethodID close;
    /** A bit per face Java has. */
    uint32_t faces;
} g_java;

/* ---- from the UI thread -------------------------------------------------- */

JNIEXPORT void JNICALL
Java_com_torirs_client_ChromeSurfaces_nativeReport(
    JNIEnv* env, jobject thiz, jint message, jint id, jint kind, jint x, jint y, jint window_x,
    jint window_y, jint w, jint h, jint time)
{
    struct ChromeQueued const now = { message,  kind, (uint32_t)id, x, y, window_x,
                                      window_y, w,    h,            (uint32_t)time };
    struct ChromeQueued* last;

    (void)env;
    (void)thiz;
    pthread_mutex_lock(&g_lock);
    last = g_queue_count > 0 ? &g_queue[g_queue_count - 1] : NULL;
    /* A finger moves more often than a frame is drawn: only where it is now
     * matters. */
    if( message == TORIRS_CHROME_REPORT_INPUT && kind == TORIRS_CHROME_INPUT_MOVE && last &&
        last->message == message && last->kind == kind && last->id == (uint32_t)id )
        *last = now;
    /* Full means the client has not asked for a long time (it is loading). A
     * press that loses its release is ended by the link. */
    else if( g_queue_count < CHROME_QUEUE_MAX )
        g_queue[g_queue_count++] = now;
    pthread_mutex_unlock(&g_lock);
}

JNIEXPORT void JNICALL
Java_com_torirs_client_ChromeSurfaces_nativeFacts(JNIEnv* env, jobject thiz, jintArray array)
{
    jint v[9];
    struct ToriRSChromeFacts facts;

    (void)thiz;
    assert((*env)->GetArrayLength(env, array) == 9);
    (*env)->GetIntArrayRegion(env, array, 0, 9, v);
    memset(&facts, 0, sizeof(facts));
    facts.window_w = v[0];
    facts.window_h = v[1];
    facts.dp_milli = v[2];
    facts.safe_left = v[3];
    facts.safe_top = v[4];
    facts.safe_right = v[5];
    facts.safe_bottom = v[6];
    facts.cutout = v[7];
    facts.keyboard_h = v[8];
    facts.touch = 1;
    facts.dark = 1;
    facts.roles = 1u << TORIRS_CHROME_ROLE_RAIL | 1u << TORIRS_CHROME_ROLE_PAGE |
                  1u << TORIRS_CHROME_ROLE_HANDLE | 1u << TORIRS_CHROME_ROLE_CARD;
    pthread_mutex_lock(&g_lock);
    g_facts = facts;
    g_facts_new = 1;
    pthread_mutex_unlock(&g_lock);
}

/* ---- the executor, on the frame thread ----------------------------------- */

static JNIEnv*
chrome_env(void)
{
    JNIEnv* env = PlatformAndroidJni_FrameEnv();

    assert(env);
    return env;
}

/** A Java exception here is a bug in ChromeSurfaces: end loudly, with its
 *  stack in the log. */
static void
chrome_check(JNIEnv* env)
{
    if( !(*env)->ExceptionCheck(env) )
        return;
    (*env)->ExceptionDescribe(env);
    (*env)->FatalError(env, "ChromeSurfaces threw");
}

static jintArray
chrome_ints(JNIEnv* env, int32_t const* words, int count)
{
    jintArray array = (*env)->NewIntArray(env, count);

    assert(array);
    (*env)->SetIntArrayRegion(env, array, 0, count, (jint const*)words);
    return array;
}

static void
chrome_surfaces(void* user, struct ToriRSChromeSurfaceWant const* wants, int count)
{
    JNIEnv* env = chrome_env();
    int32_t words[TORIRS_CHROME_SURFACE_MAX * CHROME_WANT_WORDS];
    jclass string_class;
    jobjectArray titles;
    jintArray array;

    (void)user;
    if( !g_java.object )
        return;
    string_class = (*env)->FindClass(env, "java/lang/String");
    assert(string_class);
    titles = (*env)->NewObjectArray(env, count, string_class, NULL);
    assert(titles);
    for( int i = 0; i < count; i++ )
    {
        jstring title = (*env)->NewStringUTF(env, wants[i].title);
        int32_t* at = words + i * CHROME_WANT_WORDS;

        at[0] = (int32_t)wants[i].id;
        at[1] = wants[i].role;
        at[2] = wants[i].x;
        at[3] = wants[i].y;
        at[4] = wants[i].w;
        at[5] = wants[i].h;
        at[6] = wants[i].z;
        (*env)->SetObjectArrayElement(env, titles, i, title);
        (*env)->DeleteLocalRef(env, title);
    }
    array = chrome_ints(env, words, count * CHROME_WANT_WORDS);
    (*env)->CallVoidMethod(env, g_java.object, g_java.surfaces, array, titles);
    chrome_check(env);
    (*env)->DeleteLocalRef(env, array);
    (*env)->DeleteLocalRef(env, titles);
    (*env)->DeleteLocalRef(env, string_class);
}

/** Hand over the fonts this picture is the first to draw in. */
static void
chrome_faces(JNIEnv* env, struct ToriRSChromePicture const* picture)
{
    int32_t const* args;
    int count;
    int at = 0;
    int op;

    while( (op = ToriRSChromePicture_Next(
                picture->words, picture->count, &at, &args, &count)) != 0 )
    {
        unsigned char const* ttf;
        int size;
        jbyteArray bytes;

        if( op != TORIRS_CHROME_OP_TEXT || g_java.faces & 1u << args[0] )
            continue;
        g_java.faces |= 1u << args[0];
        ttf = ToriRSChromeGlyphs_UiTtf(args[0], &size);
        bytes = (*env)->NewByteArray(env, size);
        assert(bytes);
        (*env)->SetByteArrayRegion(env, bytes, 0, size, (jbyte const*)ttf);
        (*env)->CallVoidMethod(env, g_java.object, g_java.face, (jint)args[0], bytes);
        chrome_check(env);
        (*env)->DeleteLocalRef(env, bytes);
    }
}

static void
chrome_picture(void* user, struct ToriRSChromePicture const* picture)
{
    JNIEnv* env = chrome_env();
    jintArray array;

    (void)user;
    if( !g_java.object )
        return;
    chrome_faces(env, picture);
    array = chrome_ints(env, picture->words, picture->count);
    (*env)->CallVoidMethod(env, g_java.object, g_java.picture, (jint)picture->surface, array);
    chrome_check(env);
    (*env)->DeleteLocalRef(env, array);
}

static void
chrome_image(void* user, struct ToriRSChromeImage const* image)
{
    JNIEnv* env = chrome_env();
    jintArray array;

    (void)user;
    if( !g_java.object )
        return;
    array = chrome_ints(env, (int32_t const*)image->argb, image->w * image->h);
    (*env)->CallVoidMethod(
        env, g_java.object, g_java.image, (jint)image->id, (jint)image->w, (jint)image->h, array);
    chrome_check(env);
    (*env)->DeleteLocalRef(env, array);
}

static void
chrome_edit(void* user, struct ToriRSChromeEdit const* edit)
{
    (void)user;
    (void)edit;
}

static void
chrome_ask(void* user, struct ToriRSChromeAsk const* ask)
{
    (void)user;
    /* Nothing asks here yet; every ask still ends. */
    Java_com_torirs_client_ChromeSurfaces_nativeReport(
        NULL, NULL, TORIRS_CHROME_REPORT_ANSWER, (jint)ask->id, TORIRS_CHROME_ANSWER_CANNOT, 0, 0,
        0, 0, 0, 0, 0);
}

static int
chrome_take(void* user, struct ToriRSChromeReport* out)
{
    struct ChromeQueued q;
    int have = 0;

    (void)user;
    pthread_mutex_lock(&g_lock);
    if( g_facts_new )
    {
        g_facts_new = 0;
        memset(out, 0, sizeof(*out));
        out->message = TORIRS_CHROME_REPORT_FACTS;
        out->facts = g_facts;
        pthread_mutex_unlock(&g_lock);
        return 1;
    }
    if( g_queue_count > 0 )
    {
        have = 1;
        q = g_queue[0];
        g_queue_count--;
        memmove(g_queue, g_queue + 1, (size_t)g_queue_count * sizeof(g_queue[0]));
    }
    pthread_mutex_unlock(&g_lock);
    if( !have )
        return 0;
    memset(out, 0, sizeof(*out));
    out->message = q.message;
    out->id = q.id;
    out->kind = q.kind;
    out->x = q.x;
    out->y = q.y;
    out->window_x = q.window_x;
    out->window_y = q.window_y;
    out->w = q.w;
    out->h = q.h;
    out->time_ms = q.time_ms;
    return 1;
}

static void
chrome_close(void* user)
{
    JNIEnv* env = chrome_env();

    (void)user;
    if( !g_java.object )
        return;
    (*env)->CallVoidMethod(env, g_java.object, g_java.close);
    chrome_check(env);
    (*env)->DeleteGlobalRef(env, g_java.object);
    memset(&g_java, 0, sizeof(g_java));
}

/** The activity's way to its ChromeSurfaces, NULL in an app that has none. */
static jmethodID
chrome_getter(JNIEnv* env)
{
    jobject const activity = PlatformAndroidJni_Activity();
    jclass cls;
    jmethodID get;

    assert(activity);
    cls = (*env)->GetObjectClass(env, activity);
    get = (*env)->GetMethodID(env, cls, "chromeSurfaces", "()Ljava/lang/Object;");
    (*env)->DeleteLocalRef(env, cls);
    if( !get )
        (*env)->ExceptionClear(env);
    return get;
}

/** Find the app's ChromeSurfaces. Leaves g_java empty when it has none. */
static void
chrome_find(JNIEnv* env)
{
    jobject const activity = PlatformAndroidJni_Activity();
    jmethodID const get = chrome_getter(env);
    jclass cls;
    jobject local;

    if( !get )
        return;
    local = (*env)->CallObjectMethod(env, activity, get);
    chrome_check(env);
    assert(local);
    cls = (*env)->GetObjectClass(env, local);
    g_java.object = (*env)->NewGlobalRef(env, local);
    g_java.open = (*env)->GetMethodID(env, cls, "open", "()V");
    g_java.face = (*env)->GetMethodID(env, cls, "face", "(I[B)V");
    g_java.surfaces = (*env)->GetMethodID(env, cls, "surfaces", "([I[Ljava/lang/String;)V");
    g_java.picture = (*env)->GetMethodID(env, cls, "picture", "(I[I)V");
    g_java.image = (*env)->GetMethodID(env, cls, "image", "(III[I)V");
    g_java.close = (*env)->GetMethodID(env, cls, "close", "()V");
    chrome_check(env);
    (*env)->DeleteLocalRef(env, cls);
    (*env)->DeleteLocalRef(env, local);
}

int
PlatformAndroidChrome_AppHasSurfaces(struct PlatformWindow* platform)
{
    assert(platform);
    return chrome_getter(chrome_env()) != NULL;
}

struct ToriRSChromeExecutor
PlatformWindow_ChromeExecutor(struct PlatformWindow* platform)
{
    JNIEnv* env = chrome_env();
    struct ToriRSChromeExecutor const executor = {
        .surfaces = chrome_surfaces,
        .picture = chrome_picture,
        .image = chrome_image,
        .edit = chrome_edit,
        .ask = chrome_ask,
        .take = chrome_take,
        .close = chrome_close,
    };

    assert(platform);
    pthread_mutex_lock(&g_lock);
    g_queue_count = 0;
    g_facts_new = 0;
    pthread_mutex_unlock(&g_lock);
    chrome_find(env);
    if( !g_java.object )
        return executor;
    (*env)->CallVoidMethod(env, g_java.object, g_java.open);
    chrome_check(env);
    return executor;
}

/* ---- the dock ------------------------------------------------------------
 *
 * A desk makes room for the chrome beside the game (platform_window.h). A
 * phone has none to give: its chrome stands over the game, and the client,
 * told that this is a touch screen, asks for no strip.
 */

bool
PlatformWindow_ChromeRailOpen(struct PlatformWindow* platform, int width, char const* title)
{
    (void)platform;
    (void)width;
    (void)title;
    return false;
}

bool
PlatformWindow_ChromeOpen(struct PlatformWindow* platform, int width, int height, char const* title)
{
    (void)platform;
    (void)width;
    (void)height;
    (void)title;
    return false;
}

void
PlatformWindow_ChromeClose(struct PlatformWindow* platform)
{
    (void)platform;
}

int
PlatformWindow_ChromeRailWidth(struct PlatformWindow const* platform)
{
    (void)platform;
    return 0;
}

int
PlatformWindow_ChromePageWidth(struct PlatformWindow const* platform)
{
    (void)platform;
    return 0;
}
