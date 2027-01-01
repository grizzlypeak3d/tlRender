// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/Timeline/Export.h>
#include <tlRender/Timeline/Audio.h>
#include <tlRender/Timeline/MediaTimeMap.h>
#include <tlRender/Timeline/TimelineOptions.h>
#include <tlRender/IO/SeqDecode.h>
#include <tlRender/Timeline/Video.h>

#include <tlRender/IO/Read.h>

#include <ftk/Core/FileIO.h>
#include <ftk/Core/Path.h>

#include <opentimelineio/timeline.h>
#include <opentimelineio/mediaReference.h>

#include <future>
#include <optional>

namespace ftk
{
    class Context;
}

namespace tl
{
    //! Video request.
    struct TL_TIMELINE_API_TYPE VideoRequest
    {
        uint64_t id = 0;
        std::future<VideoFrame> future;
    };

    //! Audio request.
    struct TL_TIMELINE_API_TYPE AudioRequest
    {
        uint64_t id = 0;
        std::future<AudioFrame> future;
    };

    //! Timeline.
    class TL_TIMELINE_API_TYPE Timeline : public std::enable_shared_from_this<Timeline>
    {
        FTK_NON_COPYABLE(Timeline);

    protected:
        void _init(
            const std::shared_ptr<ftk::Context>&,
            const ftk::Path& inputPath,
            const ftk::Path& inputAudioPath,
            const Options&);
        void _init(
            const std::shared_ptr<ftk::Context>&,
            const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline>&,
            const Options&);

        Timeline();

    public:
        TL_TIMELINE_API ~Timeline();

        //! Create a new timeline.
        TL_TIMELINE_API static std::shared_ptr<Timeline> create(
            const std::shared_ptr<ftk::Context>&,
            const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline>&,
            const Options& = Options());

        //! Create a new timeline from a path. The path can point to an
        //! .otio file, movie file, or image sequence.
        TL_TIMELINE_API static std::shared_ptr<Timeline> create(
            const std::shared_ptr<ftk::Context>&,
            const ftk::Path&,
            const Options& = Options());

        //! Create a new timeline from a path and audio path. The path can
        //! point to an .otio file, movie file, or image sequence.
        TL_TIMELINE_API static std::shared_ptr<Timeline> create(
            const std::shared_ptr<ftk::Context>&,
            const ftk::Path& path,
            const ftk::Path& audioPath,
            const Options& = Options());

        //! Create a new timeline from a file name. The file name can point
        //! to an .otio file, movie file, or image sequence.
        TL_TIMELINE_API static std::shared_ptr<Timeline> create(
            const std::shared_ptr<ftk::Context>&,
            const std::string&,
            const Options& = Options());

        //! Create a new timeline from a file name and audio file name.
        //! The file name can point to an .otio file, movie file, or
        //! image sequence.
        TL_TIMELINE_API static std::shared_ptr<Timeline> create(
            const std::shared_ptr<ftk::Context>&,
            const std::string& fileName,
            const std::string& audioFilename,
            const Options& = Options());

        //! Get the context.
        TL_TIMELINE_API std::shared_ptr<ftk::Context> getContext() const;

        //! Get the OTIO timeline.
        TL_TIMELINE_API const OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline>& getOTIOTimeline() const;

        //! Get the file path.
        TL_TIMELINE_API const ftk::Path& getPath() const;

        //! Get the audio file path.
        TL_TIMELINE_API const ftk::Path& getAudioPath() const;

        //! Get the timeline options.
        TL_TIMELINE_API const Options& getOptions() const;

        //! Get the memory for the given media reference.
        TL_TIMELINE_API std::vector<ftk::MemFile> getMem(
            const OTIO_NS::MediaReference*);

        //! Get how many video requests the timeline keeps in flight.
        //!
        //! Twice the decoding threads: enough that a thread finishing a frame
        //! always has another waiting, without queueing work that a seek
        //! would only throw away.
        TL_TIMELINE_API size_t getVideoRequestMax() const;

