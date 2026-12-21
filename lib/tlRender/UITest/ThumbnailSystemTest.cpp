// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/UITest/ThumbnailSystemTest.h>

#include <tlRender/UI/ThumbnailSystem.h>

#include <tlRender/IO/System.h>
#if defined(TLRENDER_FFMPEG_PLUGIN)
#include <tlRender/IO/FFmpegCmd.h>
#endif // TLRENDER_FFMPEG_PLUGIN

#include <tlRender/Timeline/Timeline.h>
#include <tlRender/Timeline/Util.h>

#include <opentimelineio/clip.h>

#include <ftk/Core/Assert.h>
#include <ftk/Core/Context.h>
#include <ftk/Core/FileIO.h>
#include <ftk/Core/Format.h>
#include <ftk/Core/LogSystem.h>
#include <ftk/Core/ObservableList.h>
#include <ftk/Core/Time.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <thread>

#include <ftk/Core/Image.h>
#include <ftk/Core/Path.h>
#include <ftk/Core/String.h>

namespace tl
{
    namespace ui_tests
    {
        ThumbnailSystemTest::ThumbnailSystemTest(const std::shared_ptr<ftk::Context>& context) :
            ITest(context, "ui_tests::ThumbnailSystemTest")
        {}

        std::shared_ptr<ThumbnailSystemTest> ThumbnailSystemTest::create(const std::shared_ptr<ftk::Context>& context)
        {
            return std::shared_ptr<ThumbnailSystemTest>(new ThumbnailSystemTest(context));
        }

