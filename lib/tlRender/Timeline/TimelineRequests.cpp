// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/Timeline/TimelinePrivate.h>

#include <filesystem>
#include <iterator>

#include <tlRender/Timeline/Util.h>
#include <tlRender/Timeline/ZipPrivate.h>

#include <tlRender/IO/SeqIO.h>
#include <tlRender/IO/System.h>

#include <tlRender/Core/URL.h>

#include <ftk/Core/Assert.h>
#include <ftk/Core/Context.h>
#include <ftk/Core/Format.h>
#include <ftk/Core/LogSystem.h>
#include <ftk/Core/OS.h>
#include <ftk/Core/Path.h>
#include <ftk/Core/Time.h>

#include <opentimelineio/externalReference.h>
#include <opentimelineio/gap.h>
#include <opentimelineio/imageSequenceReference.h>
#include <opentimelineio/transition.h>

#include <algorithm>
#include <cmath>
#include <set>

namespace tl
{
    namespace
    {
        // The order a request is served in, given where the playhead is:
        // lowest first. At and ahead of it in the direction of playback,
        // nearest first; then those behind it, in order of time, so that a
        // movie reader, which starts its decoder again whenever a time is
        // not the next, reads them in one run; then those with no time.
        double getRequestKey(
            const OTIO_NS::RationalTime* priorityTime,
            bool reverse,
            const std::optional<OTIO_NS::RationalTime>& time)
        {
            constexpr double behind = 1.0e12;
            if (!priorityTime || !time.has_value())
            {
                return 2.0 * behind;
            }
            const double d =
                time->rescaled_to(priorityTime->rate()).value() -
                priorityTime->value();
            const double ahead = reverse ? -d : d;
            return ahead >= 0.0 ? ahead : (behind + d);
        }

        // How many frames a time is ahead of the playhead, in the direction
        // of playback; negative behind it.
        double getAhead(
            const OTIO_NS::RationalTime& playhead,
            bool reverse,
            const OTIO_NS::RationalTime& time)
        {
            const double d =
                time.rescaled_to(playhead.rate()).value() - playhead.value();
            return reverse ? -d : d;
        }

        // While playing, a frame nearer than this is gone by the time it
        // is decoded.
        double getSkip(bool playing, double lead)
        {
            return playing ? std::max(std::ceil(lead - .5), 0.0) : 0.0;
        }

        const std::chrono::milliseconds timeout(5);

        // How often an otherwise idle timeline wakes to log itself, and so
        // how long it will wait for a request before looking again.
        const std::chrono::seconds logInterval(10);

        // How long a timeline without a thread waits for one of its own
        // requests before giving up on it.
        const std::chrono::seconds syncRequestTimeout(60);

        template<typename T>
        void eraseRequest(std::list<std::shared_ptr<T> >& list, const T* request)
        {
            for (auto i = list.begin(); i != list.end(); ++i)
            {
                if (i->get() == request)
                {
                    list.erase(i);
                    return;
                }
            }
        }
    }

    ReadPick pickRead(
        const std::vector<ReadCandidate>& candidates,
        const OTIO_NS::RationalTime* playhead,
        bool reverse,
        bool playing,
        double lead)
    {
        ReadPick out;
        if (candidates.empty())
        {
            return out;
        }
        if (!playhead)
        {
            out.next = 0;
            return out;
        }

        const double skip = getSkip(playing, lead);
        std::optional<size_t> inTime;
        double inTimeAhead = 0.0;
        std::vector<size_t> tooNear;
        std::optional<size_t> furthest;
        double furthestAhead = 0.0;
        std::optional<size_t> other;
        double otherKey = 0.0;
        std::optional<size_t> asked;
        for (size_t i = 0; i < candidates.size(); ++i)
        {
            const ReadCandidate& candidate = candidates[i];
            if (playing && !candidate.skippable)
            {
                // Someone waits for it, and it is not given up on: it is
                // not left behind the frames of the playback either.
                if (!asked)
                {
                    asked = i;
                }
                continue;
            }
            if (candidate.time.has_value())
            {
                const double ahead = getAhead(*playhead, reverse, *candidate.time);
                if (ahead >= 0.0)
                {
                    if (ahead < skip)
                    {
                        tooNear.push_back(i);
                        if (!furthest || ahead > furthestAhead)
                        {
                            furthest = i;
                            furthestAhead = ahead;
                        }
                    }
                    else if (!inTime || ahead < inTimeAhead)
                    {
                        inTime = i;
                        inTimeAhead = ahead;
                    }
                    continue;
                }
                if (playing && candidate.wasAhead)
                {
                    // The playhead has passed it. A frame behind it when it
                    // was asked for is not: it is one a loop comes to.
                    out.declined.push_back(i);
                    continue;
                }
            }
            const double key = getRequestKey(playhead, reverse, candidate.time);
            if (!other || key < otherKey)
            {
                other = i;
                otherKey = key;
            }
        }
        // With nothing that can make it, the furthest ahead comes nearest
        // to it, and is decoded. It still arrives late when more frames go
        // by during a decode than are asked for ahead.
        out.next = asked ? asked : (inTime ? inTime : (furthest ? furthest : other));
        // The rest that cannot make it make room for frames that can: only
        // so many are asked for at a time, and the decode can take longer
        // than the playhead takes to pass all of them.
        for (const size_t i : tooNear)
        {
            if (i != out.next)
            {
                out.declined.push_back(i);
            }
        }
        return out;
    }

