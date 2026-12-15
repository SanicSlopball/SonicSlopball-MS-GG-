/*
 * gg-widescreen-frontend
 *
 * SDL2 frontend for Game Gear ROMs you supply (nothing from any game is embedded).
 *
 * Two engines:
 *   built-in  (default for Sonic Spinball) a small Game Gear core with a widescreen renderer that
 *             decodes the game's level data, so the picture is a true, glitch-free 256x144 (16:9)
 *             during tables. No libretro core needed. Sound: built-in SN76489 emulation.
 *   libretro  (any other ROM, or --core PATH) loads a libretro core such as Genesis Plus GX.
 *
 * Usage:   ggfrontend [options] game.gg
 *
 * Options:
 *   --engine auto|builtin|libretro   (default auto: built-in when the ROM is recognised)
 *   --core PATH        libretro core DLL/so (implies --engine libretro)
 *   --scale N          initial window scale (default 4)
 *   --view MODE        wide (default, built-in engine), native, 4:3, full (libretro engine only)
 *   --bars black|mirror  side-bar fill when the picture is narrower than the window (key B)
 *   --patch FILE.ips   apply an additional IPS patch to the ROM in memory
 *   --aspect W:H, --stretch, --integer, --linear, --fullscreen
 *   --no-extended, --opt KEY=VALUE   (libretro engine core options)
 *
 * Controller (Xbox/XInput etc.): D-pad or left stick, A/X = button 1, B/Y = button 2, Start.
 * Keys: arrows, Z = button 1, X = button 2, Enter = Start, V = cycle view, F1 = menu, F11 = fullscreen,
 *       F = filter, I = integer scale, S = stretch, B = side bars, Esc = quit
 */

#include <SDL.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ggcore.h"

#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
  #define DL_OPEN(p)   LoadLibraryA(p)
  #define DL_SYM(h, s) ((void *)GetProcAddress((HMODULE)(h), (s)))
  #define DL_CLOSE(h)  FreeLibrary((HMODULE)(h))
  #define DEFAULT_CORE "genesis_plus_gx_libretro.dll"
#else
  #include <dlfcn.h>
  #define DL_OPEN(p)   dlopen((p), RTLD_NOW)
  #define DL_SYM(h, s) dlsym((h), (s))
  #define DL_CLOSE(h)  dlclose(h)
  #define DEFAULT_CORE "./genesis_plus_gx_libretro.so"
#endif

/* ---- Minimal libretro ABI (subset of libretro.h) ---- */
#define RETRO_API_VERSION 1
#define RETRO_DEVICE_JOYPAD 1
#define RETRO_DEVICE_ID_JOYPAD_B 0
#define RETRO_DEVICE_ID_JOYPAD_Y 1
#define RETRO_DEVICE_ID_JOYPAD_SELECT 2
#define RETRO_DEVICE_ID_JOYPAD_START 3
#define RETRO_DEVICE_ID_JOYPAD_UP 4
#define RETRO_DEVICE_ID_JOYPAD_DOWN 5
#define RETRO_DEVICE_ID_JOYPAD_LEFT 6
#define RETRO_DEVICE_ID_JOYPAD_RIGHT 7
#define RETRO_DEVICE_ID_JOYPAD_A 8
#define RETRO_DEVICE_ID_JOYPAD_X 9
#define RETRO_DEVICE_ID_JOYPAD_MASK 256

#define RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY 9
#define RETRO_ENVIRONMENT_SET_PIXEL_FORMAT 10
#define RETRO_ENVIRONMENT_GET_VARIABLE 15
#define RETRO_ENVIRONMENT_SET_VARIABLES 16
#define RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE 17
#define RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY 31
#define RETRO_ENVIRONMENT_SET_GEOMETRY 37

#define RETRO_PIXEL_FORMAT_RGB565 2

struct retro_system_info {
    const char *library_name;
    const char *library_version;
    const char *valid_extensions;
    bool need_fullpath;
    bool block_extract;
};
struct retro_game_geometry {
    unsigned base_width, base_height, max_width, max_height;
    float aspect_ratio;
};
struct retro_system_timing { double fps, sample_rate; };
struct retro_system_av_info {
    struct retro_game_geometry geometry;
    struct retro_system_timing timing;
};
struct retro_game_info {
    const char *path;
    const void *data;
    size_t size;
    const char *meta;
};
struct retro_variable { const char *key; const char *value; };

typedef bool   (*retro_environment_t)(unsigned, void *);
typedef void   (*retro_video_refresh_t)(const void *, unsigned, unsigned, size_t);
typedef void   (*retro_audio_sample_t)(int16_t, int16_t);
typedef size_t (*retro_audio_sample_batch_t)(const int16_t *, size_t);
typedef void   (*retro_input_poll_t)(void);
typedef int16_t (*retro_input_state_t)(unsigned, unsigned, unsigned, unsigned);

