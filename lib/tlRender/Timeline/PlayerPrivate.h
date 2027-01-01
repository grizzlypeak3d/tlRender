// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/Timeline/Export.h>
#include <tlRender/Timeline/Player.h>

#include <tlRender/Timeline/Util.h>

#include <tlRender/Core/AudioResample.h>

#if defined(FTK_SDL2)
#include <SDL2/SDL.h>
#endif // FTK_SDL2
#if defined(FTK_SDL3)
#include <SDL3/SDL.h>
#endif // FTK_SDL3

#include <atomic>
#include <chrono>
#include <mutex>
#include <optional>
#include <thread>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif // __APPLE__

namespace tl
{
#if defined(__APPLE__) && TARGET_OS_IPHONE
    //! How long the audio session says a sample takes to be heard once it
    //! is handed over, in seconds: a few milliseconds to a speaker, and
    //! up to seconds to an AirPlay receiver.
    double getAudioOutputLatency();
#elif defined(__APPLE__)
    //! How long the default output device takes to play a sample once it
    //! has it, in seconds, as CoreAudio says: its latency, its safety
    //! offset and its stream's latency (13.8 ms to the UltraStudio's HDMI).
    double getAudioDeviceLatency();
#endif // TARGET_OS_IPHONE

    struct Player::Private
    {
        OTIO_NS::RationalTime loopPlayback(const OTIO_NS::RationalTime&, bool& looped);

        void clearRequests();
        //! Whether frames that cannot be shown in time are skipped.
        bool isSkipping() const;
        //! How many frames a time is ahead of the current time, in the
        //! direction of the cache.
        double getAhead(const OTIO_NS::RationalTime&) const;
        //! Cancel the requests outside the cache window and keep the rest.
        void pruneRequests();
        void clearCache();
        size_t getVideoCacheMax() const;
        size_t getAudioCacheMax() const;
        OTIO_NS::TimeRange getVideoLoopRange() const;
        OTIO_NS::TimeRange getVideoCacheRange(size_t max) const;
        ftk::Range<int64_t> getAudioSecondsRange() const;
        ftk::Range<int64_t> getAudioCacheRange(size_t max) const;
        //! Returns whether there was anything to do.
        bool cacheUpdate();
        void cacheEvictAndFill();

        bool hasVideo() const;
        bool hasAudio() const;
        //! Whether the audio callback is the clock: there is audio, and
        //! every frame is not being played (which needs the wall clock, the
        //! one that can wait). Read from the player thread as well.
        bool audioIsClock() const;
        //! The current time when every frame is played, from the wall
        //! clock's start and seconds since it: no further than the frame
        //! after the one shown, and not past the current time until its
        //! frame is shown.
        OTIO_NS::RationalTime playEveryFrameTime(
            const OTIO_NS::RationalTime& start,
            double t,
            Playback,
            double timelineSpeed);
        //! Start the wall clock at a time: paced, at the last tick's frame
        //! time, where the current time is shown, or with next the refresh
        //! after it, where a time not shown yet will be.
        void playbackReset(const OTIO_NS::RationalTime&, bool next = false);
        void resetPlaybackTime(const OTIO_NS::RationalTime&);
        //! Paced with audio: the wall clock, which counts the refreshes,
        //! held to the sound at audioSeconds, and its start and seconds
        //! since it for the frame time (see AudioClock::steered).
        void audioSteer(
            double audioSeconds,
            int64_t generation,
            Playback,
            double timelineSpeed,
            OTIO_NS::RationalTime& start,
            double& t);
        void droppedFramesTick(
            const std::optional<OTIO_NS::RationalTime>& presentedTime,
            Playback,
            double timelineSpeed);
        void audioInit(const std::shared_ptr<ftk::Context>&);
        int64_t toAudioSamples(const OTIO_NS::RationalTime&) const;
        void audioReset(const OTIO_NS::RationalTime&);
        //! Copy audio from the cache into audioThread.layers, and return how
        //! many samples, or -1 when the cache does not have it.
        int64_t audioRead(const AudioInfo&, Playback, int64_t frame, int64_t size);
        struct Declick;
        void declick(Declick&, uint8_t*, size_t sampleCount, const AudioInfo&, bool audio);
#if defined(FTK_SDL2) || defined(FTK_SDL3)
        void sdlCallback(uint8_t* stream, int len);
#if defined(FTK_SDL2)
        static void sdl2Callback(void* user, Uint8* stream, int len);
#elif defined(FTK_SDL3)
        static void sdl3Callback(void* user, SDL_AudioStream *stream, int additional_amount, int total_amount);
#endif // FTK_SDL2
#endif // FTK_SDL2 || FTK_SDL3

