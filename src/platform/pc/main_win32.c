#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <mmsystem.h>
#include <xinput.h>

#include "ines.h"
#include "video_enhance.h"
#include "ct2_mod.h"
#include "ct2_hud.h"
#include "ct2_replay.h"
#include "nes_runtime.h"

#ifdef CT2_USE_STATIC_RECOMP
#include "recomp_prg.h"
#endif

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AUDIO_BUFFERS 4
#define AUDIO_BUF_SAMPLES 1024

static ct2_nes_t g_nes;
static ct2_mod_t g_mod;
static ct2_replay_t g_replay;
static bool g_running = true;
static bool g_hold_boost = false;
static bool g_hud_enabled = false;
static char g_roster_path[MAX_PATH] = {0};
static int  g_speed_idx = 0; /* 0=1x, 1=1.5x, 2=2x, 3=3x */
static const char  *k_speed_labels[4]  = { "1x", "1.5x", "2x", "3x" };
static ct2_video_filter_t g_filter     = CT2_FILTER_SCALE2X;
static ct2_palette_mode_t g_palette    = CT2_PALETTE_VIBRANT;
static bool g_crop_overscan            = true;
static const char  *k_filter_labels[3] = { "Sharp", "HD 2x", "CRT" };
static const char  *k_pal_labels[3]    = { "Vibrant", "Classic", "Warm" };
static uint32_t g_upscaled_fb[CT2_SCREEN_W * 2 * CT2_SCREEN_H * 2];

static char g_rom_path[MAX_PATH] = {0};
static char g_patch_path[MAX_PATH] = {0};
static int  g_save_slot = 1;
static const char *g_config_path   = "ct2_config.ini";
static const char *g_autosave_path = "ct2_autosave.state";
static const char *g_sram_path     = "ct2_save.sav";

static bool g_prev_lb = false;

/* WinMM waveOut audio */
static HWAVEOUT g_wave_out = NULL;
static WAVEHDR g_wave_hdrs[AUDIO_BUFFERS];
static int16_t g_wave_bufs[AUDIO_BUFFERS][AUDIO_BUF_SAMPLES];
static int g_wave_idx = 0;

static void get_slot_path(int slot, char *out, size_t cap) {
    snprintf(out, cap, "ct2_slot%d.state", slot);
}