        //! Get how many sequence frames the timeline decodes at once.
        TL_TIMELINE_API size_t getReadThreadCount() const;

        //! Get the paths of the media in the timeline.
        //!
        //! A bundle's media are byte ranges rather than files on disk, so a
        //! caller that wants one of them read cannot open its path. These
        //! name the media to getMediaInfo() and readMedia() instead, which
        //! keeps the reading on the side that knows where the bytes are.
        TL_TIMELINE_API std::vector<ftk::Path> getMediaPaths() const;

        //! Get the information for one of the media in the timeline.
        TL_TIMELINE_API bool getMediaInfo(
            const ftk::Path&,
            IOInfo&,
            const IOOptions& = IOOptions());

        //! \name Media Frame Numbers
        //!
        //! A timeline time is not a frame number. A clip can be trimmed, so
        //! that its first frame is not the media's first frame, and a sequence
        //! read with frames skipped is only as long as the frames it has.
        //! These convert between the two using the clip at the given time,
        //! which is the clip the caller is looking at.
        ///@{

        //! The media time that names the frame shown at a timeline time.
        //!
        //! This is the time to show someone watching, whatever units they
        //! read it in: it matches the file on disk, where the timeline's own
        //! time only counts off the frames that are being played.
        TL_TIMELINE_API std::optional<OTIO_NS::RationalTime> getMediaTime(
            const OTIO_NS::RationalTime&);

        //! The timeline time that shows the given media time, taking the clip
        //! from the given time.
        TL_TIMELINE_API std::optional<OTIO_NS::RationalTime> getTimelineTime(
            const OTIO_NS::RationalTime&,
            const OTIO_NS::RationalTime& mediaTime);

        //! The frame number the media gives to a timeline time.
        TL_TIMELINE_API std::optional<int64_t> getMediaFrame(
            const OTIO_NS::RationalTime&);

        //! The timeline time that reads the given media frame number, taking
        //! the clip from the given time.
        //!
        //! A frame the media does not have snaps as the media requires, so
        //! there is always an answer for a clip that was found.
        TL_TIMELINE_API std::optional<OTIO_NS::RationalTime> getMediaFrameTime(
            const OTIO_NS::RationalTime&,
            int64_t frame);

        //! Whether media times increase over the whole timeline, which is
        //! what makes them worth showing in place of it.
        //!
        //! They do when every video clip reads the same media and takes a
        //! later part of it than the one before: one file played through, in
        //! one piece or in the runs a sparse sequence is cut into. Cutting
        //! between media, or playing the same media twice, restarts the
        //! numbering.
        TL_TIMELINE_API bool isMediaTimeContinuous() const;

        //! The whole correspondence between the timeline's times and the
        //! media's, for keeping what is said about a frame with the frame.
        //! No pieces when media times are not continuous, when the media
        //! does not run at the timeline's rate, or when the times are the
        //! same already.
        TL_TIMELINE_API MediaTimeMap getMediaTimeMap();

        ///@}

        //! Read one frame of one of the media in the timeline.
        //!
        //! On a timeline with no thread the future comes back resolved.
        TL_TIMELINE_API std::future<VideoData> readMedia(
            const ftk::Path&,
            const OTIO_NS::RationalTime&,
            const IOOptions& = IOOptions());

        //! Read audio from one of the media in the timeline.
        TL_TIMELINE_API std::future<AudioData> readMediaAudio(
            const ftk::Path&,
            const OTIO_NS::TimeRange&,
            const IOOptions& = IOOptions());

        //! Read audio of a clip in the timeline, its active media, over a
        //! range of the timeline in seconds from its start: the clip's
        //! sound alone, as an audio track's waveform draws it.
        TL_TIMELINE_API std::future<AudioData> readClipAudio(
            const OTIO_NS::Clip*,
            const OTIO_NS::TimeRange&,
            const IOOptions& = IOOptions());

        //! \name Media References
        ///
        //! Clips may carry several media references, for example a proxy and
        //! a full resolution version of the same media, and one of them is
        //! active at a time. Which one is active is tracked here rather than
        //! written back to the OTIO timeline, so that the timeline can be read
        //! by the request thread without locking.
        ///@{

