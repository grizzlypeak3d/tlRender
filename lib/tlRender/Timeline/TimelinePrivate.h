// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/Timeline/Timeline.h>

#include <ftk/Core/LRUCache.h>

#include <opentimelineio/clip.h>

#include <atomic>
#include <functional>
#include <future>
#include <list>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>

namespace tl
{
    class ZipReader;

    //! An absolute form of a file name, for comparing paths.
    std::string absoluteFileName(const std::string&);

    //! An absolute, normalized form of a media path, used only to compare
    //! paths that name the same file in different ways.
    std::string normalMediaPath(const ftk::Path&);

    //! Resolve which media reference a clip should be read from.
    //!
    //! A key set for the clip alone takes precedence over the timeline
    //! wide key. Clips that do not have the requested key fall back to the
    //! default media key, and then to the media reference OTIO has active.
    OTIO_NS::MediaReference* resolveMediaReference(
        const OTIO_NS::Clip* otioClip,
        const std::string& key,
        const std::map<const OTIO_NS::Clip*, std::string>& clipKeys);

    //! Get the OTIO spatial coordinates of a media reference. These are
    //! optional; media without them is laid out from the image size.
    //! The coordinates are returned as authored, in the OTIO coordinate
    //! system: unit-less and Y-up.
    std::optional<ftk::Box2F> getMediaReferenceBounds(
        const OTIO_NS::MediaReference* otioMediaReference);

    //! Get a clip's box within the timeline canvas.
    std::optional<ftk::Box2F> getCanvasBox(
        const std::optional<ftk::Box2F>& clipBounds,
        Spatial spatial,
        const ftk::Size2I& normalizeSize,
        double scale,
        const ftk::V2F& offset);

    //! A frame waiting to be decoded; see pickRead().
    struct ReadCandidate
    {
        //! The timeline time of the frame, when it has one.
        std::optional<OTIO_NS::RationalTime> time;
        //! Whether it was at or ahead of the playhead when it was queued.
        bool wasAhead = false;
        //! Whether it may be given up on; see Timeline::getVideo().
        bool skippable = false;
    };

    //! What a decoding thread does next; see pickRead().
    struct ReadPick
    {
        //! The frame to decode, if any.
        std::optional<size_t> next;
        //! The frames to give up on.
        std::vector<size_t> declined;
    };

    //! Choose the next frame to decode, given where the playhead is: those
    //! ahead of it first, nearest first. While playing, a skippable frame the
    //! playhead will have passed before it is decoded, and one it has passed
    //! already, are declined rather than decoded (VideoData::declined); one
    //! that is not skippable comes before them all. "lead" is how
    //! far the playhead moves while a frame is decoded, in frames. When none
    //! can be decoded in time the furthest ahead is decoded anyway.
    TL_TIMELINE_API ReadPick pickRead(
        const std::vector<ReadCandidate>&,
        const OTIO_NS::RationalTime* playhead,
        bool reverse,
        bool playing,
        double lead);

    struct Timeline::Private
    {
        std::weak_ptr<ftk::Context> context;
        std::weak_ptr<ftk::LogSystem> logSystem;
        //! What the log calls this timeline.
        //!
        //! Counted rather than the address, which the allocator hands out
        //! again: two timelines in one session can print the same pointer,
        //! and the log then says one of them was destroyed twice.
        size_t logId = 0;
        std::shared_ptr<ftk::FileIO> fileIO;
        OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> otioTimeline;
        // OTIO works out an item's range in its track by summing the duration
        // of every preceding sibling, and _requests() asks each track child
        // for its range on every request to find the one covering the
        // requested time. Left to OTIO that is quadratic in the number of
        // clips: 20,000 clips took nine seconds to reach the first frame and
        // 100,000 never got there. Filled in once by _init(), which can be
        // done in a single pass per track; the OTIO timeline is never
        // written, so this can be read without locking.
        std::map<const OTIO_NS::Composable*, OTIO_NS::TimeRange> trimmedRangeInParent;
        // The items of each track in time order. Only one item can cover a
        // given time, but finding it by walking and casting every child of
        // every track keeps a hundred thousand clips from reaching the first
        // frame even with the ranges above cached.
        struct TrackItem
        {
            OTIO_NS::Item* item = nullptr;
            OTIO_NS::TimeRange range;
        };
        std::map<const OTIO_NS::Track*, std::vector<TrackItem> > trackItems;
        // The bundle stays open so that a media reference's byte ranges can
        // be worked out when it is first read. Doing it for every reference
        // at open meant generating a file name, decoding it as a URL and
        // parsing it as a path for all 25,000 frames of a bundle before
        // anything could be shown.
        std::shared_ptr<ZipReader> zipReader;
        std::set<const OTIO_NS::MediaReference*> bundleMediaReferences;
        // Always the inner of the two locks: creating a reader holds
        // readCacheMutex and then asks getMem()/mediaUnavailable() where the
        // media lives. Nothing guarded here may reach back for readCacheMutex.
        std::mutex memFilesMutex;
        std::map<const OTIO_NS::MediaReference*,
            std::shared_ptr<std::vector<ftk::MemFile> > > memFiles;
        // Media references named by a bundle but not found inside it. They are
        // not read from their path, since a bundle is meant to be self
        // contained and quietly reading a file from somewhere else would be
        // misleading; reading one of these fails instead. Filled in while the
        // timeline is read and only read afterwards.
        std::set<const OTIO_NS::MediaReference*> unavailableMediaReferences;
        // Guarded by memFilesMutex once the timeline is running, since a
        // reference can also turn out to be unavailable when its byte ranges
        // are worked out on first read.
        bool mediaUnavailable(const OTIO_NS::MediaReference*);
        // Where a media reference's files live inside the bundle, worked out
        // on first use. Shared rather than copied: inside a bundle a
        // sequence reference carries a byte range per frame, and a long one
        // is not a vector to hand out by value.
        std::shared_ptr<std::vector<ftk::MemFile> > getMem(
            const OTIO_NS::MediaReference*);

