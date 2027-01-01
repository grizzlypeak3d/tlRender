// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/Timeline/PlayerPrivate.h>

#include <tlRender/Timeline/System.h>
#include <tlRender/Timeline/Util.h>

#include <ftk/Core/Context.h>
#include <ftk/Core/Error.h>
#include <ftk/Core/Format.h>
#include <ftk/Core/Image.h>
#include <ftk/Core/Memory.h>
#include <ftk/Core/OS.h>
#include <ftk/Core/String.h>
#include <ftk/Core/Time.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <sstream>

namespace tl
{
    namespace
    {
        //! The image buffer pool's maximum for a cache: the cache, plus an
        //! eighth for the frames in flight. With the cache full, the frame
        //! the reader is decoding is alive before the one it displaces is
        //! freed, so a pool bounded by the cache alone kept nothing while
        //! playing, and every 8K frame (190 MB) was mapped and faulted in
        //! afresh: a third of the reader's time.
        size_t getBufferPoolMax(const PlayerCacheOptions& value)
        {
            return static_cast<size_t>(value.videoGB * ftk::gigabyte * 9.0 / 8.0);
        }
    }

    FTK_ENUM_IMPL(
        Playback,
        "Stop",
        "Forward",
        "Reverse");

    FTK_ENUM_IMPL(
        Loop,
        "Loop",
        "Once",
        "Ping-Pong");

    FTK_ENUM_IMPL(TimeAction,
        "Start",
        "End",
        "Frame Previous",
        "Frame Previous X10",
        "Frame Previous X100",
        "Frame Next",
        "Frame Next X10",
        "Frame Next X100",
        "Jump Back 1s",
        "Jump Back 10s",
        "Jump Forward 1s",
        "Jump Forward 10s");

    void Player::_init(
        const std::shared_ptr<ftk::Context>& context,
        const std::shared_ptr<Timeline>& timeline,
        const PlayerOptions& playerOptions)
    {
        FTK_P();

        // The player's audio stream is destroyed in its destructor, so it
        // holds SDL's audio open for itself rather than relying on the
        // AudioSystem to: in Python the context, and the systems in it, can
        // be freed before the player is, and SDL counts each subsystem's
        // users.
#if defined(FTK_SDL2)
        p.sdlAudio = SDL_InitSubSystem(SDL_INIT_AUDIO) >= 0;
#elif defined(FTK_SDL3)
        p.sdlAudio = SDL_InitSubSystem(SDL_INIT_AUDIO);
#endif // FTK_SDL2

        if (auto system = context->getSystem<System>())
        {
            system->_addPlayer(shared_from_this());
        }

        auto logSystem = context->getLogSystem();
        p.logSystem = logSystem;
        {
            static std::atomic<size_t> logIdCounter(0);
            p.logId = ++logIdCounter;
        }
        {
            std::vector<std::string> lines;
            lines.push_back(std::string());
            lines.push_back(ftk::Format("    * Video cache: {0}GB").
                arg(playerOptions.cache.videoGB));
            lines.push_back(ftk::Format("    * Audio cache: {0}GB").
                arg(playerOptions.cache.audioGB));
            lines.push_back(ftk::Format("    * Cache read behind: {0}").
                arg(playerOptions.cache.readBehind));
            lines.push_back(ftk::Format("    * Audio buffer frame count: {0}").
                arg(playerOptions.audioBufferFrameCount));
            lines.push_back(ftk::Format("    * Mute timeout: {0}ms").
                arg(playerOptions.muteTimeout.count()));
            lines.push_back(ftk::Format("    * Sleep timeout: {0}ms").
                arg(playerOptions.sleepTimeout.count()));
            logSystem->print(
                ftk::Format("tl::Player {0}").arg(p.logId),
                ftk::join(lines, "\n"));
        }

        p.playerOptions = playerOptions;
        // Asking for fewer frames than the timeline can decode at once leaves
        // its decoding threads with nothing to do. The default here cannot
        // know the timeline's thread count, so raise it to match; a caller
        // that asked for more keeps what it asked for.
        if (p.playerOptions.videoRequestMax < timeline->getVideoRequestMax())
        {
            p.playerOptions.videoRequestMax = timeline->getVideoRequestMax();
        }
        p.timeline = timeline;
        p.timeRange = timeline->getTimeRange();
        p.sourceAudioInfo = timeline->getIOInfo().audio;

        // Create observables.
        p.speed = ftk::Observable<double>::create(p.timeRange.duration().rate());
        p.speedMult = ftk::Observable<double>::create(1.0);
        p.actualSpeed = ftk::Observable<double>::create(p.timeRange.duration().rate());
        p.playback = ftk::Observable<Playback>::create(Playback::Stop);
        p.loop = ftk::Observable<Loop>::create(Loop::Loop);
        p.currentTime = ftk::Observable<OTIO_NS::RationalTime>::create(
            playerOptions.currentTime.value_or(p.timeRange.start_time()));
        p.seek = ftk::Observable<OTIO_NS::RationalTime>::create(p.currentTime->get());
        p.inOutRange = ftk::Observable<OTIO_NS::TimeRange>::create(p.timeRange);
        p.compare = ftk::ObservableList<std::shared_ptr<Timeline> >::create();
        p.compareTime = ftk::Observable<CompareTime>::create(CompareTime::Relative);
        p.ioOptions = ftk::Observable<IOOptions>::create();
        p.mediaReferenceKey = ftk::Observable<std::string>::create(
            timeline->getMediaReferenceKey());
        p.compareMediaReferenceKeys = ftk::ObservableList<std::string>::create();
        p.videoLayer = ftk::Observable<int>::create(0);
        p.compareVideoLayers = ftk::ObservableList<int>::create();
        p.currentVideoFrame = ftk::ObservableList<VideoFrame>::create();
        p.audioDevice = ftk::Observable<AudioDeviceID>::create(playerOptions.audioDevice);
        p.volume = ftk::Observable<float>::create(1.F);
        p.mute = ftk::Observable<bool>::create(false);
        p.channelMute = ftk::ObservableList<bool>::create();
        p.audioLevels = ftk::ObservableList<float>::create(
            std::vector<float>(p.sourceAudioInfo.channelCount, 0.F));
        p.audioOffset = ftk::Observable<double>::create(0.0);
        p.currentAudioFrame = ftk::ObservableList<AudioFrame>::create();
        p.cacheOptions = ftk::Observable<PlayerCacheOptions>::create(playerOptions.cache);
        // The image buffer pool keeps the room the video cache gives up, for
        // the cache to fill again, rather than freeing and allocating it:
        // after a seek the whole cache goes at once.
        ftk::Image::setBufferPoolMax(getBufferPoolMax(playerOptions.cache));
        p.cacheInfo = ftk::Observable<PlayerCacheInfo>::create();
        p.droppedFrames = ftk::Observable<size_t>::create(0);
        p.playEveryFrame = ftk::Observable<bool>::create(false);
        p.buffering = ftk::Observable<bool>::create(false);

        // Create observers.
        auto audioSystem = context->getSystem<AudioSystem>();
        auto weak = std::weak_ptr<Player>(shared_from_this());
        p.audioDevicesObserver = ftk::ListObserver<AudioDeviceInfo>::create(
            audioSystem->observeDevices(),
            [weak](const std::vector<AudioDeviceInfo>&)
            {
                if (auto player = weak.lock())
                {
                    if (auto context = player->getContext())
                    {
                        player->_p->audioInit(context);
                    }
                }
            },
            ftk::ObserverAction::Suppress);
        p.defaultAudioDeviceObserver = ftk::Observer<AudioDeviceInfo>::create(
            audioSystem->observeDefaultDevice(),
            [weak](const AudioDeviceInfo&)
            {
                if (auto player = weak.lock())
                {
                    if (AudioDeviceID() == player->_p->audioDevice->get())
                    {
                        if (auto context = player->getContext())
                        {
                            player->_p->audioInit(context);
                        }
                    }
                }
            },
            ftk::ObserverAction::Suppress);

        // Initialize the audio.
        p.audioInit(context);

        // Create a new thread.
        p.mutex.state.currentTime = p.currentTime->get();
        p.mutex.state.inOutRange = p.inOutRange->get();
        p.mutex.state.audioOffset = p.audioOffset->get();
        p.mutex.state.cacheOptions = p.cacheOptions->get();
        p.audioMutex.state.speed = p.speed->get() * p.speedMult->get();
        p.audioMutex.state.loop = p.loop->get();
        p.audioMutex.state.inOutRange = p.inOutRange->get();
        p.log();
        p.running = true;
        p.thread.thread = std::thread(
            [this]
            {
                ftk::setCurrentThreadName("tl:player");
                _thread();
            });
    }

