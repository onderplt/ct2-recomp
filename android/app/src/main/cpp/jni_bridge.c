#include <jni.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <pthread.h>

#include "ines.h"
#include "patcher.h"
#include "video_enhance.h"
#include "nes_runtime.h"

#include <stdlib.h>
#include <string.h>

#define LOG_TAG "CT2Recomp"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

static pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;
static ct2_nes_t g_nes;
static bool g_initialized = false;
static ct2_video_filter_t g_filter = CT2_FILTER_SCALE2X;
static ct2_palette_mode_t g_palette = CT2_PALETTE_VIBRANT;
static bool g_crop_overscan = true;
static uint8_t g_live_input = 0;

static uint32_t g_scratch_fb[CT2_SCREEN_W * 2 * CT2_SCREEN_H * 2];
static ANativeWindow *g_last_win = NULL;
static int g_last_out_w = 0;
static int g_last_out_h = 0;

static void ensure_init_locked(void) {
    if (!g_initialized) {
        ct2_nes_init(&g_nes);
        ct2_nes_set_palette(&g_nes, g_palette);
        g_initialized = true;
    }
}

JNIEXPORT void JNICALL
Java_com_ct2recomp_app_MainActivity_nativeInit(JNIEnv *env, jobject thiz) {
    (void)env; (void)thiz;
    pthread_mutex_lock(&g_mutex);
    ensure_init_locked();
    pthread_mutex_unlock(&g_mutex);
}

JNIEXPORT void JNICALL
Java_com_ct2recomp_app_MainActivity_nativeSetVideoOptions(
        JNIEnv *env, jobject thiz, jint filterMode, jint paletteMode, jboolean cropOverscan) {
    (void)env; (void)thiz;
    pthread_mutex_lock(&g_mutex);
    g_filter = (ct2_video_filter_t)(filterMode % 3);
    g_palette = (ct2_palette_mode_t)(paletteMode % 3);
    g_crop_overscan = (cropOverscan != JNI_FALSE);
    if (g_initialized) {
        ct2_nes_set_palette(&g_nes, g_palette);
    }
    pthread_mutex_unlock(&g_mutex);
}

JNIEXPORT jstring JNICALL
Java_com_ct2recomp_app_MainActivity_nativeLoadRom(
        JNIEnv *env, jobject thiz, jbyteArray romBytes, jbyteArray patchBytes) {
    (void)thiz;
    if (!romBytes) {
        return (*env)->NewStringUTF(env, "No ROM bytes provided");
    }

    jsize rom_len = (*env)->GetArrayLength(env, romBytes);
    jbyte *rom_ptr = (*env)->GetByteArrayElements(env, romBytes, NULL);
    if (!rom_ptr) return (*env)->NewStringUTF(env, "Failed to read ROM array");

    uint8_t *work_buf = (uint8_t *)malloc((size_t)rom_len);
    if (!work_buf) {
        (*env)->ReleaseByteArrayElements(env, romBytes, rom_ptr, JNI_ABORT);
        return (*env)->NewStringUTF(env, "Out of memory");
    }
    memcpy(work_buf, rom_ptr, (size_t)rom_len);
    size_t work_len = (size_t)rom_len;
    (*env)->ReleaseByteArrayElements(env, romBytes, rom_ptr, JNI_ABORT);

    char err[256] = {0};

    if (patchBytes != NULL) {
        jsize patch_len = (*env)->GetArrayLength(env, patchBytes);
        if (patch_len > 0) {
            jbyte *patch_ptr = (*env)->GetByteArrayElements(env, patchBytes, NULL);
            uint8_t *patched = NULL;
            size_t patched_len = 0;
            bool pok = ct2_patch_apply(work_buf, work_len,
                                       (const uint8_t *)patch_ptr, (size_t)patch_len,
                                       &patched, &patched_len, err, sizeof(err));
            (*env)->ReleaseByteArrayElements(env, patchBytes, patch_ptr, JNI_ABORT);
            free(work_buf);
            if (!pok) {
                LOGE("Patch failed: %s", err);
                return (*env)->NewStringUTF(env, err);
            }
            work_buf = patched;
            work_len = patched_len;
        }
    }

    ct2_rom_t rom;
    bool ok = ct2_ines_load_memory(work_buf, work_len, &rom, err, sizeof(err));
    free(work_buf);
    if (!ok) {
        LOGE("iNES load failed: %s", err);
        return (*env)->NewStringUTF(env, err);
    }

    pthread_mutex_lock(&g_mutex);
    ensure_init_locked();
    bool loaded = ct2_nes_load_rom(&g_nes, &rom);
    ct2_ines_free(&rom);
    if (!loaded) {
        pthread_mutex_unlock(&g_mutex);
        return (*env)->NewStringUTF(env, "Failed to initialize NES runtime");
    }
    ct2_nes_set_palette(&g_nes, g_palette);
    pthread_mutex_unlock(&g_mutex);

    LOGI("ROM loaded successfully (mapper=%u, prg=%zuKB, chr=%zuKB)",
         g_nes.rom.mapper, g_nes.rom.prg_size / 1024u, g_nes.rom.chr_size / 1024u);
    return NULL;
}