        //! Get the media reference keys used anywhere in the timeline, sorted
        //! and without duplicates.
        TL_TIMELINE_API std::vector<std::string> getMediaReferenceKeys() const;

        //! Get the media reference key applied to the whole timeline. An empty
        //! key, the default, leaves every clip on the media reference that
        //! OTIO has active.
        TL_TIMELINE_API std::string getMediaReferenceKey() const;

        //! Set the media reference key for the whole timeline. Clips that have
        //! no media reference with this key fall back to
        //! OTIO_NS::Clip::default_media_key, and then to the media reference
        //! OTIO has active.
        //!
        //! The change applies to media read after it; the caller is
        //! responsible for discarding anything already read, for example with
        //! Player::clearCache().
        TL_TIMELINE_API void setMediaReferenceKey(const std::string&);

        //! Get the media reference key applied to the given clip, which may be
        //! empty. This is the key set for the clip alone, not the timeline
        //! wide key it falls back to.
        TL_TIMELINE_API std::string getMediaReferenceKey(const OTIO_NS::Clip*) const;

        //! Set the media reference key for a single clip, overriding the
        //! timeline wide key. An empty key returns the clip to the timeline
        //! wide key.
        TL_TIMELINE_API void setMediaReferenceKey(
            const OTIO_NS::Clip*,
            const std::string&);

        //! Get the media reference a clip is read from, honoring the keys set
        //! above.
        TL_TIMELINE_API OTIO_NS::MediaReference* getMediaReference(
            const OTIO_NS::Clip*) const;

        ///@}

        //! \name Information
        ///@{

        //! Get the time range.
        TL_TIMELINE_API const OTIO_NS::TimeRange& getTimeRange() const;

        //! Get the duration.
        TL_TIMELINE_API OTIO_NS::RationalTime getDuration() const;

        //! Get the I/O information. This information is retrieved from
        //! the first clip in the timeline.
        //!
        //! The video information follows the media reference the clip is
        //! being read from, so that it describes the media on screen rather
        //! than the media that was active when the timeline was read.
        TL_TIMELINE_API const IOInfo& getIOInfo() const;

        //! Get the first error encountered while reading, or an empty
        //! string. Errors are also sent to the log.
        TL_TIMELINE_API std::string getReadError() const;

        //! Get the number of errors encountered while reading. The count
        //! is a lower bound; errors from readers that have been evicted
        //! from the internal cache may not be included.
        TL_TIMELINE_API size_t getReadErrorCount() const;

        ///@}

        //! \name Video and Audio
        ///@{

        //! Get video. "skippable" says an image sequence frame may be given
        //! up on while playing, when it cannot be read before the playhead
        //! passes it: it then resolves with VideoData::declined set and no
        //! image. The player asks that way, and asks again if it needs to; a
        //! caller that asks once, for a still or a preview, leaves it false.
        //! While playing and skipping frames (not with every frame played),
        //! such a request is also served before the skippable ones, for movies
        //! as for sequences. Movie readers give up on frames the playhead has
        //! passed either way.
        TL_TIMELINE_API VideoRequest getVideo(
            const OTIO_NS::RationalTime&,
            const IOOptions& = IOOptions(),
            bool skippable = false);

        //! Get audio.
        TL_TIMELINE_API AudioRequest getAudio(
            double seconds,
            const IOOptions& = IOOptions());

        //! Cancel requests.
        TL_TIMELINE_API void cancelRequests(const std::vector<uint64_t>&);

        //! Set the time requests are served nearest to. Video requests at
        //! and ahead of it, in the direction given, are served first, nearest
        //! first; those behind it after, in order of time. Without it they
        //! are served in the order they were made. The readers hear it too,
        //! and while the playhead is moving decode what can still reach the
        //! screen; see IVideoRead::setPlayhead(). "rate" is how many frames
        //! a second the playhead moves while playing, which image sequences
        //! use to skip the frames they cannot decode in time. It is zero when
        //! the playhead stands still: the frame there is then decoded with
        //! more than one thread.
        //! Sequence frames are only given up on for requests made as
        //! skippable, and while "playing" is set the other requests are
        //! served before those; see getVideo().
        TL_TIMELINE_API void setRequestPriority(
            const OTIO_NS::RationalTime&,
            bool reverse = false,
            bool playing = false,
            double rate = 0.0);

