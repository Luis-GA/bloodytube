#import <Cocoa/Cocoa.h>
#import <MediaPlayer/MediaPlayer.h>
#include <fcntl.h>

@interface FakeEvent : NSObject
@property NSTimeInterval positionTime;
@end
@implementation FakeEvent
@end

typedef MPRemoteCommandHandlerStatus (^Handler)(id);

@interface FakeCommand : NSObject
@property BOOL enabled;
@property NSMutableArray<Handler> *handlers;
@end
@implementation FakeCommand
- (id)addTargetWithHandler:(Handler)handler {
    if (!self.handlers) self.handlers = [NSMutableArray array];
    [self.handlers addObject:handler];
    return self.handlers.lastObject;
}
- (void)removeTarget:(id)target { [self.handlers removeObjectIdenticalTo:target]; }
@end

@interface FakeCommands : NSObject
@property FakeCommand *playCommand, *pauseCommand, *togglePlayPauseCommand;
@property FakeCommand *nextTrackCommand, *previousTrackCommand, *changePlaybackPositionCommand;
@end
@implementation FakeCommands
+ (instancetype)sharedCommandCenter {
    static FakeCommands *shared;
    if (shared) return shared;
    shared = [FakeCommands new];
    for (NSString *name in @[ @"play", @"pause", @"togglePlayPause", @"nextTrack", @"previousTrack", @"changePlaybackPosition" ])
        [shared setValue:[FakeCommand new] forKey:[name stringByAppendingString:@"Command"]];
    return shared;
}
@end

@interface FakeCenter : NSObject
@property(copy) NSDictionary *nowPlayingInfo;
@property MPNowPlayingPlaybackState playbackState;
@end
@implementation FakeCenter
+ (instancetype)defaultCenter {
    static FakeCenter *shared;
    if (!shared) shared = [FakeCenter new];
    return shared;
}
@end

#define MPRemoteCommand FakeCommand
#define MPRemoteCommandCenter FakeCommands
#define MPRemoteCommandEvent FakeEvent
#define MPChangePlaybackPositionCommandEvent FakeEvent
#define MPNowPlayingInfoCenter FakeCenter
#include "now_playing_macos.m"
#undef NDEBUG
#include <assert.h>

static int wake[2];
static const uint32_t ALL = BYM_CAN_PLAY | BYM_CAN_NEXT | BYM_CAN_PREV | BYM_CAN_SEEK;

static void open_desk(void) {
    assert(pipe(wake) == 0);
    fcntl(wake[0], F_SETFL, O_NONBLOCK);
    fcntl(wake[1], F_SETFL, O_NONBLOCK);
    assert(bym_now_open(wake[1]) == 1);
}

static void close_desk(void) {
    bym_now_close();
    close(wake[0]);
    close(wake[1]);
}

static void show(uint32_t state, uint64_t pos_ms, uint32_t allows) {
    BymNowFacts facts = { pos_ms, 200000, state, allows, 100 };
    bym_now_show((const uint8_t *)"Café", 5, (const uint8_t *)"Band", 4, (const uint8_t *)"LP", 2, &facts);
}

static MPRemoteCommandHandlerStatus fire(FakeCommand *command, NSTimeInterval at) {
    FakeEvent *event = [FakeEvent new];
    event.positionTime = at;
    return command.handlers[0](event);
}

static id info(NSString *key) { return FakeCenter.defaultCenter.nowPlayingInfo[key]; }

static void facts_reach_the_center(void) {
    open_desk();
    show(BYM_NOW_PLAYING, 12500, ALL);
    assert([info(MPMediaItemPropertyTitle) isEqual:@"Café"] && [info(MPMediaItemPropertyArtist) isEqual:@"Band"]);
    assert([info(MPMediaItemPropertyPlaybackDuration) isEqual:@200] && [info(MPNowPlayingInfoPropertyElapsedPlaybackTime) isEqual:@12.5]);
    assert([info(MPNowPlayingInfoPropertyPlaybackRate) isEqual:@1] && FakeCenter.defaultCenter.playbackState == MPNowPlayingPlaybackStatePlaying);
    show(BYM_NOW_WAITING, 0, ALL);
    assert([info(MPNowPlayingInfoPropertyPlaybackRate) isEqual:@0] && FakeCenter.defaultCenter.playbackState == MPNowPlayingPlaybackStatePlaying);
    show(BYM_NOW_PAUSED, 0, ALL);
    assert([info(MPNowPlayingInfoPropertyPlaybackRate) isEqual:@0] && FakeCenter.defaultCenter.playbackState == MPNowPlayingPlaybackStatePaused);
    close_desk();
}