static struct {
    void *handle;
    void (*retro_init)(void);
    void (*retro_deinit)(void);
    unsigned (*retro_api_version)(void);
    void (*retro_get_system_info)(struct retro_system_info *);
    void (*retro_get_system_av_info)(struct retro_system_av_info *);
    void (*retro_set_environment)(retro_environment_t);
    void (*retro_set_video_refresh)(retro_video_refresh_t);
    void (*retro_set_audio_sample)(retro_audio_sample_t);
    void (*retro_set_audio_sample_batch)(retro_audio_sample_batch_t);
    void (*retro_set_input_poll)(retro_input_poll_t);
    void (*retro_set_input_state)(retro_input_state_t);
    void (*retro_run)(void);
    bool (*retro_load_game)(const struct retro_game_info *);
    void (*retro_unload_game)(void);
} core;

/* ---- Frontend state ---- */
#define MAX_OPTS 32
static char *opt_keys[MAX_OPTS], *opt_vals[MAX_OPTS];
static int   opt_count;

static SDL_Window   *window;
static SDL_Renderer *renderer;
static SDL_Texture  *texture;
static int tex_w, tex_h;
static int frame_w, frame_h;

static SDL_AudioDeviceID audio_dev;
static double sample_rate = 44100.0;

static bool opt_stretch, opt_integer, opt_linear;
enum { VIEW_NATIVE, VIEW_FULL169, VIEW_43 };        /* libretro engine */
static int  view_mode = VIEW_NATIVE;
enum { BV_WIDE, BV_NATIVE, BV_43 };                  /* built-in engine */
static int  bview = BV_WIDE;
static bool engine_builtin = false;
static bool bars_mirror = false;    /* optionally fill pillarbox bars with a darkened mirror of the picture */
static bool use_wspatch = false, wspatch_ok = false;   /* camera patch is opt-in (--wspatch): it stops Sonic reaching the pipe at the end of Green Hill Act 2 */
static int  mask_left, mask_right;  /* source pixels blacked out at the view's edges */
static bool mask_on = true;
static bool extended = true;
static int  force_aw, force_ah;
static bool running = true;
static bool need_new_texture = true;

static char *dupstr(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = (char *)malloc(n);
    if (p) memcpy(p, s, n);
    return p;
}

static void set_opt(const char *key, const char *val)
{
    for (int i = 0; i < opt_count; i++) {
        if (!strcmp(opt_keys[i], key)) {
            free(opt_vals[i]);
            opt_vals[i] = dupstr(val);
            return;
        }
    }
    if (opt_count < MAX_OPTS) {
        opt_keys[opt_count] = dupstr(key);
        opt_vals[opt_count] = dupstr(val);
        opt_count++;
    }
}

/* ---- libretro callbacks ---- */
static struct retro_system_av_info av;

static bool env_cb(unsigned cmd, void *data)
{
    switch (cmd) {
    case RETRO_ENVIRONMENT_SET_PIXEL_FORMAT:
        return *(const int *)data == RETRO_PIXEL_FORMAT_RGB565;
    case RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY:
    case RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY:
        *(const char **)data = ".";
        return true;
    case RETRO_ENVIRONMENT_SET_VARIABLES:
        return true; /* accept; we answer GET_VARIABLE from our own table */
    case RETRO_ENVIRONMENT_GET_VARIABLE: {
        struct retro_variable *v = (struct retro_variable *)data;
        for (int i = 0; i < opt_count; i++) {
            if (!strcmp(opt_keys[i], v->key)) {
                v->value = opt_vals[i];
                return true;
            }
        }
        v->value = NULL;
        return false;
    }
    case RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE:
        *(bool *)data = false;
        return true;
    case RETRO_ENVIRONMENT_SET_GEOMETRY:
        av.geometry = *(const struct retro_game_geometry *)data;
        return true;
    default:
        return false;
    }
}

static void video_cb(const void *data, unsigned w, unsigned h, size_t pitch)
{
    if (!data) return; /* frame duplicate */
    if (need_new_texture || (int)w != tex_w || (int)h != tex_h) {
        if (texture) SDL_DestroyTexture(texture);
        SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, opt_linear ? "linear" : "nearest");
        texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB565,
                                    SDL_TEXTUREACCESS_STREAMING, (int)w, (int)h);
        tex_w = (int)w;
        tex_h = (int)h;
        need_new_texture = false;
        if (!texture) {
            fprintf(stderr, "SDL_CreateTexture: %s\n", SDL_GetError());
            return;
        }
    }
    frame_w = (int)w;
    frame_h = (int)h;
    SDL_UpdateTexture(texture, NULL, data, (int)pitch);
}

static void audio_sample_cb(int16_t l, int16_t r)
{
    int16_t s[2] = { l, r };
    if (audio_dev && SDL_GetQueuedAudioSize(audio_dev) < (Uint32)(sample_rate * 4 / 4))
        SDL_QueueAudio(audio_dev, s, sizeof s);
}

static size_t audio_batch_cb(const int16_t *data, size_t frames)
{
    /* Cap queue at ~0.25 s so we never build up latency. */
    if (audio_dev && SDL_GetQueuedAudioSize(audio_dev) < (Uint32)(sample_rate * 4 / 4))
        SDL_QueueAudio(audio_dev, data, (Uint32)(frames * 4));
    return frames;
}

static void input_poll_cb(void) { SDL_PumpEvents(); }

