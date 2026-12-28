#include <jni.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>

#include "ines.h"
#include "patcher.h"
#include "video_enhance.h"
#include "ct2_mod.h"
#include "ct2_hud.h"
#include "ct2_replay.h"
#include "nes_runtime.h"

#include <stdlib.h>
#include <string.h>

#define LOG_TAG "CT2Recomp"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

static ct2_nes_t g_nes;
static ct2_mod_t g_mod;
static ct2_replay_t g_replay;
static bool g_initialized = false;
static ct2_video_filter_t g_filter = CT2_FILTER_SCALE2X;
static ct2_palette_mode_t g_palette = CT2_PALETTE_VIBRANT;
static bool g_crop_overscan = true;
static bool g_hud_enabled = false;
static uint8_t g_live_input = 0;

JNIEXPORT void JNICALL
Java_com_ct2recomp_app_MainActivity_nativeInit(JNIEnv *env, jobject thiz) {
    (void)env; (void)thiz;
    if (!g_initialized) {
        ct2_nes_init(&g_nes);
        ct2_mod_init(&g_mod);
        ct2_replay_init(&g_replay);
        ct2_nes_set_palette(&g_nes, g_palette);
        g_initialized = true;
    }
}

JNIEXPORT void JNICALL
Java_com_ct2recomp_app_MainActivity_nativeSetVideoOptions(
        JNIEnv *env, jobject thiz, jint filterMode, jint paletteMode, jboolean cropOverscan) {
    (void)env; (void)thiz;
    g_filter = (ct2_video_filter_t)(filterMode % 3);
    g_palette = (ct2_palette_mode_t)(paletteMode % 3);
    g_crop_overscan = (cropOverscan != JNI_FALSE);
    if (g_initialized) {
        ct2_nes_set_palette(&g_nes, g_palette);
    }
}

JNIEXPORT void JNICALL
Java_com_ct2recomp_app_MainActivity_nativeSetHudEnabled(JNIEnv *env, jobject thiz, jboolean enabled) {
    (void)env; (void)thiz;
    g_hud_enabled = (enabled != JNI_FALSE);
}

JNIEXPORT jstring JNICALL
Java_com_ct2recomp_app_MainActivity_nativeLoadRosterJson(JNIEnv *env, jobject thiz, jbyteArray jsonBytes) {
    (void)thiz;
    if (!g_initialized) {
        ct2_nes_init(&g_nes);
        ct2_mod_init(&g_mod);
        ct2_replay_init(&g_replay);
        g_initialized = true;
    }
    if (!jsonBytes) {
        ct2_mod_init(&g_mod);
        return NULL;
    }
    jsize len = (*env)->GetArrayLength(env, jsonBytes);
    jbyte *ptr = (*env)->GetByteArrayElements(env, jsonBytes, NULL);
    if (!ptr) return (*env)->NewStringUTF(env, "Failed to read roster JSON");

    char err[256] = {0};
    bool ok = ct2_mod_load_json((const char *)ptr, (size_t)len, &g_mod, err, sizeof(err));
    (*env)->ReleaseByteArrayElements(env, jsonBytes, ptr, JNI_ABORT);
    if (!ok) {
        LOGE("Roster JSON error: %s", err);
        return (*env)->NewStringUTF(env, err);
    }
    if (g_nes.rom_loaded) {
        ct2_mod_apply_rom(&g_mod, &g_nes);
    }
    LOGI("Roster mod loaded: %s (%zu players, %zu rom patches)",
         g_mod.name, g_mod.player_count, g_mod.rom_patch_count);
    return NULL;
}

JNIEXPORT jboolean JNICALL
Java_com_ct2recomp_app_MainActivity_nativeToggleReplay(JNIEnv *env, jobject thiz) {
    (void)env; (void)thiz;
    if (!g_initialized || !g_nes.rom_loaded) return JNI_FALSE;
    if (g_replay.replaying) {
        ct2_replay_stop(&g_replay, &g_nes);
        return JNI_FALSE;
    }
    return ct2_replay_start(&g_replay, &g_nes) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jstring JNICALL
Java_com_ct2recomp_app_MainActivity_nativeLoadRom(
        JNIEnv *env, jobject thiz, jbyteArray romBytes, jbyteArray patchBytes) {
    (void)thiz;
    if (!g_initialized) {
        ct2_nes_init(&g_nes);
        ct2_mod_init(&g_mod);
        ct2_replay_init(&g_replay);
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
    ct2_nes_set_palette(&g_nes, g_palette);
    ct2_mod_apply_rom(&g_mod, &g_nes);
    ct2_replay_reset(&g_replay);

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
    if (!g_initialized || !g_nes.rom_loaded) return 0;
    if (steps < 1) steps = 1;
    if (steps > 4) steps = 4;
    if (g_replay.replaying) steps = 1; /* Always play goal replays at crisp 1x speed */

    int16_t combined[CT2_AUDIO_BUF_CAP];
    size_t total = 0;

    for (int f = 0; f < steps; ++f) {
        uint8_t inp = g_live_input;
        if (g_replay.replaying) {
            if (!ct2_replay_step_input(&g_replay, &g_nes, &inp)) {
                inp = g_live_input;
            }
        } else {
            ct2_replay_record(&g_replay, &g_nes, inp);
        }
        ct2_nes_set_input(&g_nes, 0, inp);
        ct2_mod_tick_ram(&g_mod, &g_nes);
        ct2_nes_run_frame(&g_nes);

        for (size_t i = 0; i < g_nes.audio_samples && total < CT2_AUDIO_BUF_CAP; ++i) {
            combined[total++] = g_nes.audio_buf[i];
        }
    }

    int16_t pcm[CT2_AUDIO_BUF_CAP];
    size_t n = 0;
    if (steps == 1) {
        n = total;
        if (n > 0) memcpy(pcm, combined, n * sizeof(int16_t));
    } else if (total > 0) {
        n = total / (size_t)steps;
        for (size_t i = 0; i < n; ++i) {
            int32_t acc = 0;
            size_t base = i * (size_t)steps;
            for (int k = 0; k < steps; ++k) acc += combined[base + (size_t)k];
            pcm[i] = (int16_t)(acc / steps);
        }
    }

    if (surface != NULL) {
        ANativeWindow *win = ANativeWindow_fromSurface(env, surface);
        if (win) {
            int crop_y = g_crop_overscan ? 8 : 0;
            int src_h  = g_crop_overscan ? (CT2_SCREEN_H - 16) : CT2_SCREEN_H;
            int out_w  = CT2_SCREEN_W * 2;
            int out_h  = src_h * 2;

            ANativeWindow_setBuffersGeometry(win, out_w, out_h, WINDOW_FORMAT_RGBA_8888);
            ANativeWindow_Buffer buf;
            if (ANativeWindow_lock(win, &buf, NULL) == 0) {
                const uint32_t *src = &g_nes.framebuffer[crop_y * CT2_SCREEN_W];
                ct2_video_upscale_2x(src, CT2_SCREEN_W, src_h,
                                     (uint32_t *)buf.bits, buf.stride,
                                     g_filter, true);
                if (g_hud_enabled || g_replay.replaying) {
                    ct2_hud_draw(&g_nes, &g_mod, g_replay.replaying,
                                 (uint32_t *)buf.bits, out_w, out_h, buf.stride, true);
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
    if (ok) ct2_replay_reset(&g_replay);
    return ok ? JNI_TRUE : JNI_FALSE;
}