    std::shared_ptr<std::vector<ftk::MemFile> > Timeline::Private::getMem(
        const OTIO_NS::MediaReference* otioRef)
    {
        std::unique_lock<std::mutex> lock(memFilesMutex);
        if (const auto i = memFiles.find(otioRef); i != memFiles.end())
        {
            return i->second;
        }
        if (bundleMediaReferences.find(otioRef) ==
            bundleMediaReferences.end())
        {
            // Not in a bundle: read from its path.
            return std::make_shared<std::vector<ftk::MemFile> >();
        }

        // First use of this reference: work out where each of its files lives
        // inside the bundle.
        //
        // A sequence member is placed at its offset from the first frame
        // rather than packed against the previous one, so that the result is
        // indexed by frame number. Packing them would misplace every frame
        // after a gap, and every frame at all when the step is greater than
        // one.
        auto out = std::make_shared<std::vector<ftk::MemFile> >();
        std::vector<std::pair<size_t, std::string> > mediaFileNames;
        if (auto externalReference = dynamic_cast<const OTIO_NS::ExternalReference*>(otioRef))
        {
            mediaFileNames.push_back(std::make_pair(
                size_t(0),
                ftk::Path(decodeURL(externalReference->target_url())).get()));
        }
        else if (auto imageSeqReference =
            dynamic_cast<const OTIO_NS::ImageSequenceReference*>(otioRef))
        {
            const int count = imageSeqReference->number_of_images_in_sequence();
            const size_t step = std::max(imageSeqReference->frame_step(), 1);
            mediaFileNames.reserve(count);
            for (int number = 0; number < count; ++number)
            {
                mediaFileNames.push_back(std::make_pair(
                    number * step,
                    ftk::Path(decodeURL(
                        imageSeqReference->target_url_for_image_number(number))).get()));
            }
        }
        if (!mediaFileNames.empty())
        {
            out->resize(mediaFileNames.back().first + 1);
        }
        size_t found = 0;
        std::string missing;
        size_t missingCount = 0;
        // A bundle that is not mapped (on a share, or a big one on iOS)
        // gives each member as a window on the bundle file: its path,
        // offset and size, and no memory. The FFmpeg reader opens a movie
        // through the file; an image is read into memory by the sequence
        // decoder when that frame is decoded (SeqDecode). Reading them
        // all here, as this once did, read a bundle of 19,517 JPEG frames
        // whole -- 5 GB -- before the first thumbnail, and iOS killed the
        // application for it.
        //
        // On the web the bundle is a URL and there is no file at all: each
        // member is a window on the URL.
        const bool mapped = fileIO && fileIO->getMemStart() != nullptr;
        for (const auto& mediaFileName : mediaFileNames)
        {
            const auto entry = zipReader->find(mediaFileName.second);
            if (!entry.has_value())
            {
                // A sequence member the bundle does not hold is a missing
                // frame, which the sequence decoder deals with. Leave its slot
                // empty and carry on.
                ++missingCount;
                if (missing.empty())
                {
                    missing = mediaFileName.second;
                }
                continue;
            }
            ftk::MemFile memFile;
            if (mapped)
            {
                memFile = ftk::MemFile(
                    fileIO,
                    fileIO->getMemStart() + entry->offset,
                    entry->size);
                // A read-only mapping of the bundle, which the decoders may
                // let go of once a frame is read.
                memFile.mapped = true;
            }
            else
            {
                memFile.size = entry->size;
            }
            // The disk address too: the bytes are STORED, so a reader
            // that cannot take memory -- the FFmpeg command line, or the
            // library reading a window -- can reach the same range
            // through the bundle file.
            memFile.path = fileIO ?
                ftk::fromFileSystem(fileIO->getPath()) :
                path.get();
            memFile.offset = entry->offset;
            (*out)[mediaFileName.first] = memFile;
            ++found;
        }
        if (0 == found)
        {
            // The bundle holds none of this media. Mark the reference
            // unavailable rather than returning nothing: an empty result reads
            // as "not in a bundle", and the caller would go on to read the
            // media from its path, which is a different file than the bundle
            // describes.
            if (auto log = logSystem.lock())
            {
                log->print(
                    "tl::Timeline",
                    ftk::Format(
                        "Cannot find zip entry: \"{0}\"; this media "
                        "reference cannot be used").arg(missing),
                    ftk::LogType::Error);
            }
            unavailableMediaReferences.insert(otioRef);
            out->clear();
        }
        else if (missingCount > 0)
        {
            if (auto log = logSystem.lock())
            {
                log->print(
                    "tl::Timeline",
                    ftk::Format(
                        "Bundle is missing {0} of {1} sequence frames, "
                        "starting with \"{2}\"").
                        arg(missingCount).
                        arg(mediaFileNames.size()).
                        arg(missing),
                    ftk::LogType::Warning);
            }
        }
        memFiles[otioRef] = out;
        return out;
    }

    OTIO_NS::MediaReference* Timeline::Private::mediaReference(
        const OTIO_NS::Clip* otioClip) const
    {
        return resolveMediaReference(
            otioClip,
            thread.mediaReferenceKey,
            thread.clipMediaReferenceKeys);
    }

    std::optional<OTIO_NS::TimeRange>
        Timeline::Private::getTrimmedRangeInParent(
            const OTIO_NS::Composable* otioComposable) const
    {
        if (const auto i = trimmedRangeInParent.find(otioComposable);
            i != trimmedRangeInParent.end())
        {
            return i->second;
        }
        if (auto otioItem = dynamic_cast<const OTIO_NS::Item*>(otioComposable))
        {
            return otioItem->trimmed_range_in_parent();
        }
        return std::nullopt;
    }

    std::vector<OTIO_NS::Composable*> Timeline::Private::getTrackChildrenAt(
        const OTIO_NS::Track* otioTrack,
        const OTIO_NS::RationalTime& time) const
    {
        std::vector<OTIO_NS::Composable*> out;
        const auto i = trackItems.find(otioTrack);
        if (i == trackItems.end())
        {
            for (const auto& otioChild : otioTrack->children())
            {
                out.push_back(otioChild.value);
            }
            return out;
        }
        const auto& items = i->second;
        auto j = std::upper_bound(
            items.begin(),
            items.end(),
            time,
            [](const OTIO_NS::RationalTime& value, const TrackItem& item)
            {
                return value < item.range.start_time();
            });
        if (j != items.begin())
        {
            --j;
            if (j->range.contains(time))
            {
                out.push_back(j->item);
            }
        }
        return out;
    }