static SDL_GameController *pad;
#define STICK_DEADZONE 12000 /* ~37% of full range; avoids drift on worn sticks */

static bool pad_btn(SDL_GameControllerButton b)
{
    return pad && SDL_GameControllerGetButton(pad, b);
}

/* dir: -1 = negative direction (left/up), +1 = positive (right/down) */
static bool pad_axis(SDL_GameControllerAxis ax, int dir)
{
    if (!pad) return false;
    int v = SDL_GameControllerGetAxis(pad, ax);
    return dir < 0 ? v < -STICK_DEADZONE : v > STICK_DEADZONE;
}

static int16_t button_state(unsigned id)
{
    const Uint8 *k = SDL_GetKeyboardState(NULL);
    switch (id) {
    case RETRO_DEVICE_ID_JOYPAD_UP:
        return k[SDL_SCANCODE_UP] || pad_btn(SDL_CONTROLLER_BUTTON_DPAD_UP) ||
               pad_axis(SDL_CONTROLLER_AXIS_LEFTY, -1);
    case RETRO_DEVICE_ID_JOYPAD_DOWN:
        return k[SDL_SCANCODE_DOWN] || pad_btn(SDL_CONTROLLER_BUTTON_DPAD_DOWN) ||
               pad_axis(SDL_CONTROLLER_AXIS_LEFTY, +1);
    case RETRO_DEVICE_ID_JOYPAD_LEFT:
        return k[SDL_SCANCODE_LEFT] || pad_btn(SDL_CONTROLLER_BUTTON_DPAD_LEFT) ||
               pad_axis(SDL_CONTROLLER_AXIS_LEFTX, -1);
    case RETRO_DEVICE_ID_JOYPAD_RIGHT:
        return k[SDL_SCANCODE_RIGHT] || pad_btn(SDL_CONTROLLER_BUTTON_DPAD_RIGHT) ||
               pad_axis(SDL_CONTROLLER_AXIS_LEFTX, +1);
    case RETRO_DEVICE_ID_JOYPAD_B: /* GG button 1: Xbox A / X */
        return k[SDL_SCANCODE_Z] || pad_btn(SDL_CONTROLLER_BUTTON_A) ||
               pad_btn(SDL_CONTROLLER_BUTTON_X);
    case RETRO_DEVICE_ID_JOYPAD_A: /* GG button 2: Xbox B / Y */
        return k[SDL_SCANCODE_X] || pad_btn(SDL_CONTROLLER_BUTTON_B) ||
               pad_btn(SDL_CONTROLLER_BUTTON_Y);
    case RETRO_DEVICE_ID_JOYPAD_START:
        return k[SDL_SCANCODE_RETURN] || pad_btn(SDL_CONTROLLER_BUTTON_START);
    default:
        return 0;
    }
}

/* Open the first available game controller (XInput pads on Windows show up here). */
static void open_first_pad(void)
{
    if (pad) return;
    for (int i = 0; i < SDL_NumJoysticks(); i++) {
        if (!SDL_IsGameController(i)) continue;
        pad = SDL_GameControllerOpen(i);
        if (pad) {
            printf("Controller: %s\n", SDL_GameControllerName(pad));
            return;
        }
    }
}

static void close_pad_if(SDL_JoystickID removed)
{
    if (!pad) return;
    SDL_JoystickID mine = SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad));
    if (mine == removed) {
        printf("Controller disconnected\n");
        SDL_GameControllerClose(pad);
        pad = NULL;
        open_first_pad(); /* fall back to another connected pad, if any */
    }
}

static int16_t input_state_cb(unsigned port, unsigned device, unsigned index, unsigned id)
{
    (void)index;
    if (port != 0 || device != RETRO_DEVICE_JOYPAD) return 0;
    if (id == RETRO_DEVICE_ID_JOYPAD_MASK) {
        int16_t m = 0;
        for (unsigned i = 0; i < 16; i++)
            if (button_state(i)) m |= (int16_t)(1 << i);
        return m;
    }
    return button_state(id);
}