        void log();

        //! The media reference key for the comparison timeline at the index.
        std::string compareMediaReferenceKey(size_t) const;

        std::weak_ptr<ftk::LogSystem> logSystem;
        //! What the log calls this player; see Timeline::Private::logId.
        size_t logId = 0;
        PlayerOptions playerOptions;
        std::shared_ptr<Timeline> timeline;
        OTIO_NS::TimeRange timeRange;

        // The audio format of the media, found when the timeline was read. This
        // is stable across media reference keys, because the timeline hands the
        // readers its own audio format to convert to, so every reference is read
        // in the format found when the timeline was read. This is what the audio
        // thread reads, and is not the audio device format; that is audioInfo.
        AudioInfo sourceAudioInfo;

        std::shared_ptr<ftk::Observable<double> > speed;
        std::shared_ptr<ftk::Observable<double> > speedMult;
        std::shared_ptr<ftk::Observable<double> > actualSpeed;
        std::shared_ptr<ftk::Observable<Playback> > playback;
        std::shared_ptr<ftk::Observable<Loop> > loop;
        std::shared_ptr<ftk::Observable<OTIO_NS::RationalTime> > currentTime;
        std::shared_ptr<ftk::Observable<OTIO_NS::RationalTime> > seek;
        std::shared_ptr<ftk::Observable<OTIO_NS::TimeRange> > inOutRange;
        std::shared_ptr<ftk::ObservableList<std::shared_ptr<Timeline> > > compare;
        std::shared_ptr<ftk::Observable<CompareTime> > compareTime;
        std::shared_ptr<ftk::Observable<IOOptions> > ioOptions;
        std::shared_ptr<ftk::Observable<std::string> > mediaReferenceKey;
        std::shared_ptr<ftk::ObservableList<std::string> > compareMediaReferenceKeys;
        std::shared_ptr<ftk::Observable<int> > videoLayer;
        std::shared_ptr<ftk::ObservableList<int> > compareVideoLayers;
        std::shared_ptr<ftk::ObservableList<VideoFrame> > currentVideoFrame;
        std::shared_ptr<ftk::Observable<AudioDeviceID> > audioDevice;
        std::shared_ptr<ftk::Observable<float> > volume;
        std::shared_ptr<ftk::Observable<bool> > mute;
        std::shared_ptr<ftk::ObservableList<bool> > channelMute;
        std::shared_ptr<ftk::ObservableList<float> > audioLevels;
        std::shared_ptr<ftk::Observable<double> > audioOffset;
        std::shared_ptr<ftk::ObservableList<AudioFrame> > currentAudioFrame;
        std::shared_ptr<ftk::Observable<PlayerCacheOptions> > cacheOptions;
        std::shared_ptr<ftk::Observable<PlayerCacheInfo> > cacheInfo;
        std::shared_ptr<ftk::Observable<size_t> > droppedFrames;
        std::shared_ptr<ftk::Observable<bool> > playEveryFrame;
        //! playEveryFrame, for the player thread.
        std::atomic<bool> playEveryFrameThread = false;
        //! Player::setAudioClock().
        std::atomic<bool> audioClockEnabled = true;
        //! The pre-roll (PlayerOptions::preroll), main thread: whether the
        //! clock is held for the cache, and whether a start or a seek has
        //! just happened, which is when the pre-roll is asked for in full.
        std::shared_ptr<ftk::Observable<bool> > buffering;
        bool bufferingArm = false;
        std::shared_ptr<ftk::ListObserver<AudioDeviceInfo> > audioDevicesObserver;
        std::shared_ptr<ftk::Observer<AudioDeviceInfo> > defaultAudioDeviceObserver;

        int accelerate = 0;
        tl::Playback toggle = tl::Playback::Forward;

