//
// Copyright(C) 1993-1996 Id Software, Inc.
// Copyright(C) 2005-2014 Simon Howard
// Copyright(C) 2008 David Flater
// Copyright(C) 2026 inMusic NI GmbH
//
// This program is free software; you can redistribute it and/or
// modify it under the terms of the GNU General Public License
// as published by the Free Software Foundation; either version 2
// of the License, or (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// SPDX-License-Identifier: GPL-2.0-or-later
//
// DESCRIPTION:
//	Sound effects through ALSA, for systems without SDL (Maschine+ and
//	other small Linux devices). GetSfxLumpName and the module table are
//	taken from i_sdlsound.c.
//
//	Doom's sound effects are 8-bit unsigned mono lumps in the DMX format,
//	mostly at 11025 Hz. A thread mixes the playing channels into a 16-bit
//	stereo stream at snd_samplerate and writes it to the ALSA device named by
//	the FBDOOM_ALSA_DEVICE environment variable ("plughw:0,0" if unset;
//	the "plug" layer converts to what the hardware takes). No music.
//

#include <alsa/asoundlib.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "deh_str.h"
#include "doomtype.h"
#include "i_sound.h"
#include "m_misc.h"
#include "w_wad.h"
#include "z_zone.h"

#define NUM_CHANNELS 16
#define PERIOD_FRAMES 256

extern int snd_samplerate;

typedef struct
{
    const byte *data;   // 8-bit unsigned samples
    unsigned int length;
    unsigned int rate;
} alsa_sound_t;

typedef struct
{
    const alsa_sound_t *sound;   // NULL: the channel is free
    uint64_t position;           // fixed point with 16 fraction bits, in samples (64 bits: long sounds do not wrap)
    uint32_t step;
    int left, right;             // 0..254
} alsa_channel_t;

static boolean use_sfx_prefix;
static snd_pcm_t *pcm;
static pthread_t mixer_thread;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static volatile boolean running;
static alsa_channel_t channels[NUM_CHANNELS];

static void GetSfxLumpName(sfxinfo_t *sfx, char *buf, size_t buf_len)
{
    if (sfx->link != NULL)
    {
        sfx = sfx->link;
    }
    if (use_sfx_prefix)
    {
        M_snprintf(buf, buf_len, "ds%s", DEH_String(sfx->name));
    }
    else
    {
        M_StringCopy(buf, DEH_String(sfx->name), buf_len);
    }
}

static int I_ALSA_GetSfxLumpNum(sfxinfo_t *sfx)
{
    char name[9];

    GetSfxLumpName(sfx, name, sizeof(name));
    return W_GetNumForName(name);
}

// Reads the DMX header of a sound lump: format 3, the sample rate, the length;
// the first and last 16 samples are padding.
static const alsa_sound_t *GetSound(sfxinfo_t *sfx)
{
    alsa_sound_t *sound;
    const byte *lump;
    unsigned int length;
    int lumpnum;

    if (sfx->driver_data != NULL)
    {
        return sfx->driver_data;
    }
    {
        char name[9];

        // not W_GetNumForName: the sound table starts with "none", which has no lump
        GetSfxLumpName(sfx, name, sizeof(name));
        lumpnum = W_CheckNumForName(name);
        if (lumpnum < 0)
        {
            return NULL;
        }
    }
    length = W_LumpLength(lumpnum);
    lump = W_CacheLumpNum(lumpnum, PU_STATIC);
    if (length < 8 || lump[0] != 0x03 || lump[1] != 0x00)
    {
        return NULL;
    }
    sound = Z_Malloc(sizeof(*sound), PU_STATIC, NULL);
    sound->rate = lump[2] | (lump[3] << 8);
    sound->length = lump[4] | (lump[5] << 8) | (lump[6] << 16) | ((unsigned) lump[7] << 24);
    if (sound->length > length - 8)
    {
        sound->length = length - 8;
    }
    sound->data = lump + 8;
    if (sound->length > 32)
    {
        sound->data += 16;
        sound->length -= 32;
    }
    sfx->driver_data = sound;
    return sound;
}

static void SetPan(alsa_channel_t *channel, int vol, int sep)
{
    // vol 0..127, sep 0 (left) .. 254 (right), as the SDL module takes them
    channel->left = ((254 - sep) * vol) / 127;
    channel->right = (sep * vol) / 127;
}

