/* What the app's Java code calls in the runtime (com.fpww.volvisionmods.GameActivity). */
#ifdef __ANDROID__
#include <jni.h>
#include <stdint.h>

extern uint32_t g_frames;                                     /* frames presented */
void usf_touch_pad(int buttons, int lt, int rt, int lx, int ly, int rx, int ry, int present);

JNIEXPORT void JNICALL Java_com_fpww_volvisionmods_GameActivity_nativeSetPad(JNIEnv *e, jclass k, jint buttons, jint lt, jint rt, jint lx, jint ly, jint rx, jint ry, jint present) {
    (void)e; (void)k;
    usf_touch_pad(buttons, lt, rt, lx, ly, rx, ry, present);
}
JNIEXPORT jint JNICALL Java_com_fpww_volvisionmods_GameActivity_nativeFrames(JNIEnv *e, jclass k) {
    (void)e; (void)k;
    return (jint)g_frames;
}
#else
typedef int usf_android_app_unused;
#endif
