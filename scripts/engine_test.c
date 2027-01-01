#define _POSIX_C_SOURCE 200809L
#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif
#include <errno.h>
#include <pthread.h>

typedef struct {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int raised;
} Signal;

static int hold_retries;
static int backoffs;
static Signal retrying = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0 };
static Signal blocked = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0 };
static Signal gated = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0 };
static Signal released = { PTHREAD_MUTEX_INITIALIZER, PTHREAD_COND_INITIALIZER, 0 };

static void raise_signal(Signal *s) {
    pthread_mutex_lock(&s->mu);
    s->raised++;
    pthread_cond_signal(&s->cv);
    pthread_mutex_unlock(&s->mu);
}

static void await_signal(Signal *s) {
    pthread_mutex_lock(&s->mu);
    while (!s->raised) pthread_cond_wait(&s->cv, &s->mu);
    s->raised--;
    pthread_mutex_unlock(&s->mu);
}

static int fake_timedwait(pthread_cond_t *cv, pthread_mutex_t *mu, const struct timespec *at) {
    (void)at;
    backoffs++;
    if (!hold_retries) return ETIMEDOUT;
    raise_signal(&retrying);
    return pthread_cond_wait(cv, mu);
}

#define pthread_cond_timedwait fake_timedwait
#include "engine.c"
#undef NDEBUG
#include <assert.h>
#include <libavutil/time.h>

#define RUNS 21
#define TONE_MS 1000
#define TONE_FRAMES (BYM_RATE * TONE_MS / 1000)
#define HUM_MS 10000
#define HUM_FRAMES (BYM_RATE / 1000 * HUM_MS)
#define HUM_LOOP 480
#define HUM_CYCLES 4
#define KEPT_MOST (HUM_FRAMES * 4 + BYM_RATE)

static char tone[256];
static char resampled_tone[256];
static char first_half[256];
static char second_half[256];
static char hum[256];
static char first_hum[256];
static char second_hum[256];
static float heard_pcm[KEPT_MOST * 2];

struct BymSink {
    BymStop stop;
};

static struct {
    int opens, writes, fail_at, fail_from, refuse_open, block_at, gate_at, held, flushes, drains;
    int64_t latency, frames, kept, first_pcm_us, lost_us, back_us;
} fake;

BymSink *bym_sink_open(int32_t rate, BymStop stop, char *err, int32_t cap) {
    (void)rate;
    fake.opens++;
    if (fake.refuse_open) {
        snprintf(err, (size_t)cap, "no device");
        return NULL;
    }
    BymSink *s = calloc(1, sizeof(*s));
    s->stop = stop;
    return s;
}

static int32_t block_until_stopped(BymSink *s) {
    raise_signal(&blocked);
    while (!s->stop.callback(s->stop.opaque)) sched_yield();
    return -1;
}

static int32_t lose_device(void) {
    fake.lost_us = av_gettime_relative();
    return -1;
}

static void stamp_pcm(void) {
    int64_t now = av_gettime_relative();
    if (!fake.first_pcm_us) fake.first_pcm_us = now;
    if (fake.lost_us && !fake.back_us) fake.back_us = now;
}

static void keep_pcm(const float *pcm, int32_t frames) {
    assert(fake.kept + frames <= KEPT_MOST);
    memcpy(heard_pcm + fake.kept * 2, pcm, (size_t)frames * 2 * sizeof(float));
    fake.kept += frames;
    fake.frames += frames;
}

static void pass_gate(void) {
    if (fake.writes != fake.gate_at) return;
    raise_signal(&gated);
    await_signal(&released);
}

int32_t bym_sink_write(BymSink *s, const float *pcm, int32_t frames, char *err, int32_t cap) {
    (void)err;
    (void)cap;
    fake.writes++;
    pass_gate();
    if (fake.writes == fake.block_at) return block_until_stopped(s);
    if (fake.writes == fake.fail_at || (fake.fail_from && fake.writes >= fake.fail_from)) return lose_device();
    stamp_pcm();
    keep_pcm(pcm, frames);
    return 0;
}