    namespace
    {
        std::atomic<size_t> objectCount = 0;
    }

    Player::Player() :
        _p(new Private)
    {
        ++objectCount;
    }

    Player::~Player()
    {
        FTK_P();
        if (auto logSystem = p.logSystem.lock())
        {
            logSystem->print(
                ftk::Format("tl::~Player {0}").arg(p.logId),
                p.timeline->getPath().get());
        }

        p.running = false;
        if (p.thread.thread.joinable())
        {
            p.thread.thread.join();
        }

        // Free the cache here rather than into the image buffer pool, where
        // it would stay: nothing is going to fill it again.
        p.thread.videoCache.clear();
        ftk::Image::clearBufferPool();

#if defined(FTK_SDL2)
        if (p.sdlID > 0)
        {
            SDL_CloseAudioDevice(p.sdlID);
            p.sdlID = 0;
        }
#elif defined(FTK_SDL3)
        if (p.sdlStream)
        {
            SDL_DestroyAudioStream(p.sdlStream);
            p.sdlStream = nullptr;
        }
#endif // FTK_SDL2
#if defined(FTK_SDL2) || defined(FTK_SDL3)
        if (p.sdlAudio)
        {
            SDL_QuitSubSystem(SDL_INIT_AUDIO);
            if (0 == SDL_WasInit(0))
            {
                SDL_Quit();
            }
        }
#endif // FTK_SDL2 || FTK_SDL3

        --objectCount;
    }

    std::shared_ptr<Player> Player::create(
        const std::shared_ptr<ftk::Context>& context,
        const std::shared_ptr<Timeline>& timeline,
        const PlayerOptions& playerOptions)
    {
        auto out = std::shared_ptr<Player>(new Player);
        out->_init(context, timeline, playerOptions);
        return out;
    }

    std::shared_ptr<ftk::Context> Player::getContext() const
    {
        return _p->timeline->getContext();
    }
        
    const std::shared_ptr<Timeline>& Player::getTimeline() const
    {
        return _p->timeline;
    }

    const ftk::Path& Player::getPath() const
    {
        return _p->timeline->getPath();
    }

    const ftk::Path& Player::getAudioPath() const
    {
        return _p->timeline->getAudioPath();
    }

    const PlayerOptions& Player::getPlayerOptions() const
    {
        return _p->playerOptions;
    }

    const Options& Player::getOptions() const
    {
        return _p->timeline->getOptions();
    }

    const OTIO_NS::TimeRange& Player::getTimeRange() const
    {
        return _p->timeRange;
    }

    OTIO_NS::RationalTime Player::getDuration() const
    {
        return _p->timeRange.duration();
    }

    const IOInfo& Player::getIOInfo() const
    {
        // From the timeline, so that the video information follows the media
        // reference key.
        //
        // The audio information has no need to follow it. The timeline hands
        // the readers its own audio format to convert to, so every media
        // reference is read in the format found when the timeline was read,
        // whichever one is active. That format is kept as sourceAudioInfo,
        // which is what the audio thread reads.
        return _p->timeline->getIOInfo();
    }

    double Player::getDefaultSpeed() const
    {
        return _p->timeRange.duration().rate();
    }

    double Player::getSpeed() const
    {
        return _p->speed->get();
    }

    std::shared_ptr<ftk::IObservable<double> > Player::observeSpeed() const
    {
        return _p->speed;
    }

    void Player::setSpeed(double value)
    {
        FTK_P();
        if (p.speed->setIfChanged(value))
        {
            const double actualSpeed = value * p.speedMult->get();
            p.actualSpeed->setIfChanged(actualSpeed);
            {
                std::unique_lock<std::mutex> lock(p.audioMutex.mutex);
                p.audioMutex.state.speed = actualSpeed;
                p.audioReset(p.currentTime->get());
            }
            p.playbackReset(p.currentTime->get());
        }
    }

    double Player::getSpeedMult() const
    {
        return _p->speedMult->get();
    }

    std::shared_ptr<ftk::IObservable<double> > Player::observeSpeedMult() const
    {
        return _p->speedMult;
    }

    void Player::setSpeedMult(double value)
    {
        FTK_P();
        p.accelerate = 0;
        _setSpeedMult(value);
    }

    double Player::getActualSpeed() const
    {
        return _p->actualSpeed->get();
    }

    std::shared_ptr<ftk::IObservable<double> > Player::observeActualSpeed() const
    {
        return _p->actualSpeed;
    }

    size_t Player::getDroppedFrames() const
    {
        return _p->droppedFrames->get();
    }

    std::shared_ptr<ftk::IObservable<size_t> > Player::observeDroppedFrames() const
    {
        return _p->droppedFrames;
    }

    Playback Player::getPlayback() const
    {
        return _p->playback->get();
    }

    std::shared_ptr<ftk::IObservable<Playback> > Player::observePlayback() const
    {
        return _p->playback;
    }

