#ifndef BBV_PROFILE_H
#define BBV_PROFILE_H
/* The release build has zero instrumentation. Profile scopes are main-thread
 * only; the audio counter is atomic and worker spans are published by jobs. */
#ifdef NGA_PROFILE
#include <stdint.h>
#include <psp2/kernel/processmgr.h>
enum {
    BBV_OTHER, BBV_HLE, BBV_GEOMETRY, BBV_TEXTURE, BBV_UPLOAD, BBV_SUBMIT,
    BBV_COMPOSITE, BBV_FBWALK, BBV_WORKER_WAIT, BBV_AUDIO, BBV_INPUT,
    BBV_ASSET, BBV_FADE, BBV_PACING, BBV_SWAP, BBV_OVERLAY,
    BBV_A6AC0, BBV_A36C0, BBV_29D5C, BBV_9A1FC, BBV_35F44, BBV_82B44, BBV_63E1C, BBV_671F4, BBV_20EA0, BBV_33F7C, BBV_87948, BBV_85044,
    BBV_LR_29F28, BBV_LR_29F3C, BBV_LR_29F70, BBV_LR_29F8C, BBV_LR_29FAC, BBV_LR_29FC8, BBV_LR_2A0A0, BBV_LR_2A0E4, BBV_LR_2A110, BBV_LR_2A1E4, BBV_LR_2A20C, BBV_PHASES
};
typedef struct { unsigned epoch, previous; } BbvScope;
extern int bbv_prof_active;
BbvScope bbv_prof_enter(unsigned phase);
void bbv_prof_leave(BbvScope *s);
void bbv_prof_dispatch(uint32_t address);
void bbv_prof_asset(const char *leaf, uint32_t bytes);
void bbv_prof_upload(uint32_t bytes);
void bbv_prof_workers(uint32_t us);
void bbv_prof_audio(unsigned missing);
void bbv_prof_delay(uint32_t us);
uint64_t bbv_collision_start(void);
void bbv_collision_end(uint64_t started);
void bbv_prof_request(void);
void bbv_scene_mark(uint32_t pc);
#define BBV_SCENE_MARK(pc) do { if (bbv_prof_active) bbv_scene_mark(pc); } while (0)
int bbv_prof_should_tick(void);
enum {
    BBV_CAPTURE_IDLE, BBV_CAPTURE_RECORD, BBV_CAPTURE_EMPTY, BBV_CAPTURE_LIMIT,
    BBV_CAPTURE_ERROR, BBV_CAPTURE_SAVED, BBV_CAPTURE_RESTART
};
int bbv_prof_status(unsigned *slot);
void bbv_prof_pause(void);
void bbv_prof_frame(uint32_t scene, int gameplay, unsigned fps_mode,
                    uint32_t heap, uint32_t tris, uint32_t sprites,
                    unsigned workers, unsigned width, unsigned height);
#define BBV_SCOPE(phase) BbvScope bbv_scope_ __attribute__((cleanup(bbv_prof_leave))) = bbv_prof_active ? bbv_prof_enter(phase) : (BbvScope){0,0}
#define BBV_DISPATCH(a) do { if (bbv_prof_active) bbv_prof_dispatch(a); } while (0)
#define BBV_ASSET_READ(a,b) bbv_prof_asset(a,b)
#define BBV_UPLOAD_BYTES(n) do { if (bbv_prof_active) bbv_prof_upload(n); } while (0)
#define BBV_WORKER_US(n) do { if (bbv_prof_active) bbv_prof_workers(n); } while (0)
#define BBV_AUDIO_MISSING(n) bbv_prof_audio(n)
#define BBV_PAUSE() bbv_prof_pause()
#else
#define BBV_SCENE_MARK(pc) ((void)0)
#define BBV_SCOPE(phase) ((void)0)
#define BBV_DISPATCH(a) ((void)0)
#define BBV_ASSET_READ(a,b) ((void)0)
#define BBV_UPLOAD_BYTES(n) ((void)0)
#define BBV_WORKER_US(n) ((void)0)
#define BBV_AUDIO_MISSING(n) ((void)0)
#define BBV_PAUSE() ((void)0)
#endif
#endif