int64_t bym_sink_latency_ms(BymSink *s) { return s ? fake.latency : 0; }
void bym_sink_warm(void) {}
void bym_sink_hold(BymSink *s, int32_t on) { (void)s; fake.held = on; }
void bym_sink_wake(BymSink *s) { (void)s; }
void bym_sink_drain(BymSink *s) { (void)s; fake.drains++; }
void bym_sink_flush(BymSink *s) {
    (void)s;
    fake.flushes++;
    fake.kept = 0;
}
void bym_sink_close(BymSink *s) { free(s); }

static int16_t tone_sample(int32_t frame) { return (int16_t)(frame % 9600 * 3 - 14400); }

static int16_t hum_sample(int32_t frame) {
    double x = (double)(frame * HUM_CYCLES % HUM_LOOP) / HUM_LOOP;
    double half = x < 0.5 ? x * 2.0 : x * 2.0 - 1.0;
    double arc = 16.0 * half * (1.0 - half) / (5.0 - 4.0 * half * (1.0 - half));
    return (int16_t)(12000.0 * (x < 0.5 ? arc : -arc));
}

static void write_song(char *path, const char *place, uint32_t rate, int32_t from, int32_t frames, int16_t (*sample)(int32_t)) {
    static int16_t pcm[HUM_FRAMES * 2];
    uint32_t size = (uint32_t)frames * 4;
    struct {
        uint32_t riff, size, wave, fmt, fmt_size;
        uint16_t format, channels;
        uint32_t rate, byte_rate;
        uint16_t align, bits;
        uint32_t data, data_size;
    } head = {
        MKTAG('R', 'I', 'F', 'F'), 36 + size, MKTAG('W', 'A', 'V', 'E'), MKTAG('f', 'm', 't', ' '), 16,
        1, 2, rate, rate * 4, 4, 16, MKTAG('d', 'a', 't', 'a'), size,
    };
    for (int32_t i = 0; i < frames * 2; i++) pcm[i] = sample(from + i / 2);
    snprintf(path, sizeof(tone), "%s.wav", place);
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(&head, sizeof(head), 1, f) == 1 && fwrite(pcm, size, 1, f) == 1);
    assert(fclose(f) == 0);
}

static void write_tone(char *path, const char *dir, const char *name, uint32_t rate, int32_t from, int32_t frames) {
    char place[200];
    snprintf(place, sizeof(place), "%s/%s", dir, name);
    write_song(path, place, rate, from, frames, tone_sample);
}

static void write_hum(char *path, const char *dir, const char *name, int32_t from, int32_t frames) {
    char place[200];
    snprintf(place, sizeof(place), "%s/%s", dir, name);
    write_song(path, place, BYM_RATE, from, frames, hum_sample);
}

typedef struct {
    int64_t state, failure, pos, dur, frames, track;
} Seen;

static Seen look(BymEngine *e) {
    int64_t out[BYM_SNAP_LEN];
    bym_snapshot(e, out);
    return (Seen){ out[BYM_SNAP_STATE], out[BYM_SNAP_FAILURE], out[BYM_SNAP_POS], out[BYM_SNAP_DUR], out[BYM_SNAP_FRAMES], out[BYM_SNAP_TRACK] };
}

static BymEngine *load(const char *path) {
    BymEngine *e = bym_create(0);
    assert(e && bym_load(e, path, "") == 0);
    return e;
}

static void expect_end(BymEngine *e, int state, int failure, int64_t pos) {
    assert(bym_wait_done(e) == state);
    assert(look(e).failure == failure);
    assert(look(e).pos == pos);
    bym_destroy(e);
}

static void a_resampled_song_plays_to_its_last_frame(void) {
    memset(&fake, 0, sizeof(fake));
    expect_end(load(resampled_tone), BYM_ENDED, BYM_FAILURE_NONE, TONE_MS);
    printf("44.1 kHz second: %lld of %d frames\n", (long long)fake.frames, TONE_FRAMES);
    assert(fake.frames == TONE_FRAMES);
}

static BymEngine *load_gated(const char *path, int gate_at, int64_t latency) {
    memset(&fake, 0, sizeof(fake));
    fake.gate_at = gate_at;
    fake.latency = latency;
    BymEngine *e = bym_create(0);
    bym_set_volume(e, 100, 0);
    assert(bym_load(e, path, "") == 0);
    await_signal(&gated);
    return e;
}

