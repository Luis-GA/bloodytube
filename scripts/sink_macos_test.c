#define _DEFAULT_SOURCE
#include <errno.h>
#include <pthread.h>

static int waits;

static int no_wait(pthread_cond_t *cv, pthread_mutex_t *mu, const struct timespec *at) {
    (void)cv;
    (void)mu;
    (void)at;
    waits++;
    return ETIMEDOUT;
}

#define pthread_cond_timedwait no_wait
#include "sink_macos.c"
#undef NDEBUG
#include <assert.h>

struct FakeQueue {
    AudioQueueBuffer bufs[BYM_AQ_BUFS];
    int allocated, queued, starts, refuse_enqueue, refuse_start;
    double played;
};

static struct FakeQueue fake;
static int stopping;

OSStatus AudioObjectGetPropertyData(AudioObjectID id, const AudioObjectPropertyAddress *at, UInt32 qs, const void *q, UInt32 *size, void *out) {
    (void)id;
    (void)qs;
    (void)q;
    UInt32 frames = 480;
    Float64 rate = 48000;
    memcpy(out, at->mSelector == kAudioDevicePropertyNominalSampleRate ? (void *)&rate : (void *)&frames, *size);
    return noErr;
}

OSStatus AudioQueueNewOutput(const AudioStreamBasicDescription *f, AudioQueueOutputCallback cb, void *u, void *l, void *m, UInt32 fl, AudioQueueRef *out) {
    (void)f;
    (void)cb;
    (void)u;
    (void)l;
    (void)m;
    (void)fl;
    *out = &fake;
    return noErr;
}

OSStatus AudioQueueAllocateBuffer(AudioQueueRef q, UInt32 bytes, AudioQueueBufferRef *out) {
    *out = &q->bufs[q->allocated++];
    (*out)->mAudioData = malloc(bytes);
    return noErr;
}

OSStatus AudioQueueEnqueueBuffer(AudioQueueRef q, AudioQueueBufferRef b, UInt32 n, const void *d) {
    (void)b;
    (void)n;
    (void)d;
    if (q->refuse_enqueue) return -50;
    q->queued++;
    return noErr;
}

OSStatus AudioQueueStart(AudioQueueRef q, const AudioTimeStamp *at) {
    (void)at;
    q->starts++;
    return q->refuse_start ? -66681 : noErr;
}

static int pauses;
OSStatus AudioQueuePause(AudioQueueRef q) { (void)q; pauses++; return noErr; }
OSStatus AudioQueueStop(AudioQueueRef q, bool now) { (void)q; (void)now; return noErr; }

OSStatus AudioQueueDispose(AudioQueueRef q, bool now) {
    (void)now;
    for (int i = 0; i < q->allocated; i++) free(q->bufs[i].mAudioData);
    return noErr;
}

OSStatus AudioQueueGetProperty(AudioQueueRef q, UInt32 id, void *out, UInt32 *size) {
    (void)q;
    (void)id;
    memset(out, 0, *size);
    return noErr;
}

OSStatus AudioQueueGetCurrentTime(AudioQueueRef q, void *line, AudioTimeStamp *out, bool *gap) {
    (void)line;
    (void)gap;
    out->mSampleTime = q->played;
    out->mFlags = kAudioTimeStampSampleTimeValid;
    return noErr;
}

static int stop_now(void *opaque) { return *(int *)opaque; }

static BymSink *fresh_sink(void) {
    memset(&fake, 0, sizeof(fake));
    waits = 0;
    stopping = 0;
    BymSink *s = bym_sink_open(48000, (BymStop){ stop_now, &stopping }, NULL, 0);
    assert(s);
    return s;
}

static int write_frames(BymSink *s, int32_t frames, char *err) {
    static float pcm[2048 * 2];
    return bym_sink_write(s, pcm, frames, err, 64);
}

static void fill(BymSink *s) {
    for (int i = 0; i < BYM_AQ_BUFS; i++) assert(write_frames(s, 480, NULL) == 0);
}

static void refused_buffers_stay_usable(void) {
    BymSink *s = fresh_sink();
    char err[64];
    fake.refuse_enqueue = 1;
    for (int i = 0; i < BYM_AQ_BUFS * 2; i++) assert(write_frames(s, 480, err) < 0);
    assert(strcmp(err, "AudioQueue error -50") == 0);
    fake.refuse_enqueue = 0;
    fill(s);
    assert(waits == 0 && fake.queued == BYM_AQ_BUFS);
    bym_sink_close(s);
}

static void missing_callbacks_end_the_write(void) {
    BymSink *s = fresh_sink();
    char err[64];
    fill(s);
    assert(write_frames(s, 480, err) < 0);
    assert(fake.starts == 2 && strcmp(err, "audio output stalled") == 0);
    bym_sink_close(s);
}

static void stop_ends_a_blocked_write(void) {
    BymSink *s = fresh_sink();
    fill(s);
    stopping = 1;
    assert(write_frames(s, 480, NULL) < 0);
    assert(waits == 0);
    bym_sink_close(s);
}

static void a_queue_that_cannot_start_is_reported(void) {
    BymSink *s = fresh_sink();
    fake.refuse_start = 1;
    assert(write_frames(s, 480, NULL) < 0);
    bym_sink_close(s);
}

static void latency_counts_queue_and_device(void) {
    BymSink *s = fresh_sink();
    fill(s);
    fake.played = 480;
    assert(bym_sink_latency_ms(s) == 70 + 20);
    bym_sink_close(s);
}

static void hold_pauses_and_resumes_queue_immediately(void) {
    BymSink *s = fresh_sink();
    pauses = 0;
    fill(s);
    int before = fake.starts;
    bym_sink_hold(s, 1);
    assert(pauses == 1);
    bym_sink_hold(s, 1);
    assert(pauses == 1);
    bym_sink_hold(s, 0);
    assert(fake.starts == before + 1);
    bym_sink_close(s);
}

int main(void) {
    refused_buffers_stay_usable();
    missing_callbacks_end_the_write();
    stop_ends_a_blocked_write();
    a_queue_that_cannot_start_is_reported();
    latency_counts_queue_and_device();
    hold_pauses_and_resumes_queue_immediately();
    return 0;
}