static void *MixerLoop(void *unused)
{
    static int16_t buffer[PERIOD_FRAMES * 2];
    int mix[PERIOD_FRAMES * 2];
    int i, c;

    (void) unused;
    while (running)
    {
        memset(mix, 0, sizeof(mix));
        pthread_mutex_lock(&lock);
        for (c = 0; c < NUM_CHANNELS; ++c)
        {
            alsa_channel_t *channel = &channels[c];

            if (channel->sound == NULL)
            {
                continue;
            }
            for (i = 0; i < PERIOD_FRAMES; ++i)
            {
                unsigned int index = (unsigned int) (channel->position >> 16);
                int sample;

                if (index >= channel->sound->length)
                {
                    channel->sound = NULL;
                    break;
                }
                sample = ((int) channel->sound->data[index] - 128) << 8;
                mix[2 * i] += sample * channel->left / 254;
                mix[2 * i + 1] += sample * channel->right / 254;
                channel->position += channel->step;
            }
        }
        pthread_mutex_unlock(&lock);

        for (i = 0; i < PERIOD_FRAMES * 2; ++i)
        {
            buffer[i] = mix[i] > 32767 ? 32767 : mix[i] < -32768 ? -32768 : mix[i];
        }
        if (snd_pcm_writei(pcm, buffer, PERIOD_FRAMES) < 0)
        {
            // an underrun: start again
            snd_pcm_prepare(pcm);
        }
    }
    return NULL;
}

static boolean I_ALSA_InitSound(boolean _use_sfx_prefix)
{
    const char *device = getenv("FBDOOM_ALSA_DEVICE");
    int err;

    use_sfx_prefix = _use_sfx_prefix;
    if (device == NULL)
    {
        device = "plughw:0,0";
    }
    err = snd_pcm_open(&pcm, device, SND_PCM_STREAM_PLAYBACK, 0);
    if (err == 0)
    {
        // 30 ms of latency: short enough to feel immediate
        err = snd_pcm_set_params(pcm, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED, 2, snd_samplerate, 1,
                                 30000);
    }
    if (err < 0)
    {
        fprintf(stderr, "I_ALSA_InitSound: %s: %s\n", device, snd_strerror(err));
        if (pcm != NULL)
        {
            snd_pcm_close(pcm);
            pcm = NULL;
        }
        return false;
    }
    running = true;
    if (pthread_create(&mixer_thread, NULL, MixerLoop, NULL) != 0)
    {
        snd_pcm_close(pcm);
        pcm = NULL;
        return false;
    }
    printf("I_ALSA_InitSound: sound effects on %s at %d Hz\n", device, snd_samplerate);
    return true;
}

static void I_ALSA_ShutdownSound(void)
{
    if (pcm == NULL)
    {
        return;
    }
    running = false;
    pthread_join(mixer_thread, NULL);
    snd_pcm_drop(pcm);
    snd_pcm_close(pcm);
    pcm = NULL;
}

static void I_ALSA_UpdateSound(void)
{
}

static void I_ALSA_UpdateSoundParams(int channel, int vol, int sep)
{
    if (channel < 0 || channel >= NUM_CHANNELS)
    {
        return;
    }
    pthread_mutex_lock(&lock);
    SetPan(&channels[channel], vol, sep);
    pthread_mutex_unlock(&lock);
}

static int I_ALSA_StartSound(sfxinfo_t *sfx, int channel, int vol, int sep)
{
    const alsa_sound_t *sound;

    if (channel < 0 || channel >= NUM_CHANNELS)
    {
        return -1;
    }
    sound = GetSound(sfx);
    if (sound == NULL || sound->rate == 0)
    {
        return -1;
    }
    pthread_mutex_lock(&lock);
    channels[channel].sound = sound;
    channels[channel].position = 0;
    channels[channel].step = (uint32_t) (((uint64_t) sound->rate << 16) / snd_samplerate);
    SetPan(&channels[channel], vol, sep);
    pthread_mutex_unlock(&lock);
    return channel;
}

static void I_ALSA_StopSound(int channel)
{
    if (channel < 0 || channel >= NUM_CHANNELS)
    {
        return;
    }
    pthread_mutex_lock(&lock);
    channels[channel].sound = NULL;
    pthread_mutex_unlock(&lock);
}

static boolean I_ALSA_SoundIsPlaying(int channel)
{
    boolean playing;

    if (channel < 0 || channel >= NUM_CHANNELS)
    {
        return false;
    }
    pthread_mutex_lock(&lock);
    playing = channels[channel].sound != NULL;
    pthread_mutex_unlock(&lock);
    return playing;
}

static void I_ALSA_PrecacheSounds(sfxinfo_t *sounds, int num_sounds)
{
    int i;

    for (i = 0; i < num_sounds; ++i)
    {
        GetSound(&sounds[i]);
    }
}

static snddevice_t sound_alsa_devices[] =
{
    SNDDEVICE_SB,
    SNDDEVICE_PAS,
    SNDDEVICE_GUS,
    SNDDEVICE_WAVEBLASTER,
    SNDDEVICE_SOUNDCANVAS,
    SNDDEVICE_AWE32,
};

sound_module_t sound_alsa_module =
{
    sound_alsa_devices,
    arrlen(sound_alsa_devices),
    I_ALSA_InitSound,
    I_ALSA_ShutdownSound,
    I_ALSA_GetSfxLumpNum,
    I_ALSA_UpdateSound,
    I_ALSA_UpdateSoundParams,
    I_ALSA_StartSound,
    I_ALSA_StopSound,
    I_ALSA_SoundIsPlaying,
    I_ALSA_PrecacheSounds,
};