static void a_seek_leaves_nothing_in_the_resampler(void) {
    BymEngine *e = load_gated(resampled_tone, 3, 0);
    bym_seek_ms(e, 0, 0);
    raise_signal(&released);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, TONE_MS);
    printf("44.1 kHz second after a seek: %lld of %d frames\n", (long long)fake.kept, TONE_FRAMES);
    assert(fake.flushes == 1 && fake.kept == TONE_FRAMES);
}

static void await_ready(BymEngine *e) {
    pthread_mutex_lock(&e->mu);
    while (!e->next_ready) pthread_cond_wait(&e->cv, &e->mu);
    pthread_mutex_unlock(&e->mu);
}

static void await_opened_or_dropped(BymEngine *e) {
    pthread_mutex_lock(&e->mu);
    while (e->has_next_job || (e->next && !e->next_ready && !has_dropped_next(e))) pthread_cond_wait(&e->cv, &e->mu);
    pthread_mutex_unlock(&e->mu);
}

static BymEngine *load_pair(int64_t latency) {
    BymEngine *e = load_gated(first_half, 1, latency);
    bym_prepare(e, 7, second_half, "");
    await_ready(e);
    return e;
}

static void release_until(int write) {
    fake.gate_at = write;
    raise_signal(&released);
    await_signal(&gated);
}

static void expect_whole_tone(void) {
    assert(fake.kept == TONE_FRAMES);
    for (int32_t i = 0; i < TONE_FRAMES * 2; i++) assert(heard_pcm[i] == (float)tone_sample(i / 2) / 32768.0f);
}

static int writes_of_first_half(void) {
    memset(&fake, 0, sizeof(fake));
    expect_end(load(first_half), BYM_ENDED, BYM_FAILURE_NONE, TONE_MS / 2);
    return fake.writes;
}

static void a_ready_song_follows_without_a_gap(void) {
    BymEngine *e = load_pair(0);
    raise_signal(&released);
    assert(bym_wait_done(e) == BYM_ENDED);
    Seen last = look(e);
    assert(last.track == 7 && last.pos == TONE_MS / 2 && last.dur == TONE_MS / 2);
    bym_destroy(e);
    expect_whole_tone();
    assert(fake.opens == 1 && fake.flushes == 0 && fake.drains == 1);
}

static BymEngine *hold_at_boundary(int split) {
    BymEngine *e = load_pair(100);
    release_until(split + 2);
    Seen now = look(e);
    assert(now.state == BYM_PLAYING && now.track == 0 && now.pos >= 400 && now.pos < 500);
    return e;
}

static void the_next_song_shows_only_once_it_is_heard(int split) {
    BymEngine *e = hold_at_boundary(split);
    uint64_t seq = bym_state_seq(e);
    fake.gate_at = 0;
    raise_signal(&released);
    assert(bym_wait_change(e, seq) > seq && look(e).track == 7);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, TONE_MS / 2);
    expect_whole_tone();
}

static void a_seek_at_the_boundary_stays_in_the_song_that_is_heard(int split) {
    BymEngine *e = hold_at_boundary(split);
    bym_seek_ms(e, 7, 50);
    assert(look(e).pos >= 400);
    bym_seek_ms(e, 0, 0);
    release_until(split + 4);
    assert(look(e).track == 0 && look(e).pos < 400 && fake.flushes == 1);
    await_ready(e);
    raise_signal(&released);
    assert(bym_wait_done(e) == BYM_ENDED && look(e).track == 7);
    bym_destroy(e);
    expect_whole_tone();
    assert(fake.opens == 1);
}

static void a_device_lost_at_the_boundary_replays_what_was_not_heard(int split) {
    BymEngine *e = hold_at_boundary(split);
    fake.fail_at = split + 2;
    fake.gate_at = split + 3;
    raise_signal(&released);
    await_signal(&gated);
    assert(look(e).track == 0 && fake.opens == 2);
    await_ready(e);
    raise_signal(&released);
    assert(bym_wait_done(e) == BYM_ENDED && look(e).track == 7);
    bym_destroy(e);
}