        // Dropped-frame detection state, owned by the main thread (_tick). The
        // count is how many frames the playback clock passed that were never
        // presented (decode/IO could not keep up): the clock's advance since the
        // baseline, minus the number of distinct frames actually shown. Measuring
        // against the clock (not just frame-to-frame) means a stall that presents
        // no frames at all still accumulates, because the clock keeps moving.
        // droppedFramesReset re-establishes the baseline after a genuine position
        // discontinuity (seek, loop wrap, play start); the stall re-sync
        // deliberately does not raise it. droppedBase carries the running total
        // across baselines so loops keep accumulating; droppedPeak is the
        // high-water deficit since the baseline, so the count never decreases.
        std::optional<OTIO_NS::RationalTime> droppedClockBaseline;
        std::optional<OTIO_NS::RationalTime> droppedPresentedLast;
        int64_t droppedShownCount = 0;
        int64_t droppedPeak = 0;
        size_t droppedBase = 0;
        std::atomic<bool> droppedFramesReset{ true };

        // The wrap count the main thread last saw from the audio callback;
        // a change in it is what a loop looks like from here.
        int64_t audioLoopCount = 0;

        bool audioDevices = false;
        AudioInfo audioInfo;
#if defined(FTK_SDL2)
        int sdlID = 0;
#elif defined(FTK_SDL3)
        SDL_AudioStream* sdlStream = nullptr;
#endif // FTK_SDL2
#if defined(FTK_SDL2) || defined(FTK_SDL3)
        // A reference to SDL's audio, held for as long as the player: see
        // _init().
        bool sdlAudio = false;
#endif // FTK_SDL2 || FTK_SDL3

        std::atomic<bool> running;

        // A snapshot of the playback parameters the main thread publishes to
        // the cache thread. Copied wholesale into Mutex::state under the lock,
        // then lifted into Thread::state (the cache thread's working copy).
        struct PlaybackState
        {
            Playback playback = Playback::Stop;
            //! Whether the clock is running: playing and not held for the
            //! cache; see IVideoRead::setPlayhead().
            bool playing = false;
            //! Frames a second the clock runs at.
            double speed = 0.0;
            OTIO_NS::RationalTime currentTime;
            OTIO_NS::TimeRange inOutRange;
            std::vector<std::shared_ptr<Timeline> > compare;
            CompareTime compareTime = CompareTime::Relative;
            IOOptions ioOptions;
            int videoLayer = 0;
            std::vector<int> compareVideoLayers;
            double audioOffset = 0.0;
            PlayerCacheOptions cacheOptions;

            TL_TIMELINE_API bool operator == (const PlaybackState&) const;
            TL_TIMELINE_API bool operator != (const PlaybackState&) const;
        };

        // What the cache eviction and fill depend on. They are idempotent:
        // the same inputs over the same cache do the same work and reach the
        // same result, so when this is unchanged there is nothing to redo.
        // The sizes are what make a completed request, a filled frame or a
        // cleared cache count as a change.
        struct CacheKey
        {
            PlaybackState state;
            CacheDir cacheDir = CacheDir::Forward;
            size_t videoCacheSize = 0;
            size_t audioCacheSize = 0;
            size_t videoRequestsSize = 0;
            size_t audioRequestsSize = 0;
        };

        // Shared between the main thread and the cache thread; every field is
        // guarded by mutex. Main thread -> cache thread: state, the clear*
        // flags, and cacheDir (written by the setters and _tick). Cache thread
        // -> main thread: currentVideoFrame, currentAudioFrame, cacheInfo,
        // which _tick reads back and publishes to the observers.
        struct Mutex
        {
            PlaybackState state;
            bool clearRequests = false;
            bool clearCache = false;
            CacheDir cacheDir = CacheDir::Forward;
            std::vector<VideoFrame> currentVideoFrame;
            // The cached frames next to the current time, either way and
            // around the in/out range's ends, so that the tick that moves
            // the playhead shows the picture for it in the same tick. Left
            // to the thread, the picture came a tick after the time, and
            // the window presented twice a frame: the first, with only the
            // time changed, could take the display's next refresh and hold
            // the picture back one, which on a slow GPU showed as pops.
            std::map<OTIO_NS::RationalTime, std::vector<VideoFrame> > videoNear;
            std::vector<AudioFrame> currentAudioFrame;
            PlayerCacheInfo cacheInfo;
            std::mutex mutex;
        };
        Mutex mutex;

