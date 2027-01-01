// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/Timeline/PlayerPrivate.h>

#include <tlRender/Timeline/Util.h>

#include <ftk/Core/Context.h>
#include <ftk/Core/Format.h>
#include <ftk/Core/String.h>

#include <algorithm>
#include <cmath>

namespace tl
{
    OTIO_NS::RationalTime Player::Private::loopPlayback(const OTIO_NS::RationalTime& time, bool& looped)
    {
        OTIO_NS::RationalTime out = time;
        looped = false;

        const auto& range = inOutRange->get();
        switch (loop->get())
        {
        case Loop::Loop:
        {
            if (audioIsClock() && audioClock.steered)
            {
                // The picture timed by the wall clock and held to the
                // sound: it wraps as without audio, and the sound on its
                // own (see audioSteer()).
                out = tl::loop(out, range, &looped);
                {
                    std::unique_lock<std::mutex> lock(audioMutex.mutex);
                    audioLoopCount = audioMutex.loops;
                }
                if (looped)
                {
                    droppedFramesReset = true;
                    std::unique_lock<std::mutex> lock(noAudio.mutex);
                    noAudio.start = noAudio.start + (out - time);
                }
            }
            else if (audioIsClock())
            {
                // The audio callback wraps its own read position, so the
                // clock arrives already inside the range and nothing here
                // moves it; the callback's wrap count is what a loop looks
                // like from this side. Resetting the clock instead, which is
                // what this did, cut the last few milliseconds before the
                // out point and skipped the first few after the in point --
                // the clock runs ahead of the device by whatever the
                // callback has buffered, so the wrap was always noticed
                // late.
                out = tl::loop(out, range);
                std::unique_lock<std::mutex> lock(audioMutex.mutex);
                looped = audioMutex.loops != audioLoopCount;
                audioLoopCount = audioMutex.loops;
                if (looped)
                {
                    droppedFramesReset = true;
                }
            }
            else
            {
                out = tl::loop(out, range, &looped);
                if (looped)
                {
                    // The clock runs on, moved back by what the loop took
                    // off, keeping where it was within a frame. Started
                    // again at the in point, it dropped that, and a loop
                    // of a length not a whole number of refreshes broke
                    // the cadence at each wrap (25 fps on 60 Hz, paced).
                    droppedFramesReset = true;
                    {
                        std::unique_lock<std::mutex> lock(audioMutex.mutex);
                        audioReset(out);
                    }
                    std::unique_lock<std::mutex> lock(noAudio.mutex);
                    noAudio.start = noAudio.start + (out - time);
                }
            }
            break;
        }
        case Loop::Once:
        {
            const auto playbackValue = playback->get();
            if (out < range.start_time() && Playback::Reverse == playbackValue)
            {
                out = range.start_time();
                playback->setIfChanged(Playback::Stop);
                {
                    std::unique_lock<std::mutex> lock(mutex.mutex);
                    mutex.state.playback = Playback::Stop;
                    mutex.clearRequests = true;
                }
                {
                    std::unique_lock<std::mutex> lock(audioMutex.mutex);
                    audioMutex.state.playback = Playback::Stop;
                }
            }
            else if (out > range.end_time_inclusive() && Playback::Forward == playbackValue)
            {
                out = range.end_time_inclusive();
                playback->setIfChanged(Playback::Stop);
                {
                    std::unique_lock<std::mutex> lock(mutex.mutex);
                    mutex.state.playback = Playback::Stop;
                    mutex.clearRequests = true;
                }
                {
                    std::unique_lock<std::mutex> lock(audioMutex.mutex);
                    audioMutex.state.playback = Playback::Stop;
                }
            }
            break;
        }
        case Loop::PingPong:
        {
            const auto playbackValue = playback->get();
            if (out < range.start_time() && Playback::Reverse == playbackValue)
            {
                out = range.start_time();
                playback->setIfChanged(Playback::Forward);
                {
                    std::unique_lock<std::mutex> lock(mutex.mutex);
                    mutex.state.playback = Playback::Forward;
                    mutex.state.currentTime = out;
                    mutex.clearRequests = true;
                    mutex.cacheDir = CacheDir::Forward;
                }
                {
                    std::unique_lock<std::mutex> lock(audioMutex.mutex);
                    audioMutex.state.playback = Playback::Forward;
                    audioReset(out);
                }
                playbackReset(out);
            }
            else if (out > range.end_time_inclusive() && Playback::Forward == playbackValue)
            {
                out = range.end_time_inclusive();
                playback->setIfChanged(Playback::Reverse);
                {
                    std::unique_lock<std::mutex> lock(mutex.mutex);
                    mutex.state.playback = Playback::Reverse;
                    mutex.state.currentTime = out;
                    mutex.clearRequests = true;
                    mutex.cacheDir = CacheDir::Reverse;
                }
                {
                    std::unique_lock<std::mutex> lock(audioMutex.mutex);
                    audioMutex.state.playback = Playback::Reverse;
                    audioReset(out);
                }
                playbackReset(out);
            }
            break;
        }
        default: break;
        }

        return out;
    }

    bool Player::Private::isSkipping() const
    {
        return thread.state.playing && !playEveryFrameThread;
    }

    double Player::Private::getAhead(const OTIO_NS::RationalTime& time) const
    {
        const double d = time.rescaled_to(thread.state.currentTime.rate()).value() -
            thread.state.currentTime.value();
        return CacheDir::Reverse == thread.cacheDir ? -d : d;
    }

    void Player::Private::clearRequests()
    {
        thread.declined.clear();
        std::vector<std::vector<uint64_t> > ids(1 + thread.state.compare.size());
        for (const auto& i : thread.videoRequests)
        {
            for (size_t j = 0; j < i.second.size() && j < ids.size(); ++j)
            {
                ids[j].push_back(i.second[j].id);
            }
        }
        for (const auto& i : thread.audioRequests)
        {
            ids[0].push_back(i.second.id);
        }
        timeline->cancelRequests(ids[0]);
        for (size_t i = 0; i < thread.state.compare.size(); ++i)
        {
            thread.state.compare[i]->cancelRequests(ids[i + 1]);
        }
        thread.videoRequests.clear();
        thread.audioRequests.clear();
    }