static void a_pause_at_the_boundary_holds_and_resumes(int split) {
    BymEngine *e = hold_at_boundary(split);
    bym_set_paused(e, 1);
    assert(look(e).state == BYM_PAUSED && look(e).track == 0 && fake.held == 1);
    raise_signal(&released);
    bym_set_paused(e, 0);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, TONE_MS / 2);
    expect_whole_tone();
    assert(fake.held == 0 && fake.flushes == 0);
}

static void a_stop_at_the_boundary_stops_both_songs(int split) {
    BymEngine *e = hold_at_boundary(split);
    bym_stop(e);
    raise_signal(&released);
    assert(bym_wait_done(e) == BYM_STOPPED);
    bym_destroy(e);
}

static void expect_only_first_half(BymEngine *e) {
    raise_signal(&released);
    assert(bym_wait_done(e) == BYM_ENDED && look(e).track == 0);
    bym_destroy(e);
    assert(fake.frames == TONE_FRAMES / 2 && fake.drains == 1);
}

static void a_withdrawn_or_broken_next_song_ends_as_before(void) {
    BymEngine *e = load_pair(0);
    bym_prepare(e, 0, "", "");
    expect_only_first_half(e);
    e = load_gated(first_half, 1, 0);
    bym_prepare(e, 7, "missing.wav", "");
    await_opened_or_dropped(e);
    expect_only_first_half(e);
}

static void the_last_song_prepared_is_the_one_that_follows(void) {
    BymEngine *e = load_pair(0);
    bym_prepare(e, 8, resampled_tone, "");
    await_ready(e);
    raise_signal(&released);
    assert(bym_wait_done(e) == BYM_ENDED && look(e).track == 8 && look(e).dur == TONE_MS);
    bym_destroy(e);
    assert(fake.frames == TONE_FRAMES / 2 + TONE_FRAMES && fake.opens == 1);
}

static void check_boundary(void) {
    int split = writes_of_first_half();
    a_ready_song_follows_without_a_gap();
    the_next_song_shows_only_once_it_is_heard(split);
    a_seek_at_the_boundary_stays_in_the_song_that_is_heard(split);
    a_device_lost_at_the_boundary_replays_what_was_not_heard(split);
    a_pause_at_the_boundary_holds_and_resumes(split);
    a_stop_at_the_boundary_stops_both_songs(split);
    a_withdrawn_or_broken_next_song_ends_as_before();
    the_last_song_prepared_is_the_one_that_follows();
}

static BymEngine *load_at_speed(const char *path, int32_t speed, int gate_at, int64_t latency) {
    memset(&fake, 0, sizeof(fake));
    fake.gate_at = gate_at;
    fake.latency = latency;
    BymEngine *e = bym_create(0);
    bym_set_volume(e, 100, 0);
    bym_set_speed(e, speed);
    assert(bym_load(e, path, "") == 0);
    if (gate_at) await_signal(&gated);
    return e;
}

static double heard_hz(void) {
    int64_t rises = 0;
    for (int64_t i = 1; i < fake.kept; i++) rises += heard_pcm[i * 2 - 2] < 0 && heard_pcm[i * 2] >= 0;
    return (double)rises * BYM_RATE / (double)fake.kept;
}

static float steepest_step(int64_t from, int64_t to) {
    float most = 0;
    for (int64_t i = from + 1; i < to; i++) {
        float step = heard_pcm[i * 2] - heard_pcm[i * 2 - 2];
        if (step < 0) step = -step;
        if (step > most) most = step;
    }
    return most;
}

static float weakest_peak(void) {
    float least = 1;
    for (int64_t at = 0; at + HUM_LOOP <= fake.kept; at += HUM_LOOP) {
        float peak = 0;
        for (int64_t i = at; i < at + HUM_LOOP; i++) if (heard_pcm[i * 2] > peak) peak = heard_pcm[i * 2];
        if (peak < least) least = peak;
    }
    return least;
}