    void Player::setPlayback(Playback value)
    {
        FTK_P();

        // Update the frame for loop modes.
        switch (p.loop->get())
        {
        case Loop::Once:
            switch (value)
            {
            case Playback::Forward:
                if (p.currentTime->get() == p.inOutRange->get().end_time_inclusive())
                {
                    seek(p.inOutRange->get().start_time());
                }
                break;
            case Playback::Reverse:
                if (p.currentTime->get() == p.inOutRange->get().start_time())
                {
                    seek(p.inOutRange->get().end_time_inclusive());
                }
                break;
            default: break;
            }
            break;
        case Loop::PingPong:
            switch (value)
            {
            case Playback::Forward:
                if (p.currentTime->get() == p.inOutRange->get().end_time_inclusive())
                {
                    value = Playback::Reverse;
                }
                break;
            case Playback::Reverse:
                if (p.currentTime->get() == p.inOutRange->get().start_time())
                {
                    value = Playback::Forward;
                }
                break;
            default: break;
            }
            break;
        default: break;
        }

        if (value != Playback::Stop && value == p.playback->get())
        {
            p.accelerate = std::min(p.accelerate + 1, 6);
            _setSpeedMult(pow(2, p.accelerate));
        }
        else if (value != Playback::Stop && p.accelerate > 0)
        {
            --p.accelerate;
            _setSpeedMult(pow(2, p.accelerate));
        }
        else if (p.playback->setIfChanged(value))
        {
            p.droppedFrames->setIfChanged(0);
            p.droppedFramesReset = true;
            p.bufferingArm = value != Playback::Stop;
            if (value != Playback::Stop)
            {
                p.toggle = value;
                {
                    std::unique_lock<std::mutex> lock(p.mutex.mutex);
                    p.mutex.state.playback = value;
                    // The tick decides whether the clock runs or is held.
                    p.mutex.state.playing = false;
                    p.mutex.state.currentTime = p.currentTime->get();
                    p.mutex.clearRequests = true;
                    p.mutex.cacheDir = Playback::Forward == value ?
                        CacheDir::Forward :
                        CacheDir::Reverse;
                }
                {
                    std::unique_lock<std::mutex> lock(p.audioMutex.mutex);
                    p.audioMutex.state.playback = value;
                    p.audioReset(p.currentTime->get());
                }
                p.playbackReset(p.currentTime->get());
                // The device runs only while there is something to play:
                // stopped, its callback filled silence many times a
                // second, which on a tablet was a few percent of a core
                // for nothing.
#if defined(FTK_SDL2)
                if (p.sdlID > 0)
                {
                    SDL_PauseAudioDevice(p.sdlID, 0);
                }
#elif defined(FTK_SDL3)
                if (p.sdlStream)
                {
                    SDL_ResumeAudioStreamDevice(p.sdlStream);
                }
#endif // FTK_SDL2
            }
            else
            {
                if (p.accelerate > 0)
                {
                    p.accelerate = 0;
                    _setSpeedMult(1.0);
                }
                {
                    std::unique_lock<std::mutex> lock(p.mutex.mutex);
                    p.mutex.state.playback = value;
                    p.mutex.state.playing = false;
                    p.mutex.clearRequests = true;
                }
                {
                    std::unique_lock<std::mutex> lock(p.audioMutex.mutex);
                    p.audioMutex.state.playback = value;
                }
#if defined(FTK_SDL2)
                if (p.sdlID > 0)
                {
                    SDL_PauseAudioDevice(p.sdlID, 1);
                }
#elif defined(FTK_SDL3)
                if (p.sdlStream)
                {
                    SDL_PauseAudioStreamDevice(p.sdlStream);
                }
#endif // FTK_SDL2
            }
        }
    }

    void Player::togglePlayback()
    {
        FTK_P();
        if (Playback::Stop == p.playback->get())
        {
            setPlayback(p.toggle);
        }
        else
        {
            stop();
        }
    }

    bool Player::isStopped() const
    {
        return Playback::Stop == _p->playback->get();
    }

    void Player::stop()
    {
        setPlayback(Playback::Stop);
    }

    void Player::forward()
    {
        setPlayback(Playback::Forward);
    }

    void Player::reverse()
    {
        setPlayback(Playback::Reverse);
    }

    Loop Player::getLoop() const
    {
        return _p->loop->get();
    }

    std::shared_ptr<ftk::IObservable<Loop> > Player::observeLoop() const
    {
        return _p->loop;
    }

    void Player::setLoop(Loop value)
    {
        FTK_P();
        if (p.loop->setIfChanged(value))
        {
            std::unique_lock<std::mutex> lock(p.audioMutex.mutex);
            p.audioMutex.state.loop = value;
        }
    }

    bool Player::isPlayEveryFrame() const
    {
        return _p->playEveryFrame->get();
    }

    std::shared_ptr<ftk::IObservable<bool> > Player::observePlayEveryFrame() const
    {
        return _p->playEveryFrame;
    }

    void Player::setPlayEveryFrame(bool value)
    {
        FTK_P();
        if (p.playEveryFrame->setIfChanged(value))
        {
            p.playEveryFrameThread = value;
            // The clock changes hands, the audio callback's for the wall
            // clock or back, and both start from where playback is. The
            // dropped frames start again too: none are dropped from here.
            {
                std::unique_lock<std::mutex> lock(p.audioMutex.mutex);
                p.audioMutex.state.playEveryFrame = value;
                p.audioReset(p.currentTime->get());
            }
            p.playbackReset(p.currentTime->get());
            p.droppedFramesReset = true;
        }
    }

    bool Player::hasAudioClock() const
    {
        return _p->audioClockEnabled;
    }

    void Player::setAudioClock(bool value)
    {
        FTK_P();
        if (value != p.audioClockEnabled)
        {
            p.audioClockEnabled = value;
            // The clock changes hands, as for setPlayEveryFrame(), and
            // starts from where playback is.
            {
                std::unique_lock<std::mutex> lock(p.audioMutex.mutex);
                p.audioReset(p.currentTime->get());
            }
            p.playbackReset(p.currentTime->get());
            p.droppedFramesReset = true;
        }
    }

    const OTIO_NS::RationalTime& Player::getCurrentTime() const
    {
        return _p->currentTime->get();
    }

    std::shared_ptr<ftk::IObservable<OTIO_NS::RationalTime> > Player::observeCurrentTime() const
    {
        return _p->currentTime;
    }

    std::shared_ptr<ftk::IObservable<OTIO_NS::RationalTime> > Player::observeSeek() const
    {
        return _p->seek;
    }

    void Player::seek(const OTIO_NS::RationalTime& time)
    {
        FTK_P();

        // Loop the time.
        OTIO_NS::RationalTime tmp = time.rescaled_to(p.timeRange.duration()).floor();
        if (tmp > p.timeRange.end_time_inclusive())
        {
            tmp = p.timeRange.start_time();
        }
        else if (tmp < p.timeRange.start_time())
        {
            tmp = p.timeRange.end_time_inclusive();
        }

        if (p.currentTime->setIfChanged(tmp))
        {
            p.seek->setAlways(tmp);
            {
                std::unique_lock<std::mutex> lock(p.mutex.mutex);
                p.mutex.state.currentTime = tmp;
                p.mutex.clearRequests = true;
            }
            p.resetPlaybackTime(tmp);
            if (p.playback->get() != Playback::Stop)
            {
                p.bufferingArm = true;
            }
        }
    }