/* ---- helpers ---- */
static bool load_core(const char *path)
{
    core.handle = DL_OPEN(path);
    if (!core.handle) {
        fprintf(stderr, "Could not load core '%s'\n", path);
        return false;
    }
#define LOADSYM(name) \
    do { *(void **)(&core.name) = DL_SYM(core.handle, #name); \
         if (!core.name) { fprintf(stderr, "Core is missing symbol %s\n", #name); return false; } \
    } while (0)
    LOADSYM(retro_init);
    LOADSYM(retro_deinit);
    LOADSYM(retro_api_version);
    LOADSYM(retro_get_system_info);
    LOADSYM(retro_get_system_av_info);
    LOADSYM(retro_set_environment);
    LOADSYM(retro_set_video_refresh);
    LOADSYM(retro_set_audio_sample);
    LOADSYM(retro_set_audio_sample_batch);
    LOADSYM(retro_set_input_poll);
    LOADSYM(retro_set_input_state);
    LOADSYM(retro_run);
    LOADSYM(retro_load_game);
    LOADSYM(retro_unload_game);
#undef LOADSYM
    if (core.retro_api_version() != RETRO_API_VERSION) {
        fprintf(stderr, "Unsupported libretro API version\n");
        return false;
    }
    return true;
}

static uint8_t *read_file(const char *path, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0) { fclose(f); return NULL; }
    uint8_t *buf = (uint8_t *)malloc((size_t)n);
    if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) { free(buf); buf = NULL; }
    fclose(f);
    *size = (size_t)n;
    return buf;
}

/* Apply an IPS patch to the ROM image in memory (the file on disk is never modified). */
static bool apply_ips(const char *path, uint8_t *rom, size_t size)
{
    size_t psz = 0;
    uint8_t *p = read_file(path, &psz);
    if (!p) { fprintf(stderr, "Could not read patch '%s'\n", path); return false; }
    if (psz < 8 || memcmp(p, "PATCH", 5) != 0) {
        fprintf(stderr, "'%s' is not an IPS patch\n", path);
        free(p);
        return false;
    }
    size_t i = 5;
    int records = 0;
    bool ok = true;
    while (i + 3 <= psz && memcmp(p + i, "EOF", 3) != 0) {
        if (i + 5 > psz) { ok = false; break; }
        size_t off = ((size_t)p[i] << 16) | ((size_t)p[i + 1] << 8) | p[i + 2];
        size_t len = ((size_t)p[i + 3] << 8) | p[i + 4];
        i += 5;
        if (len == 0) { /* RLE record */
            if (i + 3 > psz) { ok = false; break; }
            len = ((size_t)p[i] << 8) | p[i + 1];
            uint8_t v = p[i + 2];
            i += 3;
            if (off + len > size) { ok = false; break; }
            memset(rom + off, v, len);
        } else {
            if (i + len > psz || off + len > size) { ok = false; break; }
            memcpy(rom + off, p + i, len);
            i += len;
        }
        records++;
    }
    free(p);
    if (!ok) fprintf(stderr, "Patch '%s' is corrupt or doesn't fit this ROM\n", path);
    else printf("Applied %d patch record(s) from %s\n", records, path);
    return ok;
}

/* ---- Built-in camera patch (applied to the ROM image in memory only) ----
   Moves the camera's min/max clamps in by 48 px (only on levels with at least 96 px of scroll
   range) so the level's left/right edges land on the edges of the 256-px widescreen picture.
   Everything else is done by the built-in engine's renderer. Every byte is checked against the
   expected original before anything is changed, so it is skipped on any other ROM revision. */
typedef struct { uint32_t off; uint8_t len; uint8_t old[32]; uint8_t neu[32]; } WsPatch;
static const WsPatch ws_patches[] = {
    { 0x0440, 28, { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
      { 0xE5, 0x2A, 0x6D, 0xDC, 0xED, 0x5B, 0x71, 0xDC, 0xB7, 0xED, 0x52, 0xD5, 0x11, 0x60, 0x00, 0xB7, 0xED, 0x52, 0xD1, 0x38, 0x05, 0x21, 0x30, 0x00, 0x19, 0xEB, 0xE1, 0xC9 } },
    { 0x0470, 29, { 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 },
      { 0xE5, 0x2A, 0x71, 0xDC, 0xED, 0x5B, 0x6D, 0xDC, 0xD5, 0xEB, 0xB7, 0xED, 0x52, 0x11, 0x60, 0x00, 0xB7, 0xED, 0x52, 0xD1, 0x38, 0x05, 0x21, 0xD0, 0xFF, 0x19, 0xEB, 0xE1, 0xC9 } },
    { 0x37FE, 4, { 0xED, 0x5B, 0x71, 0xDC },
      { 0xCD, 0x40, 0x04, 0x00 } },
    { 0x37EE, 4, { 0xED, 0x5B, 0x6D, 0xDC },
      { 0xCD, 0x70, 0x04, 0x00 } },
};
static bool apply_wspatch(uint8_t *rom, size_t size)
{
    const size_t n = sizeof ws_patches / sizeof ws_patches[0];
    for (size_t i = 0; i < n; i++) {
        const WsPatch *p = &ws_patches[i];
        if (p->off + p->len > size) return false;
        if (memcmp(rom + p->off, p->old, p->len) != 0) return false;
    }
    for (size_t i = 0; i < n; i++) memcpy(rom + ws_patches[i].off, ws_patches[i].neu, ws_patches[i].len);
    return true;
}

/* Which rectangle of the core's frame to display.
   With the Game Gear extended screen the core outputs 256x192 with the real 160x144
   LCD window centred. 256x144 (same rows as the LCD, full width) is exactly 16:9. */
static bool extended_frame(void) { return frame_w > 160 && frame_h > 144; }

static const char *view_name(void)
{
    if (engine_builtin && gg_is_sms()) return bview == BV_WIDE ? "widescreen 16:9 (256x144 band following the ball in play, full 4:3 on menus)" : "4:3 (full 256x192)";
    if (engine_builtin) {
        switch (bview) {
        case BV_WIDE:   return "widescreen 16:9 (256x144 in levels, native 160x144 on menus)";
        case BV_NATIVE: return "native 160x144";
        default:        return "4:3 (full 256x192, debug)";
        }
    }
    switch (view_mode) {
    case VIEW_FULL169: return "full-width 16:9 (256x144, stale tiles at the edges)";
    case VIEW_43:      return "4:3 (full 256x192)";
    default:           return "native 160x144";
    }
}

static SDL_Rect compute_view(void)
{
    SDL_Rect r = { 0, 0, frame_w, frame_h };
    if (engine_builtin) {
        if (gg_is_sms()) {   /* Master System: 256x192 native; 16:9 = a 256x144 band that follows the ball during play */
            if (bview == BV_WIDE && gg_wide_on()) { r.y = gg_sms_top(); r.h = 144; }
            return r;
        }
        if (bview == BV_43) return r;
        if (bview == BV_WIDE && gg_wide_on()) { r.y = 24; r.h = 144; return r; } /* x 0..255 */
        r.x = 48; r.y = 24; r.w = 160; r.h = 144;
        return r;
    }
    if (!extended_frame()) return r;
    if (view_mode == VIEW_NATIVE) { r.w = 160; r.h = 144; }
    else if (view_mode == VIEW_FULL169) { r.h = frame_w * 9 / 16; if (r.h > frame_h) r.h = frame_h; }
    r.x = (frame_w - r.w) / 2;
    r.y = (frame_h - r.h) / 2;
    return r;
}

static void render(void)
{
    SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
    SDL_RenderClear(renderer);
    if (texture && frame_w > 0 && frame_h > 0) {
        int ww, wh;
        SDL_GetRendererOutputSize(renderer, &ww, &wh);
        SDL_Rect src = compute_view();
        SDL_Rect dst = { 0, 0, ww, wh };
        if (!opt_stretch) {
            double aspect = force_aw ? (double)force_aw / force_ah
                          : (double)src.w / src.h;
            int dw, dh;
            if (opt_integer) {
                int s = ww / src.w < wh / src.h ? ww / src.w : wh / src.h;
                if (s < 1) s = 1;
                dh = src.h * s;
                dw = (int)(dh * aspect + 0.5);
                if (dw > ww) { dw = src.w * s; dh = src.h * s; }
            } else {
                dw = ww;
                dh = (int)(ww / aspect + 0.5);
                if (dh > wh) { dh = wh; dw = (int)(wh * aspect + 0.5); }
            }
            dst.w = dw;
            dst.h = dh;
            dst.x = (ww - dw) / 2;
            dst.y = (wh - dh) / 2;
        }
        SDL_RenderCopy(renderer, texture, &src, &dst);

        /* Pillarbox bars: darkened mirror of the picture's own edges (only uses correct pixels). */
        if (bars_mirror && !opt_stretch && dst.x > 0 && dst.w > 0) {
            int sw = (int)((double)dst.x * src.w / dst.w + 0.5);
            if (sw > src.w) sw = src.w;
            if (sw > 0) {
                int bw = (int)((double)sw * dst.w / src.w + 0.5);
                SDL_Rect sl = { src.x, src.y, sw, src.h };
                SDL_Rect sr = { src.x + src.w - sw, src.y, sw, src.h };
                SDL_Rect dl = { dst.x - bw, dst.y, bw, dst.h };
                SDL_Rect dr = { dst.x + dst.w, dst.y, bw, dst.h };
                SDL_RenderCopyEx(renderer, texture, &sl, &dl, 0.0, NULL, SDL_FLIP_HORIZONTAL);
                SDL_RenderCopyEx(renderer, texture, &sr, &dr, 0.0, NULL, SDL_FLIP_HORIZONTAL);
                SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_BLEND);
                SDL_SetRenderDrawColor(renderer, 0, 0, 0, 150);
                SDL_RenderFillRect(renderer, &dl);
                SDL_RenderFillRect(renderer, &dr);
                SDL_SetRenderDrawBlendMode(renderer, SDL_BLENDMODE_NONE);
            }
        }

        /* Optional stopgap: black out edge strips where the game hasn't streamed tiles yet. */
        if (mask_on && (mask_left > 0 || mask_right > 0)) {
            SDL_SetRenderDrawColor(renderer, 0, 0, 0, 255);
            if (mask_left > 0) {
                SDL_Rect m = { dst.x, dst.y, dst.w * mask_left / src.w, dst.h };
                SDL_RenderFillRect(renderer, &m);
            }
            if (mask_right > 0) {
                int mw = dst.w * mask_right / src.w;
                SDL_Rect m = { dst.x + dst.w - mw, dst.y, mw, dst.h };
                SDL_RenderFillRect(renderer, &m);
            }
        }
    }
    SDL_RenderPresent(renderer);
}

static void toggle_fullscreen(void)
{
    Uint32 f = SDL_GetWindowFlags(window);
    SDL_SetWindowFullscreen(window, (f & SDL_WINDOW_FULLSCREEN_DESKTOP) ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
}

static void usage(const char *argv0)
{
    fprintf(stderr,
        "Usage: %s [--engine auto|builtin|libretro] [--core PATH] [--scale N] [--view wide|native|4:3|full]\n"
        "          [--bars black|mirror] [--patch FILE.ips] [--aspect W:H] [--stretch]\n"
        "          [--integer] [--linear] [--fullscreen] [--no-extended] [--opt KEY=VALUE] game.gg\n", argv0);
}

/* Sonic Spinball (Game Gear) signature: the level loader at 1163h/1173h and the level-struct pointer store at 1253h */
static bool wspatch_matches(const uint8_t *rom, size_t size)
{
    /* Game Gear: level loader at 1163h/1173h, level-struct store at 1253h */
    static const uint8_t gg_a[] = { 0x3A, 0x37, 0xC7, 0x87, 0x5F, 0x16, 0x00, 0x21, 0x0D, 0x79 };
    static const uint8_t gg_b[] = { 0x3A, 0x00, 0xC7, 0xFE, 0x00, 0x28, 0x19, 0x3E, 0xFF, 0x32, 0x07, 0xC7 };
    static const uint8_t gg_c[] = { 0xED, 0x53, 0x3B, 0xC7, 0xC9 };
    /* Master System: level-record lookup at 11BFh (level index in RAM C842, table at 7970h) */
    static const uint8_t sms_a[] = { 0x3A, 0x42, 0xC8, 0x87, 0x5F, 0x16, 0x00, 0x21, 0x70, 0x79, 0x19, 0x5E, 0x23, 0x56, 0xEB, 0xC9 };
    if (size < 0x20000) return false;
    if (!memcmp(rom + 0x1163, gg_a, sizeof gg_a) && !memcmp(rom + 0x1173, gg_b, sizeof gg_b) && !memcmp(rom + 0x1253, gg_c, sizeof gg_c)) return true;
    return !memcmp(rom + 0x11BF, sms_a, sizeof sms_a);
}

/* Shared event handling. Returns true if the texture must be rebuilt (filter changed). */
static bool handle_events(void)
{
    bool rebuild = false;
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_QUIT) running = false;
        else if (e.type == SDL_CONTROLLERDEVICEADDED) open_first_pad();
        else if (e.type == SDL_CONTROLLERDEVICEREMOVED) close_pad_if(e.cdevice.which);
        else if (e.type == SDL_KEYDOWN && !e.key.repeat) {
            if (engine_builtin && gg_menu_is_open()) {       /* F1 menu eats the keys while open */
                switch (e.key.keysym.sym) {
                case SDLK_F1: case SDLK_ESCAPE: gg_menu_toggle(); break;
                case SDLK_UP: gg_menu_key(0); break;
                case SDLK_DOWN: gg_menu_key(1); break;
                case SDLK_LEFT: gg_menu_key(2); break;
                case SDLK_RIGHT: gg_menu_key(3); break;
                case SDLK_RETURN: case SDLK_KP_ENTER: case SDLK_z: case SDLK_SPACE: gg_menu_key(4); break;
                default: break;
                }
                continue;
            }
            switch (e.key.keysym.sym) {
            case SDLK_F1: if (engine_builtin) gg_menu_toggle(); break;
            case SDLK_ESCAPE: running = false; break;
            case SDLK_F11: toggle_fullscreen(); break;
            case SDLK_F12: if (engine_builtin) { static int dumpn; char pfx[64]; snprintf(pfx, sizeof pfx, "ggdump_%d", ++dumpn); printf("Dump %s: %s\n", pfx, gg_dump(pfx) ? "saved" : "FAILED"); } break;
            case SDLK_f: opt_linear = !opt_linear; need_new_texture = true; rebuild = true; break;
            case SDLK_i: opt_integer = !opt_integer; break;
            case SDLK_s: opt_stretch = !opt_stretch; break;
            case SDLK_v:
                if (engine_builtin) bview = (bview + 1) % 3; else view_mode = (view_mode + 1) % 3;
                printf("View: %s\n", view_name());
                break;
            case SDLK_b: bars_mirror = !bars_mirror; printf("Side bars: %s\n", bars_mirror ? "mirrored" : "black"); break;
            default: break;
            }
        }
    }
    return rebuild;
}