static void any_speed_keeps_the_pitch(void) {
    static const int32_t speeds[] = { 25, 50, 75, 95, 105, 125, 150, 175, 200 };
    for (size_t i = 0; i < sizeof(speeds) / sizeof(speeds[0]); i++) {
        int64_t since = av_gettime_relative();
        BymEngine *e = load_at_speed(hum, speeds[i], 0, 0);
        expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, HUM_MS);
        double took = (double)(av_gettime_relative() - since) / 1000.0;
        double hz = heard_hz();
        double span_ms = (double)fake.kept * 1000 / BYM_RATE;
        printf("%3d%%: %d ms of song sound for %.0f ms at %.1f Hz, worked %.1f ms\n", speeds[i], HUM_MS, span_ms, hz, took);
        assert(llabs((int64_t)span_ms - HUM_MS * 100 / speeds[i]) <= 120);
        assert(hz > 398 && hz < 402);
        assert(steepest_step(0, fake.kept) < 0.024f && weakest_peak() > 0.35f);
    }
}

static void expect_plain_tail(int32_t frames) {
    for (int32_t i = 1; i <= frames; i++) {
        assert(heard_pcm[(fake.kept - i) * 2] == (float)tone_sample(TONE_FRAMES - i) / 32768.0f);
    }
}

static void normal_speed_is_exact_again_without_a_gap(void) {
    BymEngine *e = load_at_speed(tone, 200, 6, 0);
    bym_set_speed(e, 100);
    fake.gate_at = 0;
    raise_signal(&released);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, TONE_MS);
    assert(fake.flushes == 0 && fake.kept < TONE_FRAMES - BYM_HOP * 3);
    expect_plain_tail(TONE_FRAMES / 2);
}

static void a_new_speed_never_moves_the_place(int32_t was, int32_t now) {
    enum { BEFORE = 40, AFTER = 24 };
    BymEngine *e = load_at_speed(hum, was, BEFORE, 160);
    int64_t from_ms = look(e).pos;
    int64_t from_frames = fake.kept;
    bym_set_speed(e, now);
    int64_t last = from_ms;
    int64_t old_ms = 0;
    for (int i = 1; i <= AFTER; i++) {
        release_until(BEFORE + i);
        int64_t pos = look(e).pos;
        if (i == 1) old_ms = 160 + (fake.kept - from_frames) * 1000 / BYM_RATE;
        assert(pos >= last && pos - last <= 90);
        last = pos;
    }
    int64_t out_ms = (fake.kept - from_frames) * 1000 / BYM_RATE;
    int64_t want = from_ms + (old_ms * was + (out_ms - old_ms) * now) / 100;
    printf("%d%% to %d%%: place %lld ms, expected %lld ms\n", was, now, (long long)last, (long long)want);
    assert(llabs(last - want) <= 35);
    fake.gate_at = 0;
    raise_signal(&released);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, HUM_MS);
    assert(steepest_step(0, fake.kept) < 0.024f && fake.flushes == 0);
}

static void a_seek_at_speed_starts_clean(void) {
    BymEngine *e = load_at_speed(hum, 200, 20, 100);
    bym_seek_ms(e, 0, 8000);
    release_until(24);
    assert(look(e).pos >= 8000 && look(e).pos < 8200);
    fake.gate_at = 0;
    raise_signal(&released);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, HUM_MS);
    assert(fake.flushes == 1 && llabs(fake.kept - BYM_RATE) < BYM_HOP * 3);
}

static void a_pause_at_speed_keeps_the_place(void) {
    BymEngine *e = load_at_speed(hum, 200, 20, 100);
    int64_t pos = look(e).pos;
    bym_set_paused(e, 1);
    raise_signal(&released);
    pthread_mutex_lock(&e->mu);
    while (atomic_load(&e->state) != BYM_PAUSED) pthread_cond_wait(&e->cv, &e->mu);
    pthread_mutex_unlock(&e->mu);
    assert(look(e).pos >= pos && look(e).pos - pos <= 60);
    bym_set_paused(e, 0);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, HUM_MS);
    assert(llabs(fake.kept - HUM_FRAMES / 2) < BYM_HOP * 3);
}

static void songs_follow_without_a_gap_at_speed(void) {
    BymEngine *e = load_at_speed(first_hum, 200, 1, 100);
    bym_prepare(e, 7, second_hum, "");
    await_ready(e);
    uint64_t seq = bym_state_seq(e);
    raise_signal(&released);
    assert(bym_wait_change(e, seq) > seq && look(e).track == 7 && look(e).pos < 200);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, HUM_MS / 2);
    assert(llabs(fake.kept - HUM_FRAMES / 2) < BYM_HOP * 3 && fake.drains == 1 && fake.opens == 1);
    assert(steepest_step(0, fake.kept) < 0.024f && weakest_peak() > 0.35f);
}