    void Player::Private::pruneRequests()
    {
        // A seek, or a change of direction: the requests for frames still
        // inside the cache window are kept, in flight as they are, and
        // only those outside are cancelled. Cleared whole, a move of one
        // frame threw away sixteen frames being read for exactly where the
        // playhead was going, and the reader started again from a
        // keyframe: scrubbing back and forth over a long GOP movie was
        // mostly that.
        thread.declined.clear();
        std::vector<std::vector<uint64_t> > ids(1 + thread.state.compare.size());
        {
            const auto looped = tl::loop(
                getVideoCacheRange(getVideoCacheMax()),
                getVideoLoopRange());
            auto i = thread.videoRequests.begin();
            while (i != thread.videoRequests.end())
            {
                bool inside = false;
                for (const auto& range : looped)
                {
                    if (range.contains(i->first))
                    {
                        inside = true;
                        break;
                    }
                }
                if (!inside)
                {
                    for (size_t j = 0; j < i->second.size() && j < ids.size(); ++j)
                    {
                        ids[j].push_back(i->second[j].id);
                    }
                    i = thread.videoRequests.erase(i);
                }
                else
                {
                    ++i;
                }
            }
        }
        {
            const auto looped = tl::loop(
                getAudioCacheRange(getAudioCacheMax()),
                getAudioSecondsRange());
            auto i = thread.audioRequests.begin();
            while (i != thread.audioRequests.end())
            {
                bool inside = false;
                for (const auto& range : looped)
                {
                    if (i->first >= range.min() && i->first <= range.max())
                    {
                        inside = true;
                        break;
                    }
                }
                if (!inside)
                {
                    ids[0].push_back(i->second.id);
                    i = thread.audioRequests.erase(i);
                }
                else
                {
                    ++i;
                }
            }
        }
        timeline->cancelRequests(ids[0]);
        for (size_t i = 0; i < thread.state.compare.size(); ++i)
        {
            thread.state.compare[i]->cancelRequests(ids[i + 1]);
        }
    }

    void Player::Private::clearCache()
    {
        thread.videoCache.clear();
        {
            std::unique_lock<std::mutex> lock(mutex.mutex);
            mutex.cacheInfo = PlayerCacheInfo();
        }
        {
            std::unique_lock<std::mutex> lock(audioMutex.mutex);
            audioMutex.cache.clear();
        }
    }

    bool Player::Private::hasVideo() const
    {
        // Asked of the timeline so that it follows the media reference key;
        // see getVideoCacheMax().
        return !timeline->getIOInfo().video.empty();
    }

    size_t Player::Private::getVideoCacheMax() const
    {
        // This function returns the approximate number of video frames
        // that can fit in the cache. Note that this doesn't take into
        // account clips with different sizes or multiple tracks.
        size_t byteCount = 0;
        const IOInfo& videoInfo = timeline->getIOInfo();
        if (thread.state.videoLayer >= 0 &&
            thread.state.videoLayer < static_cast<int>(videoInfo.video.size()))
        {
            byteCount += videoInfo.video[thread.state.videoLayer].getByteCount();

            // Add byte counts from timelines that are being compared.
            for (size_t i = 0; i < thread.state.compare.size(); ++i)
            {
                const int compareLayer = i < thread.state.compareVideoLayers.size() ?
                    thread.state.compareVideoLayers[i] :
                    thread.state.videoLayer;
                const IOInfo& compareInfo = thread.state.compare[i]->getIOInfo();
                if (compareLayer >= 0 &&
                    compareLayer < static_cast<int>(compareInfo.video.size()))
                {
                    byteCount += compareInfo.video[compareLayer].getByteCount();
                }
            }
        }

        return byteCount > 0 ?
            ((thread.state.cacheOptions.videoGB * ftk::gigabyte) / byteCount) :
            0;
    }

    size_t Player::Private::getAudioCacheMax() const
    {
        // This function returns the approximate number seconds of audio
        // that can fit in the cache. Note that this doesn't take into
        // account clips with different sizes or multiple tracks.
        const size_t byteCount =
            sourceAudioInfo.sampleRate * sourceAudioInfo.getByteCount();

        return byteCount > 0 ?
            ((thread.state.cacheOptions.audioGB * ftk::gigabyte) / byteCount) :
            0;
    }

    OTIO_NS::TimeRange Player::Private::getVideoLoopRange() const
    {
        // Past the in/out range while the current time is outside it, as
        // far as the end of the timeline on that side: scrubbing before the
        // in point to set a new one should show those frames, not the in
        // point's (DJV #928). The range itself stays, for going back to it,
        // and nothing past it on the other side is read.
        const OTIO_NS::TimeRange& inOut = thread.state.inOutRange;
        const OTIO_NS::RationalTime& time = thread.state.currentTime;
        OTIO_NS::TimeRange out = inOut;
        if (time < inOut.start_time())
        {
            out = OTIO_NS::TimeRange::range_from_start_end_time_inclusive(
                timeRange.start_time(),
                inOut.end_time_inclusive());
        }
        else if (time > inOut.end_time_inclusive())
        {
            out = OTIO_NS::TimeRange::range_from_start_end_time_inclusive(
                inOut.start_time(),
                timeRange.end_time_inclusive());
        }
        return out;
    }

