/* Android: the achievement toast handed to the app, which draws it at the screen's own resolution (AchToastView).
 *
 * Why: the game renders at the "Resolution scale" lines (540 in Performance) and the screen enlarges the picture,
 * so a card drawn into the back buffer (d3d9/ach_toast.c) came out soft and small on a phone.
 * What it does: ach_toast_push calls usf_app_toast first; on Android it calls the game activity's
 * onAchievement(byte[] title, byte[] desc, byte[] icon, boolean gold, int lang) through SDL's JNI environment (the
 * texts as UTF-8 bytes: NewStringUTF wants modified UTF-8 and aborts on a bad byte under CheckJNI) and returns 1, so
 * the runtime's own toast is not drawn: on Android nothing of the toast touches the game's frame (no device call),
 * like the touch controls (the user saw the game's picture glitch under the back-buffer one). Without the method
 * (another activity) the unlock is only logged. USF_ACH_TOAST=runtime returns 0: the runtime draws its toast into
 * the back buffer as on the PC (tests). One JNI call per unlock; nothing when idle.
 * What it does not do: anything off Android (it returns 0 there).
 */
int usf_app_toast(const char *title, const char *desc, const char *icon, int gold, int lang);

#ifndef __ANDROID__
int usf_app_toast(const char *title, const char *desc, const char *icon, int gold, int lang) {
    (void)title; (void)desc; (void)icon; (void)gold; (void)lang;
    return 0;
}
#else
#include <jni.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

static jbyteArray bytes(JNIEnv *e, const char *s) {
    if (!s) s = "";
    jsize n = (jsize)strlen(s);
    jbyteArray a = (*e)->NewByteArray(e, n);
    if (a) (*e)->SetByteArrayRegion(e, a, 0, n, (const jbyte *)s);
    return a;
}

int usf_app_toast(const char *title, const char *desc, const char *icon, int gold, int lang) {
    static int off = -1;
    if (off < 0) { const char *v = getenv("USF_ACH_TOAST"); off = v && !strcmp(v, "runtime"); }
    if (off) return 0;
    JNIEnv *e = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jobject act = e ? (jobject)SDL_GetAndroidActivity() : NULL;
    if (!act) { fprintf(stderr, "usf: toast: no activity, not shown\n"); return 1; }
    int ok = 0;
    jclass cls = (*e)->GetObjectClass(e, act);
    jmethodID m = cls ? (*e)->GetMethodID(e, cls, "onAchievement", "([B[B[BZI)V") : NULL;
    if ((*e)->ExceptionCheck(e)) { (*e)->ExceptionClear(e); m = NULL; }
    if (m) {
        jbyteArray t = bytes(e, title), d = bytes(e, desc), i = bytes(e, icon);
        if (t && d && i) (*e)->CallVoidMethod(e, act, m, t, d, i, (jboolean)(gold != 0), (jint)lang);
        ok = t && d && i && !(*e)->ExceptionCheck(e);
        if ((*e)->ExceptionCheck(e)) (*e)->ExceptionClear(e);
        if (t) (*e)->DeleteLocalRef(e, t);
        if (d) (*e)->DeleteLocalRef(e, d);
        if (i) (*e)->DeleteLocalRef(e, i);
    }
    if (cls) (*e)->DeleteLocalRef(e, cls);
    (*e)->DeleteLocalRef(e, act);
    fprintf(stderr, "usf: toast: %s\n", ok ? "handed to the app (AchToastView)" : "the app has no onAchievement: not shown");
    return 1;
}
#endif
