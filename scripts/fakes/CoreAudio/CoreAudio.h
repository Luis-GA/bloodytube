#ifndef FAKE_CORE_AUDIO_H
#define FAKE_CORE_AUDIO_H

#include <stdint.h>

typedef uint32_t UInt32;
typedef int32_t OSStatus;
typedef double Float64;
typedef UInt32 AudioObjectID;
typedef UInt32 AudioObjectPropertySelector;
typedef struct { UInt32 mSelector, mScope, mElement; } AudioObjectPropertyAddress;

enum {
    noErr = 0,
    kAudioObjectUnknown = 0,
    kAudioObjectSystemObject = 1,
    kAudioObjectPropertyScopeGlobal = 1,
    kAudioObjectPropertyScopeOutput = 2,
    kAudioObjectPropertyElementMain = 0,
    kAudioHardwarePropertyDefaultOutputDevice = 1,
    kAudioDevicePropertyLatency = 2,
    kAudioDevicePropertySafetyOffset = 3,
    kAudioDevicePropertyNominalSampleRate = 4
};

OSStatus AudioObjectGetPropertyData(AudioObjectID id, const AudioObjectPropertyAddress *at, UInt32 qualifier_size, const void *qualifier, UInt32 *size, void *out);

#endif
