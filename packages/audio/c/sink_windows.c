#define COBJMACROS

#include "sink.h"

#include <pthread.h>

#include <objbase.h>
#include <mmreg.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BYM_FRAME_BYTES 8u
#define BYM_BUFFER_TICKS 2000000
#define BYM_TICK_MS 10u
#define BYM_STALL_MS 4000u
#define BYM_DRAIN_MS 2000u
#define BYM_LOOK_MS 1000u
#define BYM_QUIET_PARTS 5

static const GUID enumerator_class = { 0xbcde0395, 0xe52f, 0x467c, { 0x8e, 0x3d, 0xc4, 0x57, 0x92, 0x91, 0x69, 0x2e } };
static const GUID enumerator_id = { 0xa95664d2, 0x9614, 0x4f35, { 0xa7, 0x46, 0xde, 0x8d, 0xb6, 0x36, 0x17, 0xe6 } };
static const GUID client_id = { 0x1cb9ad4c, 0xdbfa, 0x4c32, { 0xb1, 0x78, 0xc2, 0xf5, 0x68, 0xa7, 0x03, 0xb2 } };
static const GUID render_id = { 0xf294acfc, 0x3146, 0x4483, { 0xa7, 0xbf, 0xad, 0xdc, 0xa7, 0xc2, 0x60, 0xe2 } };
static const GUID float_format = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71 } };

struct BymSink {
    pthread_mutex_t mu;
    HANDLE nudge;
    IMMDeviceEnumerator *devices;
    IAudioClient *client;
    IAudioRenderClient *render;
    LPWSTR device_id;
    BymStop stop;
    ULONGLONG looked_at;
    ULONGLONG quiet_at;
    int64_t quiet_frames;
    UINT32 room;
    int64_t device_ms;
    int32_t rate;
    int32_t started;
    int32_t held;
    int32_t deaf;
};

static int32_t is_stopped(BymSink *s) {
    return s->stop.callback && s->stop.callback(s->stop.opaque);
}

static void put_err(char *buf, int32_t cap, HRESULT hr) {
    if (!buf || cap <= 0) return;
    if (hr == S_OK) snprintf(buf, (size_t)cap, "audio output stalled");
    else snprintf(buf, (size_t)cap, "Windows audio error 0x%08lx", (unsigned long)hr);
}

static WAVEFORMATEXTENSIBLE pcm_desc(int32_t rate) {
    WAVEFORMATEXTENSIBLE f;
    memset(&f, 0, sizeof(f));
    f.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    f.Format.nChannels = 2;
    f.Format.nSamplesPerSec = (DWORD)rate;
    f.Format.nAvgBytesPerSec = (DWORD)rate * BYM_FRAME_BYTES;
    f.Format.nBlockAlign = BYM_FRAME_BYTES;
    f.Format.wBitsPerSample = 32;
    f.Format.cbSize = sizeof(f) - sizeof(f.Format);
    f.Samples.wValidBitsPerSample = 32;
    f.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    f.SubFormat = float_format;
    return f;
}

static void drop_device(BymSink *s) {
    if (s->client) IAudioClient_Stop(s->client);
    if (s->render) IAudioRenderClient_Release(s->render);
    if (s->client) IAudioClient_Release(s->client);
    CoTaskMemFree(s->device_id);
    s->render = NULL;
    s->client = NULL;
    s->device_id = NULL;
    s->started = 0;
}

static HRESULT start_client(BymSink *s, IMMDevice *device) {
    WAVEFORMATEXTENSIBLE format = pcm_desc(s->rate);
    DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    REFERENCE_TIME latency = 0;
    HRESULT hr = IMMDevice_Activate(device, &client_id, CLSCTX_ALL, NULL, (void **)&s->client);
    if (SUCCEEDED(hr)) hr = IAudioClient_Initialize(s->client, AUDCLNT_SHAREMODE_SHARED, flags, BYM_BUFFER_TICKS, 0, &format.Format, NULL);
    if (SUCCEEDED(hr)) hr = IAudioClient_GetBufferSize(s->client, &s->room);
    if (SUCCEEDED(hr)) hr = IAudioClient_GetService(s->client, &render_id, (void **)&s->render);
    if (SUCCEEDED(hr) && SUCCEEDED(IAudioClient_GetStreamLatency(s->client, &latency))) s->device_ms = latency / 10000;
    return hr;
}

