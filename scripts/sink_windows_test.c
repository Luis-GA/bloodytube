#include "../packages/audio/c/sink_windows.c"
#undef NDEBUG
#include <assert.h>

#define RATE 48000

static float silence[RATE * 2];

static int never(void *opaque) { return *(int *)opaque; }

static int64_t ms_to_write(BymSink *s, int32_t frames) {
    char why[128] = "";
    ULONGLONG from = GetTickCount64();
    int32_t rc = bym_sink_write(s, silence, frames, why, sizeof(why));
    if (rc != 0) printf("%s\n", why);
    assert(rc == 0);
    return (int64_t)(GetTickCount64() - from);
}

int main(void) {
    char why[128] = "";
    int stopped = 0;
    BymSink *s = bym_sink_open(RATE, (BymStop){ never, &stopped }, why, sizeof(why));
    if (!s) printf("%s\n", why);
    assert(s);
    printf("speakers: %s\n", s->deaf ? "none, playing silently" : "found");
    int64_t took = ms_to_write(s, RATE);
    printf("one second took %lld ms to hand over\n", (long long)took);
    assert(took > 600 && took < 1300);
    int64_t behind = bym_sink_latency_ms(s);
    assert(behind > 50 && behind < 500);
    bym_sink_hold(s, 1);
    int64_t held = bym_sink_latency_ms(s);
    Sleep(300);
    assert(held - bym_sink_latency_ms(s) <= 20);
    bym_sink_hold(s, 0);
    bym_sink_drain(s);
    assert(frames_waiting(s) == 0);
    ms_to_write(s, 4800);
    bym_sink_flush(s);
    assert(frames_waiting(s) == 0);
    stopped = 1;
    assert(bym_sink_write(s, silence, RATE, why, sizeof(why)) == -1);
    bym_sink_close(s);
    puts("checked the Windows sound output");
    return 0;
}