    OTIO_NS::TimeRange Player::Private::getVideoCacheRange(size_t max) const
    {
        OTIO_NS::TimeRange out;

        // Clamp the read behind and read ahead so that the total cache
        // range, including the current frame, fits within the maximum
        // size.
        const double rate = thread.state.currentTime.rate();
        double behindFrames = std::min(
            OTIO_NS::RationalTime(thread.state.cacheOptions.readBehind, 1.0).
                rescaled_to(rate).round().value(),
            // No more than a quarter of the cache: against a budget of
            // only a couple dozen frames, a fixed half second behind
            // would leave almost nothing ahead.
            max > 0 ? std::floor((max - 1) / 4.0) : 0.0);
        // Stopped, the window is the same both ways: a scrub goes back as
        // much as forward, and a window biased the way playback last went
        // had nothing kept for half of its moves. Playing, the read behind
        // is what the options say and the rest is ahead.
        if (Playback::Stop == thread.state.playback)
        {
            behindFrames = max > 0 ? std::floor((max - 1) / 2.0) : 0.0;
        }
        const double aheadFrames = std::max(
            static_cast<double>(max) - behindFrames - 1.0,
            0.0);
        const OTIO_NS::RationalTime readBehind(behindFrames, rate);
        const OTIO_NS::RationalTime readAhead = std::min(
            OTIO_NS::RationalTime(aheadFrames, rate),
            getVideoLoopRange().duration());

        switch (thread.cacheDir)
        {
        case CacheDir::Forward:
            out = OTIO_NS::TimeRange::range_from_start_end_time_inclusive(
                (thread.state.currentTime - readBehind).round(),
                (thread.state.currentTime + readAhead).round());
            break;
        case CacheDir::Reverse:
            out = OTIO_NS::TimeRange::range_from_start_end_time_inclusive(
                (thread.state.currentTime - readAhead).round(),
                (thread.state.currentTime + readBehind).round());
            break;
        default: break;
        }

        return out;
    }

    ftk::Range<int64_t> Player::Private::getAudioSecondsRange() const
    {
        // The audio cache is keyed by whole seconds of the source, and an
        // in/out range hardly ever lands on a second boundary: the range
        // needs the second holding the in point through the second
        // holding the last sample before the out point. Looping a key
        // means looping it in these bounds. Looped in the in/out range
        // itself, the fill asked for seconds outside the range, which the
        // eviction then threw away, and never asked for the one at the in
        // point at all -- the first part of the range had no audio.
        const double start =
            thread.state.inOutRange.start_time().rescaled_to(1.0).value();
        const double end =
            thread.state.inOutRange.end_time_exclusive().rescaled_to(1.0).value();
        const int64_t min = static_cast<int64_t>(std::floor(start));
        return ftk::Range<int64_t>(
            min,
            std::max(static_cast<int64_t>(std::ceil(end)) - 1, min));
    }

    ftk::Range<int64_t> Player::Private::getAudioCacheRange(size_t max) const
    {
        ftk::Range<int64_t> out;

        // Clamp the read behind and read ahead so that the total cache
        // range, including the current second, fits within the maximum
        // size.
        const int64_t c = thread.state.currentTime.rescaled_to(1.0).value();
        const int64_t readBehind = std::min(
            static_cast<int64_t>(
                OTIO_NS::RationalTime(thread.state.cacheOptions.readBehind, 1.0).value()),
            max > 0 ? static_cast<int64_t>(max - 1) : 0);
        const ftk::Range<int64_t> seconds = getAudioSecondsRange();
        const int64_t readAhead = std::min(
            std::max(static_cast<int64_t>(max) - readBehind - 1, static_cast<int64_t>(0)),
            seconds.max() - seconds.min());

        switch (thread.cacheDir)
        {
        case CacheDir::Forward:
            out = ftk::Range<int64_t>(c - readBehind, c + readAhead);
            break;
        case CacheDir::Reverse:
            out = ftk::Range<int64_t>(c - readAhead, c + readBehind);
            break;
        default: break;
        }

        return out;
    }

    bool Player::Private::PlaybackState::operator == (
        const PlaybackState& other) const
    {
        return
            playback == other.playback &&
            playing == other.playing &&
            speed == other.speed &&
            currentTime == other.currentTime &&
            inOutRange == other.inOutRange &&
            compare == other.compare &&
            compareTime == other.compareTime &&
            ioOptions == other.ioOptions &&
            videoLayer == other.videoLayer &&
            compareVideoLayers == other.compareVideoLayers &&
            audioOffset == other.audioOffset &&
            cacheOptions == other.cacheOptions;
    }

    bool Player::Private::PlaybackState::operator != (
        const PlaybackState& other) const
    {
        return !(*this == other);
    }