    VideoRequest Timeline::getVideo(
        const OTIO_NS::RationalTime& time,
        const IOOptions& options,
        bool skippable)
    {
        FTK_P();
        (p.requestId)++;
        auto request = std::make_shared<Private::PendingVideoRequest>();
        request->id = p.requestId;
        request->time = time;
        request->options = options;
        request->skippable = skippable;
        VideoRequest out;
        out.id = p.requestId;
        out.future = request->promise.get_future();
        bool valid = false;
        {
            std::unique_lock<std::mutex> lock(p.mutex.mutex);
            if (!p.mutex.stopped)
            {
                valid = true;
                p.mutex.videoRequests.push_back(request);
            }
        }
        if (valid)
        {
            p.thread.cv.notify_one();
        }
        else
        {
            request->promise.set_value(VideoFrame());
        }
        if (!p.options.threaded)
        {
            // Nothing else is going to run this request. Bounded because a
            // caller blocking on the future would have no way to find out
            // that it is never going to resolve; reaching the bound is a bug
            // here rather than a slow read.
            std::unique_lock<std::mutex> driver(p.driverMutex);
            const auto start = std::chrono::steady_clock::now();
            while (out.future.valid() &&
                out.future.wait_for(std::chrono::seconds(0)) !=
                    std::future_status::ready)
            {
                if (std::chrono::steady_clock::now() - start > syncRequestTimeout)
                {
                    p.abandon(request);
                    break;
                }
                _tick();
            }
        }
        return out;
    }

    AudioRequest Timeline::getAudio(
        double seconds,
        const IOOptions& options)
    {
        FTK_P();
        (p.requestId)++;
        auto request = std::make_shared<Private::PendingAudioRequest>();
        request->id = p.requestId;
        request->seconds = seconds;
        request->options = options;
        AudioRequest out;
        out.id = p.requestId;
        out.future = request->promise.get_future();
        bool valid = false;
        {
            std::unique_lock<std::mutex> lock(p.mutex.mutex);
            if (!p.mutex.stopped)
            {
                valid = true;
                p.mutex.audioRequests.push_back(request);
            }
        }
        if (valid)
        {
            p.thread.cv.notify_one();
        }
        else
        {
            request->promise.set_value(AudioFrame());
        }
        if (!p.options.threaded)
        {
            // Nothing else is going to run this request. Bounded because a
            // caller blocking on the future would have no way to find out
            // that it is never going to resolve; reaching the bound is a bug
            // here rather than a slow read.
            std::unique_lock<std::mutex> driver(p.driverMutex);
            const auto start = std::chrono::steady_clock::now();
            while (out.future.valid() &&
                out.future.wait_for(std::chrono::seconds(0)) !=
                    std::future_status::ready)
            {
                if (std::chrono::steady_clock::now() - start > syncRequestTimeout)
                {
                    p.abandon(request);
                    break;
                }
                _tick();
            }
        }
        return out;
    }

    void Timeline::setRequestPriority(
        const OTIO_NS::RationalTime& time,
        bool reverse,
        bool playing,
        double rate)
    {
        FTK_P();
        const Private::RequestPriority priority{ time, reverse, playing, rate };
        {
            std::unique_lock<std::mutex> lock(p.mutex.mutex);
            p.mutex.requestPriority = priority;
        }
        {
            std::unique_lock<std::mutex> lock(p.readPool.mutex);
            p.readPool.priority = priority;
        }
        p.pruneReads();
    }

    void Timeline::cancelRequests(const std::vector<uint64_t>& ids)
    {
        FTK_P();
        auto cancel = [&ids](auto& requests)
        {
            auto i = requests.begin();
            while (i != requests.end())
            {
                if (std::find(ids.begin(), ids.end(), (*i)->id) != ids.end())
                {
                    i = requests.erase(i);
                }
                else
                {
                    ++i;
                }
            }
        };
        {
            std::unique_lock<std::mutex> lock(p.mutex.mutex);
            cancel(p.mutex.videoRequests);
            cancel(p.mutex.audioRequests);
            // The ones already in progress are the request thread's to
            // deal with, at the readers.
            p.mutex.cancelledIds.insert(p.mutex.cancelledIds.end(), ids.begin(), ids.end());
        }
        p.thread.cv.notify_one();
    }

    void Timeline::closeReaders()
    {
        FTK_P();
        // Taken out under the lock and let go of after it: a reader's
        // destructor cancels what it has queued and waits for the frame in
        // its decoder, and every read of this timeline waits on the lock.
        // A read already under way holds its own reference, and finishes.
        std::vector<std::shared_ptr<IVideoRead> > video;
        std::vector<std::shared_ptr<IAudioRead> > audio;
        {
            std::unique_lock<std::mutex> lock(p.readCacheMutex);
            video = p.videoReadCache.getValues();
            audio = p.audioReadCache.getValues();
            p.videoReadCache.clear();
            p.audioReadCache.clear();
        }
    }

    float Timeline::_transitionValue(double frame, double in, double out) const
    {
        return (frame - in) / (out - in);
    }

    void Timeline::_tick()
    {
        FTK_P();

        const auto t0 = std::chrono::steady_clock::now();

        _requests();

        // Logging.
        auto t1 = std::chrono::steady_clock::now();
        const std::chrono::duration<float> diff = t1 - p.thread.logTimer;
        if (diff > logInterval)
        {
            p.thread.logTimer = t1;
            if (auto logSystem = p.logSystem.lock())
            {
                size_t videoRequestsSize = 0;
                size_t audioRequestsSize = 0;
                {
                    std::unique_lock<std::mutex> lock(p.mutex.mutex);
                    videoRequestsSize = p.mutex.videoRequests.size();
                    audioRequestsSize = p.mutex.audioRequests.size();
                }
                logSystem->print(
                    ftk::Format("tl::Timeline {0}").arg(p.logId),
                    ftk::Format(
                        "\n"
                        "    * Path: {0}\n"
                        "    * Video requests: {1}, {2} in-progress, {3} max\n"
                        "    * Audio requests: {4}, {5} in-progress, {6} max").
                    arg(p.path.get()).
                    arg(videoRequestsSize).
                    arg(p.thread.videoRequestsInProgress.size()).
                    arg(getVideoRequestMax()).
                    arg(audioRequestsSize).
                    arg(p.thread.audioRequestsInProgress.size()).
                    arg(p.options.audioRequestMax));
            }
            t1 = std::chrono::steady_clock::now();
        }

        // Sleep for a bit, unless the caller is driving this itself and is
        // waiting on the very request that just finished.
        if (p.options.threaded)
        {
            ftk::sleep(timeout, t0, t1);
        }
    }