        void ThumbnailSystemTest::run()
        {
            _gapSeq();
            _seqFrame();
            _overwritten();
            _separateAudio();
            _timelineCache();
            _clipRequests();
            _unreadable();
            auto thumbnailSystem = _context->getSystem<ui::ThumbnailSystem>();
            const std::vector<ftk::Path> paths =
            {
                ftk::Path(TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0001.jpg"),
#if defined(TLRENDER_FFMPEG_PLUGIN)
                ftk::Path(TLRENDER_SAMPLE_DATA, "BART_2021-02-07.m4v"),
                ftk::Path(TLRENDER_SAMPLE_DATA, "MovieAndSeq.otio"),
                ftk::Path(TLRENDER_SAMPLE_DATA, "TransitionGap.otio"),
#endif // TLRENDER_FFMPEG_PLUGIN
#if defined(TLRENDER_FFMPEG_PLUGIN)
                ftk::Path(TLRENDER_SAMPLE_DATA, "SingleClip.otioz"),
#endif // TLRENDER_FFMPEG_PLUGIN
                ftk::Path(TLRENDER_SAMPLE_DATA, "SingleClipSeq.otioz"),
                ftk::Path(TLRENDER_SAMPLE_DATA, "StreamedSeq.otioz"),
                ftk::Path(TLRENDER_SAMPLE_DATA, "MixedSeq.otioz")
            };
            for (const auto& path : paths)
            {
                std::vector<ui::InfoRequest> infoRequests;
                std::vector<ui::ThumbnailRequest> thumbnailRequests;
                std::vector<ui::WaveformRequest> waveformRequests;
                bool mediaReadable = false;
                try
                {
                    auto timeline = Timeline::create(_context, path);
                    for (const auto& clip : timeline->getOTIOTimeline()->find_clips())
                    {
                        const auto mediaPath = getPath(
                            clip->media_reference(),
                            timeline->getPath().getDir(),
                            ftk::PathOptions());
                        // Named by the timeline it lives in, so that media
                        // held as byte ranges in a bundle is reachable.
                        const auto& timelinePath = timeline->getPath();
                        // A bundle opens whatever its media is, so the
                        // requests can be made either way; only a build with
                        // the media's format can answer them.
                        mediaReadable |= _context->getSystem<ReadSystem>()->
                            getPlugin(mediaPath) != nullptr;
                        infoRequests.push_back(thumbnailSystem->getInfo(
                            timelinePath,
                            mediaPath));
                        thumbnailRequests.push_back(thumbnailSystem->getThumbnail(
                            timelinePath,
                            mediaPath,
                            100));
                        waveformRequests.push_back(thumbnailSystem->getWaveform(
                            timelinePath,
                            mediaPath,
                            ftk::Size2I(200, 100)));
                    }
                }
                catch (const std::exception& e)
                {
                    _error(e.what());
                }
                // Draining the futures is not enough: media named inside a
                // bundle has to actually come back, since reaching it is the
                // whole point of naming the timeline as well.
                size_t infoCount = 0;
                for (auto& request : infoRequests)
                {
                    const auto info = request.future.get();
                    if (!info.video.empty() || info.audio.channelCount > 0)
                    {
                        ++infoCount;
                    }
                }
                FTK_CHECK(!mediaReadable || infoCount > 0);
                size_t thumbnailCount = 0;
                for (auto& request : thumbnailRequests)
                {
                    const auto thumbnail = request.future.get();
                    if (thumbnail)
                    {
                        ++thumbnailCount;
                    }
                }
#if defined(TLRENDER_FFMPEG)
                FTK_CHECK(!mediaReadable || thumbnailCount > 0);
#else // TLRENDER_FFMPEG
                // Without FFmpeg there is no scaler and no thumbnails;
                // the requests still answer, with nothing.
                FTK_CHECK(0 == thumbnailCount);
#endif // TLRENDER_FFMPEG
                for (auto& request : waveformRequests)
                {
                    const auto waveform = request.future.get();
                }
            }
        }

        namespace
        {
            ftk::Path mediaPathFor(const std::shared_ptr<Timeline>& timeline)
            {
                return getPath(
                    timeline->getOTIOTimeline()->find_clips()[0]->media_reference(),
                    timeline->getPath().getDir(),
                    ftk::PathOptions());
            }
        }

        void ThumbnailSystemTest::_separateAudio()
        {
#if defined(TLRENDER_FFMPEG_PLUGIN)
            // A movie opened with an audio file chosen alongside it. Nothing
            // in the movie records the audio, so a request that does not name
            // it is about a timeline with no audio, and gets no waveform.
            const ftk::Path videoPath(TLRENDER_SAMPLE_DATA, "BART_2021-02-07.m4v");
            const ftk::Path audioPath(TLRENDER_SAMPLE_DATA, "AudioToneStereo.wav");
            ftk::Path audioMediaPath;
            try
            {
                auto timeline = Timeline::create(_context, videoPath, audioPath);
                for (const auto& clip : timeline->getOTIOTimeline()->find_clips())
                {
                    const auto mediaPath = getPath(
                        clip->media_reference(),
                        timeline->getPath().getDir(),
                        ftk::PathOptions());
                    if (mediaPath.getFileName() == audioPath.getFileName())
                    {
                        audioMediaPath = mediaPath;
                    }
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
                return;
            }
            FTK_CHECK(!audioMediaPath.isEmpty());

            auto thumbnailSystem = _context->getSystem<ui::ThumbnailSystem>();
            auto info = thumbnailSystem->getInfo(
                videoPath,
                audioMediaPath,
                IOOptions(),
                audioPath).future.get();
            FTK_CHECK(info.audio.channelCount > 0);

            auto waveform = thumbnailSystem->getWaveform(
                videoPath,
                audioMediaPath,
                ftk::Size2I(200, 100),
                std::nullopt,
                IOOptions(),
                audioPath).future.get();
            FTK_CHECK(waveform != nullptr);
#endif // TLRENDER_FFMPEG_PLUGIN
        }

        void ThumbnailSystemTest::_timelineCache()
        {
            // Thumbnails of one file after another keep the last few files
            // open and no more: sixteen, the thumbnail system's limit. It
            // was one (DJV #873), when a kept timeline held its decoders;
            // a reader closes those itself when idle now, and with one kept
            // a timeline of many clips opened a file for every thumbnail.
            const size_t ioCacheMax = 16;
            const ftk::Path a(TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0001.jpg");
            const ftk::Path b(TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0002.jpg");
            if (!_context->getSystem<ReadSystem>()->getPlugin(a))
            {
                return;
            }
            // The thread lets go of what it read from after answering, so
            // the count is given a moment to settle.
            const auto settle = [](size_t count)
                {
                    const auto start = std::chrono::steady_clock::now();
                    while (Timeline::getObjectCount() != count &&
                        std::chrono::steady_clock::now() - start < std::chrono::seconds(2))
                    {
                        std::this_thread::sleep_for(std::chrono::milliseconds(10));
                    }
                    return Timeline::getObjectCount();
                };
            auto thumbnailSystem = _context->getSystem<ui::ThumbnailSystem>();
            const size_t count = Timeline::getObjectCount();
            thumbnailSystem->getThumbnail(a, 16).future.get();
            const size_t open = settle(count + 1);
            FTK_CHECK(open <= count + 1);
            thumbnailSystem->getThumbnail(b, 16).future.get();
            FTK_CHECK(open + 1 == settle(open + 1));
            // One more than the limit, each a file of its own: the first
            // is let go of.
            for (size_t i = 3; i <= ioCacheMax + 1; ++i)
            {
                const ftk::Path path(
                    TLRENDER_SAMPLE_DATA,
                    ftk::Format("Seq/BART_2021-02-07.{0}.jpg").arg(static_cast<int>(i), 4, '0'));
                thumbnailSystem->getThumbnail(path, 16).future.get();
            }
            // The timelines the earlier cases left in the cache are let go
            // of too, so the count is bounded rather than exact: no more
            // than the limit on top of what was there, and at least the
            // limit, since the last sixteen are kept.
            const auto start = std::chrono::steady_clock::now();
            while (Timeline::getObjectCount() > count + ioCacheMax &&
                std::chrono::steady_clock::now() - start < std::chrono::seconds(2))
            {
                std::this_thread::sleep_for(std::chrono::milliseconds(10));
            }
            const size_t kept = Timeline::getObjectCount();
            _print(ftk::Format("Timelines before: {0}, after {1} files: {2}").
                arg(count).
                arg(ioCacheMax + 1).
                arg(kept));
            FTK_CHECK(kept <= count + ioCacheMax);
            FTK_CHECK(kept >= ioCacheMax);
        }

        void ThumbnailSystemTest::_clipRequests()
        {
            // The timeline widget asks about each clip of a timeline, with
            // the clip's name as the USD camera. All of them are answered
            // from one open timeline: each used to open it again, which for
            // a large bundle is seconds apiece.
            const ftk::Path path(TLRENDER_SAMPLE_DATA, "SingleClipSeq.otioz");
            std::vector<ftk::Path> mediaPaths;
            try
            {
                // The video clips: those are what the camera is set for.
                auto timeline = Timeline::create(_context, path);
                for (const auto& track : timeline->getOTIOTimeline()->video_tracks())
                {
                    for (const auto& clip : track->find_clips())
                    {
                        mediaPaths.push_back(getPath(
                            clip->media_reference(),
                            timeline->getPath().getDir(),
                            ftk::PathOptions()));
                    }
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
                return;
            }
            FTK_CHECK(!mediaPaths.empty());
            if (mediaPaths.empty() ||
                !_context->getSystem<ReadSystem>()->getPlugin(mediaPaths[0]))
            {
                return;
            }

            // Count the opens by what the timeline logs when it is created.
            auto logSystem = _context->getLogSystem();
            size_t opens = 0;
            auto logObserver = ftk::ListObserver<ftk::LogItem>::create(
                logSystem->observeLogItems(),
                [&opens, &path](const std::vector<ftk::LogItem>& value)
                {
                    for (const auto& item : value)
                    {
                        if ("tl::Timeline::_init" == item.prefix &&
                            path.get() == item.message)
                        {
                            ++opens;
                        }
                    }
                });
            logSystem->tick();
            opens = 0;

            // In the order the timeline widget asks: the information first,
            // and the thumbnails once it has come back. Asked for at once,
            // two threads can both find nothing open and both open it, which
            // is allowed.
            auto thumbnailSystem = _context->getSystem<ui::ThumbnailSystem>();
            const std::vector<std::string> cameras = { "A", "B", "C" };
            std::vector<ui::InfoRequest> infoRequests;
            for (const auto& mediaPath : mediaPaths)
            {
                for (const auto& camera : cameras)
                {
                    IOOptions options;
                    options["USD/CameraName"] = camera;
                    infoRequests.push_back(thumbnailSystem->getInfo(
                        path, mediaPath, options));
                }
            }
            for (auto& request : infoRequests)
            {
                FTK_CHECK(!request.future.get().video.empty());
            }
            std::vector<ui::ThumbnailRequest> thumbnailRequests;
            for (const auto& mediaPath : mediaPaths)
            {
                for (const auto& camera : cameras)
                {
                    IOOptions options;
                    options["USD/CameraName"] = camera;
                    thumbnailRequests.push_back(thumbnailSystem->getThumbnail(
                        path, mediaPath, 16, std::nullopt, options));
                }
            }
            for (auto& request : thumbnailRequests)
            {
                request.future.get();
            }
            logSystem->tick();
            _print(ftk::Format("Timeline opens for {0} requests: {1}").
                arg(infoRequests.size() + thumbnailRequests.size()).
                arg(opens));
            FTK_CHECK(1 == opens);
        }

        void ThumbnailSystemTest::_unreadable()
        {
            // A file with a movie's name that is not one, as a render
            // still being written is not one yet: it has no thumbnail, and
            // nothing is said about it. The error is for whoever opens the
            // file, and a file browser asks every file in the folder
            // (DJV #1005: with FFmpeg installed, ffprobe's error was logged
            // for each).
#if defined(TLRENDER_FFMPEG_PLUGIN)
            const ftk::Path path(ftk::fromFileSystem(
                _getTempDir() / "ThumbUnreadable.mov"));
            {
                auto io = ftk::FileIO::create(path.get(), ftk::FileMode::Write);
                io->write("This is not a movie.\n");
            }
            if (!_context->getSystem<ReadSystem>()->getPlugin(path))
            {
                return;
            }
            _print(ftk::Format("ffprobe: \"{0}\"").arg(ffmpeg_cmd::findCommand("ffprobe")));

            auto logSystem = _context->getLogSystem();
            std::vector<std::string> errors;
            auto logObserver = ftk::ListObserver<ftk::LogItem>::create(
                logSystem->observeLogItems(),
                [&errors](const std::vector<ftk::LogItem>& value)
                {
                    for (const auto& item : value)
                    {
                        if (ftk::LogType::Error == item.type)
                        {
                            errors.push_back(ftk::getLabel(item));
                        }
                    }
                });
            logSystem->tick();
            errors.clear();

            auto thumbnailSystem = _context->getSystem<ui::ThumbnailSystem>();
            auto infoRequest = thumbnailSystem->getInfo(path);
            FTK_CHECK(infoRequest.future.get().video.empty());
            auto thumbnailRequest = thumbnailSystem->getThumbnail(path, 64);
            FTK_CHECK(!thumbnailRequest.future.get());
            logSystem->tick();
            for (const auto& error : errors)
            {
                _print(error);
            }
            FTK_CHECK(errors.empty());

            // Opened, it says why.
            std::string error;
            try
            {
                Timeline::create(_context, path);
            }
            catch (const std::exception& e)
            {
                error = e.what();
            }
            _print(error);
            FTK_CHECK(error.find("ThumbUnreadable.mov") != std::string::npos);
#endif // TLRENDER_FFMPEG_PLUGIN
        }

        void ThumbnailSystemTest::_overwritten()
        {
            // A file written again under the same name is different media,
            // and the thumbnail of what used to be there is not a thumbnail
            // of it: an export run twice showed the picture of the first run
            // (DJV #884).
            auto readSystem = _context->getSystem<ReadSystem>();
            auto writeSystem = _context->getSystem<WriteSystem>();
            const ftk::Path path(ftk::fromFileSystem(
                _getTempDir() / "ThumbOverwritten.png"));
            auto writePlugin = writeSystem->getPlugin(path);
            if (!writePlugin || !readSystem->getPlugin(path))
            {
                return;
            }
            IOInfo writeInfo;
            writeInfo.video.push_back(writePlugin->getInfo(
                ftk::ImageInfo(ftk::Size2I(16, 16), ftk::ImageType::RGB_U8)));

            auto thumbnailSystem = _context->getSystem<ui::ThumbnailSystem>();
            std::vector<int> values;
            for (int value : { 60, 180 })
            {
                {
                    auto write = writeSystem->write(path, writeInfo);
                    auto image = ftk::Image::create(writeInfo.video[0]);
                    std::memset(image->getData(), value, image->getByteCount());
                    write->writeVideo(OTIO_NS::RationalTime(0.0, 24.0), image);
                }
                // The file systems that keep whole seconds would otherwise
                // give both writes the same time.
                ftk::sleep(std::chrono::milliseconds(1100));
                auto request = thumbnailSystem->getThumbnail(path, 16);
                auto image = request.future.get();
                // Thumbnails are scaled with FFmpeg; without it every request
                // is cancelled and there is no thumbnail to be stale.
#if defined(TLRENDER_FFMPEG)
                FTK_CHECK(image);
                values.push_back(image->getData()[0]);
                _print(ftk::Format("Thumbnail of {0}: {1}").
                    arg(value).arg(values.back()));
#else // TLRENDER_FFMPEG
                FTK_CHECK(!image);
#endif // TLRENDER_FFMPEG
            }
#if defined(TLRENDER_FFMPEG)
            FTK_CHECK(values[0] != values[1]);
#endif // TLRENDER_FFMPEG
        }

        void ThumbnailSystemTest::_seqFrame()
        {
            // A thumbnail is of the file it names. One frame of a sequence,
            // asked for on its own, must not be expanded into the sequence it
            // belongs to: every frame in a directory would come back as the
            // first one, which is what a directory listed without sequences
            // asks for.
            auto readSystem = _context->getSystem<ReadSystem>();
            auto writeSystem = _context->getSystem<WriteSystem>();
            const auto framePath = [this](int64_t frame)
                {
                    return ftk::Path(ftk::fromFileSystem(_getTempDir() /
                        ftk::Format("ThumbFrame.000{0}.png").arg(frame).str()));
                };
            auto writePlugin = writeSystem->getPlugin(framePath(1));
            if (!writePlugin || !readSystem->getPlugin(framePath(1)))
            {
                return;
            }
            IOInfo writeInfo;
            writeInfo.video.push_back(writePlugin->getInfo(
                ftk::ImageInfo(ftk::Size2I(16, 16), ftk::ImageType::RGB_U8)));
            {
                auto write = writeSystem->write(framePath(1), writeInfo);
                for (int64_t frame = 1; frame <= 4; ++frame)
                {
                    auto image = ftk::Image::create(writeInfo.video[0]);
                    // Every frame a different value, so that a thumbnail of
                    // the wrong frame cannot pass for the right one.
                    std::memset(
                        image->getData(),
                        static_cast<int>(frame * 60),
                        image->getByteCount());
                    write->writeVideo(
                        OTIO_NS::RationalTime(static_cast<double>(frame), 24.0),
                        image);
                }
            }

            auto thumbnailSystem = _context->getSystem<ui::ThumbnailSystem>();
            std::vector<int> values;
            for (int64_t frame : { 1, 3 })
            {
                const ftk::Path path = framePath(frame);
                // The frame is parsed out of the name, but no range is
                // stated: this is the path a directory listing hands over
                // when it is not collapsing sequences.
                FTK_CHECK(path.hasNum());
                FTK_CHECK(!path.isSeq());
                auto request = thumbnailSystem->getThumbnail(path, 16);
                auto image = request.future.get();
#if defined(TLRENDER_FFMPEG)
                FTK_CHECK(image);
                values.push_back(image->getData()[0]);
                _print(ftk::Format("Frame {0} thumbnail: {1}").
                    arg(frame).arg(values.back()));
#else // TLRENDER_FFMPEG
                FTK_CHECK(!image);
#endif // TLRENDER_FFMPEG
            }
#if defined(TLRENDER_FFMPEG)
            FTK_CHECK(values[0] != values[1]);
#endif // TLRENDER_FFMPEG
        }

        void ThumbnailSystemTest::_gapSeq()
        {
            // A sequence with a gap, opened over a range wider than the
            // frames on disk. Which times give a thumbnail has to match which
            // frames are actually there.
            auto readSystem = _context->getSystem<ReadSystem>();
            auto writeSystem = _context->getSystem<WriteSystem>();
            const ftk::Path path(
                ftk::fromFileSystem(_getTempDir() / "ThumbGap.0001.png"));
            auto writePlugin = writeSystem->getPlugin(path);
            if (!writePlugin || !readSystem->getPlugin(path))
            {
                return;
            }
            IOInfo writeInfo;
            writeInfo.video.push_back(writePlugin->getInfo(
                ftk::ImageInfo(ftk::Size2I(16, 16), ftk::ImageType::RGB_U8)));
            const std::vector<int64_t> onDisk = { 1, 2, 3, 5 };
            {
                auto write = writeSystem->write(path, writeInfo);
                for (int64_t frame : onDisk)
                {
                    write->writeVideo(
                        OTIO_NS::RationalTime(static_cast<double>(frame), 24.0),
                        ftk::Image::create(writeInfo.video[0]));
                }
            }

            ftk::Path wide(path);
            wide.setFrames(ftk::RangeI64(1, 25));
            Options options;
            auto timeline = Timeline::create(_context, wide, options);
            FTK_CHECK(25 == timeline->getTimeRange().duration().value());

            auto thumbnailSystem = _context->getSystem<ui::ThumbnailSystem>();
            const auto mediaPath = mediaPathFor(timeline);

            // Which frames readMedia gives an image for, which is the call
            // the thumbnail system makes. Splits a fault in the read from one
            // in the thumbnail cache above it.
            {
                std::vector<std::string> direct;
                for (int64_t frame = 1; frame <= 25; ++frame)
                {
                    auto r = timeline->readMedia(
                        mediaPath,
                        OTIO_NS::RationalTime(static_cast<double>(frame), 24.0));
                    bool image = false;
                    try
                    {
                        image = r.valid() && r.get().image != nullptr;
                    }
                    catch (const std::exception&)
                    {}
                    if (image)
                    {
                        direct.push_back(ftk::Format("{0}").arg(frame).str());
                    }
                }
                _print("readMedia images: " + ftk::join(direct, ','));
            }

            std::vector<ui::ThumbnailRequest> requests;
            for (int64_t frame = 1; frame <= 25; ++frame)
            {
                requests.push_back(thumbnailSystem->getThumbnail(
                    timeline->getPath(),
                    mediaPath,
                    16,
                    OTIO_NS::RationalTime(static_cast<double>(frame), 24.0)));
            }
            std::vector<int64_t> withImage;
            for (size_t i = 0; i < requests.size(); ++i)
            {
                if (requests[i].future.get())
                {
                    withImage.push_back(static_cast<int64_t>(i) + 1);
                }
            }
            _print("Thumbnails for frames: " + ftk::join(
                [&withImage]
                {
                    std::vector<std::string> out;
                    for (int64_t i : withImage)
                    {
                        out.push_back(ftk::Format("{0}").arg(i).str());
                    }
                    return out;
                }(), ','));

            // Frame 24 is the one to watch: at 24fps it is one second, which
            // is what the old unset-time marker of -1/-1 was worth. Comparing
            // times rescales them, so a request for it once read as "no time
            // given" and came back with the first frame.
#if defined(TLRENDER_FFMPEG)
            FTK_CHECK(onDisk == withImage);
#else // TLRENDER_FFMPEG
            FTK_CHECK(withImage.empty());
#endif // TLRENDER_FFMPEG
        }
    }
}