static HRESULT open_device(BymSink *s) {
    IMMDevice *device = NULL;
    s->looked_at = GetTickCount64();
    s->deaf = FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(s->devices, eRender, eMultimedia, &device));
    if (s->deaf) return S_OK;
    HRESULT hr = IMMDevice_GetId(device, &s->device_id);
    if (SUCCEEDED(hr)) hr = start_client(s, device);
    IMMDevice_Release(device);
    if (FAILED(hr)) drop_device(s);
    return hr;
}

static int64_t quiet_waiting(BymSink *s) {
    ULONGLONG now = GetTickCount64();
    int64_t gone = s->started ? (int64_t)(now - s->quiet_at) * s->rate / 1000 : 0;
    s->quiet_at = now;
    s->quiet_frames = s->quiet_frames > gone ? s->quiet_frames - gone : 0;
    return s->quiet_frames;
}

static UINT32 put_quietly(BymSink *s, UINT32 frames) {
    int64_t room = s->rate / BYM_QUIET_PARTS - quiet_waiting(s);
    UINT32 n = room <= 0 ? 0 : (int64_t)frames < room ? frames : (UINT32)room;
    s->quiet_frames += n;
    s->started = 1;
    return n;
}

static int32_t device_changed(BymSink *s) {
    IMMDevice *device = NULL;
    LPWSTR id = NULL;
    if (FAILED(IMMDeviceEnumerator_GetDefaultAudioEndpoint(s->devices, eRender, eMultimedia, &device))) return 0;
    int32_t changed = SUCCEEDED(IMMDevice_GetId(device, &id)) && wcscmp(id, s->device_id) != 0;
    CoTaskMemFree(id);
    IMMDevice_Release(device);
    return changed;
}

static HRESULT follow_device(BymSink *s) {
    if (!s->client && !s->deaf) return open_device(s);
    if (GetTickCount64() - s->looked_at < BYM_LOOK_MS) return S_OK;
    s->looked_at = GetTickCount64();
    if (!s->deaf && !device_changed(s)) return S_OK;
    drop_device(s);
    s->quiet_frames = 0;
    return open_device(s);
}

BymSink *bym_sink_open(int32_t sample_rate, BymStop stop, char *err_buf, int32_t err_cap) {
    CO_MTA_USAGE_COOKIE kept;
    CoIncrementMTAUsage(&kept);
    BymSink *s = (BymSink *)calloc(1, sizeof(BymSink));
    if (!s) return NULL;
    s->rate = sample_rate;
    s->stop = stop;
    pthread_mutex_init(&s->mu, NULL);
    s->nudge = CreateEventW(NULL, FALSE, FALSE, NULL);
    HRESULT hr = s->nudge ? CoCreateInstance(&enumerator_class, NULL, CLSCTX_ALL, &enumerator_id, (void **)&s->devices) : E_OUTOFMEMORY;
    if (SUCCEEDED(hr)) hr = open_device(s);
    if (SUCCEEDED(hr)) return s;
    put_err(err_buf, err_cap, hr);
    bym_sink_close(s);
    return NULL;
}

static HRESULT start_if_idle(BymSink *s) {
    if (s->started || s->held) return S_OK;
    HRESULT hr = IAudioClient_Start(s->client);
    if (SUCCEEDED(hr)) s->started = 1;
    return hr;
}

static HRESULT copy_in(BymSink *s, const float *pcm, UINT32 frames) {
    BYTE *into = NULL;
    HRESULT hr = IAudioRenderClient_GetBuffer(s->render, frames, &into);
    if (FAILED(hr)) return hr;
    memcpy(into, pcm, (size_t)frames * BYM_FRAME_BYTES);
    return IAudioRenderClient_ReleaseBuffer(s->render, frames, 0);
}

static HRESULT put_some(BymSink *s, const float *pcm, UINT32 frames, UINT32 *put) {
    UINT32 waiting = 0;
    HRESULT hr = follow_device(s);
    if (SUCCEEDED(hr) && s->deaf) {
        *put = put_quietly(s, frames);
        return S_OK;
    }
    if (SUCCEEDED(hr)) hr = IAudioClient_GetCurrentPadding(s->client, &waiting);
    if (FAILED(hr)) return hr;
    UINT32 free_frames = s->room > waiting ? s->room - waiting : 0;
    UINT32 n = frames < free_frames ? frames : free_frames;
    if (n > 0) hr = copy_in(s, pcm, n);
    if (SUCCEEDED(hr)) *put = n;
    return SUCCEEDED(hr) ? start_if_idle(s) : hr;
}