    void Player::timeAction(TimeAction time)
    {
        FTK_P();
        const auto& currentTime = p.currentTime->get();
        // A jump of seconds is the rate rounded per second, as timecode
        // counts them: 24 frames at 23.976, where a second of time was
        // 23.976 frames and came out as 23 (DJV #720). Past the in or out
        // point it stops there, where it wrapped to the other end of the
        // whole timeline, which in a range shorter than the jump looked
        // like nowhere in particular (DJV #659). Playing in a loop, it
        // goes to the frame the loop would wrap to instead: the out point
        // shown for a frame and then wrapped flashed.
        const auto jump = [this, &p, &currentTime](double seconds)
        {
            const double rate = p.timeRange.duration().rate();
            OTIO_NS::RationalTime t = currentTime +
                OTIO_NS::RationalTime(std::round(rate) * seconds, rate);
            const OTIO_NS::TimeRange& inOutRange = p.inOutRange->get();
            const bool looping =
                p.playback->get() != Playback::Stop &&
                Loop::Loop == p.loop->get();
            if (t > inOutRange.end_time_inclusive())
            {
                t = looping ?
                    inOutRange.start_time() :
                    inOutRange.end_time_inclusive();
            }
            else if (t < inOutRange.start_time())
            {
                t = looping ?
                    inOutRange.end_time_inclusive() :
                    inOutRange.start_time();
            }
            seek(t);
        };
        switch (time)
        {
        case TimeAction::Start:
            setPlayback(Playback::Stop);
            seek(p.inOutRange->get().start_time());
            break;
        case TimeAction::End:
            setPlayback(Playback::Stop);
            seek(p.inOutRange->get().end_time_inclusive());
            break;
        case TimeAction::FramePrev:
            setPlayback(Playback::Stop);
            seek(currentTime - OTIO_NS::RationalTime(1, p.timeRange.duration().rate()));
            break;
        case TimeAction::FramePrevX10:
            setPlayback(Playback::Stop);
            seek(currentTime - OTIO_NS::RationalTime(10, p.timeRange.duration().rate()));
            break;
        case TimeAction::FramePrevX100:
            setPlayback(Playback::Stop);
            seek(currentTime - OTIO_NS::RationalTime(100, p.timeRange.duration().rate()));
            break;
        case TimeAction::FrameNext:
            setPlayback(Playback::Stop);
            seek(currentTime + OTIO_NS::RationalTime(1, p.timeRange.duration().rate()));
            break;
        case TimeAction::FrameNextX10:
            setPlayback(Playback::Stop);
            seek(currentTime + OTIO_NS::RationalTime(10, p.timeRange.duration().rate()));
            break;
        case TimeAction::FrameNextX100:
            setPlayback(Playback::Stop);
            seek(currentTime + OTIO_NS::RationalTime(100, p.timeRange.duration().rate()));
            break;
        case TimeAction::JumpBack1s:
            jump(-1.0);
            break;
        case TimeAction::JumpBack10s:
            jump(-10.0);
            break;
        case TimeAction::JumpForward1s:
            jump(1.0);
            break;
        case TimeAction::JumpForward10s:
            jump(10.0);
            break;
        default: break;
        }
    }

    void Player::gotoStart()
    {
        timeAction(TimeAction::Start);
    }

    void Player::gotoEnd()
    {
        timeAction(TimeAction::End);
    }

    void Player::framePrev()
    {
        timeAction(TimeAction::FramePrev);
    }

    void Player::frameNext()
    {
        timeAction(TimeAction::FrameNext);
    }

    const OTIO_NS::TimeRange& Player::getInOutRange() const
    {
        return _p->inOutRange->get();
    }

    std::shared_ptr<ftk::IObservable<OTIO_NS::TimeRange> > Player::observeInOutRange() const
    {
        return _p->inOutRange;
    }

    void Player::setInOutRange(const OTIO_NS::TimeRange& value)
    {
        FTK_P();
        OTIO_NS::TimeRange tmp(
            value.start_time().rescaled_to(p.timeRange.duration().rate()).floor(),
            value.duration().rescaled_to(p.timeRange.duration().rate()).ceil());
        tmp = p.timeRange.clamped(tmp);
        if (p.inOutRange->setIfChanged(tmp))
        {
            {
                std::unique_lock<std::mutex> lock(p.mutex.mutex);
                p.mutex.state.inOutRange = tmp;
                p.mutex.clearRequests = true;
            }
            {
                std::unique_lock<std::mutex> lock(p.audioMutex.mutex);
                p.audioMutex.state.inOutRange = tmp;
            }
        }
    }

    void Player::setInPoint()
    {
        FTK_P();
        setInOutRange(OTIO_NS::TimeRange::range_from_start_end_time(
            p.currentTime->get(),
            p.inOutRange->get().end_time_exclusive()));
    }

    void Player::resetInPoint()
    {
        FTK_P();
        setInOutRange(OTIO_NS::TimeRange::range_from_start_end_time(
            p.timeRange.start_time(),
            p.inOutRange->get().end_time_exclusive()));
    }

    void Player::setOutPoint()
    {
        FTK_P();
        setInOutRange(OTIO_NS::TimeRange::range_from_start_end_time_inclusive(
            p.inOutRange->get().start_time(),
            p.currentTime->get()));
    }

    void Player::resetOutPoint()
    {
        FTK_P();
        setInOutRange(OTIO_NS::TimeRange::range_from_start_end_time_inclusive(
            p.inOutRange->get().start_time(),
            p.timeRange.end_time_inclusive()));
    }

    const std::vector<std::shared_ptr<Timeline> >& Player::getCompare() const
    {
        return _p->compare->get();
    }

    std::shared_ptr<ftk::IObservableList<std::shared_ptr<Timeline> > > Player::observeCompare() const
    {
        return _p->compare;
    }

    void Player::setCompare(const std::vector<std::shared_ptr<Timeline> >& value)
    {
        FTK_P();
        if (p.compare->setIfChanged(value))
        {
            // Bring the comparison timelines onto the media reference keys
            // that are already in use.
            for (size_t i = 0; i < value.size(); ++i)
            {
                value[i]->setMediaReferenceKey(p.compareMediaReferenceKey(i));
            }
            std::unique_lock<std::mutex> lock(p.mutex.mutex);
            p.mutex.state.compare = value;
            p.mutex.clearRequests = true;
            p.mutex.clearCache = true;
        }
    }

    CompareTime Player::getCompareTime() const
    {
        return _p->compareTime->get();
    }

    std::shared_ptr<ftk::IObservable<CompareTime> > Player::observeCompareTime() const
    {
        return _p->compareTime;
    }

    void Player::setCompareTime(CompareTime value)
    {
        FTK_P();
        if (p.compareTime->setIfChanged(value))
        {
            std::unique_lock<std::mutex> lock(p.mutex.mutex);
            p.mutex.state.compareTime = value;
            p.mutex.clearRequests = true;
            p.mutex.clearCache = true;
        }
    }

    const IOOptions& Player::getIOOptions() const
    {
        return _p->ioOptions->get();
    }

    std::shared_ptr<ftk::IObservable<IOOptions> > Player::observeIOOptions() const
    {
        return _p->ioOptions;
    }

    void Player::setIOOptions(const IOOptions& value)
    {
        FTK_P();
        if (p.ioOptions->setIfChanged(value))
        {
            std::unique_lock<std::mutex> lock(p.mutex.mutex);
            p.mutex.state.ioOptions = value;
            p.mutex.clearRequests = true;
            p.mutex.clearCache = true;
        }
    }

    const std::string& Player::getMediaReferenceKey() const
    {
        return _p->mediaReferenceKey->get();
    }

    std::shared_ptr<ftk::IObservable<std::string> > Player::observeMediaReferenceKey() const
    {
        return _p->mediaReferenceKey;
    }

    void Player::setMediaReferenceKey(const std::string& value)
    {
        FTK_P();
        if (value != p.mediaReferenceKey->get())
        {
            p.timeline->setMediaReferenceKey(value);
            const auto& compare = p.compare->get();
            for (size_t i = p.compareMediaReferenceKeys->getSize(); i < compare.size(); ++i)
            {
                compare[i]->setMediaReferenceKey(value);
            }
            {
                std::unique_lock<std::mutex> lock(p.mutex.mutex);
                p.mutex.clearRequests = true;
                p.mutex.clearCache = true;
            }

            // Notified last, so that an observer asking the timeline what it
            // is reading sees the new media reference and not the old one.
            p.mediaReferenceKey->setIfChanged(value);
        }
    }

    std::vector<std::string> Player::getMediaReferenceKeys() const
    {
        FTK_P();
        std::set<std::string> keys;
        for (const auto& key : p.timeline->getMediaReferenceKeys())
        {
            keys.insert(key);
        }
        for (const auto& timeline : p.compare->get())
        {
            for (const auto& key : timeline->getMediaReferenceKeys())
            {
                keys.insert(key);
            }
        }
        return std::vector<std::string>(keys.begin(), keys.end());
    }

