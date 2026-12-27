#include <jni.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>

#include "ines.h"
#include "patcher.h"
#include "nes_runtime.h"

#include <stdlib.h>
#include <string.h>

#define LOG_TAG "CT2Recomp"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

static ct2_nes_t g_nes;
static bool g_initialized = false;

JNIEXPORT void JNICALL
Java_com_ct2recomp_app_MainActivity_nativeInit(JNIEnv *env, jobject thiz) {
    (void)env; (void)thiz;
    if (!g_initialized) {
        ct2_nes_init(&g_nes);
        g_initialized = true;
    }
}

JNIEXPORT jstring JNICALL
Java_com_ct2recomp_app_MainActivity_nativeLoadRom(
        JNIEnv *env, jobject thiz, jbyteArray romBytes, jbyteArray patchBytes) {
    (void)thiz;
    if (!g_initialized) {
        ct2_nes_init(&g_nes);
        g_initialized = true;
    }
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

    bool loaded = ct2_nes_load_rom(&g_nes, &rom);
    ct2_ines_free(&rom);
    if (!loaded) {
        return (*env)->NewStringUTF(env, "Failed to initialize NES runtime");
    }

    LOGI("ROM loaded successfully (mapper=%u, prg=%zuKB, chr=%zuKB)",
         g_nes.rom.mapper, g_nes.rom.prg_size / 1024u, g_nes.rom.chr_size / 1024u);
    return NULL; /* NULL = success */
}

JNIEXPORT void JNICALL
Java_com_ct2recomp_app_MainActivity_nativeSetInput(JNIEnv *env, jobject thiz, jint buttons) {
    (void)env; (void)thiz;
    ct2_nes_set_input(&g_nes, 0, (uint8_t)(buttons & 0xFF));
}

JNIEXPORT jint JNICALL
Java_com_ct2recomp_app_MainActivity_nativeRunFrame(
        JNIEnv *env, jobject thiz, jobject surface, jshortArray audioOut) {
    (void)thiz;
    if (!g_initialized || !g_nes.rom_loaded) return 0;

    ct2_nes_run_frame(&g_nes);

    if (surface != NULL) {
        ANativeWindow *win = ANativeWindow_fromSurface(env, surface);
        if (win) {
            ANativeWindow_setBuffersGeometry(win, CT2_SCREEN_W, CT2_SCREEN_H, WINDOW_FORMAT_RGBA_8888);
            ANativeWindow_Buffer buf;
            if (ANativeWindow_lock(win, &buf, NULL) == 0) {
                uint32_t *dst = (uint32_t *)buf.bits;
                for (int y = 0; y < CT2_SCREEN_H; ++y) {
                    const uint32_t *src_row = &g_nes.framebuffer[y * CT2_SCREEN_W];
                    uint32_t *dst_row = &dst[y * buf.stride];
                    for (int x = 0; x < CT2_SCREEN_W; ++x) {
                        /* Convert 0xFFRRGGBB -> ABGR8888 (little-endian RGBA_8888) */
                        uint32_t c = src_row[x];
                        uint32_t r = (c >> 16) & 0xFFu;
                        uint32_t g = (c >> 8) & 0xFFu;
                        uint32_t b = c & 0xFFu;
                        dst_row[x] = 0xFF000000u | (b << 16) | (g << 8) | r;
                    }
                }
                ANativeWindow_unlockAndPost(win);
            }
            ANativeWindow_release(win);
        }
    }

    jsize max_samples = audioOut ? (*env)->GetArrayLength(env, audioOut) : 0;
    jsize count = (jsize)g_nes.audio_samples;
    if (count > max_samples) count = max_samples;
    if (audioOut && count > 0) {
        (*env)->SetShortArrayRegion(env, audioOut, 0, count, (const jshort *)g_nes.audio_buf);
    }
    return count;
}

JNIEXPORT jboolean JNICALL
Java_com_ct2recomp_app_MainActivity_nativeSaveState(JNIEnv *env, jobject thiz, jstring path) {
    (void)thiz;
    const char *cpath = (*env)->GetStringUTFChars(env, path, NULL);
    bool ok = ct2_nes_save_state_file(&g_nes, cpath);
    (*env)->ReleaseStringUTFChars(env, path, cpath);
    return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_ct2recomp_app_MainActivity_nativeLoadState(JNIEnv *env, jobject thiz, jstring path) {
    (void)thiz;
    const char *cpath = (*env)->GetStringUTFChars(env, path, NULL);
    bool ok = ct2_nes_load_state_file(&g_nes, cpath);
    (*env)->ReleaseStringUTFChars(env, path, cpath);
    return ok ? JNI_TRUE : JNI_FALSE;
}