static void pace(Uint64 *next, Uint64 step, Uint64 freq)
{
    *next += step;
    Uint64 now = SDL_GetPerformanceCounter();
    if (now > *next + freq / 10) *next = now; /* fell behind: resync */
    else while ((now = SDL_GetPerformanceCounter()) < *next) {
        Uint64 left_ms = (*next - now) * 1000 / freq;
        if (left_ms > 1) SDL_Delay((Uint32)(left_ms - 1));
    }
}

/* ---- built-in engine ---- */
static int run_builtin(const uint8_t *rom, size_t rom_size, int scale, bool fullscreen)
{
    if (gg_load(rom, (uint32_t)rom_size) != 0) { fprintf(stderr, "ROM too large for the built-in engine\n"); return 1; }
    gg_set_wide(1);
    engine_builtin = true;
    frame_w = 256; frame_h = 192; extended = true;

    window = SDL_CreateWindow(gg_is_sms() ? "Sonic Spinball (Master System) - widescreen" : "Sonic Spinball (Game Gear) - widescreen",
                              SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                              256 * scale, 144 * scale,
                              SDL_WINDOW_RESIZABLE | (fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
    if (!window) { fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError()); return 1; }
    renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer) { fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError()); return 1; }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, opt_linear ? "linear" : "nearest");
    texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, 256, 192);
    if (!texture) { fprintf(stderr, "SDL_CreateTexture: %s\n", SDL_GetError()); return 1; }

    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = 44100; want.format = AUDIO_S16SYS; want.channels = 1; want.samples = 1024;
    audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (audio_dev) SDL_PauseAudioDevice(audio_dev, 0);
    else fprintf(stderr, "Audio disabled: %s\n", SDL_GetError());
    open_first_pad();

    Uint64 freq = SDL_GetPerformanceFrequency();
    Uint64 next = SDL_GetPerformanceCounter();
    Uint64 step = (Uint64)((double)freq / 59.92);
    static int16_t abuf[4096];
    int vsync_applied = 1;

    while (running) {
        if (handle_events()) {
            SDL_DestroyTexture(texture);
            SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, opt_linear ? "linear" : "nearest");
            texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, 256, 192);
            if (!texture) { fprintf(stderr, "SDL_CreateTexture: %s\n", SDL_GetError()); break; }
        }
        int mask = (button_state(RETRO_DEVICE_ID_JOYPAD_UP) ? 1 : 0) | (button_state(RETRO_DEVICE_ID_JOYPAD_DOWN) ? 2 : 0) |
                   (button_state(RETRO_DEVICE_ID_JOYPAD_LEFT) ? 4 : 0) | (button_state(RETRO_DEVICE_ID_JOYPAD_RIGHT) ? 8 : 0) |
                   (button_state(RETRO_DEVICE_ID_JOYPAD_B) ? 16 : 0) | (button_state(RETRO_DEVICE_ID_JOYPAD_A) ? 32 : 0);
        if (gg_menu_is_open()) mask = 0;
        gg_set_pad((uint8_t)mask, !gg_menu_is_open() && button_state(RETRO_DEVICE_ID_JOYPAD_START) ? 1 : 0);
        gg_run_frame();
        if (gg_menu_vsync() != vsync_applied) {          /* Vsync option from the F1 menu */
            vsync_applied = gg_menu_vsync();
#if SDL_VERSION_ATLEAST(2, 0, 18)
            SDL_RenderSetVSync(renderer, vsync_applied);
#else
            SDL_GL_SetSwapInterval(vsync_applied);
#endif
        }
        SDL_UpdateTexture(texture, NULL, gg_fb(), 256 * 4);

        int n = gg_audio_read(abuf, 4096);
        if (audio_dev && n > 0) {
            if (SDL_GetQueuedAudioSize(audio_dev) < (Uint32)(44100 * 2 / 4)) SDL_QueueAudio(audio_dev, abuf, (Uint32)(n * 2));
        }
        render();
        pace(&next, step, freq);
    }

    if (audio_dev) SDL_CloseAudioDevice(audio_dev);
    if (pad) SDL_GameControllerClose(pad);
    if (texture) SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    return 0;
}