    void Player::Private::cacheEvictAndFill()
    {
        const size_t videoCacheMax = getVideoCacheMax();
        const size_t audioCacheMax = getAudioCacheMax();
        const OTIO_NS::TimeRange videoCacheRange = getVideoCacheRange(videoCacheMax);
        const OTIO_NS::TimeRange videoLoopRange = getVideoLoopRange();
        const ftk::Range<int64_t> audioCacheRange = getAudioCacheRange(audioCacheMax);

        // Remove frames from the video cache.
        {
            const auto looped = tl::loop(
                videoCacheRange,
                videoLoopRange);
            auto i = thread.videoCache.begin();
            while (i != thread.videoCache.end())
            {
                const OTIO_NS::RationalTime& t = i->first;
                bool found = false;
                for (const auto& range : looped)
                {
                    if (range.contains(t))
                    {
                        found = true;
                        break;
                    }
                }
                if (!found)
                {
                    i = thread.videoCache.erase(i);
                }
                else
                {
                    ++i;
                }
            }
        }

        // Remove frames from the audio cache.
        {
            const auto looped = tl::loop(
                audioCacheRange,
                getAudioSecondsRange());
            std::unique_lock<std::mutex> lock(audioMutex.mutex);
            auto i = audioMutex.cache.begin();
            while (i != audioMutex.cache.end())
            {
                const int64_t seconds = i->first;
                bool found = false;
                for (const auto& range : looped)
                {
                    if (seconds >= range.min() && seconds <= range.max())
                    {
                        found = true;
                        break;
                    }
                }
                if (!found)
                {
                    i = audioMutex.cache.erase(i);
                }
                else
                {
                    ++i;
                }
            }
        }

        // Forget the declined frames that can be asked for again.
        if (!isSkipping())
        {
            thread.declined.clear();
        }
        else
        {
            auto i = thread.declined.begin();
            while (i != thread.declined.end())
            {
                const double ahead = getAhead(i->first);
                if (ahead < 0.0 || ahead > i->second)
                {
                    i = thread.declined.erase(i);
                }
                else
                {
                    ++i;
                }
            }
        }

        // Fill the video cache.
        if (hasVideo())
        {
            const auto request = [this, videoLoopRange](const OTIO_NS::RationalTime& time)
            {
                const OTIO_NS::RationalTime timeLooped = tl::loop(time, videoLoopRange);
                const auto j = thread.videoCache.find(timeLooped);
                if (j == thread.videoCache.end() &&
                    thread.declined.find(timeLooped) == thread.declined.end())
                {
                    const auto k = thread.videoRequests.find(timeLooped);
                    if (k == thread.videoRequests.end())
                    {
                        auto& requests = thread.videoRequests[timeLooped];
                        IOOptions ioOptions2 = thread.state.ioOptions;
                        ioOptions2["Layer"] = ftk::Format("{0}").arg(thread.state.videoLayer);
                        const IOOptions ioOptionsA = ioOptions2;
                        requests.clear();
                        requests.push_back(timeline->getVideo(timeLooped, ioOptions2, true));

                        for (size_t k = 0; k < thread.state.compare.size(); ++k)
                        {
                            const OTIO_NS::RationalTime t2 = tl::getCompareTime(
                                timeLooped,
                                timeRange,
                                thread.state.compare[k]->getTimeRange(),
                                thread.state.compareTime);
                            ioOptions2["Layer"] = ftk::Format("{0}").
                                arg(k < thread.state.compareVideoLayers.size() ?
                                    thread.state.compareVideoLayers[k] :
                                    thread.state.videoLayer);

                            // A file compared with itself is the same
                            // timeline asked for the same frame twice. The
                            // movie readers hand out frames in the order
                            // they were asked for and start the decoder
                            // again whenever the time is not the one they
                            // expected, so the second ask restarts it for
                            // every frame -- playback fell to about one
                            // frame a second. It is the same frame: leave a
                            // request without a future and take a copy of
                            // the first one when it arrives.
                            if (thread.state.compare[k] == timeline &&
                                t2.strictly_equal(timeLooped) &&
                                ioOptions2 == ioOptionsA)
                            {
                                requests.push_back(VideoRequest());
                            }
                            else
                            {
                                requests.push_back(
                                    thread.state.compare[k]->getVideo(t2, ioOptions2, true));
                            }
                        }
                    }
                }
            };

            // The frames the playhead reaches first are asked for first, and
            // the read behind after them: asked for first, the read behind
            // put a second of frames the playhead has passed ahead of the
            // one it needs. In order, a block at a time, because the movie
            // readers decode in the order they are asked and start again
            // whenever a time is not the next.
            //
            // The read behind stops at the in point rather than wrapping to
            // the end of the range: from the start of a movie it asked for
            // the last half second of it first, a seek to the end and back.
            const OTIO_NS::RationalTime inc(1.0, thread.state.currentTime.rate());
            const auto full = [this]
            {
                return thread.videoRequests.size() >= playerOptions.videoRequestMax;
            };
            const OTIO_NS::RationalTime& current = thread.state.currentTime;
            if (CacheDir::Forward == thread.cacheDir)
            {
                for (OTIO_NS::RationalTime time = std::max(current, videoCacheRange.start_time());
                    time <= videoCacheRange.end_time_inclusive() && !full();
                    time += inc)
                {
                    request(time);
                }
                // Not while the clock runs: the reader would complete them
                // empty, the playhead having passed them (see
                // IVideoRead::setPlayhead()), and they would be asked for
                // again on the next pass. Stopping asks for them.
                if (!thread.state.playing)
                {
                    for (OTIO_NS::RationalTime time = std::max(
                            videoCacheRange.start_time(),
                            videoLoopRange.start_time());
                        time < current && !full();
                        time += inc)
                    {
                        request(time);
                    }
                }
            }
            else
            {
                for (OTIO_NS::RationalTime time = videoCacheRange.start_time();
                    time <= videoCacheRange.end_time_inclusive() && !full();
                    time += inc)
                {
                    if (time > current &&
                        (thread.state.playing || time > videoLoopRange.end_time_inclusive()))
                    {
                        break;
                    }
                    request(time);
                }
            }
        }

        // Fill the audio cache.
        if (sourceAudioInfo.isValid())
        {
            const ftk::Range<int64_t> audioSecondsRange = getAudioSecondsRange();
            for (int64_t seconds = audioCacheRange.min();
                seconds <= audioCacheRange.max() &&
                thread.audioRequests.size() < playerOptions.audioRequestMax;
                ++seconds)
            {
                const int64_t secondsLooped = tl::loop(
                    seconds + thread.state.audioOffset,
                    audioSecondsRange);
                bool found = false;
                {
                    std::unique_lock<std::mutex> lock(audioMutex.mutex);
                    const auto j = audioMutex.cache.find(secondsLooped);
                    found = j != audioMutex.cache.end();
                }
                if (!found)
                {
                    const auto j = thread.audioRequests.find(secondsLooped);
                    if (j == thread.audioRequests.end())
                    {
                        auto& request = thread.audioRequests[secondsLooped];
                        request = timeline->getAudio(secondsLooped, thread.state.ioOptions);
                    }
                }
            }
        }
    }