        // Look up the reader or decoder for a media reference, creating one
        // on a miss. The three caches differ only in what they hold and how
        // an entry is made; the availability checks either side of resolving
        // the byte ranges, the key and the lock are the same for all of
        // them, and were easy to get subtly wrong three times over.
        template<typename T>
        std::shared_ptr<T> getCached(
            ftk::LRUCache<std::string, std::shared_ptr<T> >&,
            const OTIO_NS::MediaReference*,
            const IOOptions&,
            const std::function<std::shared_ptr<T>(
                const std::shared_ptr<ftk::Context>&,
                const ftk::Path&,
                const std::vector<ftk::MemFile>&,
                const IOOptions&)>&);
        ftk::Path path;
        ftk::Path audioPath;
        Options options;
        // Held while a caller drives an unthreaded timeline. _requests()
        // mutates the thread-owned lists without locking, on the assumption
        // that one thread runs it; without a thread that is whichever caller
        // is in getVideo()/getAudio(), and the thumbnail system has three.
        std::mutex driverMutex;
        // Guards the three caches below: a timeline opened without a thread
        // is read by whichever thread drives it, and the thumbnail system
        // drives one from three.
        //
        // Always the outer of the two locks; see memFilesMutex.
        std::mutex readCacheMutex;
        // Video and audio are read by separate readers, cached separately so
        // that a reference read for only one of them -- a silent plate, a
        // bundle's .wav -- costs only that one.
        ftk::LRUCache<std::string, std::shared_ptr<IVideoRead> > videoReadCache;
        ftk::LRUCache<std::string, std::shared_ptr<IAudioRead> > audioReadCache;
        // Sequences, which unlike the read caches hold no thread and no
        // queue: a decoder is stateless, so what is cached here is only where
        // each frame lives. Evicting one costs nothing, which is why this
        // holds far more entries than the read caches can afford to.
        ftk::LRUCache<std::string, std::shared_ptr<SeqDecode> > seqCache;
        // Errors observed while building frames (broken promises caught
        // in videoFrame()/audioFrame()). Owned by the request thread.
        size_t frameErrorCount = 0;
        std::string frameError;
        // High water mark of the reader error total, so the count stays
        // monotonic when readers are evicted from the cache. Owned by
        // the request thread.
        size_t readErrorMax = 0;
        // Media by resolved path, built once while the timeline is read.
        // Resolving a path means decoding a URL and parsing it, so doing it
        // per lookup made every thumbnail request walk the whole timeline.
        std::map<std::string, OTIO_NS::MediaReference*> mediaByPath;
        //! The same references keyed by an absolute, normalized path, so
        //! that a caller which opened the timeline with a relative path
        //! still finds them. mediaByPath keeps the paths as written,
        //! which is what getMediaPaths() reports.
        std::map<std::string, OTIO_NS::MediaReference*> mediaByNormalPath;
        OTIO_NS::TimeRange timeRange;
        IOInfo ioInfo;
        // The clip whose media references provide the video information, and
        // the information for each of those references. Both are filled in
        // while the timeline is read and only read afterwards, so that
        // getIOInfo() can follow the media reference key without any I/O, and
        // without touching the read cache from the main thread.
        const OTIO_NS::Clip* videoInfoClip = nullptr;
        std::map<const OTIO_NS::MediaReference*, IOInfo> videoInfoByReference;
        // The pixels per unit for OTIO spatial coordinates, taken from the
        // first clip that has them. The coordinates are unit-less, so a
        // reference is needed to map them onto a pixel size. Stays 1.0 when no
        // clip has bounds, where it is unused.
        double boundsScale = 1.0;
        // The canvas shared by the whole timeline, the union of every clip's
        // spatial coordinates. Empty when no clip has bounds, which leaves
        // the layout to the image sizes. The offset translates the canvas
        // minimum to the origin.
        ftk::Size2I canvasSize;
        ftk::V2F canvasOffset;
        // The reference size used by Spatial::Normalize for clips that have
        // no spatial coordinates of their own, taken from the first video
        // clip.
        ftk::Size2I normalizeSize;
        // The largest resolution among the media references of the first video
        // clip. The canvas is built from this rather than from the resolution
        // of whichever reference happens to be active when the timeline is
        // read, so that switching to a higher resolution reference is not
        // capped by a canvas built for a proxy. Equal to the resolution of the
        // active reference when a clip has only one.
        ftk::Size2I maxVideoSize;
        uint64_t requestId = 0;