static void a_fast_video_tells_its_speed(void) {
    open_desk();
    BymNowFacts facts = { 1000, 200000, BYM_NOW_PLAYING, ALL, 150 };
    bym_now_show((const uint8_t *)"V", 1, (const uint8_t *)"B", 1, (const uint8_t *)"Y", 1, &facts);
    assert([info(MPNowPlayingInfoPropertyPlaybackRate) isEqual:@1.5]);
    close_desk();
}

static void artwork_keeps_its_pixels_and_goes_with_the_song(void) {
    open_desk();
    uint8_t red[16] = { 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255, 255, 0, 0, 255 };
    bym_now_art(red, sizeof(red), 2);
    memset(red, 0, sizeof(red));
    show(BYM_NOW_PLAYING, 0, ALL);
    NSImage *image = [info(MPMediaItemPropertyArtwork) imageWithSize:NSMakeSize(2, 2)];
    NSColor *color = [[[NSBitmapImageRep alloc] initWithData:image.TIFFRepresentation] colorAtX:0 y:0];
    assert(color.redComponent > 0.9 && color.greenComponent < 0.1 && color.alphaComponent > 0.9);
    bym_now_art(red, 3, 2);
    show(BYM_NOW_PLAYING, 0, ALL);
    assert(!info(MPMediaItemPropertyArtwork));
    close_desk();
}

static void commands_queue_off_the_main_thread_and_ring(void) {
    open_desk();
    show(BYM_NOW_PLAYING, 0, ALL);
    FakeCommands *c = FakeCommands.sharedCommandCenter;
    NSArray<FakeCommand *> *all = @[ c.playCommand, c.pauseCommand, c.togglePlayPauseCommand, c.nextTrackCommand, c.previousTrackCommand, c.changePlaybackPositionCommand ];
    dispatch_group_t fired = dispatch_group_create();
    dispatch_group_async(fired, dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
        assert(!NSThread.isMainThread);
        for (FakeCommand *command in all) assert(command.enabled && fire(command, 61.25) == MPRemoteCommandHandlerStatusSuccess);
    });
    dispatch_group_wait(fired, DISPATCH_TIME_FOREVER);
    char rung[8];
    assert(read(wake[0], rung, sizeof(rung)) == 6);
    BymNowOrder order;
    for (uint32_t kind = BYM_ORDER_PLAY; kind <= BYM_ORDER_SEEK; kind++) assert(bym_now_take(&order) && order.kind == kind);
    assert(order.pos_ms == 61250 && !bym_now_take(&order));
    close_desk();
}

static void what_cannot_be_done_is_refused(void) {
    open_desk();
    show(BYM_NOW_WAITING, 0, BYM_CAN_SEEK);
    FakeCommands *c = FakeCommands.sharedCommandCenter;
    assert(!c.nextTrackCommand.enabled && !c.previousTrackCommand.enabled && c.changePlaybackPositionCommand.enabled);
    assert(fire(c.nextTrackCommand, 0) == MPRemoteCommandHandlerStatusCommandFailed);
    assert(fire(c.playCommand, 0) == MPRemoteCommandHandlerStatusCommandFailed);
    for (NSNumber *at in @[ @(NAN), @(INFINITY), @(-1) ])
        assert(fire(c.changePlaybackPositionCommand, at.doubleValue) == MPRemoteCommandHandlerStatusCommandFailed);
    BymNowOrder order;
    assert(!bym_now_take(&order));
    close_desk();
}

static void stop_and_close_leave_nothing_behind(void) {
    open_desk();
    show(BYM_NOW_PLAYING, 0, ALL);
    show(BYM_NOW_STOPPED, 0, BYM_CAN_PLAY);
    assert(!FakeCenter.defaultCenter.nowPlayingInfo && FakeCenter.defaultCenter.playbackState == MPNowPlayingPlaybackStateStopped);
    show(BYM_NOW_PLAYING, 0, ALL);
    FakeCommand *play = FakeCommands.sharedCommandCenter.playCommand;
    Handler late = play.handlers[0];
    assert(play.handlers.count == 1);
    close_desk();
    assert(play.handlers.count == 0 && !play.enabled && late([FakeEvent new]) == MPRemoteCommandHandlerStatusCommandFailed);
    assert(!FakeCenter.defaultCenter.nowPlayingInfo && FakeCenter.defaultCenter.playbackState == MPNowPlayingPlaybackStateStopped);
}

int main(void) {
    @autoreleasepool {
        facts_reach_the_center();
        a_fast_video_tells_its_speed();
        artwork_keeps_its_pixels_and_goes_with_the_song();
        commands_queue_off_the_main_thread_and_ring();
        what_cannot_be_done_is_refused();
        stop_and_close_leave_nothing_behind();
    }
    return 0;
}