    bool Player::Private::cacheUpdate()
    {

        // Stopped on a filled cache this decides, two hundred times a
        // second, that there is nothing to do: evicting walks the whole
        // cache and filling walks the whole range to find that out. The key
        // holds everything those two read, so an unchanged key means an
        // unchanged answer. Completing a request or moving the playhead
        // changes a size or the state, which is what puts the work back.
        size_t audioCacheSize = 0;
        {
            std::unique_lock<std::mutex> lock(audioMutex.mutex);
            audioCacheSize = audioMutex.cache.size();
        }
        // Compared in place rather than into a key: holding the state costs
        // a copy of its options and layers, which is not worth paying on a
        // tick that turns out to have nothing to do.
        const bool changed =
            !thread.cacheKeyValid ||
            thread.cacheKey.cacheDir != thread.cacheDir ||
            thread.cacheKey.videoCacheSize != thread.videoCache.size() ||
            thread.cacheKey.audioCacheSize != audioCacheSize ||
            thread.cacheKey.videoRequestsSize != thread.videoRequests.size() ||
            thread.cacheKey.audioRequestsSize != thread.audioRequests.size() ||
            thread.cacheKey.state != thread.state;
        bool out = changed;
        if (changed)
        {
            cacheEvictAndFill();

            thread.cacheKey.state = thread.state;
            thread.cacheKey.cacheDir = thread.cacheDir;
            thread.cacheKey.videoCacheSize = thread.videoCache.size();
            {
                std::unique_lock<std::mutex> lock(audioMutex.mutex);
                thread.cacheKey.audioCacheSize = audioMutex.cache.size();
            }
            thread.cacheKey.videoRequestsSize = thread.videoRequests.size();
            thread.cacheKey.audioRequestsSize = thread.audioRequests.size();
            thread.cacheKeyValid = true;
        }

        // Check for finished video.
        auto videoRequestsIt = thread.videoRequests.begin();
        while (videoRequestsIt != thread.videoRequests.end())
        {
            bool ready = true;
            for (auto videoRequestIt = videoRequestsIt->second.begin();
                videoRequestIt != videoRequestsIt->second.end();
                ++videoRequestIt)
            {
                // A request without a future is one that was not made,
                // because it would have asked for a frame already being
                // read; it is filled in below.
                if (videoRequestIt->future.valid())
                {
                    ready &= videoRequestIt->future.wait_for(std::chrono::seconds(0)) ==
                        std::future_status::ready;
                }
            }
            if (ready)
            {
                const OTIO_NS::RationalTime time = videoRequestsIt->first;
                std::vector<VideoFrame> videoFrameList;
                for (auto videoRequestIt = videoRequestsIt->second.begin();
                    videoRequestIt != videoRequestsIt->second.end();
                    ++videoRequestIt)
                {
                    VideoFrame videoFrame;
                    if (videoRequestIt->future.valid())
                    {
                        videoFrame = videoRequestIt->future.get();
                    }
                    else if (!videoFrameList.empty())
                    {
                        videoFrame = videoFrameList.front();
                    }
                    videoFrame.time = time;
                    videoFrameList.emplace_back(videoFrame);
                }
                // A frame a reader declined, the playhead having passed it
                // while playing (see IVideoRead::setPlayhead()), is not
                // what the file holds there: dropped rather than cached, and
                // asked for again when it is wanted -- after a stop, or now
                // if the playhead has since moved back before it.
                bool declined = false;
                for (const auto& videoFrame : videoFrameList)
                {
                    for (const auto& layer : videoFrame.layers)
                    {
                        declined |= layer.declined;
                    }
                }
                if (!declined)
                {
                    thread.videoCache[time] = videoFrameList;
                }
                else if (isSkipping())
                {
                    // Ahead of the playhead, it was declined as too near:
                    // asking again would only have it declined again.
                    const double ahead = getAhead(time);
                    if (ahead >= 0.0)
                    {
                        thread.declined[time] = ahead;
                    }
                }
                videoRequestsIt = thread.videoRequests.erase(videoRequestsIt);
                out = true;
            }
            else
            {
                ++videoRequestsIt;
            }
        }

        // Check for finished audio.
        auto audioRequestsIt = thread.audioRequests.begin();
        while (audioRequestsIt != thread.audioRequests.end())
        {
            const int64_t s = audioRequestsIt->first;
            if (audioRequestsIt->second.future.valid() &&
                audioRequestsIt->second.future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
            {
                auto audioFrame = audioRequestsIt->second.future.get();
                audioFrame.seconds = s;
                {
                    std::unique_lock<std::mutex> lock(audioMutex.mutex);
                    audioMutex.cache[audioRequestsIt->first] = audioFrame;
                }
                audioRequestsIt = thread.audioRequests.erase(audioRequestsIt);
                out = true;
            }
            else
            {
                ++audioRequestsIt;
            }
        }

        // Update cache information.
        const auto now = std::chrono::steady_clock::now();
        const std::chrono::duration<float> diff = now - thread.cacheTimer;
        if (diff.count() > .5F)
        {
            thread.cacheTimer = now;

            const size_t videoCacheMax = getVideoCacheMax();
            const size_t audioCacheMax = getAudioCacheMax();

            std::vector<OTIO_NS::RationalTime> videoCacheFrames;
            for (const auto& i : thread.videoCache)
            {
                videoCacheFrames.push_back(i.first);
            }
            const float videoCachePercentage = videoCacheMax > 0 ?
                (videoCacheFrames.size() / static_cast<float>(videoCacheMax) * 100.F) :
                0.F;

            std::vector<int64_t> audioCacheKeys;
            {
                std::unique_lock<std::mutex> lock(audioMutex.mutex);
                for (const auto& i : audioMutex.cache)
                {
                    audioCacheKeys.push_back(i.first);
                }
            }
            std::vector<OTIO_NS::RationalTime> audioCacheFrames;
            for (const auto& key : audioCacheKeys)
            {
                audioCacheFrames.push_back(OTIO_NS::RationalTime(key, 1.0));
            }
            const float audioCachePercentage = audioCacheMax > 0 ?
                (audioCacheKeys.size() / static_cast<float>(audioCacheMax) * 100.F) :
                0.F;

            auto videoCacheRanges = toRanges(videoCacheFrames);
            auto audioCacheRanges = toRanges(audioCacheFrames);
            for (auto& i : audioCacheRanges)
            {
                i = OTIO_NS::TimeRange(
                    i.start_time().rescaled_to(timeRange.duration().rate()).floor(),
                    i.duration().rescaled_to(timeRange.duration().rate()).ceil());
            }
            {
                std::unique_lock<std::mutex> lock(mutex.mutex);
                mutex.cacheInfo.videoPercentage = videoCachePercentage;
                mutex.cacheInfo.audioPercentage = audioCachePercentage;
                mutex.cacheInfo.video = videoCacheRanges;
                mutex.cacheInfo.audio = audioCacheRanges;
            }
        }

        return out;
    }

    namespace
    {
        //! How far before the frame time, as a fraction of a refresh, to
        //! start the clock, so that the frame boundaries fall as far from
        //! the refreshes as they can: started at the frame time itself,
        //! at 60 fps on a 60 Hz display every boundary fell on a refresh,
        //! where the refresh estimate moving by a fraction of a
        //! millisecond chose one frame or the other (the A4000: a hundred
        //! hitches a minute). Half a refresh at 60 and 30 fps on 60 Hz, a
        //! quarter at 24.
        double clockOffset(double period, double frameDuration)
        {
            if (period <= 0.0 || frameDuration <= 0.0)
            {
                return 0.0;
            }
            // Frames a refresh; a boundary is where the frame count from
            // the start is whole.
            const double x = period / frameDuration;
            double out = 0.5;
            double best = -1.0;
            for (int i = 0; i < 64; ++i)
            {
                const double offset = (i + 0.5) / 64.0;
                double margin = 1.0;
                for (int j = 0; j < 120; ++j)
                {
                    const double v = (offset + j) * x;
                    const double f = v - std::floor(v);
                    margin = std::min(margin, std::min(f, 1.0 - f));
                }
                if (margin > best)
                {
                    best = margin;
                    out = offset;
                }
            }
            return out;
        }
    }

    void Player::Private::playbackReset(const OTIO_NS::RationalTime& time, bool next)
    {
        std::unique_lock<std::mutex> lock(noAudio.mutex);
        if (noAudio.frameTime)
        {
            const double rate = speed->get() * speedMult->get();
            const double offset = clockOffset(
                noAudio.framePeriod,
                rate > 0.0 ? 1.0 / rate : 0.0);
            noAudio.playbackTimer = *noAudio.frameTime -
                std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                    std::chrono::duration<double>(
                        ((next ? -1.0 : 0.0) + offset) * noAudio.framePeriod));
        }
        else
        {
            noAudio.playbackTimer = std::chrono::steady_clock::now();
        }
        noAudio.start = time;
    }