        struct VideoLayerData
        {
            VideoLayerData() {};
            VideoLayerData(VideoLayerData&&) = default;

            std::future<VideoData> image;
            std::future<VideoData> imageB;
            // The readers the futures came from, for cancelling what they
            // have queued; none for a sequence, which the pool decodes.
            std::shared_ptr<IVideoRead> read;
            std::shared_ptr<IVideoRead> readB;
            // The readers' own times of the frames, for telling them where
            // the playhead is in those times.
            OTIO_NS::RationalTime mediaTime;
            OTIO_NS::RationalTime mediaTimeB;
            std::string path;
            std::string pathB;
            std::optional<ftk::Box2F> bounds;
            std::optional<ftk::Box2F> boundsB;
            Transition transition = Transition::None;
            float transitionValue = 0.F;
        };
        // The internal, in-flight record for a request: the promise the caller
        // is waiting on plus the per-layer IO futures still being assembled.
        // Distinct from the public tl::VideoRequest (id + future) handed back
        // by getVideo(); this is the worker side of that handle.
        struct PendingVideoRequest
        {
            PendingVideoRequest() {};
            PendingVideoRequest(PendingVideoRequest&&) = default;

            uint64_t id = 0;
            OTIO_NS::RationalTime time;
            IOOptions options;
            bool skippable = false;
            std::promise<VideoFrame> promise;
            // Cancelled while in progress: finished like any other, with
            // whatever the reads return, since nobody is waiting.
            bool cancelled = false;

            std::vector<VideoLayerData> layerData;
        };

        struct AudioLayerData
        {
            AudioLayerData() {};
            AudioLayerData(AudioLayerData&&) = default;

            double seconds = -1.0;
            OTIO_NS::TimeRange timeRange;
            std::future<AudioData> audio;
        };
        struct PendingAudioRequest
        {
            PendingAudioRequest() {};
            PendingAudioRequest(PendingAudioRequest&&) = default;

            uint64_t id = 0;
            double seconds = -1.0;
            IOOptions options;
            std::promise<AudioFrame> promise;

            std::vector<AudioLayerData> layerData;
        };

        // Shared between the main thread and the request thread; every field
        // is guarded by mutex. The request queues are filled by the main
        // thread (getVideo/getAudio, cancelRequests) and drained by the
        // request thread (_requests). stopped is set by the request thread at
        // shutdown and read by the main thread to reject late requests.
        //! Where requests are served from; see setRequestPriority().
        struct RequestPriority
        {
            OTIO_NS::RationalTime time;
            bool reverse = false;
            bool playing = false;
            double rate = 0.0;

            bool operator == (const RequestPriority&) const = default;
        };

        struct Mutex
        {
            //! Where the pending video requests are served from.
            std::optional<RequestPriority> requestPriority;
            std::list<std::shared_ptr<PendingVideoRequest> > videoRequests;
            std::list<std::shared_ptr<PendingAudioRequest> > audioRequests;
            // Cancelled ids for the request thread to match against what
            // is in progress; see cancelRequests().
            std::vector<uint64_t> cancelledIds;
            bool stopped = false;
            std::string readError;
            size_t readErrorCount = 0;
            // The requested media reference keys, handed to the request
            // thread. The timeline wide key applies to clips that have no
            // entry of their own in clipMediaReferenceKeys. An empty key
            // leaves a clip on the media reference that OTIO has active.
            // The OTIO timeline itself is never written, so that it can be
            // read without locking; see Timeline::setMediaReferenceKey().
            std::string mediaReferenceKey;
            std::map<const OTIO_NS::Clip*, std::string> clipMediaReferenceKeys;
            bool mediaReferenceKeysChanged = false;
            std::mutex mutex;
        };
        Mutex mutex;
        // Owned by the request thread; no locking. The in-progress lists hold
        // requests whose IO futures are outstanding. thread and running are the
        // exceptions: the main thread starts the thread (in _init) and clears
        // running (in ~Timeline) to ask it to stop; running is atomic for that
        // handoff.
        struct Thread
        {
            std::list<std::shared_ptr<PendingVideoRequest> > videoRequestsInProgress;
            //! The priority last passed on to the readers.
            std::optional<RequestPriority> readersPriority;
            std::list<std::shared_ptr<PendingAudioRequest> > audioRequestsInProgress;
            std::condition_variable cv;
            std::thread thread;
            std::atomic<bool> running{ false };
            std::chrono::steady_clock::time_point logTimer;
            // Copies of the media reference keys, refreshed under the mutex
            // when the main thread changes them.
            std::string mediaReferenceKey;
            std::map<const OTIO_NS::Clip*, std::string> clipMediaReferenceKeys;
        };
        Thread thread;

