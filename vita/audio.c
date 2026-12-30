/* One producer (the HLE) and one blocking Vita audio output thread.
 * The game fills signed mono PCM at 8 kHz. Queue sizes are reported in bytes. */
#include <SDL3/SDL.h>
#include "profile.h"
#include <psp2/audioout.h>
#include <stdatomic.h>

enum { QUEUE = 4096, FRAMES = 128 };
struct SDL_AudioStream {
    int port;
    SceUID thread;
    atomic_uint head, tail;
    atomic_bool paused, stop;
    int16_t pcm[QUEUE];
};
static SDL_AudioStream audio;

static int play(SceSize args, void *argp) {
    (void)args; (void)argp;
    int16_t buffers[2][FRAMES];
    unsigned which = 0;
    while (!atomic_load(&audio.stop)) {
        if (atomic_load(&audio.paused)) {
            sceKernelDelayThread(4000);
            continue;
        }
        unsigned tail = atomic_load(&audio.tail);
        unsigned count = atomic_load(&audio.head) - tail;
        if (count > FRAMES) count = FRAMES;
        int16_t *out = buffers[which];
        for (unsigned i = 0; i < count; i++) out[i] = audio.pcm[(tail + i) % QUEUE];
        memset(out + count, 0, (FRAMES - count) * sizeof(*out));
        BBV_AUDIO_MISSING(FRAMES-count);
        atomic_store(&audio.tail, tail + count);
        if (sceAudioOutOutput(audio.port, out) < 0) sceKernelDelayThread(16000);
        which ^= 1;
    }
    sceAudioOutOutput(audio.port, NULL);
    return 0;
}

static void close_audio(void) {
    atomic_store(&audio.stop, true);
    sceKernelWaitThreadEnd(audio.thread, NULL, NULL);
    sceKernelDeleteThread(audio.thread);
    sceAudioOutReleasePort(audio.port);
}

SDL_AudioStream *SDL_OpenAudioDeviceStream(uint32_t dev, const SDL_AudioSpec *spec, void *cb, void *ud) {
    (void)dev; (void)cb; (void)ud;
    if (!spec || spec->channels != 1 || spec->format != SDL_AUDIO_S16 || spec->freq != 8000) return NULL;
    audio.port = sceAudioOutOpenPort(SCE_AUDIO_OUT_PORT_TYPE_VOICE, FRAMES, 8000, SCE_AUDIO_OUT_MODE_MONO);
    if (audio.port < 0) return NULL;
    atomic_store(&audio.paused, true);
    audio.thread = sceKernelCreateThread("bounce_pcm", play, 0x60, 16384, 0, 0, NULL);
    if (audio.thread < 0 || sceKernelStartThread(audio.thread, 0, NULL) < 0) {
        if (audio.thread >= 0) sceKernelDeleteThread(audio.thread);
        sceAudioOutReleasePort(audio.port);
        return NULL;
    }
    atexit(close_audio);
    return &audio;
}

bool SDL_ResumeAudioStreamDevice(SDL_AudioStream *s) {
    atomic_store(&s->paused, false);
    return true;
}
bool SDL_PauseAudioStreamDevice(SDL_AudioStream *s) {
    atomic_store(&s->paused, true);
    return true;
}
int SDL_GetAudioStreamQueued(SDL_AudioStream *s) {
    return (int)(atomic_load(&s->head) - atomic_load(&s->tail)) * 2;
}
bool SDL_PutAudioStreamData(SDL_AudioStream *s, const void *buf, int len) {
    if (!buf || len < 0 || (len & 1)) return false;
    unsigned head = atomic_load(&s->head);
    unsigned n = (unsigned)len / 2;
    if (n > QUEUE - (head - atomic_load(&s->tail))) return false;
    unsigned first = QUEUE - head % QUEUE;
    if (first > n) first = n;
    memcpy(s->pcm + head % QUEUE, buf, first * 2);
    memcpy(s->pcm, (const char *)buf + first * 2, (n - first) * 2);
    atomic_store(&s->head, head + n);
    return true;
}