    void Player::Private::audioSteer(
        double audioSeconds,
        int64_t generation,
        Playback playback,
        double timelineSpeed,
        OTIO_NS::RationalTime& start,
        double& t)
    {
        // Seconds of the timeline a second of the clock, and a refresh.
        const double rate = speed->get() * speedMult->get();
        const double ratio = rate / timelineSpeed;
        const double dir = Playback::Reverse == playback ? -1.0 : 1.0;
        std::unique_lock<std::mutex> lock(noAudio.mutex);
        const double framePeriod = noAudio.framePeriod;
        const double refresh = framePeriod * ratio;
        const auto frameTime = *noAudio.frameTime;
        const auto seconds = [](double value)
        {
            return std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                std::chrono::duration<double>(value));
        };
        const auto picture = [&]
        {
            return noAudio.start.to_seconds() + dir *
                std::chrono::duration<double>(frameTime - noAudio.playbackTimer).count() * ratio;
        };

        // The sound wraps at the loop point on its own, and the picture
        // when its frame does: either can be a loop on from the other.
        const OTIO_NS::TimeRange& range = inOutRange->get();
        const double loopLength = Loop::Loop == loop->get() ?
            range.duration().to_seconds() :
            0.0;
        const auto wrap = [loopLength](double value)
        {
            return loopLength > 0.0 ?
                value - std::round(value / loopLength) * loopLength :
                value;
        };