int main(int argc, char **argv)
{
    const char *core_path = DEFAULT_CORE;
    const char *rom_path = NULL;
    int scale = 4;
    int engine_opt = 0; /* 0 auto, 1 built-in, 2 libretro */
    const char *patch_path = NULL;
    bool fullscreen = false;

    /* Default core options (libretro engine). Genesis Plus GX's "Game Gear Extended Screen". */
    set_opt("genesis_plus_gx_gg_extra", "enabled");

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--core") && i + 1 < argc) { core_path = argv[++i]; engine_opt = 2; }
        else if (!strcmp(argv[i], "--engine") && i + 1 < argc) {
            const char *v = argv[++i];
            if (!strcmp(v, "builtin")) engine_opt = 1;
            else if (!strcmp(v, "libretro")) engine_opt = 2;
            else if (!strcmp(v, "auto")) engine_opt = 0;
            else fprintf(stderr, "Bad --engine (use auto, builtin or libretro)\n");
        }
        else if (!strcmp(argv[i], "--scale") && i + 1 < argc) scale = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--aspect") && i + 1 < argc) {
            if (sscanf(argv[++i], "%d:%d", &force_aw, &force_ah) != 2 || force_aw <= 0 || force_ah <= 0) {
                force_aw = force_ah = 0;
                fprintf(stderr, "Bad --aspect, expected W:H\n");
            }
        }
        else if (!strcmp(argv[i], "--stretch")) opt_stretch = true;
        else if (!strcmp(argv[i], "--integer")) opt_integer = true;
        else if (!strcmp(argv[i], "--linear")) opt_linear = true;
        else if (!strcmp(argv[i], "--no-extended")) {
            set_opt("genesis_plus_gx_gg_extra", "disabled");
            extended = false;
        }
        else if (!strcmp(argv[i], "--view") && i + 1 < argc) {
            const char *v = argv[++i];
            if (!strcmp(v, "wide")) bview = BV_WIDE;
            else if (!strcmp(v, "full")) view_mode = VIEW_FULL169;
            else if (!strcmp(v, "4:3")) { view_mode = VIEW_43; bview = BV_43; }
            else if (!strcmp(v, "native")) { view_mode = VIEW_NATIVE; bview = BV_NATIVE; }
            else fprintf(stderr, "Bad --view (use wide, native, 4:3 or full)\n");
        }
        else if (!strcmp(argv[i], "--no-wspatch")) use_wspatch = false;
        else if (!strcmp(argv[i], "--wspatch")) use_wspatch = true;
        else if (!strcmp(argv[i], "--bars") && i + 1 < argc) { const char *v = argv[++i]; bars_mirror = !strcmp(v, "mirror"); }
        else if (!strcmp(argv[i], "--patch") && i + 1 < argc) patch_path = argv[++i];
        else if (!strcmp(argv[i], "--fullscreen")) fullscreen = true;
        else if (!strcmp(argv[i], "--opt") && i + 1 < argc) {
            char *kv = dupstr(argv[++i]);
            char *eq = kv ? strchr(kv, '=') : NULL;
            if (eq) { *eq = 0; set_opt(kv, eq + 1); }
            else fprintf(stderr, "Bad --opt, expected KEY=VALUE\n");
            free(kv);
        }
        else if (argv[i][0] != '-') rom_path = argv[i];
        else { usage(argv[0]); return 1; }
    }
    if (!rom_path) { usage(argv[0]); return 1; }
    if (scale < 1) scale = 1;

    size_t rom_size = 0;
    uint8_t *rom = read_file(rom_path, &rom_size);
    if (!rom) { fprintf(stderr, "Could not read ROM '%s'\n", rom_path); return 1; }

    bool known = wspatch_matches(rom, rom_size);
    bool builtin = engine_opt == 1 || (engine_opt == 0 && known);
    if (builtin && use_wspatch) {
        if (known) { apply_wspatch(rom, rom_size); wspatch_ok = true; printf("Camera patch applied.\n"); }
        else fprintf(stderr, "Note: unrecognised ROM revision; camera patch not applied.\n");
    }
    if (patch_path && !apply_ips(patch_path, rom, rom_size)) return 1;

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
        return 1;
    }
    /* Optional: extra mappings for non-Xbox pads (gamecontrollerdb.txt next to the exe).
       Xbox/XInput controllers work without it. Silently ignored if the file is absent. */
    SDL_GameControllerAddMappingsFromFile("gamecontrollerdb.txt");

    if (builtin) {
        printf("Engine: built-in (widescreen)\n");
        int rc = run_builtin(rom, rom_size, scale, fullscreen);
        free(rom);
        return rc;
    }

    /* ---- libretro engine (compatibility path) ---- */
    printf("Engine: libretro\n");
    if (!load_core(core_path)) return 1;

    core.retro_set_environment(env_cb);
    core.retro_init();
    core.retro_set_video_refresh(video_cb);
    core.retro_set_audio_sample(audio_sample_cb);
    core.retro_set_audio_sample_batch(audio_batch_cb);
    core.retro_set_input_poll(input_poll_cb);
    core.retro_set_input_state(input_state_cb);

    struct retro_system_info si;
    memset(&si, 0, sizeof si);
    core.retro_get_system_info(&si);
    printf("Core: %s %s\n", si.library_name, si.library_version);

    struct retro_game_info gi;
    memset(&gi, 0, sizeof gi);
    gi.path = rom_path;
    gi.data = rom;
    gi.size = rom_size;

    int win_w = 256, win_h = 144; /* 16:9 views */
    if (!extended || view_mode == VIEW_NATIVE) { win_w = 160; win_h = 144; }
    else if (view_mode == VIEW_43) win_h = 192;

    /* Window/renderer must exist before the core's first video callback. */
    window = SDL_CreateWindow("Game Gear (libretro)",
                              SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                              win_w * scale, win_h * scale,
                              SDL_WINDOW_RESIZABLE | (fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0));
    if (!window) { fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError()); return 1; }
    renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
    if (!renderer) { fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError()); return 1; }

    if (!core.retro_load_game(&gi)) {
        fprintf(stderr, "Core rejected the ROM\n");
        return 1;
    }
    core.retro_get_system_av_info(&av);
    sample_rate = av.timing.sample_rate > 0 ? av.timing.sample_rate : 44100.0;
    double fps = av.timing.fps > 0 ? av.timing.fps : 60.0;

    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = (int)(sample_rate + 0.5);
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    audio_dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (audio_dev) SDL_PauseAudioDevice(audio_dev, 0);
    else fprintf(stderr, "Audio disabled: %s\n", SDL_GetError());

    open_first_pad();

    Uint64 freq = SDL_GetPerformanceFrequency();
    Uint64 next = SDL_GetPerformanceCounter();
    Uint64 step = (Uint64)((double)freq / fps);

    while (running) {
        handle_events();
        core.retro_run();
        render();
        pace(&next, step, freq);
    }

    core.retro_unload_game();
    core.retro_deinit();
    if (audio_dev) SDL_CloseAudioDevice(audio_dev);
    if (pad) SDL_GameControllerClose(pad);
    if (texture) SDL_DestroyTexture(texture);
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    SDL_Quit();
    DL_CLOSE(core.handle);
    free(rom);
    return 0;
}