        // Owned by the cache thread (_thread); no locking. state is its working
        // copy of the last PlaybackState it observed through Mutex; the request
        // and cache maps are its in-flight IO. thread is the handle: started in
        // the constructor, joined by the main thread in the destructor.
        struct Thread
        {
            PlaybackState state;
            CacheDir cacheDir = CacheDir::Forward;
            CacheKey cacheKey;
            bool cacheKeyValid = false;
            std::map<OTIO_NS::RationalTime, std::vector<VideoRequest> > videoRequests;
            std::map<OTIO_NS::RationalTime, std::vector<VideoFrame> > videoCache;
            std::map<int64_t, AudioRequest> audioRequests;
            std::chrono::steady_clock::time_point cacheTimer;
            std::chrono::steady_clock::time_point logTimer;
            // What the timelines were last told about the playhead; see
            // Timeline::setRequestPriority().
            std::optional<OTIO_NS::RationalTime> requestPriorityTime;
            CacheDir requestPriorityDir = CacheDir::Forward;
            bool requestPriorityPlaying = false;
            double requestPrioritySpeed = 0.0;
            //! Frames ahead that a reader declined as too near to be
            //! decoded in time, with how far ahead they were. They are not
            //! asked for again until the playhead has passed them.
            std::map<OTIO_NS::RationalTime, double> declined;
            std::thread thread;
        };
        Thread thread;

        // The audio parameters the main thread publishes to the audio callback
        // thread; copied wholesale into AudioMutex::state under the lock.
        struct AudioState
        {
            Playback playback = Playback::Stop;
            double speed = 0.0;
            float volume = 1.F;
            bool mute = false;
            std::vector<bool> channelMute;
            std::chrono::steady_clock::time_point muteTimeout;
            double audioOffset = 0.0;
            Loop loop = Loop::Loop;
            OTIO_NS::TimeRange inOutRange;
            //! The clock is held: silence, and the position stays.
            bool hold = false;
            //! Every frame is played: silence, as with hold, since the
            //! clock is the wall clock and waits for the frames.
            bool playEveryFrame = false;
        };

        // Shared by three threads, all guarded by mutex: the main thread, the
        // cache thread, and the audio callback thread. Main thread writes state
        // (the setters) and, via audioReset, reset/start. Cache thread fills and
        // evicts cache and can also reset (the stall re-sync). Audio callback
        // reads state/cache/start, consumes reset, and writes frame back, which
        // the main thread reads in _tick to drive the clock.
        struct AudioMutex
        {
            AudioState state;
            std::map<int64_t, AudioFrame> cache;
            bool reset = false;

            // The playback clock: the callback's read position in source
            // samples, and how many times it has wrapped. While looping the
            // callback keeps the position inside the in/out range, so the
            // main thread reads a position instead of correcting one.
            int64_t position = 0;
            int64_t loops = 0;

            // The clock only moves when the callback runs, which is once
            // per block of audio the device takes: tens of milliseconds on
            // some systems, more than a frame. So the callback also says
            // when it ran, how long its block lasts, and how fast the
            // position moves, and the main thread moves the clock on in
            // between. The generation counts the resets, so a jump that
            // was asked for is not mistaken for jitter.
            std::chrono::steady_clock::time_point positionTime;
            double positionDuration = 0.0;
            double positionRate = 0.0;
            int64_t generation = 0;

            // What the callback last saw of the output latency, for the
            // main thread to log when it changes.
            double outputLatency = 0.0;

            // The peak level of each channel of what the callback has mixed
            // since the main thread last took them, which empties them.
            std::vector<float> peaks;

            std::mutex mutex;
        };
        AudioMutex audioMutex;

        // The last clock read from the audio, owned by the main thread. The
        // estimate between callbacks can run ahead of where the next one
        // lands, when the blocks vary in size, and the clock holds rather
        // than stepping back a frame.
        struct AudioClock
        {
            int64_t position = 0;
            int64_t loops = 0;
            int64_t generation = -1;
            double outputLatency = 0.0;

            // Paced, the picture is timed by the wall clock, which counts
            // the refreshes as it does without audio, and held to the
            // sound: lined up with it when the sound starts (to within
            // half a refresh, by whole refreshes, so the frame boundaries
            // keep clear of them), then moved a refresh when it is more
            // than half a frame from it. Read from the sound each tick,
            // the frame chosen at a refresh moved with when the callback
            // ran, and on a launch whose sound put the frame boundaries on
            // the refreshes it flipped between two frames (the Mac at 60
            // fps, one launch in five, 40 to 80 hitches a minute).
            bool steered = false;
            int64_t steerGeneration = -1;
            //! How far the picture is from the sound, in seconds of the
            //! timeline, smoothed.
            double steerError = 0.0;
        };
        AudioClock audioClock;