        const double frame = 1.0 / timelineSpeed;
        std::string message;
        double error = 0.0;
        if (!audioClock.steered ||
            generation != audioClock.steerGeneration ||
            std::abs(error = wrap(picture() - audioSeconds)) > 4.0 * std::max(frame, refresh))
        {
            // Lined up with the sound: started at this refresh as
            // playbackReset() does, so the frame boundaries keep clear of
            // the refreshes, from the sound's frame, then moved by whole
            // refreshes to within half of one of the sound. A start, a
            // seek, or the sound jumping (a device that stalled).
            const OTIO_NS::RationalTime audioFrame =
                OTIO_NS::RationalTime(audioSeconds, 1.0).rescaled_to(timelineSpeed).floor();
            noAudio.start = audioFrame;
            noAudio.playbackTimer = frameTime -
                seconds(clockOffset(framePeriod, 1.0 / rate) * framePeriod);
            error = wrap(picture() - audioSeconds);
            const double k = std::round(error / refresh);
            noAudio.playbackTimer += seconds(dir * k * framePeriod);
            error -= k * refresh;
            // From the frame before when that put the frame time before
            // the start: the count from the start is whole frames, not
            // below it.
            const double since = std::chrono::duration<double>(
                frameTime - noAudio.playbackTimer).count() * ratio;
            if (since < 0.0)
            {
                const double n = std::floor(since / frame);
                noAudio.start = noAudio.start + OTIO_NS::RationalTime(dir * n, timelineSpeed);
                noAudio.playbackTimer += seconds(n * frame / ratio);
            }
            audioClock.steerError = error;
            message = ftk::Format("Audio clock: picture lined up with the sound, {0}ms").
                arg(error * 1000.0, 2);
        }
        else
        {
            // Smoothed over a third of a second or so: the sound's
            // position between callbacks is an estimate, and its jitter
            // is not the clocks drifting apart.
            audioClock.steerError += (error - audioClock.steerError) * 0.05;
            // A refresh moves it no further than a quarter of one past
            // the other side, so it does not come straight back.
            const double threshold = std::max(frame / 2.0, refresh * 0.75);
            if (std::abs(audioClock.steerError) > threshold)
            {
                const double k = audioClock.steerError > 0.0 ? 1.0 : -1.0;
                noAudio.playbackTimer += seconds(dir * k * framePeriod);
                audioClock.steerError -= k * refresh;
                message = ftk::Format("Audio clock: picture moved a refresh {0}, {1}ms from the sound").
                    arg(std::string(k > 0.0 ? "back" : "on")).
                    arg((audioClock.steerError + k * refresh) * 1000.0, 2);
            }
        }
        audioClock.steered = true;
        audioClock.steerGeneration = generation;
        // In reverse the frame the sound is in, the one below the time,
        // where counted back from the start it is the start's until a
        // whole frame has gone (see Player::_tick()): from the frame
        // before, the picture was a frame from the sound.
        start = noAudio.start;
        if (Playback::Reverse == playback)
        {
            start = start - OTIO_NS::RationalTime(1.0, timelineSpeed);
        }
        t = std::chrono::duration<double>(frameTime - noAudio.playbackTimer).count() * ratio;
        lock.unlock();