    void Timeline::_requests()
    {
        FTK_P();

        // Gather requests.
        std::list<std::shared_ptr<Private::PendingVideoRequest> > newVideoRequests;
        std::list<std::shared_ptr<Private::PendingAudioRequest> > newAudioRequests;
        std::vector<uint64_t> cancelledIds;
        {
            std::unique_lock<std::mutex> lock(p.mutex.mutex);
            p.thread.cv.wait_for(
                lock,
                logInterval,
                [this]
                {
                    return
                        !_p->thread.running ||
                        !_p->mutex.videoRequests.empty() ||
                        !_p->thread.videoRequestsInProgress.empty() ||
                        !_p->mutex.audioRequests.empty() ||
                        !_p->thread.audioRequestsInProgress.empty() ||
                        !_p->mutex.cancelledIds.empty();
                });
            cancelledIds.swap(p.mutex.cancelledIds);
            // Nearest the playhead first, when there is one to be near: the
            // oldest request is not the most urgent once the playhead has
            // moved on from it. A stable sort, so that requests the same
            // distance away keep their order. While skipping frames, one that is
            // not skippable comes before them all: the player asks for
            // another as each of its own is done, and a request behind
            // the playhead would never get a turn.
            if (p.mutex.requestPriority.has_value() && p.mutex.videoRequests.size() > 1)
            {
                const OTIO_NS::RationalTime priorityTime = p.mutex.requestPriority->time;
                const bool reverse = p.mutex.requestPriority->reverse;
                const bool playing = p.mutex.requestPriority->playing;
                p.mutex.videoRequests.sort(
                    [&priorityTime, reverse, playing](
                        const std::shared_ptr<Private::PendingVideoRequest>& a,
                        const std::shared_ptr<Private::PendingVideoRequest>& b)
                    {
                        if (playing && a->skippable != b->skippable)
                        {
                            return !a->skippable;
                        }
                        return
                            getRequestKey(&priorityTime, reverse, a->time) <
                            getRequestKey(&priorityTime, reverse, b->time);
                    });
            }
            while (!p.mutex.videoRequests.empty() &&
                (p.thread.videoRequestsInProgress.size() + newVideoRequests.size()) <
                    getVideoRequestMax())
            {
                newVideoRequests.push_back(p.mutex.videoRequests.front());
                p.mutex.videoRequests.pop_front();
            }
            while (!p.mutex.audioRequests.empty() &&
                (p.thread.audioRequestsInProgress.size() + newAudioRequests.size()) < p.options.audioRequestMax)
            {
                newAudioRequests.push_back(p.mutex.audioRequests.front());
                p.mutex.audioRequests.pop_front();
            }
            // Take a copy of the media reference keys so that the rest of the
            // traversal can resolve media references without locking.
            if (p.mutex.mediaReferenceKeysChanged)
            {
                p.thread.mediaReferenceKey = p.mutex.mediaReferenceKey;
                p.thread.clipMediaReferenceKeys = p.mutex.clipMediaReferenceKeys;
                p.mutex.mediaReferenceKeysChanged = false;
            }
        }

        // Requests cancelled while in progress have their reads queued at
        // the readers, and a reader works through its queue in order:
        // scrubbing a long GOP movie, every seek left each reader six stale
        // frames to decode, a seek and a walk from the keyframe among them,
        // before the frame the playhead had moved to, and no frame reached
        // the screen while the finger moved. A reader's queue is cancelled
        // once nothing in progress at it is wanted any more; the frame in
        // its decoder finishes. The cancelled requests complete as usual,
        // with what the reads return, since nobody is waiting on them.
        if (!cancelledIds.empty())
        {
            // Sequence frames not yet started are not decoded at all.
            p.dropReads(cancelledIds);

            std::set<std::shared_ptr<IVideoRead> > cancelledReads;
            std::set<std::shared_ptr<IVideoRead> > wantedReads;
            for (const auto& request : p.thread.videoRequestsInProgress)
            {
                if (!request->cancelled &&
                    std::find(cancelledIds.begin(), cancelledIds.end(), request->id) != cancelledIds.end())
                {
                    request->cancelled = true;
                }
                auto& reads = request->cancelled ? cancelledReads : wantedReads;
                for (const auto& layer : request->layerData)
                {
                    if (layer.read)
                    {
                        reads.insert(layer.read);
                    }
                    if (layer.readB)
                    {
                        reads.insert(layer.readB);
                    }
                }
            }
            for (const auto& read : cancelledReads)
            {
                if (wantedReads.find(read) == wantedReads.end())
                {
                    read->cancelRequests();
                }
            }
        }

        // Traverse the timeline for new video requests.
        for (auto& request : newVideoRequests)
        {
            for (const auto& otioTrack : p.otioTimeline->video_tracks())
            {
                if (otioTrack->enabled())
                {
                    // Only the item covering the requested time can add a
                    // layer, so bisect for it rather than asking every child of
                    // the track.
                    for (const auto& otioChild : p.getTrackChildrenAt(
                        otioTrack, request->time - p.timeRange.start_time()))
                    {
                        if (auto otioItem = dynamic_cast<OTIO_NS::Item*>(otioChild))
                        {
                            const auto requestTime = request->time - p.timeRange.start_time();
                            OTIO_NS::ErrorStatus errorStatus;
                            const auto range = p.getTrimmedRangeInParent(otioItem);
                            if (range.has_value() && range.value().contains(requestTime))
                            {
                                Private::VideoLayerData videoLayerData;
                                try
                                {
                                    if (auto otioClip = dynamic_cast<const OTIO_NS::Clip*>(otioItem))
                                    {
                                        videoLayerData.image = _readVideo(otioClip, requestTime, request->options, &videoLayerData.path, &videoLayerData.read, &videoLayerData.mediaTime, request->id, request->skippable);
                                        videoLayerData.bounds = getCanvasBox(
                                            getMediaReferenceBounds(p.mediaReference(otioClip)),
                                            p.options.spatial,
                                            p.normalizeSize,
                                            p.boundsScale,
                                            p.canvasOffset);
                                    }
                                    const auto neighbors = otioTrack->neighbors_of(otioItem, &errorStatus);
                                    if (auto otioTransition = dynamic_cast<OTIO_NS::Transition*>(neighbors.second.value))
                                    {
                                        if (requestTime > range.value().end_time_inclusive() - otioTransition->in_offset())
                                        {
                                            videoLayerData.transition = toTransition(otioTransition->transition_type());
                                            videoLayerData.transitionValue = _transitionValue(
                                                requestTime.value(),
                                                range.value().end_time_inclusive().value() - otioTransition->in_offset().value(),
                                                range.value().end_time_inclusive().value() + otioTransition->out_offset().value() + 1.0);
                                            const auto transitionNeighbors = otioTrack->neighbors_of(otioTransition, &errorStatus);
                                            if (const auto otioClipB = dynamic_cast<OTIO_NS::Clip*>(transitionNeighbors.second.value))
                                            {
                                                videoLayerData.imageB = _readVideo(otioClipB, requestTime, request->options, &videoLayerData.pathB, &videoLayerData.readB, &videoLayerData.mediaTimeB, request->id, request->skippable);
                                                videoLayerData.boundsB = getCanvasBox(
                                                    getMediaReferenceBounds(p.mediaReference(otioClipB)),
                                                    p.options.spatial,
                                                    p.normalizeSize,
                                                    p.boundsScale,
                                                    p.canvasOffset);
                                            }
                                        }
                                    }
                                    if (auto otioTransition = dynamic_cast<OTIO_NS::Transition*>(neighbors.first.value))
                                    {
                                        if (requestTime < range.value().start_time() + otioTransition->out_offset())
                                        {
                                            // The clip coming in becomes B, all of it: its
                                            // reader and media time too, which the cancels
                                            // and the playhead hints go by, or the read of
                                            // the clip going out below took their place.
                                            std::swap(videoLayerData.image, videoLayerData.imageB);
                                            std::swap(videoLayerData.bounds, videoLayerData.boundsB);
                                            std::swap(videoLayerData.path, videoLayerData.pathB);
                                            std::swap(videoLayerData.read, videoLayerData.readB);
                                            std::swap(videoLayerData.mediaTime, videoLayerData.mediaTimeB);
                                            videoLayerData.transition = toTransition(otioTransition->transition_type());
                                            videoLayerData.transitionValue = _transitionValue(
                                                requestTime.value(),
                                                range.value().start_time().value() - otioTransition->in_offset().value() - 1.0,
                                                range.value().start_time().value() + otioTransition->out_offset().value());
                                            const auto transitionNeighbors = otioTrack->neighbors_of(otioTransition, &errorStatus);
                                            if (const auto otioClipB = dynamic_cast<OTIO_NS::Clip*>(transitionNeighbors.first.value))
                                            {
                                                videoLayerData.image = _readVideo(otioClipB, requestTime, request->options, &videoLayerData.path, &videoLayerData.read, &videoLayerData.mediaTime, request->id, request->skippable);
                                                videoLayerData.bounds = getCanvasBox(
                                                    getMediaReferenceBounds(p.mediaReference(otioClipB)),
                                                    p.options.spatial,
                                                    p.normalizeSize,
                                                    p.boundsScale,
                                                    p.canvasOffset);
                                            }
                                        }
                                    }
                                }
                                catch (const std::exception&)
                                {
                                    //! \todo How should this be handled?
                                }
                                request->layerData.push_back(std::move(videoLayerData));
                            }
                        }
                    }
                }
            }

            p.thread.videoRequestsInProgress.push_back(request);
        }

        // Tell the readers where the playhead is, each in its own time,
        // through a request in progress at it: see IVideoRead::setPlayhead().
        {
            std::optional<Private::RequestPriority> priority;
            {
                std::unique_lock<std::mutex> lock(p.mutex.mutex);
                priority = p.mutex.requestPriority;
            }
            if (priority != p.thread.readersPriority || !newVideoRequests.empty())
            {
                p.thread.readersPriority = priority;
                std::set<IVideoRead*> told;
                for (const auto& request : p.thread.videoRequestsInProgress)
                {
                    const auto tell = [&priority, &request, &told](
                        const std::shared_ptr<IVideoRead>& read,
                        const OTIO_NS::RationalTime& mediaTime)
                    {
                        if (read && told.insert(read.get()).second)
                        {
                            std::optional<Playhead> playhead;
                            if (priority.has_value())
                            {
                                playhead = Playhead{
                                    mediaTime + (priority->time - request->time).rescaled_to(mediaTime.rate()),
                                    priority->reverse,
                                    // Whether it moves, with every frame
                                    // played as well.
                                    priority->playing || priority->rate > 0.0 };
                            }
                            read->setPlayhead(playhead);
                        }
                    };
                    for (const auto& layer : request->layerData)
                    {
                        tell(layer.read, layer.mediaTime);
                        tell(layer.readB, layer.mediaTimeB);
                    }
                }
            }
        }

        // Traverse the timeline for new audio requests.
        for (auto& request : newAudioRequests)
        {
            for (const auto& otioTrack : p.otioTimeline->audio_tracks())
            {
                if (otioTrack->enabled())
                {
                    for (const auto& otioChild : otioTrack->children())
                    {
                        if (auto otioClip = dynamic_cast<OTIO_NS::Clip*>(otioChild.value))
                        {
                            const auto rangeOptional = p.getTrimmedRangeInParent(otioClip);
                            if (rangeOptional.has_value())
                            {
                                const OTIO_NS::TimeRange clipTimeRange(
                                    rangeOptional.value().start_time().rescaled_to(1.0),
                                    rangeOptional.value().duration().rescaled_to(1.0));
                                const double start = request->seconds -
                                    p.timeRange.start_time().rescaled_to(1.0).value();
                                const OTIO_NS::TimeRange requestTimeRange = OTIO_NS::TimeRange(
                                    OTIO_NS::RationalTime(start, 1.0),
                                    OTIO_NS::RationalTime(1.0, 1.0));
                                if (requestTimeRange.intersects(clipTimeRange))
                                {
                                    Private::AudioLayerData audioData;
                                    audioData.seconds = request->seconds;
                                    try
                                    {
                                        //! \bug Why is OTIO_NS::TimeRange::clamped() not giving us the
                                        //! result we expect?
                                        //audioData.timeRange = requestTimeRange.clamped(clipTimeRange);
                                        const double start = std::max(
                                            clipTimeRange.start_time().value(),
                                            requestTimeRange.start_time().value());
                                        const double end = std::min(
                                            clipTimeRange.start_time().value() + clipTimeRange.duration().value(),
                                            requestTimeRange.start_time().value() + requestTimeRange.duration().value());
                                        audioData.timeRange = OTIO_NS::TimeRange(
                                            OTIO_NS::RationalTime(start, 1.0),
                                            OTIO_NS::RationalTime(end - start, 1.0));
                                        audioData.audio = _readAudio(otioClip, audioData.timeRange, request->options);
                                    }
                                    catch (const std::exception&)
                                    {
                                        // Left with no audio, and handled
                                        // below by not contributing a layer.
                                    }
                                    // A clip whose media cannot be read
                                    // contributes nothing, the same as a gap.
                                    // An empty layer is not the same as no
                                    // layer: it reaches the player as a
                                    // stream that never produces a sample,
                                    // and playback is timed by the audio, so
                                    // the clock stops and the video stops
                                    // with it.
                                    if (audioData.audio.valid())
                                    {
                                        request->layerData.push_back(std::move(audioData));
                                    }
                                }
                            }
                        }
                    }
                }
            }
            p.thread.audioRequestsInProgress.push_back(request);
        }

        // Check for finished video requests.
        auto videoRequestIt = p.thread.videoRequestsInProgress.begin();
        while (videoRequestIt != p.thread.videoRequestsInProgress.end())
        {
            bool valid = true;
            for (auto& i : (*videoRequestIt)->layerData)
            {
                if (i.image.valid())
                {
                    valid &= i.image.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
                }
                if (i.imageB.valid())
                {
                    valid &= i.imageB.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
                }
            }
            if (valid)
            {
                const auto frame = p.videoFrame(**videoRequestIt);
                p.updateReadErrors();
                (*videoRequestIt)->promise.set_value(frame);
                videoRequestIt = p.thread.videoRequestsInProgress.erase(videoRequestIt);
                continue;
            }
            ++videoRequestIt;
        }

        // Check for finished audio requests.
        auto audioRequestIt = p.thread.audioRequestsInProgress.begin();
        while (audioRequestIt != p.thread.audioRequestsInProgress.end())
        {
            bool valid = true;
            for (auto& i : (*audioRequestIt)->layerData)
            {
                if (i.audio.valid())
                {
                    valid &= i.audio.wait_for(std::chrono::seconds(0)) == std::future_status::ready;
                }
            }
            if (valid)
            {
                const auto frame = p.audioFrame(**audioRequestIt);
                p.updateReadErrors();
                (*audioRequestIt)->promise.set_value(frame);
                audioRequestIt = p.thread.audioRequestsInProgress.erase(audioRequestIt);
                continue;
            }
            ++audioRequestIt;
        }
    }

