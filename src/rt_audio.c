/* Blitz3D Audio APIs (14 built-ins) backed natively by SDL2_mixer (WAV + OGG + 3D spatial). */
#include "vog_port.h"

#include <SDL2/SDL.h>
#include <SDL2/SDL_mixer.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const char *vog_str_cstr(const BBStr *s);
extern void vog_entity_world_pos(int32_t ent, float *ox, float *oy, float *oz);

typedef struct BBSound {
    Mix_Chunk *chunk;
    bool loop;
    bool is_3d;
} BBSound;

#define MAX_SOUNDS 512
#define MAX_MIX_CHANNELS 64
#define MUSIC_CHANNEL_HANDLE 0x7FFF0000

static BBSound g_sounds[MAX_SOUNDS];
static bool g_audio_ready = false;
static Mix_Music *g_cur_music = NULL;
static float g_listener_x = 0.0f, g_listener_y = 0.0f, g_listener_z = 0.0f, g_listener_yaw = 0.0f;
static float g_rolloff = 1.0f;
static int32_t g_listener_entity = 0;
/* Per-channel generation tags so expired Blitz3D channel handles never stomp reused mixer slots! */
static uint32_t g_chan_gen[MAX_MIX_CHANNELS];
static uint32_t g_next_chan_gen = 1;

static int32_t make_chan_handle(int slot) {
    uint32_t gen = g_next_chan_gen++;
    if (g_next_chan_gen >= 0x7F0000u) g_next_chan_gen = 1;
    g_chan_gen[slot] = gen;
    return (int32_t)((gen << 8) | (uint32_t)(slot + 1));
}

static int resolve_chan_slot(int32_t handle) {
    if (handle <= 0 || handle == MUSIC_CHANNEL_HANDLE) return -1;
    int slot = (handle & 0xFF) - 1;
    uint32_t gen = (uint32_t)handle >> 8;
    if (slot < 0 || slot >= MAX_MIX_CHANNELS) return -1;
    if (gen == 0 || g_chan_gen[slot] != gen) return -1;
    return slot;
}

void vog_audio_init(void) {
    if (g_vog_cfg.no_audio || g_vog_cfg.headless) return;
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0) {
        fprintf(stderr, "[Audio] SDL audio init skipped: %s\n", SDL_GetError());
        return;
    }
    int flags = MIX_INIT_OGG;
    Mix_Init(flags);
    if (Mix_OpenAudio(44100, MIX_DEFAULT_FORMAT, 2, 1024) != 0) {
        fprintf(stderr, "[Audio] Mix_OpenAudio failed: %s\n", Mix_GetError());
        return;
    }
    Mix_AllocateChannels(MAX_MIX_CHANNELS);
    g_audio_ready = true;
}

void vog_audio_shutdown(void) {
    if (!g_audio_ready) return;
    Mix_HaltChannel(-1);
    Mix_HaltMusic();
    if (g_cur_music) { Mix_FreeMusic(g_cur_music); g_cur_music = NULL; }
    for (int i = 1; i < MAX_SOUNDS; i++) {
        if (g_sounds[i].chunk) {
            Mix_FreeChunk(g_sounds[i].chunk);
            g_sounds[i].chunk = NULL;
        }
    }
    Mix_CloseAudio();
    Mix_Quit();
    g_audio_ready = false;
}

void vog_audio_update_listener(float x, float y, float z, float yaw_deg) {
    g_listener_x = x;
    g_listener_y = y;
    g_listener_z = z;
    g_listener_yaw = yaw_deg;
}

static int32_t load_sound_common(BBStr *filename, bool is_3d) {
    char path[1024];
    bool ok = vog_resolve_path(vog_str_cstr(filename), path, sizeof(path), false);
    __bbStrRelease(filename);
    if (!ok) return 0;

    for (int32_t i = 1; i < MAX_SOUNDS; i++) {
        if (!g_sounds[i].chunk && !g_sounds[i].is_3d && !g_sounds[i].loop) {
            if (g_audio_ready) {
                Mix_Chunk *c = Mix_LoadWAV(path);
                if (!c) return 0;
                g_sounds[i].chunk = c;
            } else {
                /* Headless/no-audio valid dummy handle so game sound init succeeds! */
                g_sounds[i].chunk = (Mix_Chunk *)(intptr_t)1;
            }
            g_sounds[i].loop = false;
            g_sounds[i].is_3d = is_3d;
            return i;
        }
    }
    return 0;
}

int32_t _floadsound(BBStr *filename) {
    return load_sound_common(filename, false);
}

int32_t _fload3dsound(BBStr *filename) {
    return load_sound_common(filename, true);
}

void _ffreesound(int32_t sound) {
    if (sound <= 0 || sound >= MAX_SOUNDS) return;
    if (g_audio_ready && g_sounds[sound].chunk && g_sounds[sound].chunk != (Mix_Chunk *)(intptr_t)1) {
        Mix_FreeChunk(g_sounds[sound].chunk);
    }
    g_sounds[sound].chunk = NULL;
    g_sounds[sound].loop = false;
    g_sounds[sound].is_3d = false;
}

void _floopsound(int32_t sound) {
    if (sound > 0 && sound < MAX_SOUNDS && g_sounds[sound].chunk) {
        g_sounds[sound].loop = true;
    }
}

