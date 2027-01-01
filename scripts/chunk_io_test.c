#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <pthread.h>

static void (*while_reader_waits)(void);

static int fake_timedwait(pthread_cond_t *cv, pthread_mutex_t *mu, const struct timespec *at) {
    (void)cv;
    (void)at;
    void (*step)(void) = while_reader_waits;
    if (!step) return ETIMEDOUT;
    while_reader_waits = NULL;
    pthread_mutex_unlock(mu);
    step();
    pthread_mutex_lock(mu);
    while_reader_waits = step;
    return 0;
}

#define pthread_cond_timedwait fake_timedwait
#include "chunk_io.c"
#undef NDEBUG
#include <assert.h>

static void buffered_audio_keeps_the_retries_going(void) {
    BymChunkIo *io = alloc_chunk_io("file:test?clen=1000", "", (AVIOInterruptCB){0});
    assert(io);
    Fetch f = { .io = io, .pos = 500, .failures = BYM_FETCH_TRIES };
    io->write_pos = 500;
    assert(!is_final(&f, AVERROR(EIO)));
    assert(is_final(&f, AVERROR_HTTP_FORBIDDEN));
    io->read_pos = 500;
    assert(is_final(&f, AVERROR(EIO)));
    bym_chunk_io_close(io);
}

static void each_stall_refills_more_up_to_a_limit(void) {
    BymChunkIo *io = alloc_chunk_io("file:test?clen=1000000", "", (AVIOInterruptCB){0});
    assert(io);
    assert(bytes_wanted(io) == 1);
    io->read_pos = io->write_pos = BYM_STARTUP_BYTES;
    assert(bytes_wanted(io) == BYM_REFILL_BYTES);
    assert(bytes_wanted(io) == BYM_REFILL_BYTES * 2);
    assert(bytes_wanted(io) == BYM_REFILL_MAX && bytes_wanted(io) == BYM_REFILL_MAX);
    move_to(io, 900000);
    assert(bytes_wanted(io) == 1);
    bym_chunk_io_close(io);
}

static int always(void *opaque) {
    (void)opaque;
    return 1;
}

static void stop_interrupts_an_empty_read(void) {
    BymChunkIo *io = alloc_chunk_io("file:test?clen=1000", "", (AVIOInterruptCB){ always, NULL });
    assert(io);
    uint8_t buf[16];
    assert(read_cb(io, buf, sizeof(buf)) == AVERROR_EXIT);
    bym_chunk_io_close(io);
}

static void a_truncated_stream_fails_and_a_whole_one_ends(void) {
    BymChunkIo *io = alloc_chunk_io("file:test?clen=1000", "", (AVIOInterruptCB){0});
    assert(io);
    Fetch f = { .io = io, .pos = 500 };
    assert(!is_final(&f, AVERROR_EOF));
    f.failures = BYM_FETCH_TRIES;
    assert(is_final(&f, AVERROR_EOF));
    handle_failure(&f, AVERROR_EOF);
    assert(io->status == AVERROR(EIO));
    f.pos = io->total;
    f.failures = 0;
    handle_failure(&f, AVERROR_EOF);
    assert(io->status == AVERROR_EOF);
    bym_chunk_io_close(io);
}

static Fetch broken;
static int broken_tries;

static void one_piece_then_failures(void) {
    static const uint8_t piece[BYM_PIECE_BYTES];
    assert(broken_tries <= BYM_FETCH_TRIES + 1);
    if (broken_tries++ == 0) keep_piece(&broken, piece, BYM_PIECE_BYTES);
    else handle_failure(&broken, AVERROR_EOF);
}

static void a_partial_refill_plays_before_the_failure(void) {
    static uint8_t buf[BYM_PIECE_BYTES];
    BymChunkIo *io = alloc_chunk_io("file:test?clen=1000000", "", (AVIOInterruptCB){0});
    assert(io);
    io->read_pos = io->write_pos = BYM_STARTUP_BYTES;
    broken = (Fetch){ .io = io, .pos = BYM_STARTUP_BYTES };
    while_reader_waits = one_piece_then_failures;
    assert(read_cb(io, buf, sizeof(buf)) == BYM_PIECE_BYTES);
    assert(read_cb(io, buf, sizeof(buf)) == AVERROR(EIO));
    while_reader_waits = NULL;
    bym_chunk_io_close(io);
}

static void head_cache_survives_seek_and_ahead_ramps(void) {
    BymChunkIo *io = alloc_chunk_io("file:test?clen=5000000", "", (AVIOInterruptCB){0});
    assert(io);
    assert(ahead_limit(io) == BYM_AHEAD_EARLY);
    uint8_t header[BYM_PIECE_BYTES];
    for (int i = 0; i < BYM_PIECE_BYTES; i++) header[i] = (uint8_t)(i & 0xFF);
    Fetch f = { .io = io, .pos = 0 };
    keep_piece(&f, header, BYM_PIECE_BYTES);
    move_to(io, 900000);
    assert(ahead_limit(io) == BYM_AHEAD_STEADY);
    move_to(io, 0);
    assert(io->write_pos == BYM_PIECE_BYTES && memcmp(io->ring, header, BYM_PIECE_BYTES) == 0);
    bym_chunk_io_close(io);
}

int main(void) {
    a_truncated_stream_fails_and_a_whole_one_ends();
    buffered_audio_keeps_the_retries_going();
    each_stall_refills_more_up_to_a_limit();
    stop_interrupts_an_empty_read();
    a_partial_refill_plays_before_the_failure();
    head_cache_survives_seek_and_ahead_ramps();
    return 0;
}