    void Timeline::_finishRequests()
    {
        FTK_P();
        {
            std::list<std::shared_ptr<Private::PendingVideoRequest> > videoRequests;
            std::list<std::shared_ptr<Private::PendingAudioRequest> > audioRequests;
            {
                std::unique_lock<std::mutex> lock(p.mutex.mutex);
                p.mutex.stopped = true;
                videoRequests = std::move(p.mutex.videoRequests);
                audioRequests = std::move(p.mutex.audioRequests);
            }
            videoRequests.insert(
                videoRequests.begin(),
                p.thread.videoRequestsInProgress.begin(),
                p.thread.videoRequestsInProgress.end());
            p.thread.videoRequestsInProgress.clear();
            audioRequests.insert(
                audioRequests.begin(),
                p.thread.audioRequestsInProgress.begin(),
                p.thread.audioRequestsInProgress.end());
            p.thread.audioRequestsInProgress.clear();
            for (auto& request : videoRequests)
            {
                const auto frame = p.videoFrame(*request);
                p.updateReadErrors();
                request->promise.set_value(frame);
            }
            for (auto& request : audioRequests)
            {
                const auto frame = p.audioFrame(*request);
                p.updateReadErrors();
                request->promise.set_value(frame);
            }
        }
    }

    void Timeline::Private::startReadPool(size_t threadCount)
    {
        readPool.stopped = false;
        for (size_t i = 0; i < std::max(threadCount, size_t(1)); ++i)
        {
            readPool.threads.push_back(std::thread(
                [this, i]
                {
                    ftk::setCurrentThreadName(ftk::Format("tl:read{0}").arg(i));
                    while (true)
                    {
                        std::optional<ReadPool::Task> task;
                        std::vector<ReadPool::Task> declined;
                        std::optional<RequestPriority> started;
                        bool parallel = false;
                        {
                            std::unique_lock<std::mutex> lock(readPool.mutex);
                            readPool.cv.wait(
                                lock,
                                [this]
                                {
                                    return readPool.stopped || !readPool.tasks.empty();
                                });
                            if (readPool.tasks.empty())
                            {
                                // Stopped and drained.
                                return;
                            }
                            // Chosen now rather than when it was queued:
                            // after a seek the frames at the new time are
                            // wanted before those queued ahead of them.
                            std::vector<ReadCandidate> candidates;
                            std::vector<std::list<ReadPool::Task>::iterator> iterators;
                            for (auto i = readPool.tasks.begin(); i != readPool.tasks.end(); ++i)
                            {
                                candidates.push_back({ i->time, i->wasAhead, i->skippable });
                                iterators.push_back(i);
                            }
                            started = readPool.priority;
                            const ReadPick pick = pickRead(
                                candidates,
                                started ? &started->time : nullptr,
                                started && started->reverse,
                                started && started->playing,
                                readLead());
                            for (const size_t i : pick.declined)
                            {
                                declined.push_back(std::move(*iterators[i]));
                                readPool.tasks.erase(iterators[i]);
                            }
                            if (pick.next)
                            {
                                task = std::move(*iterators[*pick.next]);
                                readPool.tasks.erase(iterators[*pick.next]);

                                // The frame at a playhead standing still is
                                // the one being waited for.
                                parallel = started && !started->playing &&
                                    0.0 == started->rate && task->time &&
                                    std::abs(getAhead(
                                        started->time,
                                        started->reverse,
                                        *task->time)) < .5;
                            }
                        }
                        // Outside the lock: whoever waits on a frame may run
                        // at once.
                        for (auto& i : declined)
                        {
                            VideoData data;
                            data.declined = true;
                            i.promise.set_value(std::move(data));
                        }
                        if (!task)
                        {
                            continue;
                        }
                        try
                        {
                            const auto start = std::chrono::steady_clock::now();
                            VideoData data = task->f(parallel);
                            // A missing frame takes no decoding, and one
                            // decoded in parallel says nothing about the time
                            // the others take.
                            if (!parallel && !data.missing && !data.heldFrom)
                            {
                                const std::chrono::duration<double> seconds =
                                    std::chrono::steady_clock::now() - start;
                                measureRead(seconds.count());
                            }
                            task->promise.set_value(std::move(data));
                        }
                        catch (const std::exception&)
                        {
                            // Passed on rather than delivered empty: the
                            // frame still comes out blank, since videoFrame()
                            // catches this and carries on, but it is counted
                            // and logged instead of going by in silence.
                            task->promise.set_exception(std::current_exception());
                        }
                    }
                }));
        }
    }

