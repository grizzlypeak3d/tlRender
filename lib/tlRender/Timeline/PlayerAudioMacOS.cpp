// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/Timeline/PlayerPrivate.h>

#include <CoreAudio/CoreAudio.h>

#include <vector>

namespace tl
{
    namespace
    {
        UInt32 getFrames(AudioObjectID object, AudioObjectPropertySelector selector)
        {
            UInt32 out = 0;
            UInt32 size = sizeof(out);
            const AudioObjectPropertyAddress address =
            {
                selector,
                kAudioObjectPropertyScopeOutput,
                kAudioObjectPropertyElementMain
            };
            if (AudioObjectGetPropertyData(object, &address, 0, nullptr, &size, &out) != noErr)
            {
                out = 0;
            }
            return out;
        }
    }

    double getAudioDeviceLatency()
    {
        // The default output, which the player plays to unless another
        // device is chosen.
        AudioObjectID device = kAudioObjectUnknown;
        UInt32 size = sizeof(device);
        AudioObjectPropertyAddress address =
        {
            kAudioHardwarePropertyDefaultOutputDevice,
            kAudioObjectPropertyScopeGlobal,
            kAudioObjectPropertyElementMain
        };
        if (AudioObjectGetPropertyData(
            kAudioObjectSystemObject, &address, 0, nullptr, &size, &device) != noErr ||
            kAudioObjectUnknown == device)
        {
            return 0.0;
        }

        // The device's latency and safety offset, and its first output
        // stream's latency, in frames.
        UInt32 frames =
            getFrames(device, kAudioDevicePropertyLatency) +
            getFrames(device, kAudioDevicePropertySafetyOffset);
        address = { kAudioDevicePropertyStreams, kAudioObjectPropertyScopeOutput, kAudioObjectPropertyElementMain };
        if (AudioObjectGetPropertyDataSize(device, &address, 0, nullptr, &size) == noErr &&
            size >= sizeof(AudioStreamID))
        {
            std::vector<AudioStreamID> streams(size / sizeof(AudioStreamID));
            if (AudioObjectGetPropertyData(device, &address, 0, nullptr, &size, streams.data()) == noErr)
            {
                frames += getFrames(streams[0], kAudioStreamPropertyLatency);
            }
        }

        Float64 rate = 0.0;
        size = sizeof(rate);
        address = { kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, kAudioObjectPropertyElementMain };
        if (AudioObjectGetPropertyData(device, &address, 0, nullptr, &size, &rate) != noErr || rate <= 0.0)
        {
            return 0.0;
        }
        return frames / rate;
    }
}
