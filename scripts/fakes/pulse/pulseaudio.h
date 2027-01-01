#ifndef FAKE_PULSE_H
#define FAKE_PULSE_H

#include <stddef.h>
#include <stdint.h>
#include <sys/time.h>

#define PA_USEC_INVALID ((pa_usec_t)-1)
#define PA_CONTEXT_IS_GOOD(state) ((state) >= PA_CONTEXT_CONNECTING && (state) <= PA_CONTEXT_READY)
#define PA_STREAM_IS_GOOD(state) ((state) == PA_STREAM_CREATING || (state) == PA_STREAM_READY)

typedef uint64_t pa_usec_t;
typedef struct pa_threaded_mainloop pa_threaded_mainloop;
typedef struct pa_context pa_context;
typedef struct pa_stream pa_stream;
typedef struct pa_operation pa_operation;
typedef struct pa_time_event pa_time_event;
typedef struct pa_spawn_api pa_spawn_api;
typedef struct pa_channel_map pa_channel_map;
typedef struct pa_cvolume pa_cvolume;
typedef struct pa_mainloop_api { void (*time_free)(pa_time_event *e); } pa_mainloop_api;

enum { PA_OK = 0, PA_ERR_INTERNAL = 10, PA_ERR_NODATA = 21 };
typedef enum { PA_CONTEXT_NOFLAGS = 0 } pa_context_flags_t;
typedef enum { PA_CONTEXT_CONNECTING = 1, PA_CONTEXT_READY = 4 } pa_context_state_t;
typedef enum { PA_STREAM_CREATING = 1, PA_STREAM_READY = 2, PA_STREAM_FAILED = 3 } pa_stream_state_t;
typedef enum { PA_OPERATION_RUNNING = 0 } pa_operation_state_t;
typedef enum { PA_SEEK_RELATIVE = 0 } pa_seek_mode_t;
typedef enum { PA_SAMPLE_FLOAT32LE = 5 } pa_sample_format_t;
typedef unsigned pa_stream_flags_t;
enum { PA_STREAM_INTERPOLATE_TIMING = 2, PA_STREAM_AUTO_TIMING_UPDATE = 8, PA_STREAM_ADJUST_LATENCY = 0x2000 };

typedef struct { pa_sample_format_t format; uint32_t rate; uint8_t channels; } pa_sample_spec;
typedef struct { uint32_t maxlength, tlength, prebuf, minreq, fragsize; } pa_buffer_attr;

typedef void (*pa_context_notify_cb_t)(pa_context *c, void *user);
typedef void (*pa_stream_notify_cb_t)(pa_stream *s, void *user);
typedef void (*pa_stream_request_cb_t)(pa_stream *s, size_t bytes, void *user);
typedef void (*pa_stream_success_cb_t)(pa_stream *s, int ok, void *user);
typedef void (*pa_free_cb_t)(void *data);
typedef void (*pa_time_event_cb_t)(pa_mainloop_api *api, pa_time_event *e, const struct timeval *at, void *user);

pa_usec_t pa_rtclock_now(void);
const char *pa_strerror(int code);

pa_threaded_mainloop *pa_threaded_mainloop_new(void);
pa_mainloop_api *pa_threaded_mainloop_get_api(pa_threaded_mainloop *m);
int pa_threaded_mainloop_start(pa_threaded_mainloop *m);
void pa_threaded_mainloop_stop(pa_threaded_mainloop *m);
void pa_threaded_mainloop_free(pa_threaded_mainloop *m);
void pa_threaded_mainloop_lock(pa_threaded_mainloop *m);
void pa_threaded_mainloop_unlock(pa_threaded_mainloop *m);
void pa_threaded_mainloop_signal(pa_threaded_mainloop *m, int wait);
void pa_threaded_mainloop_wait(pa_threaded_mainloop *m);

pa_context *pa_context_new(pa_mainloop_api *api, const char *name);
void pa_context_set_state_callback(pa_context *c, pa_context_notify_cb_t cb, void *user);
int pa_context_connect(pa_context *c, const char *server, pa_context_flags_t flags, const pa_spawn_api *api);
void pa_context_disconnect(pa_context *c);
void pa_context_unref(pa_context *c);
int pa_context_errno(const pa_context *c);
pa_context_state_t pa_context_get_state(const pa_context *c);
pa_time_event *pa_context_rttime_new(const pa_context *c, pa_usec_t at, pa_time_event_cb_t cb, void *user);
void pa_context_rttime_restart(const pa_context *c, pa_time_event *e, pa_usec_t at);

pa_stream *pa_stream_new(pa_context *c, const char *name, const pa_sample_spec *spec, const pa_channel_map *map);
void pa_stream_set_state_callback(pa_stream *s, pa_stream_notify_cb_t cb, void *user);
void pa_stream_set_write_callback(pa_stream *s, pa_stream_request_cb_t cb, void *user);
int pa_stream_connect_playback(pa_stream *s, const char *device, const pa_buffer_attr *attr, pa_stream_flags_t flags, const pa_cvolume *volume, pa_stream *sync);
int pa_stream_disconnect(pa_stream *s);
void pa_stream_unref(pa_stream *s);
pa_stream_state_t pa_stream_get_state(const pa_stream *s);
size_t pa_stream_writable_size(const pa_stream *s);
int pa_stream_write(pa_stream *s, const void *data, size_t bytes, pa_free_cb_t free_cb, int64_t offset, pa_seek_mode_t seek);
int pa_stream_get_latency(pa_stream *s, pa_usec_t *us, int *negative);
pa_operation *pa_stream_cork(pa_stream *s, int on, pa_stream_success_cb_t cb, void *user);
pa_operation *pa_stream_flush(pa_stream *s, pa_stream_success_cb_t cb, void *user);
pa_operation *pa_stream_drain(pa_stream *s, pa_stream_success_cb_t cb, void *user);

pa_operation_state_t pa_operation_get_state(const pa_operation *o);
void pa_operation_cancel(pa_operation *o);
void pa_operation_unref(pa_operation *o);

#endif