    void Timeline::Private::stopReadPool()
    {
        std::list<ReadPool::Task> dropped;
        {
            std::unique_lock<std::mutex> lock(readPool.mutex);
            readPool.stopped = true;
            // Whatever has not started decoding is not going to be looked at,
            // so give the frames back empty rather than making the close wait
            // for a queue of them.
            dropped = std::move(readPool.tasks);
            readPool.tasks.clear();
        }
        for (auto& task : dropped)
        {
            task.promise.set_value(VideoData());
        }
        readPool.cv.notify_all();
        for (auto& thread : readPool.threads)
        {
            if (thread.joinable())
            {
                thread.join();
            }
        }
        readPool.threads.clear();
    }

    void Timeline::Private::dropReads(const std::vector<uint64_t>& requestIds)
    {
        std::vector<ReadPool::Task> dropped;
        {
            std::unique_lock<std::mutex> lock(readPool.mutex);
            auto i = readPool.tasks.begin();
            while (i != readPool.tasks.end())
            {
                if (i->requestId &&
                    std::find(requestIds.begin(), requestIds.end(), i->requestId) != requestIds.end())
                {
                    dropped.push_back(std::move(*i));
                    i = readPool.tasks.erase(i);
                }
                else
                {
                    ++i;
                }
            }
        }
        for (auto& task : dropped)
        {
            VideoData data;
            data.declined = true;
            task.promise.set_value(std::move(data));
        }
    }