        //! Close the readers, which hold the decoders and what they have
        //! decoded. The next read opens them again, while the timeline
        //! itself stays open.
        TL_TIMELINE_API void closeReaders();

        ///@}

        //! Get the number of objects currenty instantiated.
        TL_TIMELINE_API static size_t getObjectCount();

    private:
        //! What is needed to convert between timeline time and media time for
        //! the clip at a time.
        struct MediaAt
        {
            std::shared_ptr<SeqDecode> seq;
            OTIO_NS::TimeRange rangeInParent;
            OTIO_NS::TimeRange trimmedRange;
            double rate = 0.0;
        };
        std::optional<MediaAt> _mediaAt(const OTIO_NS::RationalTime&);
        std::optional<MediaAt> _mediaFrom(
            const OTIO_NS::Clip*,
            const OTIO_NS::TimeRange& rangeInParent);
        std::vector<MediaAt> _mediaAll();
        OTIO_NS::RationalTime _toMediaTime(
            const MediaAt&,
            const OTIO_NS::RationalTime&) const;
        OTIO_NS::RationalTime _fromMediaTime(const MediaAt&, int64_t frame) const;

        // Find a media reference by its resolved path.
        OTIO_NS::MediaReference* _findMedia(const ftk::Path&);
        // Get the sequence for a media reference, or null when the format is
        // not read as a sequence of stateless files: a movie carries a
        // demuxer position and keeps its own reader.
        std::shared_ptr<SeqDecode> _getSeqDecode(
            const OTIO_NS::MediaReference*,
            const IOOptions&);
        // Get one half of the information for a media reference, from
        // whichever of the decoder or the reader provides it.
        bool _getVideoIOInfo(
            const OTIO_NS::MediaReference*,
            const IOOptions&,
            IOInfo&);
        bool _getAudioIOInfo(
            const OTIO_NS::MediaReference*,
            const IOOptions&,
            IOInfo&);
        // Get both halves, merged. Callers that want only one half should ask
        // for it: asking for both opens both readers.
        bool _getIOInfo(
            const OTIO_NS::MediaReference*,
            const IOOptions&,
            IOInfo&);
        // Get the reader for one half of a media reference. Video and audio
        // are separate readers and separately cached, so a reference that is
        // read for only one of them costs only that one.
        std::shared_ptr<IVideoRead> _getVideoRead(
            const OTIO_NS::Clip*,
            const IOOptions&);
        std::shared_ptr<IVideoRead> _getVideoRead(
            const OTIO_NS::MediaReference*,
            const IOOptions&);
        std::shared_ptr<IAudioRead> _getAudioRead(
            const OTIO_NS::Clip*,
            const IOOptions&);
        std::shared_ptr<IAudioRead> _getAudioRead(
            const OTIO_NS::MediaReference*,
            const IOOptions&);
        std::future<VideoData> _readVideo(
            const OTIO_NS::Clip*,
            const OTIO_NS::RationalTime&,
            const IOOptions&,
            std::string* path = nullptr,
            std::shared_ptr<IVideoRead>* read = nullptr,
            OTIO_NS::RationalTime* mediaTime = nullptr,
            uint64_t requestId = 0,
            bool skippable = false);
        std::future<AudioData> _readAudio(
            const OTIO_NS::Clip*,
            const OTIO_NS::TimeRange&,
            const IOOptions&);

        bool _getVideoInfo(const OTIO_NS::Composable*);
        bool _getAudioInfo(const OTIO_NS::Composable*);
        void _getCanvas();

        float _transitionValue(double frame, double in, double out) const;

        void _tick();
        void _requests();
        void _finishRequests();

        FTK_PRIVATE();
    };
}