static HRESULT step(BymSink *s, const float *pcm, UINT32 frames, UINT32 *put, int32_t *held) {
    HRESULT hr = S_OK;
    *put = 0;
    pthread_mutex_lock(&s->mu);
    *held = s->held;
    if (!s->held) hr = put_some(s, pcm, frames, put);
    if (FAILED(hr)) drop_device(s);
    pthread_mutex_unlock(&s->mu);
    return hr;
}

int32_t bym_sink_write(BymSink *s, const float *pcm, int32_t frames, char *err_buf, int32_t err_cap) {
    if (!s || frames <= 0) return 0;
    UINT32 left = (UINT32)frames;
    ULONGLONG moved_at = GetTickCount64();
    HRESULT hr = S_OK;
    while (left > 0) {
        UINT32 put = 0;
        int32_t held = 0;
        if (is_stopped(s)) break;
        hr = step(s, pcm, left, &put, &held);
        pcm += (size_t)put * 2;
        left -= put;
        if (put > 0 || held) moved_at = GetTickCount64();
        if (GetTickCount64() - moved_at > BYM_STALL_MS) break;
        if (left > 0) WaitForSingleObject(s->nudge, held ? 50u : BYM_TICK_MS);
    }
    if (left == 0) return 0;
    put_err(err_buf, err_cap, hr);
    return -1;
}

static UINT32 frames_waiting(BymSink *s) {
    UINT32 waiting = 0;
    if (s->deaf) return (UINT32)quiet_waiting(s);
    if (!s->client || FAILED(IAudioClient_GetCurrentPadding(s->client, &waiting))) return 0;
    return waiting;
}

int64_t bym_sink_latency_ms(BymSink *s) {
    if (!s) return 0;
    pthread_mutex_lock(&s->mu);
    int64_t ms = s->client || s->deaf ? (int64_t)frames_waiting(s) * 1000 / s->rate + s->device_ms : 0;
    pthread_mutex_unlock(&s->mu);
    return ms;
}

void bym_sink_warm(void) {}

void bym_sink_wake(BymSink *s) {
    if (s) SetEvent(s->nudge);
}

void bym_sink_hold(BymSink *s, int32_t on) {
    if (!s) return;
    pthread_mutex_lock(&s->mu);
    s->held = on != 0;
    if (s->deaf) {
        quiet_waiting(s);
        s->started = !s->held;
    } else if (s->held && s->started) {
        IAudioClient_Stop(s->client);
        s->started = 0;
    } else if (!s->held && s->client && frames_waiting(s) > 0) {
        start_if_idle(s);
    }
    pthread_mutex_unlock(&s->mu);
    bym_sink_wake(s);
}

void bym_sink_drain(BymSink *s) {
    if (!s) return;
    ULONGLONG until = GetTickCount64() + BYM_DRAIN_MS;
    while (!is_stopped(s) && GetTickCount64() < until) {
        pthread_mutex_lock(&s->mu);
        UINT32 waiting = s->started ? frames_waiting(s) : 0;
        pthread_mutex_unlock(&s->mu);
        if (waiting == 0) break;
        WaitForSingleObject(s->nudge, BYM_TICK_MS);
    }
}

void bym_sink_flush(BymSink *s) {
    if (!s) return;
    pthread_mutex_lock(&s->mu);
    if (s->client) {
        IAudioClient_Stop(s->client);
        IAudioClient_Reset(s->client);
    }
    s->quiet_frames = 0;
    s->started = 0;
    s->held = 0;
    pthread_mutex_unlock(&s->mu);
    bym_sink_wake(s);
}

void bym_sink_close(BymSink *s) {
    if (!s) return;
    drop_device(s);
    if (s->devices) IMMDeviceEnumerator_Release(s->devices);
    if (s->nudge) CloseHandle(s->nudge);
    pthread_mutex_destroy(&s->mu);
    free(s);
}