        // Where sequence frames are decoded. One pool serves every clip in
        // the timeline rather than a reader thread per clip: with 198 clips
        // and room for ten readers, a single pass used to create and join a
        // thread nearly two hundred times.
        struct ReadPool
        {
            struct Task
            {
                //! Told whether the frame is waited for, and may be decoded
                //! with more than one thread.
                std::function<VideoData(bool parallel)> f;
                std::promise<VideoData> promise;
                //! The timeline time of the frame, for the priority.
                std::optional<OTIO_NS::RationalTime> time;
                //! Whether it was at or ahead of the playhead when queued.
                bool wasAhead = false;
                //! The request the frame is for, or zero; see dropReads().
                uint64_t requestId = 0;
                bool skippable = false;
            };
            std::vector<std::thread> threads;
            std::list<Task> tasks;
            std::condition_variable cv;
            std::mutex mutex;
            bool stopped = false;
            //! A copy of the request priority, guarded by the pool's mutex.
            std::optional<RequestPriority> priority;
            //! How long a frame takes to decode, in seconds, averaged over
            //! the last decodes; guarded by the pool's mutex.
            std::optional<double> decodeSeconds;
        };
        ReadPool readPool;

        // Start and stop the decoding threads.
        void startReadPool(size_t threadCount);
        void stopReadPool();
        // Decode on the pool. The future carries an empty VideoData if the
        // decode throws, which is what a reader did with a failed frame.
        std::future<VideoData> submitRead(
            std::function<VideoData(bool parallel)>,
            const std::optional<OTIO_NS::RationalTime>& time = std::nullopt,
            uint64_t requestId = 0,
            bool skippable = false);
        // Give the frames of cancelled requests back without decoding the
        // ones that have not started.
        void dropReads(const std::vector<uint64_t>& requestIds);
        // Give up on the queued frames that can no longer be shown, as the
        // playhead moves rather than when a thread is next free: the frames
        // further ahead that take their places are then waiting for it.
        void pruneReads();
        // How far the playhead moves while a frame is decoded, in frames;
        // call with the pool's mutex held.
        double readLead() const;
        // Add a decode to the average time a frame takes.
        void measureRead(double seconds);

        // Give up on a request that has not resolved, so that a caller
        // waiting on its future is not left waiting forever. The frame comes
        // back empty and the reason goes to the log.
        void abandon(const std::shared_ptr<PendingVideoRequest>&);
        void abandon(const std::shared_ptr<PendingAudioRequest>&);

        // Build a finished frame from a request whose futures are ready.
        // Calling these blocks on the layer futures via get(), so callers
        // must ensure readiness (poll with wait_for, or accept the block at
        // shutdown).
        VideoFrame videoFrame(PendingVideoRequest&);
        AudioFrame audioFrame(PendingAudioRequest&);
        // Resolve which media reference a clip should be read from, using the
        // thread-owned key state. Request thread only; the main thread goes
        // through Timeline::getMediaReference(), which takes the mutex.
        OTIO_NS::MediaReference* mediaReference(const OTIO_NS::Clip*) const;

        //! Get a track child's trimmed range in its parent, from
        //! trimmedRangeInParent. Anything not covered by the cache, such as an
        //! item nested below a track, falls back to asking OTIO.
        std::optional<OTIO_NS::TimeRange> getTrimmedRangeInParent(
            const OTIO_NS::Composable*) const;

        //! Get the children of a track that can cover the given time, found by
        //! bisecting trackItems. A track that was not indexed gives back all
        //! of its children, so the caller still sees everything it used to.
        std::vector<OTIO_NS::Composable*> getTrackChildrenAt(
            const OTIO_NS::Track*,
            const OTIO_NS::RationalTime&) const;
        // Aggregate reader and frame errors into the mutex-guarded
        // fields. Called on the request thread before completing a
        // request, so the error state is current by the time a caller's
        // future resolves.
        void updateReadErrors();
        std::shared_ptr<Audio> padAudioToOneSecond(
            const std::shared_ptr<Audio>&,
            double seconds,
            const OTIO_NS::TimeRange&);
    };
}