    const std::vector<std::string>& Player::getCompareMediaReferenceKeys() const
    {
        return _p->compareMediaReferenceKeys->get();
    }

    std::shared_ptr<ftk::IObservableList<std::string> > Player::observeCompareMediaReferenceKeys() const
    {
        return _p->compareMediaReferenceKeys;
    }

    void Player::setCompareMediaReferenceKeys(const std::vector<std::string>& value)
    {
        FTK_P();
        if (value != p.compareMediaReferenceKeys->get())
        {
            // Set on the timelines before anyone is told, as with the key
            // for the whole player.
            const auto& compare = p.compare->get();
            bool changed = false;
            for (size_t i = 0; i < compare.size(); ++i)
            {
                const std::string key = i < value.size() ?
                    value[i] :
                    p.mediaReferenceKey->get();
                if (key != compare[i]->getMediaReferenceKey())
                {
                    compare[i]->setMediaReferenceKey(key);
                    changed = true;
                }
            }
            if (changed)
            {
                std::unique_lock<std::mutex> lock(p.mutex.mutex);
                p.mutex.clearRequests = true;
                p.mutex.clearCache = true;
            }
            p.compareMediaReferenceKeys->setIfChanged(value);
        }
    }

    std::string Player::Private::compareMediaReferenceKey(size_t index) const
    {
        const auto& keys = compareMediaReferenceKeys->get();
        return index < keys.size() ? keys[index] : mediaReferenceKey->get();
    }

    int Player::getVideoLayer() const
    {
        return _p->videoLayer->get();
    }

    std::shared_ptr<ftk::IObservable<int> > Player::observeVideoLayer() const
    {
        return _p->videoLayer;
    }

    void Player::setVideoLayer(int value)
    {
        FTK_P();
        if (p.videoLayer->setIfChanged(value))
        {
            std::unique_lock<std::mutex> lock(p.mutex.mutex);
            p.mutex.state.videoLayer = value;
            p.mutex.clearRequests = true;
            p.mutex.clearCache = true;
        }
    }

    const std::vector<int>& Player::getCompareVideoLayers() const
    {
        return _p->compareVideoLayers->get();
    }

    std::shared_ptr<ftk::IObservableList<int> > Player::observeCompareVideoLayers() const
    {
        return _p->compareVideoLayers;
    }

    void Player::setCompareVideoLayers(const std::vector<int>& value)
    {
        FTK_P();
        if (p.compareVideoLayers->setIfChanged(value))
        {
            std::unique_lock<std::mutex> lock(p.mutex.mutex);
            p.mutex.state.compareVideoLayers = value;
            p.mutex.clearRequests = true;
            p.mutex.clearCache = true;
        }
    }

    const std::vector<VideoFrame>& Player::getCurrentVideo() const
    {
        return _p->currentVideoFrame->get();
    }

    std::shared_ptr<ftk::IObservableList<VideoFrame> > Player::observeCurrentVideo() const
    {
        return _p->currentVideoFrame;
    }

    std::optional<OTIO_NS::RationalTime> Player::getTimeAt(
        const std::chrono::steady_clock::time_point& value) const
    {
        return _getTimeAt(value, nullptr);
    }