int32_t _fplaysound(int32_t sound) {
    if (sound <= 0 || sound >= MAX_SOUNDS || !g_sounds[sound].chunk) return 0;
    if (!g_audio_ready) return 1;
    int ch = Mix_PlayChannel(-1, g_sounds[sound].chunk, g_sounds[sound].loop ? -1 : 0);
    return (ch >= 0 && ch < MAX_MIX_CHANNELS) ? make_chan_handle(ch) : 0;
}

int32_t _femitsound(int32_t sound, int32_t entity) {
    int32_t ch_h = _fplaysound(sound);
    if (ch_h <= 0 || !g_audio_ready) return ch_h;
    int ch = resolve_chan_slot(ch_h);
    if (ch < 0) return ch_h;
    if (g_listener_entity > 0) {
        vog_entity_world_pos(g_listener_entity, &g_listener_x, &g_listener_y, &g_listener_z);
    }
    float ex = 0, ey = 0, ez = 0;
    vog_entity_world_pos(entity, &ex, &ey, &ez);
    float dx = ex - g_listener_x;
    float dy = ey - g_listener_y;
    float dz = ez - g_listener_z;
    float dist = sqrtf(dx * dx + dy * dy + dz * dz) * g_rolloff;
    float atten = 1.0f / (1.0f + dist * 0.12f);
    if (atten < 0.0f) atten = 0.0f;
    if (atten > 1.0f) atten = 1.0f;
    Mix_Volume(ch, (int)(atten * MIX_MAX_VOLUME));
    /* Simple stereo pan */
    float rad = g_listener_yaw * (3.14159265f / 180.0f);
    float right_x = cosf(rad), right_z = -sinf(rad);
    float len = sqrtf(dx * dx + dz * dz) + 0.001f;
    float pan = (dx * right_x + dz * right_z) / len;
    if (pan < -1.0f) pan = -1.0f;
    if (pan > 1.0f) pan = 1.0f;
    uint8_t left = (uint8_t)((1.0f - (pan > 0 ? pan : 0)) * 255.0f);
    uint8_t right = (uint8_t)((1.0f + (pan < 0 ? pan : 0)) * 255.0f);
    Mix_SetPanning(ch, left, right);
    return ch_h;
}

int32_t _fplaymusic(BBStr *midifile) {
    char path[1024];
    bool ok = vog_resolve_path(vog_str_cstr(midifile), path, sizeof(path), false);
    __bbStrRelease(midifile);
    if (!ok) return 0;
    if (!g_audio_ready) return MUSIC_CHANNEL_HANDLE;
    if (g_cur_music) {
        Mix_HaltMusic();
        Mix_FreeMusic(g_cur_music);
        g_cur_music = NULL;
    }
    g_cur_music = Mix_LoadMUS(path);
    if (!g_cur_music) return 0;
    Mix_PlayMusic(g_cur_music, -1);
    return MUSIC_CHANNEL_HANDLE;
}

void _fchannelvolume(int32_t channel, float volume) {
    if (!g_audio_ready) return;
    if (volume < 0.0f) volume = 0.0f;
    if (volume > 1.0f) volume = 1.0f;
    int v = (int)(volume * MIX_MAX_VOLUME);
    if (channel == MUSIC_CHANNEL_HANDLE) {
        Mix_VolumeMusic(v);
    } else {
        int slot = resolve_chan_slot(channel);
        if (slot >= 0) Mix_Volume(slot, v);
    }
}

void _fchannelpan(int32_t channel, float pan) {
    if (!g_audio_ready) return;
    int slot = resolve_chan_slot(channel);
    if (slot < 0) return;
    if (pan < -1.0f) pan = -1.0f;
    if (pan > 1.0f) pan = 1.0f;
    uint8_t left = (uint8_t)((1.0f - (pan > 0 ? pan : 0)) * 255.0f);
    uint8_t right = (uint8_t)((1.0f + (pan < 0 ? pan : 0)) * 255.0f);
    Mix_SetPanning(slot, left, right);
}

void _fchannelpitch(int32_t channel, int32_t hertz) {
    (void)channel;
    (void)hertz;
    /* SDL2_mixer does not natively resample per-channel pitch without custom effect; safe no-op */
}

int32_t _fchannelplaying(int32_t channel) {
    if (!g_audio_ready) return 0;
    if (channel == MUSIC_CHANNEL_HANDLE) return Mix_PlayingMusic() ? 1 : 0;
    int slot = resolve_chan_slot(channel);
    if (slot < 0) return 0;
    return Mix_Playing(slot) ? 1 : 0;
}

void _fpausechannel(int32_t channel) {
    if (!g_audio_ready) return;
    if (channel == MUSIC_CHANNEL_HANDLE) Mix_PauseMusic();
    else {
        int slot = resolve_chan_slot(channel);
        if (slot >= 0) Mix_Pause(slot);
    }
}

void _fstopchannel(int32_t channel) {
    if (!g_audio_ready) return;
    if (channel == MUSIC_CHANNEL_HANDLE) Mix_HaltMusic();
    else {
        int slot = resolve_chan_slot(channel);
        if (slot >= 0) {
            Mix_HaltChannel(slot);
            g_chan_gen[slot] = 0;
        }
    }
}

int32_t _fcreatelistener(int32_t parent, float rolloff_factor, float doppler_scale, float distance_scale) {
    (void)doppler_scale;
    g_rolloff = (rolloff_factor > 0.0f ? rolloff_factor : 1.0f) * (distance_scale > 0.0f ? distance_scale : 1.0f);
    g_listener_entity = _fcreatepivot(parent);
    return g_listener_entity;
}