        // Owned by the audio callback thread; no locking. The resampler, output
        // buffer, and sample counters that only the callback touches.
        //
        // Nothing here is allocated by the callback once it is running. A
        // thread that allocates or frees can page fault, and a page fault
        // waits for the process's memory map, which the video threads hold
        // while they map and unmap frames tens of megabytes at a time: the
        // callback stalled for up to half a second, and the device ran dry.
        // So the buffers only grow, when a larger block than any before is
        // asked for, and the samples are copied out of the cache rather
        // than holding on to it, or letting go of the last hold on a second
        // of audio would free it here.
        //! The state of a declick; see AudioThread.
        struct Declick
        {
            std::vector<double> lastFrame;
            std::vector<double> step;
            size_t pos = 0;
            size_t length = 0;
            bool pending = false;
            bool silent = true;
        };

        struct AudioThread
        {
            AudioInfo info;
            int64_t position = 0;
            std::shared_ptr<AudioResample> resample;

            // The output's latency, in seconds, taken off the audio offset:
            // the samples handed over are the ones that will be heard when
            // the clock gets there. Zero where nothing reports it; on iOS
            // the audio session does, and an AirPlay receiver is seconds
            // behind a speaker.
            double outputLatency = 0.0;

            // A copy of AudioMutex::state, kept so that copying into it
            // reuses its storage.
            AudioState state;

            // The source audio for one read: a buffer for each layer, then
            // the layers mixed, then reversed when playing backwards.
            std::vector<std::vector<uint8_t> > layers;
            std::vector<const uint8_t*> layerData;
            std::vector<float> channelVolumes;
            // The volume each channel ended the last read on: the next read
            // moves from it to the new volume rather than stepping to it.
            std::vector<float> channelVolumesPrev;
            std::vector<uint8_t> mix;
            std::vector<uint8_t> reverse;
            // The peak level of each channel of this callback's mixes.
            std::vector<float> peaks;

            // Resampled audio waiting for the device, in its format.
            std::vector<uint8_t> fifo;
            size_t fifoByteCount = 0;

            // The SDL 3 stream is given audio from here.
            std::vector<uint8_t> sdlBuffer;

            // Whether the priority of the thread the callback runs on has
            // been raised.
            bool priority = false;

            // Declicking. A seek moves the read position from one place in
            // the waveform to another, and a stop or an empty buffer drops
            // it to silence; either is a step between one sample and the
            // next, which is heard as a click. The step is taken from the
            // last frame given on, and an offset starting at it ramps down
            // to nothing over a few milliseconds.
            //
            // Done twice. Before the resampler, so that what it is given
            // does not jump: a filter given a step rings, for longer than
            // the ramp after it, and a seek played at another rate than the
            // media's still clicked. And after it, on what the device is
            // given, for the silences and the buffered audio a seek throws
            // away.
            Declick sourceDeclick;
            Declick outputDeclick;
        };
        AudioThread audioThread;

        // The wall clock used for timing when no audio device is open: read by
        // the main thread in _tick, written by playbackReset(). Guarded by
        // mutex because the cache thread also resets it from the stall re-sync
        // path in _thread (the no-audio counterpart of audioReset, which guards
        // the audio clock with audioMutex). Writes are rare, so the per-tick
        // read lock is effectively uncontended.
        struct NoAudio
        {
            std::chrono::steady_clock::time_point playbackTimer;
            OTIO_NS::RationalTime start;
            //! The last tick's frame time, when the application is paced
            //! to the display: the refresh the current time is shown at,
            //! which a reset starts the clock at rather than now, a refresh
            //! or so before it. Started at now, the clock ran a frame ahead
            //! at the next tick, and a loop skipped a frame (the A4000 at
            //! 60 and 24 fps).
            std::optional<std::chrono::steady_clock::time_point> frameTime;
            //! The refresh period with it, in seconds.
            double framePeriod = 0.0;
            std::mutex mutex;
        };
        NoAudio noAudio;

        //! The clock as the last tick read it, for getTimeAt().
        struct ClockRead
        {
            bool valid = false;
            std::chrono::steady_clock::time_point frameTime;
            OTIO_NS::RationalTime start;
            double t = 0.0;
            double dir = 1.0;
            double ratio = 1.0;
            double timelineSpeed = 0.0;
        };
        ClockRead clockRead;
    };
}