    std::optional<OTIO_NS::RationalTime> Player::getTimeAt(
        const std::chrono::steady_clock::time_point& value,
        double& bias) const
    {
        const auto seconds = [](double value)
            {
                return std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                    std::chrono::duration<double>(value));
            };
        double edge = 0.0;
        double period = 0.0;
        auto out = _getTimeAt(value + seconds(bias), &edge, &period);
        if (out)
        {
            // A millisecond and a half, or an eighth of a frame where the
            // frames are shorter: moved by it, a refresh that came within
            // a quarter of it of an edge is three quarters of it away,
            // and the others' distances from the edges are larger (three
            // milliseconds apart for 25 frames a second on 60 Hz).
            const double guard = std::min(0.0015, period / 8.0);
            if (std::abs(edge) < guard / 4.0)
            {
                bias = bias > 0.0 ? 0.0 : guard;
                out = _getTimeAt(value + seconds(bias), nullptr);
            }
        }
        return out;
    }

    std::optional<OTIO_NS::RationalTime> Player::_getTimeAt(
        const std::chrono::steady_clock::time_point& value,
        double* edge,
        double* period) const
    {
        FTK_P();
        const auto& c = p.clockRead;
        if (!c.valid)
        {
            return std::nullopt;
        }
        const double t = c.t + c.dir *
            std::chrono::duration<double>(value - c.frameTime).count() * c.ratio;
        if (edge)
        {
            // How far the time is from the nearest edge between two
            // frames, in seconds as the display counts them.
            const double f = std::abs(t) * c.timelineSpeed;
            const double frac = f - std::floor(f);
            const double perSecond = c.ratio * c.timelineSpeed;
            *edge = perSecond > 0.0 ?
                (frac < 0.5 ? frac : frac - 1.0) / perSecond :
                1.0;
            if (period)
            {
                *period = perSecond > 0.0 ? 1.0 / perSecond : 0.0;
            }
        }
        const OTIO_NS::RationalTime frames =
            OTIO_NS::RationalTime(std::abs(t), 1.0).rescaled_to(c.timelineSpeed).floor();
        OTIO_NS::RationalTime out = t < 0.0 ? c.start - frames : c.start + frames;
        const auto& range = p.inOutRange->get();
        if (Loop::Loop == p.loop->get())
        {
            out = tl::loop(out, range);
        }
        else
        {
            out = std::clamp(out, range.start_time(), range.end_time_inclusive());
        }
        return out;
    }

    std::vector<VideoFrame> Player::getVideoAt(const OTIO_NS::RationalTime& value) const
    {
        FTK_P();
        std::unique_lock<std::mutex> lock(p.mutex.mutex);
        const auto i = p.mutex.videoNear.find(value);
        return i != p.mutex.videoNear.end() ? i->second : std::vector<VideoFrame>();
    }

    const PlayerCacheOptions& Player::getCacheOptions() const
    {
        return _p->cacheOptions->get();
    }

    std::shared_ptr<ftk::IObservable<PlayerCacheOptions> > Player::observeCacheOptions() const
    {
        return _p->cacheOptions;
    }

    void Player::setCacheOptions(const PlayerCacheOptions& value)
    {
        FTK_P();
        if (p.cacheOptions->setIfChanged(value))
        {
            ftk::Image::setBufferPoolMax(getBufferPoolMax(value));
            std::unique_lock<std::mutex> lock(p.mutex.mutex);
            p.mutex.state.cacheOptions = value;
        }
    }

    std::shared_ptr<ftk::IObservable<PlayerCacheInfo> > Player::observeCacheInfo() const
    {
        return _p->cacheInfo;
    }

    bool Player::isBuffering() const
    {
        return _p->buffering->get();
    }

    std::shared_ptr<ftk::IObservable<bool> > Player::observeBuffering() const
    {
        return _p->buffering;
    }

    void Player::clearCache()
    {
        FTK_P();
        std::unique_lock<std::mutex> lock(p.mutex.mutex);
        p.mutex.clearRequests = true;
        p.mutex.clearCache = true;
    }

    void Player::_setSpeedMult(double value)
    {
        FTK_P();
        if (p.speedMult->setIfChanged(value))
        {
            const double actualSpeed = p.speed->get() * value;
            p.actualSpeed->setIfChanged(actualSpeed);
            {
                std::unique_lock<std::mutex> lock(p.audioMutex.mutex);
                p.audioMutex.state.speed = actualSpeed;
                p.audioReset(p.currentTime->get());
            }
            p.playbackReset(p.currentTime->get());
        }
    }

    void Player::_tick()
    {
        FTK_P();

        // The audio levels: what the callback has mixed since the last
        // tick, and nothing when it has mixed nothing.
        if (p.sourceAudioInfo.channelCount > 0)
        {
            std::vector<float> levels(p.sourceAudioInfo.channelCount, 0.F);
            {
                std::unique_lock<std::mutex> lock(p.audioMutex.mutex);
                if (p.audioMutex.peaks.size() == levels.size())
                {
                    levels.swap(p.audioMutex.peaks);
                    p.audioMutex.peaks.assign(levels.size(), 0.F);
                }
            }
            p.audioLevels->setIfChanged(levels);
        }

        // The pre-roll: the clock is held while the cache fills ahead of
        // the playhead, for as long as the options ask, at a start or a
        // seek and whenever the cache runs out. A held clock is a reset
        // every tick without audio, and the callback keeping its position
        // with audio.
        const double timelineSpeed = p.timeRange.duration().rate();
        const auto playback = p.playback->get();
        if (playback != Playback::Stop && timelineSpeed > 0.0 &&
            p.playerOptions.preroll > 0.F)
        {
            const OTIO_NS::RationalTime currentTime = p.currentTime->get();
            const OTIO_NS::TimeRange& inOutRange = p.inOutRange->get();
            const PlayerCacheInfo& info = p.cacheInfo->get();
            double ahead = 0.0;
            for (const auto& range : info.video)
            {
                if (range.contains(currentTime))
                {
                    ahead = Playback::Reverse == playback ?
                        (currentTime - range.start_time()).rescaled_to(1.0).value() :
                        (range.end_time_exclusive() - currentTime).rescaled_to(1.0).value();
                    break;
                }
            }
            // No more than there is to the end of the range: the cache
            // cannot hold what is past it.
            const double remaining = Playback::Reverse == playback ?
                (currentTime - inOutRange.start_time()).rescaled_to(1.0).value() :
                (inOutRange.end_time_exclusive() - currentTime).rescaled_to(1.0).value();
            // Nor more than the cache can hold ahead of the playhead: a
            // frame of 4K 16-bit 4:4:4 is fifty megabytes, and a cache of
            // half a gigabyte holds a third of a second of them.
            double capacity = static_cast<double>(p.playerOptions.preroll);
            const auto& ioInfo = p.timeline->getIOInfo();
            const size_t frameBytes = !ioInfo.video.empty() ? ioInfo.video[0].getByteCount() : 0;
            if (frameBytes > 0 && timelineSpeed > 0.0)
            {
                const double maxFrames = std::floor(
                    p.cacheOptions->get().videoGB * ftk::gigabyte / static_cast<double>(frameBytes));
                const double behindFrames = std::min(
                    std::round(p.cacheOptions->get().readBehind * timelineSpeed),
                    maxFrames > 0.0 ? std::floor((maxFrames - 1.0) / 4.0) : 0.0);
                const double aheadFrames = std::max(maxFrames - behindFrames - 1.0, 0.0);
                capacity = aheadFrames / timelineSpeed;
            }
            const double need = std::min(
                std::min(static_cast<double>(p.playerOptions.preroll), capacity),
                std::max(remaining, 0.0));
            // Nor more than the cache can hold: full, it has all it is
            // going to get, and waiting for more would wait forever. A
            // dissolve doubles what a frame costs, which is where a small
            // cache fills short of the pre-roll.
            const bool full = info.videoPercentage >= 99.F;
            // Held when playback starts and after a seek while playing,
            // until the pre-roll is cached; not again when the cache runs
            // out while playing. A reader slower than the playhead then
            // decodes what can still reach the screen and the player drops
            // the rest (see IVideoRead::setPlayhead()), which plays at the
            // reader's rate and says so in the dropped frames; held, it
            // played in bursts with nothing dropped.
            bool buffering = p.buffering->get();
            if (buffering || p.bufferingArm)
            {
                buffering = ahead < need && !full;
            }
            p.bufferingArm = false;
            if (p.buffering->setIfChanged(buffering))
            {
                std::unique_lock<std::mutex> lock(p.audioMutex.mutex);
                p.audioMutex.state.hold = buffering;
                if (!buffering)
                {
                    p.audioReset(currentTime);
                }
            }
            if (buffering)
            {
                p.playbackReset(currentTime);
            }
        }
        else if (p.buffering->setIfChanged(false))
        {
            std::unique_lock<std::mutex> lock(p.audioMutex.mutex);
            p.audioMutex.state.hold = false;
        }

        // Calculate the current time: of the refresh the frame will be
        // shown at, when the application knows it, and otherwise of now.
        p.clockRead.valid = false;
        if (Playback::Stop == playback)
        {
            // Not kept while stopped: a start minutes later would begin
            // the clock at a refresh long gone.
            {
                std::unique_lock<std::mutex> lock(p.noAudio.mutex);
                p.noAudio.frameTime.reset();
            }
            p.audioClock.steered = false;
        }
        else if (timelineSpeed > 0.0)
        {
            const auto realNow = std::chrono::steady_clock::now();
            auto frameTime = realNow;
            double framePeriod = 0.0;
            bool paced = false;
            if (auto context = getContext())
            {
                if (const auto& value = context->getFrameTime())
                {
                    frameTime = *value;
                    framePeriod = context->getFramePeriod();
                    paced = true;
                }
            }
            bool firstPaced = false;
            {
                std::unique_lock<std::mutex> lock(p.noAudio.mutex);
                firstPaced = paced && !p.noAudio.frameTime;
                if (paced && p.noAudio.frameTime && framePeriod > 0.0)
                {
                    // From one tick to the next the frame time moves by
                    // whole refreshes, and what is over is the estimate of
                    // them moving. The clock moves with it, so it counts
                    // the refreshes and its frame boundaries stay where
                    // they were among them: after a pause the estimate can
                    // be out by a fraction of a refresh, drifted while
                    // nothing presented, and as it was corrected the
                    // boundaries crossed refreshes (a frame shown twice
                    // and the next skipped). So playback without audio
                    // runs at the display's rate as the system gives it:
                    // on one a little slower than it says, a little slow
                    // and even, rather than on time and uneven.
                    const double step = std::chrono::duration<double>(
                        frameTime - *p.noAudio.frameTime).count();
                    const double move = step - std::round(step / framePeriod) * framePeriod;
                    p.noAudio.playbackTimer +=
                        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                            std::chrono::duration<double>(move));
                }
                p.noAudio.frameTime = paced ?
                    std::optional<std::chrono::steady_clock::time_point>(frameTime) :
                    std::nullopt;
                p.noAudio.framePeriod = paced ? framePeriod : 0.0;
            }
            if (firstPaced && !p.audioIsClock())
            {
                // The first paced tick since playback started: the clock
                // was started at whenever that was, and starts again at
                // this refresh, where the current time is shown, so the
                // frame boundaries keep clear of the refreshes (see
                // clockOffset()). Loops keep the clock running, so a start
                // between them stayed for as long as it played.
                p.playbackReset(p.currentTime->get());
            }
            OTIO_NS::RationalTime start;
            double t = 0.0;
            if (p.audioIsClock())
            {
                // The audio callback keeps the read position, so the clock
                // is read rather than composed from an anchor and a count,
                // and moved on from when the callback last ran, up to the
                // length of the block it handed over.
                int64_t position = 0;
                int64_t loops = 0;
                int64_t generation = 0;
                double outputLatency = 0.0;
                bool running = false;
                {
                    std::unique_lock<std::mutex> lock(p.audioMutex.mutex);
                    position = p.audioMutex.position;
                    loops = p.audioMutex.loops;
                    generation = p.audioMutex.generation;
                    outputLatency = p.audioMutex.outputLatency;
                    running = p.audioMutex.positionDuration > 0.0;
                    if (running)
                    {
                        // Up to the block handed over, and on to the
                        // refresh the frame is for.
                        const std::chrono::duration<double> elapsed =
                            frameTime - p.audioMutex.positionTime;
                        const std::chrono::duration<double> ahead = frameTime - realNow;
                        position += static_cast<int64_t>(
                            std::clamp(
                                elapsed.count(),
                                0.0,
                                p.audioMutex.positionDuration + std::max(ahead.count(), 0.0)) *
                            p.audioMutex.positionRate);
                    }
                }
                if (generation == p.audioClock.generation &&
                    loops == p.audioClock.loops)
                {
                    position = Playback::Reverse == playback ?
                        std::min(position, p.audioClock.position) :
                        std::max(position, p.audioClock.position);
                }
                p.audioClock.position = position;
                p.audioClock.loops = loops;
                p.audioClock.generation = generation;
                if (std::abs(outputLatency - p.audioClock.outputLatency) > 0.001)
                {
                    p.audioClock.outputLatency = outputLatency;
                    if (auto logSystem = p.logSystem.lock())
                    {
                        logSystem->print(
                            "tl::Player",
                            ftk::Format("Audio output latency: {0}ms").
                                arg(static_cast<int>(outputLatency * 1000.0)));
                    }
                }
                start = OTIO_NS::RationalTime(
                    position,
                    p.sourceAudioInfo.sampleRate).
                    rescaled_to(timelineSpeed).floor();

                // Paced, and once the sound is running (not held for the
                // cache, nor waiting for its first callback after a
                // reset): the picture by the refreshes, held to the sound.
                if (paced && framePeriod > 0.0 && running &&
                    p.speed->get() * p.speedMult->get() > 0.0 &&
                    p.sourceAudioInfo.sampleRate > 0)
                {
                    p.audioSteer(
                        position / static_cast<double>(p.sourceAudioInfo.sampleRate),
                        generation,
                        playback,
                        timelineSpeed,
                        start,
                        t);
                }
                else
                {
                    p.audioClock.steered = false;
                }
            }
            else
            {
                std::chrono::steady_clock::time_point playbackTimer;
                {
                    std::unique_lock<std::mutex> lock(p.noAudio.mutex);
                    start = p.noAudio.start;
                    playbackTimer = p.noAudio.playbackTimer;
                }
                const std::chrono::duration<double> diff = frameTime - playbackTimer;
                t = diff.count() * (p.speed->get() * p.speedMult->get()) / timelineSpeed;
            }
            if (Playback::Reverse == playback && (!p.audioIsClock() || p.audioClock.steered))
            {
                t = -t;
            }
            if (!p.playEveryFrame->get())
            {
                p.clockRead.valid = true;
                p.clockRead.frameTime = frameTime;
                p.clockRead.start = start;
                p.clockRead.t = t;
                p.clockRead.dir = Playback::Reverse == playback ? -1.0 : 1.0;
                p.clockRead.ratio = p.speed->get() * p.speedMult->get() / timelineSpeed;
                p.clockRead.timelineSpeed = timelineSpeed;
            }
            // Whole frames from the start, counted toward it when the time
            // is negative, in reverse: the frame played from is shown first
            // and for all of its time, as forward. The floor of a negative
            // time went to the frame before at once, and a start or a seek
            // in reverse never showed its frame.
            const OTIO_NS::RationalTime frames =
                OTIO_NS::RationalTime(std::abs(t), 1.0).rescaled_to(timelineSpeed).floor();
            OTIO_NS::RationalTime time = t < 0.0 ? start - frames : start + frames;
            if (p.playEveryFrame->get())
            {
                time = p.playEveryFrameTime(start, t, playback, timelineSpeed);
            }
            bool looped = false;
            const OTIO_NS::RationalTime currentTime = p.loopPlayback(time, looped);

            //const double currentTimeDiff = abs(currentTime.value() - p.currentTime->get().value());
            if (p.currentTime->setIfChanged(currentTime))
            {
                if (looped)
                {
                    p.seek->setAlways(currentTime);
                }
            }
        }

        // Sync with the thread.
        std::vector<VideoFrame> currentVideoFrame;
        std::vector<AudioFrame> currentAudioFrame;
        PlayerCacheInfo cacheInfo;
        {
            std::unique_lock<std::mutex> lock(p.mutex.mutex);
            p.mutex.state.currentTime = p.currentTime->get();
            p.mutex.state.playing =
                p.playback->get() != Playback::Stop &&
                !p.buffering->get();
            p.mutex.state.speed = p.speed->get() * p.speedMult->get();
            // The picture for the time this tick moved to, when the thread
            // has it ready; otherwise what the thread last found, unless
            // the picture already shown is nearer the time: the thread
            // runs behind the tick, and what it last found can be a frame
            // before one picked here, which went back a frame.
            const OTIO_NS::RationalTime& time = p.mutex.state.currentTime;
            const auto i = p.mutex.videoNear.find(time);
            if (i != p.mutex.videoNear.end())
            {
                currentVideoFrame = i->second;
            }
            else
            {
                currentVideoFrame = p.mutex.currentVideoFrame;
                const auto& shown = p.currentVideoFrame->get();
                if (!currentVideoFrame.empty() && !shown.empty() &&
                    std::abs(shown.front().time.to_seconds() - time.to_seconds()) <
                    std::abs(currentVideoFrame.front().time.to_seconds() - time.to_seconds()))
                {
                    currentVideoFrame = shown;
                }
            }
            currentAudioFrame = p.mutex.currentAudioFrame;
            cacheInfo = p.mutex.cacheInfo;
        }
        p.currentVideoFrame->setIfChanged(currentVideoFrame);
        p.currentAudioFrame->setIfChanged(currentAudioFrame);
        p.cacheInfo->setIfChanged(cacheInfo);

        // A timeline with no video has nothing to drop; without this its
        // "frames" are audio samples, and every tick misses tens of them.
        if (playback != Playback::Stop && timelineSpeed > 0.0 &&
            !p.timeline->getIOInfo().video.empty())
        {
            p.droppedFramesTick(
                !currentVideoFrame.empty() ?
                    std::optional<OTIO_NS::RationalTime>(currentVideoFrame[0].time) :
                    std::nullopt,
                playback,
                timelineSpeed);
        }
    }

    void Player::_thread()
    {
        FTK_P();
        p.thread.cacheTimer = std::chrono::steady_clock::now();
        p.thread.logTimer = std::chrono::steady_clock::now();
        while (p.running)
        {
            const auto t0 = std::chrono::steady_clock::now();

            // Get mutex protected values.
            Private::PlaybackState state;
            bool clearRequests = false;
            bool clearCache = false;
            CacheDir cacheDir = CacheDir::First;
            {
                std::unique_lock<std::mutex> lock(p.mutex.mutex);
                state = p.mutex.state;
                clearRequests = p.mutex.clearRequests;
                p.mutex.clearRequests = false;
                clearCache = p.mutex.clearCache;
                p.mutex.clearCache = false;
                if (clearCache)
                {
                    // Frames made with the old settings, which the tick
                    // must not pick up before this pass replaces them.
                    p.mutex.videoNear.clear();
                }
                cacheDir = p.mutex.cacheDir;
            }
            p.thread.state = state;
            p.thread.cacheDir = cacheDir;

            // Tell the timelines where the playhead is, so that they serve
            // the frames it reaches first. With every frame played the clock
            // waits for them, so none is declined.
            const bool skipping = p.isSkipping();
            const double rate = state.playing ? state.speed : 0.0;
            // A timeline that joins the comparison has not been told yet, and
            // one that returns to it holds what it was told before. What
            // changes the comparison clears the cache as well.
            if (clearCache)
            {
                p.thread.requestPriorityTime.reset();
            }
            if (!p.thread.requestPriorityTime.has_value() ||
                !p.thread.requestPriorityTime->strictly_equal(state.currentTime) ||
                p.thread.requestPriorityDir != cacheDir ||
                p.thread.requestPriorityPlaying != skipping ||
                p.thread.requestPrioritySpeed != rate)
            {
                p.thread.requestPriorityTime = state.currentTime;
                p.thread.requestPriorityDir = cacheDir;
                p.thread.requestPriorityPlaying = skipping;
                p.thread.requestPrioritySpeed = rate;
                const bool reverse = CacheDir::Reverse == cacheDir;
                p.timeline->setRequestPriority(
                    state.currentTime,
                    reverse,
                    skipping,
                    rate);
                for (const auto& compare : state.compare)
                {
                    const OTIO_NS::RationalTime compareTime = tl::getCompareTime(
                        state.currentTime,
                        p.timeRange,
                        compare->getTimeRange(),
                        state.compareTime);
                    compare->setRequestPriority(
                        compareTime,
                        reverse,
                        skipping,
                        // The same seconds pass in both, at its own rate.
                        rate * compareTime.rate() / state.currentTime.rate());
                }
            }

            // Clear the requests, or only those the window has moved off
            // when the frames themselves are still good.
            if (clearRequests)
            {
                if (clearCache)
                {
                    p.clearRequests();
                }
                else
                {
                    p.pruneRequests();
                }
            }

            // Clear the cache.
            if (clearCache)
            {
                p.clearCache();
            }

            // Update the cache.
            const bool cacheWork = p.cacheUpdate();

            // Update the current video frame.
            if (p.hasVideo())
            {
                // And the frames next to it, for the tick to pick from.
                std::map<OTIO_NS::RationalTime, std::vector<VideoFrame> > near;
                const OTIO_NS::RationalTime& current = p.thread.state.currentTime;
                const OTIO_NS::TimeRange& inOut = p.thread.state.inOutRange;
                const double rate = current.rate();
                const auto add = [&p, &near](const OTIO_NS::RationalTime& time)
                    {
                        const auto i = p.thread.videoCache.find(time);
                        if (i != p.thread.videoCache.end())
                        {
                            near[time] = i->second;
                        }
                    };
                add(current);
                for (int k = 1; k <= 4; ++k)
                {
                    add(current + OTIO_NS::RationalTime(k, rate));
                    add(current - OTIO_NS::RationalTime(k, rate));
                    add(inOut.start_time() + OTIO_NS::RationalTime(k - 1, rate));
                    add(inOut.end_time_inclusive() - OTIO_NS::RationalTime(k - 1, rate));
                }
                {
                    std::unique_lock<std::mutex> lock(p.mutex.mutex);
                    p.mutex.videoNear = std::move(near);
                }

                if (const auto i = p.thread.videoCache.find(p.thread.state.currentTime);
                    i != p.thread.videoCache.end())
                {
                    std::unique_lock<std::mutex> lock(p.mutex.mutex);
                    p.mutex.currentVideoFrame = i->second;
                }
                else if (p.thread.state.playback != Playback::Stop)
                {
                    if (!p.timeRange.contains(p.thread.state.currentTime))
                    {
                        std::unique_lock<std::mutex> lock(p.mutex.mutex);
                        p.mutex.currentVideoFrame.clear();
                    }
                    // Not with audio: the audio is the clock, so resetting
                    // it to the current time holds nothing back, and it only
                    // muted the sound and threw away what the device had
                    // buffered -- every half second while the cache could
                    // not keep up, which sounded as popping and the audio
                    // shifting. The sound plays through; the picture shows
                    // what the cache has.
                    const auto now = std::chrono::steady_clock::now();
                    // Nor when every frame is played: waiting for the
                    // frame is the tick's to do, and it does it every tick.
                    if (!p.audioIsClock() &&
                        !p.playEveryFrameThread &&
                        now > p.audioMutex.state.muteTimeout)
                    {
                        {
                            std::unique_lock<std::mutex> lock(p.audioMutex.mutex);
                            p.audioMutex.state.muteTimeout = now + p.playerOptions.muteTimeout;
                        }
                        p.playbackReset(p.currentTime->get());
                    }
                }
                else
                {
                    std::unique_lock<std::mutex> lock(p.mutex.mutex);
                    if (!p.timeRange.contains(p.thread.state.currentTime))
                    {
                        p.mutex.currentVideoFrame.clear();
                    }
                }
            }

            // Update the current audio frames.
            if (p.sourceAudioInfo.isValid())
            {
                std::vector<AudioFrame> audioFrameList;
                {
                    const int64_t seconds =
                        p.thread.state.currentTime.rescaled_to(1.0).value() -
                        p.thread.state.audioOffset;
                    const ftk::Range<int64_t> secondsRange = p.getAudioSecondsRange();
                    std::unique_lock<std::mutex> lock(p.audioMutex.mutex);
                    // Looping, the seconds either side wrap around the
                    // in/out range as the cache does: near the out point
                    // the next second is the one at the in point, which is
                    // what a reader of these frames running on through the
                    // loop point (an output device's sound) needs next.
                    const bool looping = Loop::Loop == p.audioMutex.state.loop;
                    for (int64_t s : { seconds - 1, seconds, seconds + 1 })
                    {
                        const int64_t key = looping ? tl::loop(s, secondsRange) : s;
                        const bool listed = std::find_if(
                            audioFrameList.begin(),
                            audioFrameList.end(),
                            [key](const AudioFrame& value) { return key == value.seconds; }) !=
                            audioFrameList.end();
                        if (const auto i = p.audioMutex.cache.find(key);
                            !listed && i != p.audioMutex.cache.end())
                        {
                            audioFrameList.push_back(i->second);
                        }
                    }
                }
                {
                    std::unique_lock<std::mutex> lock(p.mutex.mutex);
                    p.mutex.currentAudioFrame = audioFrameList;
                }
            }

            // Logging.
            auto t1 = std::chrono::steady_clock::now();
            const std::chrono::duration<double> diff = t1 - p.thread.logTimer;
            if (diff.count() > 10.0)
            {
                p.thread.logTimer = t1;
                if (auto context = getContext())
                {
                    p.log();
                }
                t1 = std::chrono::steady_clock::now();
            }

            // Sleep for a bit; longer with nothing to do -- stopped, nothing
            // being read, nothing new -- which is most of the time a player
            // is open. Looking every few milliseconds then woke the thread
            // two hundred times a second for nothing.
            const bool idle =
                Playback::Stop == p.thread.state.playback &&
                !cacheWork &&
                p.thread.videoRequests.empty() &&
                p.thread.audioRequests.empty();
            ftk::sleep(
                idle ? p.playerOptions.idleTimeout : p.playerOptions.sleepTimeout,
                t0,
                t1);
        }

        // Finished.
        p.clearRequests();
    }

    size_t Player::getObjectCount()
    {
        return objectCount;
    }
}