static void a_device_lost_at_speed_replays(void) {
    memset(&fake, 0, sizeof(fake));
    BymEngine *e = load_at_speed(hum, 200, 0, 0);
    bym_wait_done(e);
    fake.kept = 0;
    fake.writes = 0;
    fake.fail_at = 30;
    assert(bym_load(e, hum, "") == 0);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, HUM_MS);
    assert(fake.opens == 2);
}

static void check_speed(const char *dir) {
    write_hum(hum, dir, "hum", 0, HUM_FRAMES);
    write_hum(first_hum, dir, "first_hum", 0, HUM_FRAMES / 2);
    write_hum(second_hum, dir, "second_hum", HUM_FRAMES / 2, HUM_FRAMES / 2);
    any_speed_keeps_the_pitch();
    normal_speed_is_exact_again_without_a_gap();
    a_new_speed_never_moves_the_place(100, 200);
    a_new_speed_never_moves_the_place(200, 25);
    a_new_speed_never_moves_the_place(25, 100);
    a_seek_at_speed_starts_clean();
    a_pause_at_speed_keeps_the_place();
    songs_follow_without_a_gap_at_speed();
    a_device_lost_at_speed_replays();
}

static void a_lost_device_reopens_and_replays(void) {
    memset(&fake, 0, sizeof(fake));
    fake.fail_at = 3;
    expect_end(load(tone), BYM_ENDED, BYM_FAILURE_NONE, TONE_MS);
    assert(fake.opens == 2 && fake.frames > TONE_FRAMES - BYM_RATE / 1000);
}

static void a_dead_device_gives_up_where_it_was_heard(void) {
    memset(&fake, 0, sizeof(fake));
    fake.fail_from = 4;
    fake.latency = 20;
    BymEngine *e = load(tone);
    assert(bym_wait_done(e) == BYM_FAILED);
    int64_t pos = look(e).pos;
    int64_t written_ms = fake.frames * 1000 / BYM_RATE;
    assert(pos > 0 && llabs(pos - (written_ms - fake.latency)) <= 1);
    expect_end(e, BYM_FAILED, BYM_FAILURE_OUTPUT, pos);
    assert(fake.opens == BYM_OUTPUT_TRIES);
}

static void a_missing_device_reports_output(void) {
    memset(&fake, 0, sizeof(fake));
    fake.refuse_open = 1;
    BymEngine *e = load(tone);
    bym_wait_done(e);
    uint8_t why[32];
    bym_last_error(e, why, sizeof(why));
    assert(strcmp((char *)why, "no device") == 0);
    expect_end(e, BYM_FAILED, BYM_FAILURE_OUTPUT, 0);
    assert(fake.opens == BYM_OUTPUT_TRIES);
}

static void stop_interrupts_a_blocked_write(void) {
    memset(&fake, 0, sizeof(fake));
    fake.block_at = 1;
    BymEngine *e = load(tone);
    await_signal(&blocked);
    bym_stop(e);
    expect_end(e, BYM_STOPPED, BYM_FAILURE_NONE, 0);
    assert(fake.opens == 1);
}

static void pause_holds_sink_immediately_and_wakes_waiter(void) {
    memset(&fake, 0, sizeof(fake));
    fake.block_at = 2;
    BymEngine *e = load(tone);
    await_signal(&blocked);
    uint64_t seq = bym_state_seq(e);
    bym_set_paused(e, 1);
    assert(fake.held == 1 && look(e).state == BYM_PAUSED);
    assert(bym_wait_change(e, seq) > seq);
    bym_unwatch(e);
    assert(bym_wait_change(e, bym_state_seq(e)) == 0);
    bym_stop(e);
    assert(bym_wait_done(e) == BYM_STOPPED && look(e).failure == BYM_FAILURE_NONE);
    bym_destroy(e);
}