    void Timeline::Private::pruneReads()
    {
        std::vector<ReadPool::Task> declined;
        {
            std::unique_lock<std::mutex> lock(readPool.mutex);
            const std::optional<RequestPriority>& priority = readPool.priority;
            if (!priority || !priority->playing)
            {
                return;
            }
            const double skip = getSkip(true, readLead());
            auto i = readPool.tasks.begin();
            while (i != readPool.tasks.end())
            {
                bool stale = false;
                if (i->time && i->skippable)
                {
                    const double ahead = getAhead(priority->time, priority->reverse, *i->time);
                    stale = ahead >= 0.0 ? ahead < skip : i->wasAhead;
                    // One a loop has come to is ahead now, and passed when
                    // the playhead goes by it.
                    i->wasAhead |= ahead >= 0.0;
                }
                if (stale)
                {
                    declined.push_back(std::move(*i));
                    i = readPool.tasks.erase(i);
                }
                else
                {
                    ++i;
                }
            }
        }
        for (auto& task : declined)
        {
            VideoData data;
            data.declined = true;
            task.promise.set_value(std::move(data));
        }
    }

    double Timeline::Private::readLead() const
    {
        return readPool.decodeSeconds && readPool.priority ?
            (*readPool.decodeSeconds * readPool.priority->rate) :
            0.0;
    }

    void Timeline::Private::measureRead(double seconds)
    {
        // A still served from its cache was not decoded, and would make the
        // frames of a slow sequence beside it look quick to read.
        if (seconds < .0001)
        {
            return;
        }
        std::unique_lock<std::mutex> lock(readPool.mutex);
        readPool.decodeSeconds = readPool.decodeSeconds ?
            (*readPool.decodeSeconds * .75 + seconds * .25) :
            seconds;
    }

    std::future<VideoData> Timeline::Private::submitRead(
        std::function<VideoData(bool)> f,
        const std::optional<OTIO_NS::RationalTime>& time,
        uint64_t requestId,
        bool skippable)
    {
        ReadPool::Task task;
        task.f = std::move(f);
        task.time = time;
        task.requestId = requestId;
        task.skippable = skippable;
        auto out = task.promise.get_future();
        if (readPool.threads.empty())
        {
            // No pool: the caller is the worker.
            try
            {
                task.promise.set_value(task.f(false));
            }
            catch (const std::exception&)
            {
                task.promise.set_exception(std::current_exception());
            }
            return out;
        }
        bool queued = false;
        {
            std::unique_lock<std::mutex> lock(readPool.mutex);
            if (!readPool.stopped)
            {
                task.wasAhead = readPool.priority && task.time &&
                    getAhead(readPool.priority->time, readPool.priority->reverse, *task.time) >= 0.0;
                readPool.tasks.push_back(std::move(task));
                queued = true;
            }
        }
        if (queued)
        {
            readPool.cv.notify_one();
        }
        else
        {
            task.promise.set_value(VideoData());
        }
        return out;
    }