        if (!message.empty())
        {
            if (auto logSystem = this->logSystem.lock())
            {
                logSystem->print("tl::Player", message);
            }
        }
    }

    OTIO_NS::RationalTime Player::Private::playEveryFrameTime(
        const OTIO_NS::RationalTime& start,
        double t,
        Playback playback,
        double timelineSpeed)
    {
        const OTIO_NS::RationalTime clock =
            start +
            OTIO_NS::RationalTime(t, 1.0).rescaled_to(timelineSpeed).floor();
        if (!hasVideo())
        {
            return clock;
        }

        // Not past the current time until its frame is shown. The clock
        // keeps running meanwhile: a frame that arrives in a tick or two,
        // which is most of them for media that plays in real time, is
        // followed on time by the next.
        const OTIO_NS::RationalTime current = currentTime->get();
        const auto& frames = currentVideoFrame->get();
        const bool shown =
            !frames.empty() &&
            frames[0].time.rescaled_to(timelineSpeed).floor() ==
            current.rescaled_to(timelineSpeed).floor();
        if (!shown)
        {
            return current;
        }

        // No further than the next frame. A clock further on than that
        // waited for the frame: it starts again from the next one, keeping
        // only where it was within a frame, so the frames after it get
        // their full time rather than following at once, and playback
        // that is merely uneven from tick to tick keeps its pace.
        const bool reverse = Playback::Reverse == playback;
        const OTIO_NS::RationalTime next =
            current + OTIO_NS::RationalTime(reverse ? -1.0 : 1.0, timelineSpeed);
        const bool behind = reverse ? clock < next : clock > next;
        if (!behind)
        {
            return clock;
        }
        const double frame = 1.0 / timelineSpeed;
        const double excess = std::max(
            (reverse ? -1.0 : 1.0) *
            (start.to_seconds() + t - next.to_seconds()),
            0.0);
        const double keep = std::fmod(excess, frame);
        const double rate = speed->get() * speedMult->get();
        const double wall = rate > 0.0 ? keep * timelineSpeed / rate : 0.0;
        {
            std::unique_lock<std::mutex> lock(noAudio.mutex);
            noAudio.start = next;
            noAudio.playbackTimer =
                std::chrono::steady_clock::now() -
                std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                    std::chrono::duration<double>(wall));
        }
        return next;
    }

    void Player::Private::resetPlaybackTime(const OTIO_NS::RationalTime& time)
    {
        // Only a seek calls this, so it is the choke point for
        // genuine position discontinuities -- the jumps the dropped-frame
        // detector must absorb rather than count. The stall re-sync resets the
        // clock through playbackReset() directly and deliberately does NOT land
        // here, so a sustained stall keeps counting the frames it skips.
        droppedFramesReset = true;

        // Reset both playback clocks. The audio-sample clock (audioMutex) is
        // read by _tick only when an audio device is open; the wall clock
        // (noAudio) only when it is not. Resetting the inactive one is a
        // harmless dead write, which lets the timing paths avoid branching on
        // hasAudio() at every call site.
        {
            std::unique_lock<std::mutex> lock(audioMutex.mutex);
            audioReset(time);
        }
        // Paced, at the next refresh: the last tick's is still showing the
        // frame before the seek, and anchored there, the seek's frame was
        // cut a refresh short (never shown at 60 fps on 60 Hz).
        playbackReset(time, true);
    }

    void Player::Private::droppedFramesTick(
        const std::optional<OTIO_NS::RationalTime>& presentedTime,
        Playback playback,
        double timelineSpeed)
    {
        const OTIO_NS::RationalTime clockTime = currentTime->get();

        // (Re)establish the baseline after a discontinuity (seek, loop wrap,
        // play start) or on the first tick. The running total carries across so
        // loops keep accumulating; the clock anchor and shown-count restart so
        // the discontinuity jump itself is not counted.
        if (droppedFramesReset.exchange(false) || !droppedClockBaseline.has_value())
        {
            droppedClockBaseline = clockTime;
            droppedPresentedLast = presentedTime;
            droppedShownCount = 0;
            droppedPeak = 0;
            droppedBase = droppedFrames->get();
            return;
        }

        // Count each distinct frame actually shown since the baseline.
        if (presentedTime.has_value() && presentedTime != droppedPresentedLast)
        {
            droppedPresentedLast = presentedTime;
            ++droppedShownCount;
        }

        // Not while accelerating: the speed multiplier skips source frames
        // by design, which is not the same as the engine failing to keep up.
        // Any playback speed counts, though, faster than the timeline's
        // included: playing at 60 asks for every frame at 60, and a frame it
        // misses is a dropped frame. The count starts again when the
        // acceleration ends, or what it skipped would be counted then.
        if (speedMult->get() > 1.001)
        {
            droppedFramesReset = true;
        }
        else
        {
            const double dir = (Playback::Reverse == playback) ? -1.0 : 1.0;
            const int64_t clockAdvance = static_cast<int64_t>(std::llround(
                (clockTime - droppedClockBaseline.value()).rescaled_to(timelineSpeed).value() * dir));

            // Frames the clock passed but never showed. The -2 absorbs the
            // in-flight current frame plus the normal sub-frame presentation
            // lag, so steady playback reads zero. droppedPeak only grows, so the
            // count never ticks backwards when presentation briefly catches up.
            const int64_t deficit = clockAdvance - droppedShownCount - 2;
            if (deficit > droppedPeak)
            {
                droppedPeak = deficit;
                droppedFrames->setIfChanged(droppedBase + static_cast<size_t>(droppedPeak));
            }
        }
    }

    void Player::Private::log()
    {
        if (auto logSystem = this->logSystem.lock())
        {
            const std::string id = ftk::Format("tl::Player {0}").arg(logId);

            // Get values.
            OTIO_NS::RationalTime currentTime;
            OTIO_NS::TimeRange inOutRange;
            IOOptions ioOptions;
            PlayerCacheInfo cacheInfo;
            {
                std::unique_lock<std::mutex> lock(mutex.mutex);
                currentTime = mutex.state.currentTime;
                inOutRange = mutex.state.inOutRange;
                ioOptions = mutex.state.ioOptions;
                cacheInfo = mutex.cacheInfo;
            }
            const size_t videoCacheMax = getVideoCacheMax();
            const size_t videoCacheSize = thread.videoCache.size();
            size_t audioCacheMax = getAudioCacheMax();
            size_t audioCacheSize = 0;
            {
                std::unique_lock<std::mutex> lock(audioMutex.mutex);
                audioCacheSize = audioMutex.cache.size();
            }

            // Create an array of characters to draw the timeline.
            const size_t lineLength = 80;
            std::string currentTimeDisplay(lineLength, '.');
            double n = (currentTime - timeRange.start_time()).value() / timeRange.duration().value();
            size_t index = ftk::clamp(n, 0.0, 1.0) * (lineLength - 1);
            if (index < currentTimeDisplay.size())
            {
                currentTimeDisplay[index] = 'T';
            }

            // Create an array of characters to draw the cached video frames.
            std::string cachedVideoFramesDisplay(lineLength, '.');
            for (const auto& i : cacheInfo.video)
            {
                n = (i.start_time() - timeRange.start_time()).value() / timeRange.duration().value();
                const size_t t0 = ftk::clamp(n, 0.0, 1.0) * (lineLength - 1);
                n = (i.end_time_inclusive() - timeRange.start_time()).value() / timeRange.duration().value();
                const size_t t1 = ftk::clamp(n, 0.0, 1.0) * (lineLength - 1);
                for (size_t j = t0; j <= t1; ++j)
                {
                    if (j < cachedVideoFramesDisplay.size())
                    {
                        cachedVideoFramesDisplay[j] = 'V';
                    }
                }
            }

            // Create an array of characters to draw the cached audio frames.
            std::string cachedAudioFramesDisplay(lineLength, '.');
            for (const auto& i : cacheInfo.audio)
            {
                double n = (i.start_time() - timeRange.start_time()).value() / timeRange.duration().value();
                const size_t t0 = ftk::clamp(n, 0.0, 1.0) * (lineLength - 1);
                n = (i.end_time_inclusive() - timeRange.start_time()).value() / timeRange.duration().value();
                const size_t t1 = ftk::clamp(n, 0.0, 1.0) * (lineLength - 1);
                for (size_t j = t0; j <= t1; ++j)
                {
                    if (j < cachedAudioFramesDisplay.size())
                    {
                        cachedAudioFramesDisplay[j] = 'A';
                    }
                }
            }

            std::vector<std::string> ioOptionStrings;
            for (const auto& i : ioOptions)
            {
                ioOptionStrings.push_back(ftk::Format("{0}:{1}").arg(i.first).arg(i.second));
            }

            logSystem->print(id, ftk::Format(
                "\n"
                "    * Path: {0}\n"
                "    * Current time: {1}\n"
                "    * In/out range: {2}\n"
                "    * I/O options: {3}\n"
                "    * Video cache: {4}% {5}GB\n"
                "    * Audio cache: {6}% {7}GB\n"
                "    * Read behind: {8} seconds\n"
                "    * Video requests: {9}\n"
                "    * Audio requests: {10}\n"
                "    {11}\n"
                "    {12}\n"
                "    {13}\n"
                "    (T=current time, V=cached video, A=cached audio)").
                arg(timeline->getPath().get()).
                arg(currentTime).
                arg(inOutRange).
                arg(ftk::join(ioOptionStrings, ", ")).
                arg(videoCacheMax > 0 ? (videoCacheSize / static_cast<double>(videoCacheMax) * 100.0) : 0.0).
                arg(cacheOptions->get().videoGB).
                arg(audioCacheMax > 0 ? (audioCacheSize / static_cast<double>(audioCacheMax) * 100.0) : 0.0).
                arg(cacheOptions->get().audioGB).
                arg(cacheOptions->get().readBehind).
                arg(thread.videoRequests.size()).
                arg(thread.audioRequests.size()).
                arg(currentTimeDisplay).
                arg(cachedVideoFramesDisplay).
                arg(cachedAudioFramesDisplay));
        }
    }
}