static bool file_exists(const char *path) {
    if (!path || !path[0]) return false;
    DWORD attr = GetFileAttributesA(path);
    return (attr != INVALID_FILE_ATTRIBUTES) && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

static void save_config(void) {
    FILE *f = fopen(g_config_path, "w");
    if (!f) return;
    fprintf(f, "rom=%s\n", g_rom_path);
    fprintf(f, "patch=%s\n", g_patch_path);
    fprintf(f, "roster=%s\n", g_roster_path);
    fprintf(f, "slot=%d\n", g_save_slot);
    fclose(f);
}

static void load_config(void) {
    FILE *f = fopen(g_config_path, "r");
    if (!f) return;
    char line[MAX_PATH + 32];
    while (fgets(line, sizeof(line), f)) {
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        if (strncmp(line, "rom=", 4) == 0 && g_rom_path[0] == '\0') {
            snprintf(g_rom_path, sizeof(g_rom_path), "%s", line + 4);
        } else if (strncmp(line, "patch=", 6) == 0 && g_patch_path[0] == '\0') {
            snprintf(g_patch_path, sizeof(g_patch_path), "%s", line + 6);
        } else if (strncmp(line, "roster=", 7) == 0 && g_roster_path[0] == '\0') {
            snprintf(g_roster_path, sizeof(g_roster_path), "%s", line + 7);
        } else if (strncmp(line, "slot=", 5) == 0) {
            int s = atoi(line + 5);
            if (s >= 1 && s <= 5) g_save_slot = s;
        }
    }
    fclose(f);
}

static void update_title(HWND hwnd, const char *status) {
    if (!hwnd) return;
    char title[256];
    if (status && status[0]) {
        snprintf(title, sizeof(title), "CT2-Recomp [Slot %d | %s | %s | %s] — %s",
                 g_save_slot, k_speed_labels[g_speed_idx], k_filter_labels[g_filter], k_pal_labels[g_palette], status);
    } else {
        snprintf(title, sizeof(title), "CT2-Recomp [Slot %d | %s | %s | %s] — F2 Slot | F3 Speed | F4 HD | F6 Pal | F5/F7 Save/Load",
                 g_save_slot, k_speed_labels[g_speed_idx], k_filter_labels[g_filter], k_pal_labels[g_palette]);
    }
    SetWindowTextA(hwnd, title);
}

static void audio_init(void) {
    WAVEFORMATEX wfx;
    memset(&wfx, 0, sizeof(wfx));
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 1;
    wfx.nSamplesPerSec = CT2_AUDIO_RATE;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 2;
    wfx.nAvgBytesPerSec = CT2_AUDIO_RATE * 2;

    if (waveOutOpen(&g_wave_out, WAVE_MAPPER, &wfx, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        g_wave_out = NULL;
        return;
    }
    for (int i = 0; i < AUDIO_BUFFERS; ++i) {
        memset(&g_wave_hdrs[i], 0, sizeof(WAVEHDR));
        g_wave_hdrs[i].lpData = (LPSTR)g_wave_bufs[i];
        g_wave_hdrs[i].dwBufferLength = AUDIO_BUF_SAMPLES * sizeof(int16_t);
        waveOutPrepareHeader(g_wave_out, &g_wave_hdrs[i], sizeof(WAVEHDR));
        g_wave_hdrs[i].dwFlags |= WHDR_DONE;
    }
}

static void audio_submit(const int16_t *samples, size_t count) {
    if (!g_wave_out || count == 0) return;
    if (count > AUDIO_BUF_SAMPLES) count = AUDIO_BUF_SAMPLES;
    WAVEHDR *hdr = &g_wave_hdrs[g_wave_idx];
    if (!(hdr->dwFlags & WHDR_DONE)) return;
    memcpy(g_wave_bufs[g_wave_idx], samples, count * sizeof(int16_t));
    hdr->dwBufferLength = (DWORD)(count * sizeof(int16_t));
    waveOutWrite(g_wave_out, hdr, sizeof(WAVEHDR));
    g_wave_idx = (g_wave_idx + 1) % AUDIO_BUFFERS;
}

static void audio_shutdown(void) {
    if (!g_wave_out) return;
    waveOutReset(g_wave_out);
    for (int i = 0; i < AUDIO_BUFFERS; ++i) {
        waveOutUnprepareHeader(g_wave_out, &g_wave_hdrs[i], sizeof(WAVEHDR));
    }
    waveOutClose(g_wave_out);
    g_wave_out = NULL;
}

static bool open_file_dialog(HWND owner, const char *title, const char *filter, char *out, size_t out_cap) {
    OPENFILENAMEA ofn;
    memset(&ofn, 0, sizeof(ofn));
    out[0] = '\0';
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = owner;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = out;
    ofn.nMaxFile = (DWORD)out_cap;
    ofn.lpstrTitle = title;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    return GetOpenFileNameA(&ofn) != FALSE;
}

static bool prompt_rom_and_patch(HWND owner) {
    char new_rom[MAX_PATH] = {0};
    char new_patch[MAX_PATH] = {0};
    if (!open_file_dialog(owner, "Select Captain Tsubasa II (.nes) ROM",
                          "NES ROMs (*.nes)\0*.nes\0All Files (*.*)\0*.*\0",
                          new_rom, sizeof(new_rom))) {
        return false;
    }
    int ask = MessageBoxA(owner,
                          "Do you want to apply a language patch (.ips or .bps, e.g. Turkish/English)?\n(Your choice will be remembered for future launches.)",
                          "CT2-Recomp — Optional Language Patch",
                          MB_YESNO | MB_ICONQUESTION);
    if (ask == IDYES) {
        open_file_dialog(owner, "Select Language Patch (.ips / .bps)",
                         "Patch Files (*.ips;*.bps)\0*.ips;*.bps\0All Files (*.*)\0*.*\0",
                         new_patch, sizeof(new_patch));
    }
    snprintf(g_rom_path, sizeof(g_rom_path), "%s", new_rom);
    snprintf(g_patch_path, sizeof(g_patch_path), "%s", new_patch);
    save_config();
    return true;
}

static bool load_current_rom(HWND owner, bool load_autosave) {
    ct2_rom_t rom;
    char err[256] = {0};
    const char *patch_arg = (g_patch_path[0] && file_exists(g_patch_path)) ? g_patch_path : NULL;
    if (!ct2_ines_load_file(g_rom_path, patch_arg, &rom, err, sizeof(err))) {
        MessageBoxA(owner, err, "CT2-Recomp — ROM Load Error", MB_OK | MB_ICONERROR);
        return false;
    }

    ct2_nes_init(&g_nes);
#ifdef CT2_USE_STATIC_RECOMP
    ct2_nes_set_recomp(&g_nes, ct2_recomp_dispatch, CT2_RECOMP_PRG_CRC32);
#endif
    if (!ct2_nes_load_rom(&g_nes, &rom)) {
        ct2_ines_free(&rom);
        MessageBoxA(owner, "Failed to initialize NES runtime.", "CT2-Recomp", MB_OK | MB_ICONERROR);
        return false;
    }
    ct2_ines_free(&rom);
    ct2_nes_set_palette(&g_nes, g_palette);
    ct2_mod_init(&g_mod);
    if (g_roster_path[0] && file_exists(g_roster_path)) {
        char merr[128] = {0};
        if (ct2_mod_load_file(g_roster_path, &g_mod, merr, sizeof(merr))) {
            ct2_mod_apply_rom(&g_mod, &g_nes);
        }
    }
    ct2_replay_init(&g_replay);
    ct2_nes_load_sram_file(&g_nes, g_sram_path);
    if (load_autosave && file_exists(g_autosave_path)) {
        ct2_nes_load_state_file(&g_nes, g_autosave_path);
    }
    return true;
}

static uint8_t poll_input(HWND hwnd) {
    uint8_t b = 0;
    if (GetAsyncKeyState(VK_UP) & 0x8000 || GetAsyncKeyState('W') & 0x8000)     b |= CT2_BTN_UP;
    if (GetAsyncKeyState(VK_DOWN) & 0x8000 || GetAsyncKeyState('S') & 0x8000)   b |= CT2_BTN_DOWN;
    if (GetAsyncKeyState(VK_LEFT) & 0x8000 || GetAsyncKeyState('A') & 0x8000)   b |= CT2_BTN_LEFT;
    if (GetAsyncKeyState(VK_RIGHT) & 0x8000 || GetAsyncKeyState('D') & 0x8000)  b |= CT2_BTN_RIGHT;
    if (GetAsyncKeyState('Z') & 0x8000 || GetAsyncKeyState('J') & 0x8000)       b |= CT2_BTN_A;
    if (GetAsyncKeyState('X') & 0x8000 || GetAsyncKeyState('K') & 0x8000)       b |= CT2_BTN_B;
    if (GetAsyncKeyState(VK_RETURN) & 0x8000 || GetAsyncKeyState(VK_SPACE) & 0x8000) b |= CT2_BTN_START;
    if (GetAsyncKeyState(VK_RSHIFT) & 0x8000 || GetAsyncKeyState(VK_TAB) & 0x8000)   b |= CT2_BTN_SELECT;

    g_hold_boost = ((GetAsyncKeyState(VK_LSHIFT) & 0x8000) != 0) || ((GetAsyncKeyState(VK_F1) & 0x8000) != 0);

    XINPUT_STATE xs;
    if (XInputGetState(0, &xs) == ERROR_SUCCESS) {
        WORD w = xs.Gamepad.wButtons;
        if (w & XINPUT_GAMEPAD_DPAD_UP || xs.Gamepad.sThumbLY > 12000)    b |= CT2_BTN_UP;
        if (w & XINPUT_GAMEPAD_DPAD_DOWN || xs.Gamepad.sThumbLY < -12000) b |= CT2_BTN_DOWN;
        if (w & XINPUT_GAMEPAD_DPAD_LEFT || xs.Gamepad.sThumbLX < -12000) b |= CT2_BTN_LEFT;
        if (w & XINPUT_GAMEPAD_DPAD_RIGHT || xs.Gamepad.sThumbLX > 12000) b |= CT2_BTN_RIGHT;
        if (w & (XINPUT_GAMEPAD_A | XINPUT_GAMEPAD_B))  b |= CT2_BTN_A;
        if (w & (XINPUT_GAMEPAD_X | XINPUT_GAMEPAD_Y))  b |= CT2_BTN_B;
        if (w & XINPUT_GAMEPAD_START)                   b |= CT2_BTN_START;
        if (w & XINPUT_GAMEPAD_BACK)                    b |= CT2_BTN_SELECT;
        if (w & XINPUT_GAMEPAD_RIGHT_SHOULDER)          g_hold_boost = true;

        bool lb = (w & XINPUT_GAMEPAD_LEFT_SHOULDER) != 0;
        if (lb && !g_prev_lb) {
            g_speed_idx = (g_speed_idx + 1) % 4;
            update_title(hwnd, NULL);
        }
        g_prev_lb = lb;
    }
    return b;
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CLOSE:
    case WM_DESTROY:
        g_running = false;
        PostQuitMessage(0);
        return 0;
    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) {
            g_running = false;
            PostQuitMessage(0);
            return 0;
        }
        if (wParam == VK_F2) {
            g_save_slot = (g_save_slot % 5) + 1;
            save_config();
            update_title(hwnd, NULL);
        } else if (wParam == VK_F3) {
            g_speed_idx = (g_speed_idx + 1) % 4;
            update_title(hwnd, NULL);
        } else if (wParam == VK_F4) {
            g_filter = (ct2_video_filter_t)((g_filter + 1) % 3);
            update_title(hwnd, NULL);
        } else if (wParam == VK_F6) {
            g_palette = (ct2_palette_mode_t)((g_palette + 1) % 3);
            ct2_nes_set_palette(&g_nes, g_palette);
            update_title(hwnd, NULL);
        } else if (wParam == VK_F8) {
            g_hud_enabled = !g_hud_enabled;
            update_title(hwnd, g_hud_enabled ? "HUD On" : "HUD Off");
        } else if (wParam == VK_F9) {
            if (g_replay.replaying) {
                ct2_replay_stop(&g_replay, &g_nes);
                update_title(hwnd, "Replay Stopped");
            } else if (ct2_replay_start(&g_replay, &g_nes)) {
                update_title(hwnd, "Instant Replay (10s)");
            }
        } else if (wParam == VK_F5) {
            char spath[64];
            get_slot_path(g_save_slot, spath, sizeof(spath));
            if (ct2_nes_save_state_file(&g_nes, spath)) {
                update_title(hwnd, "Saved!");
            }
        } else if (wParam == VK_F7) {
            char spath[64];
            get_slot_path(g_save_slot, spath, sizeof(spath));
            if (ct2_nes_load_state_file(&g_nes, spath)) {
                update_title(hwnd, "Loaded!");
            }
        } else if (wParam == 'R' && (GetAsyncKeyState(VK_CONTROL) & 0x8000)) {
            ct2_nes_reset(&g_nes);
            update_title(hwnd, "Reset");
        } else if (wParam == 'O' && (GetAsyncKeyState(VK_CONTROL) & 0x8000)) {
            if (prompt_rom_and_patch(hwnd)) {
                ct2_nes_destroy(&g_nes);
                load_current_rom(hwnd, false);
                update_title(hwnd, "ROM Reloaded");
            }
        }
        break;
    default:
        break;
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

static void present_frame(HWND hwnd) {
    HDC hdc = GetDC(hwnd);
    if (!hdc) return;
    RECT rc;
    GetClientRect(hwnd, &rc);
    int cw = rc.right - rc.left;
    int ch = rc.bottom - rc.top;

    int crop_y = g_crop_overscan ? 8 : 0;
    int src_h  = g_crop_overscan ? (CT2_SCREEN_H - 16) : CT2_SCREEN_H;
    int out_w  = CT2_SCREEN_W * 2;
    int out_h  = src_h * 2;

    ct2_video_upscale_2x(&g_nes.framebuffer[crop_y * CT2_SCREEN_W], CT2_SCREEN_W, src_h,
                         g_upscaled_fb, out_w, g_filter, false);
    if (g_hud_enabled || g_replay.replaying) {
        ct2_hud_draw(&g_nes, &g_mod, g_replay.replaying,
                     g_upscaled_fb, out_w, out_h, out_w, false);
    }

    BITMAPINFO bmi;
    memset(&bmi, 0, sizeof(bmi));
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = out_w;
    bmi.bmiHeader.biHeight = -out_h;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    int draw_w = cw;
    int draw_h = (cw * 3) / 4;
    if (draw_h > ch) {
        draw_h = ch;
        draw_w = (ch * 4) / 3;
    }
    int ox = (cw - draw_w) / 2;
    int oy = (ch - draw_h) / 2;

    SetStretchBltMode(hdc, COLORONCOLOR);
    StretchDIBits(hdc, ox, oy, draw_w, draw_h,
                  0, 0, out_w, out_h,
                  g_upscaled_fb, &bmi, DIB_RGB_COLORS, SRCCOPY);
    ReleaseDC(hwnd, hdc);
}

int main(int argc, char **argv) {
    bool force_pick = false;
    bool no_autosave = false;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--rom") == 0 && i + 1 < argc) {
            snprintf(g_rom_path, sizeof(g_rom_path), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--patch") == 0 && i + 1 < argc) {
            snprintf(g_patch_path, sizeof(g_patch_path), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--roster") == 0 && i + 1 < argc) {
            snprintf(g_roster_path, sizeof(g_roster_path), "%s", argv[++i]);
        } else if (strcmp(argv[i], "--pick") == 0) {
            force_pick = true;
        } else if (strcmp(argv[i], "--fresh") == 0) {
            no_autosave = true;
        } else if (argv[i][0] != '-' && g_rom_path[0] == '\0') {
            snprintf(g_rom_path, sizeof(g_rom_path), "%s", argv[i]);
        }
    }

    if (!force_pick && g_rom_path[0] == '\0') {
        load_config();
    }

    if (force_pick || !file_exists(g_rom_path)) {
        if (!prompt_rom_and_patch(NULL)) {
            return 0;
        }
    } else {
        save_config();
    }

    if (!load_current_rom(NULL, !no_autosave)) {
        return 1;
    }

    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.lpszClassName = "CT2RecompWindow";
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    RegisterClassA(&wc);

    RECT wr = {0, 0, CT2_SCREEN_W * 3, CT2_SCREEN_H * 3};
    AdjustWindowRect(&wr, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowA(wc.lpszClassName,
                              "CT2-Recomp",
                              WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                              CW_USEDEFAULT, CW_USEDEFAULT,
                              wr.right - wr.left, wr.bottom - wr.top,
                              NULL, NULL, wc.hInstance, NULL);
    update_title(hwnd, file_exists(g_autosave_path) && !no_autosave ? "Resumed Auto-Save" : NULL);

    audio_init();

    LARGE_INTEGER freq, last_t, now_t;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&last_t);
    uint64_t autosave_counter = 0;
    int half_tick = 0;
    int16_t pcm_out[CT2_AUDIO_BUF_CAP];
    const double frame_sec = 1.0 / 60.0988;

    MSG msg;
    while (g_running) {
        while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) g_running = false;
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
        if (!g_running) break;

        uint8_t live_in = poll_input(hwnd);

        int steps = 1;
        if (g_replay.replaying) {
            steps = 1;
        } else if (g_hold_boost || g_speed_idx == 3) {
            steps = 3;
        } else if (g_speed_idx == 2) {
            steps = 2;
        } else if (g_speed_idx == 1) {
            half_tick = 1 - half_tick;
            steps = 1 + half_tick;
        }

        int16_t combined[CT2_AUDIO_BUF_CAP];
        size_t total_a = 0;
        for (int f = 0; f < steps; ++f) {
            uint8_t inp = live_in;
            if (g_replay.replaying) {
                if (!ct2_replay_step_input(&g_replay, &g_nes, &inp)) inp = live_in;
            } else {
                ct2_replay_record(&g_replay, &g_nes, inp);
            }
            ct2_nes_set_input(&g_nes, 0, inp);
            ct2_mod_tick_ram(&g_mod, &g_nes);
            ct2_nes_run_frame(&g_nes);
            for (size_t k = 0; k < g_nes.audio_samples && total_a < CT2_AUDIO_BUF_CAP; ++k) {
                combined[total_a++] = g_nes.audio_buf[k];
            }
        }
        size_t n = 0;
        if (steps == 1) {
            n = total_a;
            if (n > 0) memcpy(pcm_out, combined, n * sizeof(int16_t));
        } else if (total_a > 0) {
            n = total_a / (size_t)steps;
            for (size_t i = 0; i < n; ++i) {
                int32_t acc = 0;
                for (int k = 0; k < steps; ++k) acc += combined[i * (size_t)steps + (size_t)k];
                pcm_out[i] = (int16_t)(acc / steps);
            }
        }
        audio_submit(pcm_out, n);
        present_frame(hwnd);

        autosave_counter += (uint64_t)steps;
        if (autosave_counter >= 3600) {
            autosave_counter = 0;
            ct2_nes_save_state_file(&g_nes, g_autosave_path);
            ct2_nes_save_sram_file(&g_nes, g_sram_path);
        }

        QueryPerformanceCounter(&now_t);
        double elapsed = (double)(now_t.QuadPart - last_t.QuadPart) / (double)freq.QuadPart;
        if (elapsed < frame_sec) {
            DWORD ms = (DWORD)((frame_sec - elapsed) * 1000.0);
            if (ms > 1) Sleep(ms - 1);
            do {
                QueryPerformanceCounter(&now_t);
                elapsed = (double)(now_t.QuadPart - last_t.QuadPart) / (double)freq.QuadPart;
            } while (elapsed < frame_sec);
        }
        last_t = now_t;
    }

    /* Auto-save on exit */
    ct2_nes_save_state_file(&g_nes, g_autosave_path);
    ct2_nes_save_sram_file(&g_nes, g_sram_path);
    audio_shutdown();
    ct2_nes_destroy(&g_nes);
    return 0;
}