    void Timeline::Private::abandon(
        const std::shared_ptr<PendingVideoRequest>& request)
    {
        if (auto log = logSystem.lock())
        {
            log->print("tl::Timeline", ftk::Format(
                "Video request {0} did not complete: \"{1}\"").
                arg(request->id).arg(path.get()),
                ftk::LogType::Error);
        }
        {
            std::unique_lock<std::mutex> lock(mutex.mutex);
            eraseRequest(mutex.videoRequests, request.get());
        }
        eraseRequest(thread.videoRequestsInProgress, request.get());
        request->promise.set_value(VideoFrame());
    }

    void Timeline::Private::abandon(
        const std::shared_ptr<PendingAudioRequest>& request)
    {
        if (auto log = logSystem.lock())
        {
            log->print("tl::Timeline", ftk::Format(
                "Audio request {0} did not complete: \"{1}\"").
                arg(request->id).arg(path.get()),
                ftk::LogType::Error);
        }
        {
            std::unique_lock<std::mutex> lock(mutex.mutex);
            eraseRequest(mutex.audioRequests, request.get());
        }
        eraseRequest(thread.audioRequestsInProgress, request.get());
        request->promise.set_value(AudioFrame());
    }

    VideoFrame Timeline::Private::videoFrame(PendingVideoRequest& request)
    {
        VideoFrame frame;
        if (!ioInfo.video.empty())
        {
            frame.size = ioInfo.video.front().size;
        }
        frame.canvasSize = canvasSize;
        frame.time = request.time;
        for (auto& i : request.layerData)
        {
            VideoLayer layer;
            try
            {
                if (i.image.valid())
                {
                    const VideoData data = i.image.get();
                    layer.image = data.image;
                    layer.size = data.size;
                    layer.missing = data.missing;
                    layer.heldFrom = data.heldFrom;
                    layer.declined = data.declined;
                }
                if (i.imageB.valid())
                {
                    const VideoData dataB = i.imageB.get();
                    layer.imageB = dataB.image;
                    layer.sizeB = dataB.size;
                    layer.declined |= dataB.declined;
                }
            }
            catch (const std::exception& e)
            {
                ++frameErrorCount;
                if (frameError.empty())
                {
                    frameError = e.what();
                }
                if (auto logSystemLocked = logSystem.lock())
                {
                    logSystemLocked->print(
                        "tl::Timeline",
                        e.what(),
                        ftk::LogType::Error);
                }
            }
            layer.path = i.path;
            layer.pathB = i.pathB;
            layer.bounds = i.bounds;
            layer.boundsB = i.boundsB;
            layer.transition = i.transition;
            layer.transitionValue = i.transitionValue;
            frame.layers.push_back(layer);
        }
        return frame;
    }

    AudioFrame Timeline::Private::audioFrame(PendingAudioRequest& request)
    {
        AudioFrame frame;
        frame.seconds = request.seconds;
        for (auto& i : request.layerData)
        {
            AudioLayer layer;
            try
            {
                if (i.audio.valid())
                {
                    const auto audioData = i.audio.get();
                    if (audioData.audio)
                    {
                        layer.audio = padAudioToOneSecond(audioData.audio, i.seconds, i.timeRange);
                    }
                }
            }
            catch (const std::exception& e)
            {
                ++frameErrorCount;
                if (frameError.empty())
                {
                    frameError = e.what();
                }
                if (auto logSystemLocked = logSystem.lock())
                {
                    logSystemLocked->print(
                        "tl::Timeline",
                        e.what(),
                        ftk::LogType::Error);
                }
            }
            if (!layer.audio)
            {
                // A clip that opened but gave no audio (it failed, or was
                // cancelled) is a second of silence: a layer with no audio
                // reaches the player as no samples, and playback, timed by
                // the audio, stops with it. See the request above.
                layer.audio = Audio::create(ioInfo.audio, ioInfo.audio.sampleRate);
                layer.audio->zero();
            }
            frame.layers.push_back(layer);
        }
        if (frame.layers.empty())
        {
            auto audio = Audio::create(ioInfo.audio, ioInfo.audio.sampleRate);
            audio->zero();
            frame.layers.push_back({ audio });
        }
        return frame;
    }

    std::shared_ptr<Audio> Timeline::Private::padAudioToOneSecond(
        const std::shared_ptr<Audio>& audio,
        double seconds,
        const OTIO_NS::TimeRange& range)
    {
        std::list<std::shared_ptr<Audio> > list;
        const double s = seconds - timeRange.start_time().rescaled_to(1.0).value();
        if (range.start_time().value() > s)
        {
            const OTIO_NS::RationalTime t =
                range.start_time() - OTIO_NS::RationalTime(s, 1.0);
            const OTIO_NS::RationalTime t2 =
                t.rescaled_to(audio->getInfo().sampleRate);
            auto silence = Audio::create(audio->getInfo(), t2.value());
            silence->zero();
            list.push_back(silence);
        }
        list.push_back(audio);
        if (range.end_time_exclusive().value() < s + 1.0)
        {
            const OTIO_NS::RationalTime t =
                OTIO_NS::RationalTime(s + 1.0, 1.0) - range.end_time_exclusive();
            const OTIO_NS::RationalTime t2 =
                t.rescaled_to(audio->getInfo().sampleRate);
            auto silence = Audio::create(audio->getInfo(), t2.value());
            silence->zero();
            list.push_back(silence);
        }
        // Exactly one second, as the name says. The silence either side is
        // worked out in seconds, and rescaling a fraction of a second to
        // samples can land just under a whole one -- 0.45s of it came to
        // 21599 rather than 21600 -- which left the layer a sample short of
        // the ones it is mixed with. The length comes from the sample rate
        // rather than from what the pieces happen to add up to, and whatever
        // they do not fill stays silent.
        const size_t sampleCount = audio->getInfo().sampleRate;
        auto out = Audio::create(audio->getInfo(), sampleCount);
        out->zero();
        moveAudio(list, out->getData(), sampleCount);
        return out;
    }
}
