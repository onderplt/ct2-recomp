#include <jni.h>
#include <android/log.h>
#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <pthread.h>

#include "ines.h"
#include "patcher.h"
#include "video_enhance.h"
#include "ct2_mod.h"
#include "ct2_campaign.h"
#include "nes_runtime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LOG_TAG "CT2Recomp"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

static pthread_mutex_t g_mutex = PTHREAD_MUTEX_INITIALIZER;
static ct2_nes_t g_nes;
static ct2_mod_t g_mod;
static ct2_session_t g_session;
static bool g_initialized = false;
static ct2_video_filter_t g_filter = CT2_FILTER_SCALE2X;
static ct2_palette_mode_t g_palette = CT2_PALETTE_VIBRANT;
static bool g_crop_overscan = true;
static uint8_t g_live_input = 0;

/* Scratch buffer for 2x upscale (512x480) so we NEVER write out of bounds on ANativeWindow_Buffer */
static uint32_t g_scratch_fb[CT2_SCREEN_W * 2 * CT2_SCREEN_H * 2];
static ANativeWindow *g_last_win = NULL;
static int g_last_out_w = 0;
static int g_last_out_h = 0;

static void ensure_init_locked(void) {
    if (!g_initialized) {
        ct2_nes_init(&g_nes);
        ct2_mod_init(&g_mod);
        ct2_session_init(&g_session);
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
Java_com_ct2recomp_app_MainActivity_nativeLoadRosterJson(JNIEnv *env, jobject thiz, jbyteArray jsonBytes) {
    (void)thiz;
    pthread_mutex_lock(&g_mutex);
    ensure_init_locked();
    if (!jsonBytes) {
        ct2_mod_init(&g_mod);
        pthread_mutex_unlock(&g_mutex);
        return NULL;
    }
    jsize len = (*env)->GetArrayLength(env, jsonBytes);
    jbyte *ptr = (*env)->GetByteArrayElements(env, jsonBytes, NULL);
    if (!ptr) {
        pthread_mutex_unlock(&g_mutex);
        return (*env)->NewStringUTF(env, "Failed to read roster JSON");
    }

    char err[256] = {0};
    bool ok = ct2_mod_load_json((const char *)ptr, (size_t)len, &g_mod, err, sizeof(err));
    (*env)->ReleaseByteArrayElements(env, jsonBytes, ptr, JNI_ABORT);
    if (!ok) {
        LOGE("Roster JSON error: %s", err);
        pthread_mutex_unlock(&g_mutex);
        return (*env)->NewStringUTF(env, err);
    }
    if (g_nes.rom_loaded) {
        ct2_mod_apply_rom(&g_mod, &g_nes);
    }
    pthread_mutex_unlock(&g_mutex);
    return NULL;
}

JNIEXPORT jstring JNICALL
Java_com_ct2recomp_app_MainActivity_nativeLoadCampaignJson(JNIEnv *env, jobject thiz, jbyteArray jsonBytes) {
    (void)thiz;
    pthread_mutex_lock(&g_mutex);
    ensure_init_locked();
    if (!jsonBytes) {
        ct2_session_init(&g_session);
        pthread_mutex_unlock(&g_mutex);
        return NULL;
    }
    jsize len = (*env)->GetArrayLength(env, jsonBytes);
    jbyte *ptr = (*env)->GetByteArrayElements(env, jsonBytes, NULL);
    if (!ptr) {
        pthread_mutex_unlock(&g_mutex);
        return (*env)->NewStringUTF(env, "Failed to read campaign JSON");
    }

    char err[256] = {0};
    bool ok = ct2_campaign_load_json((const char *)ptr, (size_t)len, &g_session.campaign, err, sizeof(err));
    (*env)->ReleaseByteArrayElements(env, jsonBytes, ptr, JNI_ABORT);
    if (!ok) {
        LOGE("Campaign JSON error: %s", err);
        pthread_mutex_unlock(&g_mutex);
        return (*env)->NewStringUTF(env, err);
    }
    g_session.current_stage = 0;
    pthread_mutex_unlock(&g_mutex);
    return NULL;
}

JNIEXPORT void JNICALL
Java_com_ct2recomp_app_MainActivity_nativeSetModeStory(JNIEnv *env, jobject thiz) {
    (void)env; (void)thiz;
    pthread_mutex_lock(&g_mutex);
    ensure_init_locked();
    ct2_session_set_story(&g_session);
    pthread_mutex_unlock(&g_mutex);
}

JNIEXPORT void JNICALL
Java_com_ct2recomp_app_MainActivity_nativeSetModeExhibition(
        JNIEnv *env, jobject thiz, jint homeTeam, jint awayTeam, jboolean skipCutscenes) {
    (void)env; (void)thiz;
    pthread_mutex_lock(&g_mutex);
    ensure_init_locked();
    ct2_session_set_exhibition(&g_session, (uint8_t)homeTeam, (uint8_t)awayTeam, skipCutscenes != JNI_FALSE);
    pthread_mutex_unlock(&g_mutex);
}

JNIEXPORT void JNICALL
Java_com_ct2recomp_app_MainActivity_nativeSetModeCampaignStage(JNIEnv *env, jobject thiz, jint stageIdx) {
    (void)env; (void)thiz;
    pthread_mutex_lock(&g_mutex);
    ensure_init_locked();
    ct2_session_set_campaign_stage(&g_session, (size_t)(stageIdx < 0 ? 0 : stageIdx));
    pthread_mutex_unlock(&g_mutex);
}

JNIEXPORT jint JNICALL
Java_com_ct2recomp_app_MainActivity_nativeGetCampaignStageCount(JNIEnv *env, jobject thiz) {
    (void)env; (void)thiz;
    pthread_mutex_lock(&g_mutex);
    ensure_init_locked();
    jint n = (jint)g_session.campaign.stage_count;
    pthread_mutex_unlock(&g_mutex);
    return n;
}

JNIEXPORT jstring JNICALL
Java_com_ct2recomp_app_MainActivity_nativeGetCampaignInfo(JNIEnv *env, jobject thiz) {
    (void)thiz;
    pthread_mutex_lock(&g_mutex);
    ensure_init_locked();
    char buf[256];
    snprintf(buf, sizeof(buf), "%s (%zu stages)", g_session.campaign.title, g_session.campaign.stage_count);
    pthread_mutex_unlock(&g_mutex);
    return (*env)->NewStringUTF(env, buf);
}

JNIEXPORT jstring JNICALL
Java_com_ct2recomp_app_MainActivity_nativeGetStageSummary(JNIEnv *env, jobject thiz, jint stageIdx) {
    (void)thiz;
    pthread_mutex_lock(&g_mutex);
    ensure_init_locked();
    char buf[256];
    if (stageIdx < 0 || (size_t)stageIdx >= g_session.campaign.stage_count) {
        snprintf(buf, sizeof(buf), "Stage");
    } else {
        const ct2_campaign_stage_t *st = &g_session.campaign.stages[stageIdx];
        snprintf(buf, sizeof(buf), "Stage %d: %s (%s vs %s)",
                 stageIdx + 1, st->title, st->home_name, st->away_name);
    }
    pthread_mutex_unlock(&g_mutex);
    return (*env)->NewStringUTF(env, buf);
}

JNIEXPORT jstring JNICALL
Java_com_ct2recomp_app_MainActivity_nativeGetStageCutscene(JNIEnv *env, jobject thiz, jint stageIdx, jboolean isPost) {
    (void)thiz;
    pthread_mutex_lock(&g_mutex);
    ensure_init_locked();
    char buf[2048];
    buf[0] = '\0';
    if (stageIdx >= 0 && (size_t)stageIdx < g_session.campaign.stage_count) {
        const ct2_campaign_stage_t *st = &g_session.campaign.stages[stageIdx];
        const ct2_cutscene_line_t *lines = isPost ? st->post_cutscene : st->pre_cutscene;
        size_t count = isPost ? st->post_count : st->pre_count;
        size_t pos = 0;
        for (size_t i = 0; i < count && pos + 8 < sizeof(buf); ++i) {
            int w = snprintf(buf + pos, sizeof(buf) - pos, "%s|%s\n", lines[i].speaker, lines[i].text);
            if (w > 0) pos += (size_t)w;
        }
    }
    pthread_mutex_unlock(&g_mutex);
    return (*env)->NewStringUTF(env, buf);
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
    ct2_mod_apply_rom(&g_mod, &g_nes);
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

    int16_t combined[CT2_AUDIO_BUF_CAP];
    size_t total = 0;

    for (int f = 0; f < steps; ++f) {
        ct2_nes_set_input(&g_nes, 0, g_live_input);
        ct2_mod_tick_ram(&g_mod, &g_nes);
        ct2_session_tick_hooks(&g_session, &g_nes);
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