static void a_new_song_interrupts_output_retries(void) {
    memset(&fake, 0, sizeof(fake));
    fake.fail_at = 1;
    hold_retries = 1;
    BymEngine *e = load(tone);
    await_signal(&retrying);
    assert(bym_load(e, tone, "") == 0);
    expect_end(e, BYM_ENDED, BYM_FAILURE_NONE, TONE_MS);
    hold_retries = 0;
}

static void quit_interrupts_output_retries(void) {
    memset(&fake, 0, sizeof(fake));
    fake.refuse_open = 1;
    hold_retries = 1;
    BymEngine *e = load(tone);
    await_signal(&retrying);
    bym_destroy(e);
    hold_retries = 0;
}

static void expect_undecodable(const char *dir, const uint8_t *head, size_t head_len, int copies) {
    char path[256];
    snprintf(path, sizeof(path), "%s/unreadable", dir);
    FILE *f = fopen(path, "wb");
    assert(f);
    uint8_t body[64];
    memset(body, 0xFF, sizeof(body));
    memcpy(body, head, head_len);
    for (int i = 0; i < copies; i++) fwrite(body, 1, sizeof(body), f);
    fclose(f);
    expect_end(load(path), BYM_FAILED, BYM_FAILURE_DECODE, 0);
}

static void unreadable_audio_reports_decode(const char *dir) {
    memset(&fake, 0, sizeof(fake));
    static const uint8_t adts[7] = { 0xFF, 0xF1, 0x50, 0x80, 0x08, 0x1F, 0xFC };
    expect_undecodable(dir, (const uint8_t *)"plain", 5, 4);
    expect_undecodable(dir, adts, sizeof(adts), 400);
}

static int by_size(const void *a, const void *b) {
    int64_t x = *(const int64_t *)a;
    int64_t y = *(const int64_t *)b;
    return (x > y) - (x < y);
}

static void report(const char *name, int64_t *us) {
    qsort(us, RUNS, sizeof(*us), by_size);
    printf("%s: median %lld us, max %lld us (%d runs)\n", name, (long long)us[RUNS / 2], (long long)us[RUNS - 1], RUNS);
}

static int64_t play_fixture(BymEngine *e, int fail_at) {
    memset(&fake, 0, sizeof(fake));
    fake.fail_at = fail_at;
    int64_t asked_us = av_gettime_relative();
    assert(bym_load(e, tone, "") == 0);
    assert(bym_wait_done(e) == BYM_ENDED);
    return asked_us;
}

static void measure_latency(void) {
    int64_t play[RUNS], recovery[RUNS];
    BymEngine *e = load(tone);
    bym_wait_done(e);
    backoffs = 0;
    for (int i = 0; i < RUNS; i++) {
        int64_t asked_us = play_fixture(e, 0);
        play[i] = fake.first_pcm_us - asked_us;
        play_fixture(e, 3);
        assert(fake.opens == 1 && fake.back_us >= fake.lost_us && fake.frames > TONE_FRAMES - BYM_RATE / 1000);
        recovery[i] = fake.back_us - fake.lost_us;
    }
    assert(backoffs == 0);
    bym_destroy(e);
    report("play to first PCM", play);
    report("lost output to next PCM", recovery);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    write_tone(tone, argv[1], "tone", BYM_RATE, 0, TONE_FRAMES);
    write_tone(resampled_tone, argv[1], "resampled", 44100, 0, 44100);
    write_tone(first_half, argv[1], "first", BYM_RATE, 0, TONE_FRAMES / 2);
    write_tone(second_half, argv[1], "second", BYM_RATE, TONE_FRAMES / 2, TONE_FRAMES / 2);
    a_resampled_song_plays_to_its_last_frame();
    a_seek_leaves_nothing_in_the_resampler();
    check_boundary();
    check_speed(argv[1]);
    a_lost_device_reopens_and_replays();
    a_dead_device_gives_up_where_it_was_heard();
    a_missing_device_reports_output();
    stop_interrupts_a_blocked_write();
    pause_holds_sink_immediately_and_wakes_waiter();
    a_new_song_interrupts_output_retries();
    quit_interrupts_output_retries();
    unreadable_audio_reports_decode(argv[1]);
    measure_latency();
    return 0;
}
