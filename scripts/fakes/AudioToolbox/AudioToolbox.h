#ifndef FAKE_AUDIO_TOOLBOX_H
#define FAKE_AUDIO_TOOLBOX_H

#include "../CoreAudio/CoreAudio.h"
#include <stdbool.h>

typedef struct FakeQueue *AudioQueueRef;
typedef struct { void *mAudioData; UInt32 mAudioDataByteSize; } AudioQueueBuffer, *AudioQueueBufferRef;
typedef struct { Float64 mSampleTime; UInt32 mFlags; } AudioTimeStamp;
typedef struct {
    Float64 mSampleRate;
    UInt32 mFormatID, mFormatFlags, mBytesPerPacket, mFramesPerPacket;
    UInt32 mBytesPerFrame, mChannelsPerFrame, mBitsPerChannel, mReserved;
} AudioStreamBasicDescription;
typedef void (*AudioQueueOutputCallback)(void *user, AudioQueueRef queue, AudioQueueBufferRef buffer);

enum {
    kAudioFormatLinearPCM = 1,
    kLinearPCMFormatFlagIsFloat = 1,
    kLinearPCMFormatFlagIsPacked = 8,
    kAudioQueueProperty_IsRunning = 1,
    kAudioTimeStampSampleTimeValid = 1
};

OSStatus AudioQueueNewOutput(const AudioStreamBasicDescription *format, AudioQueueOutputCallback callback, void *user, void *loop, void *mode, UInt32 flags, AudioQueueRef *out);
OSStatus AudioQueueAllocateBuffer(AudioQueueRef queue, UInt32 bytes, AudioQueueBufferRef *out);
OSStatus AudioQueueEnqueueBuffer(AudioQueueRef queue, AudioQueueBufferRef buffer, UInt32 packets, const void *descriptions);
OSStatus AudioQueueStart(AudioQueueRef queue, const AudioTimeStamp *at);
OSStatus AudioQueuePause(AudioQueueRef queue);
OSStatus AudioQueueStop(AudioQueueRef queue, bool immediate);
OSStatus AudioQueueDispose(AudioQueueRef queue, bool immediate);
OSStatus AudioQueueGetProperty(AudioQueueRef queue, UInt32 id, void *out, UInt32 *size);
OSStatus AudioQueueGetCurrentTime(AudioQueueRef queue, void *timeline, AudioTimeStamp *out, bool *discontinuity);

#endif