JNIEXPORT void JNICALL
Java_com_ct2recomp_app_MainActivity_nativeSetInput(JNIEnv *env, jobject thiz, jint buttons) {
    (void)env; (void)thiz;
    g_live_input = (uint8_t)(buttons & 0xFF);
}

JNIEXPORT jint JNICALL
Java_com_ct2recomp_app_MainActivity_nativeRunFrame(
        JNIEnv *env, jobject thiz, jobject surface, jint steps, jshortArray audioOut) {
    (void)thiz;
    pthread_mutex_lock(&g_mutex);
    if (!g_initialized || !g_nes.rom_loaded) {
        pthread_mutex_unlock(&g_mutex);
        return 0;
    }
    if (steps < 1) steps = 1;
    if (steps > 4) steps = 4;

    ct2_nes_set_input(&g_nes, 0, g_live_input);
    int16_t pcm[CT2_AUDIO_BUF_CAP];
    size_t n = ct2_nes_run_frames_audio(&g_nes, (int)steps, pcm, CT2_AUDIO_BUF_CAP);

    int crop_y = g_crop_overscan ? 8 : 0;
    int src_h  = g_crop_overscan ? (CT2_SCREEN_H - 16) : CT2_SCREEN_H;
    int out_w  = CT2_SCREEN_W * 2;
    int out_h  = src_h * 2;

    if (surface != NULL) {
        ct2_video_upscale_2x(&g_nes.framebuffer[crop_y * CT2_SCREEN_W], CT2_SCREEN_W, src_h,
                             g_scratch_fb, out_w, g_filter, true);
    }
    pthread_mutex_unlock(&g_mutex);

    if (surface != NULL) {
        ANativeWindow *win = ANativeWindow_fromSurface(env, surface);
        if (win) {
            if (win != g_last_win || g_last_out_w != out_w || g_last_out_h != out_h) {
                ANativeWindow_setBuffersGeometry(win, out_w, out_h, WINDOW_FORMAT_RGBA_8888);
                g_last_win = win;
                g_last_out_w = out_w;
                g_last_out_h = out_h;
            }
            ANativeWindow_Buffer buf;
            if (ANativeWindow_lock(win, &buf, NULL) == 0) {
                if (buf.bits != NULL && buf.width > 0 && buf.height > 0 && buf.stride > 0) {
                    int copy_w = (buf.width < out_w) ? buf.width : out_w;
                    int copy_h = (buf.height < out_h) ? buf.height : out_h;
                    uint32_t *dst = (uint32_t *)buf.bits;
                    for (int y = 0; y < copy_h; ++y) {
                        memcpy(&dst[y * buf.stride], &g_scratch_fb[y * out_w], (size_t)copy_w * sizeof(uint32_t));
                    }
                }
                ANativeWindow_unlockAndPost(win);
            }
            ANativeWindow_release(win);
        }
    }

    jsize max_samples = audioOut ? (*env)->GetArrayLength(env, audioOut) : 0;
    jsize count = (jsize)n;
    if (count > max_samples) count = max_samples;
    if (audioOut && count > 0) {
        (*env)->SetShortArrayRegion(env, audioOut, 0, count, (const jshort *)pcm);
    }
    return count;
}

JNIEXPORT jboolean JNICALL
Java_com_ct2recomp_app_MainActivity_nativeSaveState(JNIEnv *env, jobject thiz, jstring path) {
    (void)thiz;
    const char *cpath = (*env)->GetStringUTFChars(env, path, NULL);
    pthread_mutex_lock(&g_mutex);
    bool ok = ct2_nes_save_state_file(&g_nes, cpath);
    pthread_mutex_unlock(&g_mutex);
    (*env)->ReleaseStringUTFChars(env, path, cpath);
    return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_ct2recomp_app_MainActivity_nativeLoadState(JNIEnv *env, jobject thiz, jstring path) {
    (void)thiz;
    const char *cpath = (*env)->GetStringUTFChars(env, path, NULL);
    pthread_mutex_lock(&g_mutex);
    bool ok = ct2_nes_load_state_file(&g_nes, cpath);
    pthread_mutex_unlock(&g_mutex);
    (*env)->ReleaseStringUTFChars(env, path, cpath);
    return ok ? JNI_TRUE : JNI_FALSE;
}
