// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/TimelineTest/TimelineTest.h>

#include <tlRender/Timeline/Bundle.h>
#include <tlRender/Timeline/DetectCuts.h>
#include <tlRender/Timeline/OTIOCompat.h>
#include <tlRender/Timeline/OTIOVersion.h>
#include <tlRender/Timeline/Timeline.h>
#include <tlRender/Timeline/TimelinePrivate.h>
#include <tlRender/Timeline/Util.h>

#include <tlRender/IO/System.h>

#include <tlRender/IO/Plugin.h>
#include <tlRender/IO/SeqDecode.h>
#include <tlRender/IO/SeqIO.h>

#include <ftk/Core/Assert.h>
#include <ftk/Core/Context.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <ftk/Core/Format.h>
#include <ftk/Core/Path.h>
#include <ftk/Core/String.h>

#include <opentimelineio/clip.h>
#include <opentimelineio/externalReference.h>
#include <opentimelineio/gap.h>
#include <opentimelineio/imageSequenceReference.h>
#include <opentimelineio/marker.h>
#include <opentimelineio/timeline.h>
#include <opentimelineio/track.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <limits>
#include <map>
#include <regex>
#include <sstream>
#include <thread>

namespace tl
{
    namespace timeline_tests
    {
        namespace
        {
            // Whether any plugin can read the given sample media. Several of
            // these tests need real pixels or the resolution behind them, and
            // a build configured without image formats has neither.
            bool canRead(
                const std::shared_ptr<ftk::Context>& context,
                const std::string& fileName)
            {
                return context->getSystem<ReadSystem>()->getPlugin(
                    ftk::Path(TLRENDER_SAMPLE_DATA, fileName)) != nullptr;
            }
        }

        TimelineTest::TimelineTest(const std::shared_ptr<ftk::Context>& context) :
            ITest(context, "timeline_tests::TimelineTest")
        {}

        std::shared_ptr<TimelineTest> TimelineTest::create(const std::shared_ptr<ftk::Context>& context)
        {
            return std::shared_ptr<TimelineTest>(new TimelineTest(context));
        }

        void TimelineTest::run()
        {
            _enums();
            _options();
            _util();
            _transitions();
            _videoData();
            _timeline();
            _synchronous();
            _media();
            _readers();
            _memLifetime();
            _shutdown();
            _path();
            _seqOnDisk();
            _seqStartFrame();
            _seqRate();
            _detectCuts();
            _separateAudio();
            _spatial();
            _mediaReferences();
            _requestPriority();
            _pickRead();
            _markers();
            _otioCompat();
            _bundle();
        }

        void TimelineTest::_otioCompat()
        {
#if TLRENDER_OTIO_MARKER_COLOR
            // Written in the latest release's format: no schema newer than
            // that release's, marker colors named, and the exact colors
            // brought back on reading.
            const OTIO_NS::Color sky(.4, .7, 1.0, 1.0);
            OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> timeline(
                new OTIO_NS::Timeline("Compat"));
            OTIO_NS::SerializableObject::Retainer<OTIO_NS::Track> track(
                new OTIO_NS::Track);
            OTIO_NS::SerializableObject::Retainer<OTIO_NS::Clip> clip(
                new OTIO_NS::Clip(
                    "Clip",
                    nullptr,
                    OTIO_NS::TimeRange(
                        OTIO_NS::RationalTime(0.0, 24.0),
                        OTIO_NS::RationalTime(48.0, 24.0))));
            const OTIO_NS::TimeRange range(
                OTIO_NS::RationalTime(5.0, 24.0),
                OTIO_NS::RationalTime(1.0, 24.0));
            clip->markers().push_back(new OTIO_NS::Marker("Red", range, OTIO_NS::Color::red));
            clip->markers().push_back(new OTIO_NS::Marker("Sky", range, sky));
            clip->markers().push_back(new OTIO_NS::Marker(
                "Named", range, OTIO_NS::Color(.4, .7, 1.0, 1.0, "Sky")));
            clip->markers().push_back(new OTIO_NS::Marker("None", range, std::nullopt));
            track->append_child(clip);
            timeline->tracks()->append_child(track);
            timeline->tracks()->markers().push_back(new OTIO_NS::Marker("Stack", range, sky));

            OTIO_NS::ErrorStatus errorStatus;
            const std::string json = toOTIOJSONString(timeline.value, &errorStatus);
            FTK_CHECK(!OTIO_NS::is_error(errorStatus));
            const OTIO_NS::schema_version_map* versions = getOTIOWriteVersions();
            FTK_CHECK(versions);
            if (!versions)
                return;
            const std::regex schemaRegex("\"OTIO_SCHEMA\"\\s*:\\s*\"(\\w+)\\.(\\d+)\"");
            size_t schemas = 0;
            for (auto i = std::sregex_iterator(json.begin(), json.end(), schemaRegex);
                i != std::sregex_iterator();
                ++i)
            {
                // The time types are not in the map: they have had one
                // version.
                const std::string name = (*i)[1].str();
                const int version = std::stoi((*i)[2].str());
                const auto j = versions->find(name);
                if (j != versions->end())
                {
                    FTK_CHECK(version <= j->second);
                }
                else
                {
                    FTK_CHECK(
                        ("RationalTime" == name ||
                            "TimeRange" == name ||
                            "TimeTransform" == name) &&
                        1 == version);
                }
                ++schemas;
            }
            FTK_CHECK(schemas > 0);
            FTK_CHECK(json.find("\"Marker.2\"") != std::string::npos);
            FTK_CHECK(json.find("\"Color.") == std::string::npos);
            FTK_CHECK(json.find("\"CYAN\"") != std::string::npos);

            // The timeline written is not changed.
            FTK_CHECK(clip->markers()[1]->color() == sky);
            FTK_CHECK(clip->markers()[1]->color()->name().empty());
            FTK_CHECK(clip->markers()[1]->metadata().empty());

            auto read = [this](const std::string& json)
            {
                std::map<std::string, std::optional<OTIO_NS::Color> > out;
                OTIO_NS::ErrorStatus errorStatus;
                OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> timeline(
                    dynamic_cast<OTIO_NS::Timeline*>(
                        OTIO_NS::Timeline::from_json_string(json, &errorStatus)));
                FTK_CHECK(timeline && !OTIO_NS::is_error(errorStatus));
                if (!timeline)
                    return out;
                for (const auto& marker : timeline->tracks()->markers())
                {
                    out[marker->name()] = getOTIOMarkerColor(marker.value);
                }
                for (const auto& clip : timeline->find_clips())
                {
                    for (const auto& marker : clip->markers())
                    {
                        out[marker->name()] = getOTIOMarkerColor(marker.value);
                    }
                }
                return out;
            };
            auto colors = read(json);
            FTK_CHECK(5 == colors.size());
            FTK_CHECK(colors["Red"] == OTIO_NS::Color::red);
            FTK_CHECK(colors["Sky"] == sky);
            FTK_CHECK(colors["Named"] == sky);
            FTK_CHECK(!colors["None"].has_value());
            FTK_CHECK(colors["Stack"] == sky);

            // Another tool changing the name changes the color.
            const std::string changed = std::regex_replace(
                json,
                std::regex("\"CYAN\""),
                "\"RED\"");
            colors = read(changed);
            FTK_CHECK(colors["Sky"] == OTIO_NS::Color::red);
            FTK_CHECK(colors["Stack"] == OTIO_NS::Color::red);

            // The same to a file.
            const std::filesystem::path path =
                std::filesystem::temp_directory_path() / "TimelineTest_otioCompat.otio";
            FTK_CHECK(toOTIOJSONFile(timeline.value, ftk::fromFileSystem(path), &errorStatus));
            {
                std::ifstream f(path);
                std::stringstream ss;
                ss << f.rdbuf();
                FTK_CHECK(ss.str() == json);
            }
            std::filesystem::remove(path);
#endif // TLRENDER_OTIO_MARKER_COLOR
        }

        void TimelineTest::_bundle()
        {
            // A timeline in memory, its media found under the media folder
            // by the end of the paths an editor's machine gave them: two
            // files with the same name, and one not there.
            namespace fs = std::filesystem;
            const fs::path tmp = fs::temp_directory_path() / "TimelineTest_bundle";
            std::error_code ec;
            fs::remove_all(tmp, ec);
            const fs::path media = tmp / "media";
            for (const auto& shot : { "shot1", "shot2" })
            {
                fs::create_directories(media / shot);
                std::ofstream f(media / shot / "clip.mov", std::ios::binary);
                f << shot;
            }
            OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> timeline(
                new OTIO_NS::Timeline("Bundle"));
            OTIO_NS::SerializableObject::Retainer<OTIO_NS::Track> track(
                new OTIO_NS::Track);
            const std::vector<std::string> urls =
            {
                "D:\\project\\shot1\\clip.mov",
                "/Volumes/editor/project/shot2/clip.mov",
                "/Volumes/editor/project/shot3/other.mov"
            };
            for (const auto& url : urls)
            {
                track->append_child(new OTIO_NS::Clip(
                    "Clip",
                    new OTIO_NS::ExternalReference(url),
                    OTIO_NS::TimeRange(
                        OTIO_NS::RationalTime(0.0, 24.0),
                        OTIO_NS::RationalTime(24.0, 24.0))));
            }
            timeline->tracks()->append_child(track);

            const fs::path out = tmp / "out.otiod";
            size_t calls = 0;
            const BundleResult result = writeOTIODBundle(
                timeline.value,
                ftk::fromFileSystem(tmp),
                ftk::fromFileSystem(media),
                ftk::fromFileSystem(out),
                [&calls](double)
                {
                    ++calls;
                    return true;
                });
            FTK_CHECK(result.written);
            FTK_CHECK(result.error.empty());
            FTK_CHECK(3 == result.media);
            FTK_CHECK(1 == result.missing.size());
            FTK_CHECK(calls > 0);
            FTK_CHECK(fs::is_regular_file(out / "content.otio"));
            FTK_CHECK(fs::is_regular_file(out / "version.txt"));
            FTK_CHECK(fs::is_regular_file(out / "media" / "clip.mov"));
            FTK_CHECK(fs::is_regular_file(out / "media" / "clip 2.mov"));

            // The timeline given is not changed.
            const auto clips = timeline->find_clips();
            FTK_CHECK(3 == clips.size());
            if (3 == clips.size())
            {
                auto ref = dynamic_cast<OTIO_NS::ExternalReference*>(
                    clips[0]->media_reference());
                FTK_CHECK(ref && urls[0] == ref->target_url());
            }

            // The output is not written over.
            FTK_CHECK(!writeOTIODBundle(
                timeline.value,
                ftk::fromFileSystem(tmp),
                ftk::fromFileSystem(media),
                ftk::fromFileSystem(out)).written);

            // Relinked: pointing at the media by its path from the folder.
            const fs::path relinked = tmp / "relinked.otio";
            const BundleResult result2 = relinkOTIO(
                timeline.value,
                ftk::fromFileSystem(tmp),
                ftk::fromFileSystem(media),
                ftk::fromFileSystem(relinked));
            FTK_CHECK(result2.written);
            FTK_CHECK(1 == result2.missing.size());
            {
                std::ifstream f(relinked);
                std::stringstream ss;
                ss << f.rdbuf();
                FTK_CHECK(ss.str().find("\"shot1/clip.mov\"") != std::string::npos);
                FTK_CHECK(ss.str().find("\"shot2/clip.mov\"") != std::string::npos);
            }

            // Stopped: nothing left behind.
            const fs::path stopped = tmp / "stopped.otiod";
            const BundleResult result3 = writeOTIODBundle(
                timeline.value,
                ftk::fromFileSystem(tmp),
                ftk::fromFileSystem(media),
                ftk::fromFileSystem(stopped),
                [](double value) { return value < 0.0; });
            FTK_CHECK(!result3.written);
            FTK_CHECK("Cancelled" == result3.error);
            FTK_CHECK(!fs::exists(stopped));

            fs::remove_all(tmp, ec);
        }

        void TimelineTest::_markers()
        {
            // Markers as OTIO 0.15 to 0.18 write them, Marker.2. OTIO read
            // them by running the 1 to 2 upgrade, a rename of "range", as
            // well as the 2 to 3 one, which left them without a range and
            // the file unreadable; see etc/SuperBuild/OTIO-patch.
            try
            {
                const ftk::Path path(TLRENDER_SAMPLE_DATA, "Markers.otio");
                _print(ftk::Format("Path: {0}").arg(path.get()));
                auto timeline = Timeline::create(_context, path);
                std::map<std::string, OTIO_NS::TimeRange> ranges;
                for (const auto& child : timeline->getOTIOTimeline()->tracks()->children())
                {
                    auto track = dynamic_cast<OTIO_NS::Track*>(child.value);
                    if (!track)
                        continue;
                    for (const auto& marker : track->markers())
                    {
                        ranges[marker->name()] = marker->marked_range();
                    }
                    for (const auto& item : track->children())
                    {
                        if (auto i = dynamic_cast<OTIO_NS::Item*>(item.value))
                        {
                            for (const auto& marker : i->markers())
                            {
                                ranges[marker->name()] = marker->marked_range();
                            }
                        }
                    }
                }
                FTK_CHECK(8 == ranges.size());
                FTK_CHECK(ranges["Marker 0"] == OTIO_NS::TimeRange(
                    OTIO_NS::RationalTime(10.0, 30.0),
                    OTIO_NS::RationalTime(10.0, 30.0)));
                FTK_CHECK(ranges["Marker 7"] == OTIO_NS::TimeRange(
                    OTIO_NS::RationalTime(0.0, 44100.0),
                    OTIO_NS::RationalTime(132300.0, 44100.0)));
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }
        }

        void TimelineTest::_spatial()
        {
            // Unit-less coordinates are scaled to pixels by the media's own
            // resolution, so a build that cannot read the media has no scale
            // to apply and lays out a canvas of a few pixels.
            if (!canRead(_context, "SpatialLarge.png"))
            {
                _print("Skipped: no plugin reads the spatial media");
                return;
            }

            // The fixtures pair a 1920x1080 clip with a 640x360 one. The
            // expected boxes are what each set of OTIO spatial coordinates
            // works out to in image space, after being scaled from unit-less
            // coordinates to pixels, flipped from Y-up to Y-down, and moved so
            // the canvas starts at the origin.
            const ftk::Box2F full(ftk::V2F(0.F, 0.F), ftk::V2F(1920.F, 1080.F));
            struct Case
            {
                std::string fileName;
                ftk::Size2I canvasSize;
                ftk::Box2F first;
                ftk::Box2F second;
            };
            const std::vector<Case> cases =
            {
                // The same box written three different ways. All three must
                // give the same result, and both clips must fill the canvas
                // whatever resolution they were rendered at.
                { "SpatialCoordinates.otio", ftk::Size2I(1920, 1080), full, full },
                { "SpatialCoordinatesUnits.otio", ftk::Size2I(1920, 1080), full, full },
                { "SpatialCoordinatesCentered.otio", ftk::Size2I(1920, 1080), full, full },

                // Side by side on a wider canvas.
                { "SpatialCoordinatesSideBySide.otio", ftk::Size2I(3840, 1080),
                  full,
                  ftk::Box2F(ftk::V2F(1920.F, 0.F), ftk::V2F(3840.F, 1080.F)) },

                // OTIO is Y-up, so "Upper" ends up at the top of the canvas
                // and "Lower", the first clip, at the bottom.
                { "SpatialCoordinatesOffsetY.otio", ftk::Size2I(1920, 2160),
                  ftk::Box2F(ftk::V2F(0.F, 1080.F), ftk::V2F(1920.F, 2160.F)),
                  full }
            };

            for (const auto& i : cases)
            {
                try
                {
                    const ftk::Path path(TLRENDER_SAMPLE_DATA, i.fileName);
                    _print(ftk::Format("Path: {0}").arg(path.get()));
                    auto timeline = Timeline::create(_context, path);

                    // The clips are 24 frames each, so these land one in each.
                    const std::vector<std::pair<double, ftk::Box2F> > frames =
                    {
                        { 0.0, i.first },
                        { 30.0, i.second }
                    };
                    for (const auto& frame : frames)
                    {
                        auto request = timeline->getVideo(
                            OTIO_NS::RationalTime(frame.first, 24.0));
                        const VideoFrame videoFrame = request.future.get();
                        FTK_CHECK(i.canvasSize == videoFrame.canvasSize);
                        FTK_CHECK(!videoFrame.layers.empty());
                        FTK_CHECK(videoFrame.layers[0].bounds.has_value());
                        FTK_CHECK(frame.second == videoFrame.layers[0].bounds.value());
                    }
                }
                catch (const std::exception& e)
                {
                    _error(e.what());
                }
            }

            // A clip whose media cannot be read must contribute no audio
            // layer at all, not an empty one. An empty layer reaches the
            // player as a stream that never produces a sample, and playback
            // is timed by the audio, so the clock stops and the video stops
            // with it: MissingMedia.otio would not play from its start, while
            // scrubbing still worked.
            try
            {
                const ftk::Path path(TLRENDER_SAMPLE_DATA, "MissingMedia.otio");
                _print(ftk::Format("Path: {0}").arg(path.get()));
                auto timeline = Timeline::create(_context, path);

                // The first second, where the audio track's clip has no media.
                auto request = timeline->getAudio(0);
                const AudioFrame frame = request.future.get();
                for (const auto& layer : frame.layers)
                {
                    FTK_CHECK(layer.audio);
                }

                // The second half has audio, so it still arrives.
                auto request2 = timeline->getAudio(4);
                const AudioFrame frame2 = request2.future.get();
                FTK_CHECK(!frame2.layers.empty());
                for (const auto& layer : frame2.layers)
                {
                    FTK_CHECK(layer.audio);
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }

            // Timelines without spatial coordinates are laid out from the
            // image sizes as before.
            try
            {
                const ftk::Path path(TLRENDER_SAMPLE_DATA, "MultipleClips.otio");
                _print(ftk::Format("Path: {0}").arg(path.get()));
                auto timeline = Timeline::create(_context, path);
                auto request = timeline->getVideo(OTIO_NS::RationalTime(0.0, 24.0));
                const VideoFrame videoFrame = request.future.get();
                FTK_CHECK(!videoFrame.canvasSize.isValid());
                for (const auto& layer : videoFrame.layers)
                {
                    FTK_CHECK(!layer.bounds.has_value());
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }

            // The pixels per unit must come from the first clip that has
            // spatial coordinates, not simply the first clip. Taking it from a
            // clip without them leaves the scale at 1 and reads the unit-less
            // coordinates as pixels, which gives a canvas of a few pixels.
            try
            {
                const ftk::Path path(TLRENDER_SAMPLE_DATA, "SpatialCoordinatesSecondClip.otio");
                _print(ftk::Format("Path: {0}").arg(path.get()));
                auto timeline = Timeline::create(_context, path);
                auto request = timeline->getVideo(OTIO_NS::RationalTime(30.0, 24.0));
                const VideoFrame videoFrame = request.future.get();
                FTK_CHECK(ftk::Size2I(1920, 1080) == videoFrame.canvasSize);
                FTK_CHECK(!videoFrame.layers.empty());
                FTK_CHECK(videoFrame.layers[0].bounds.has_value());
                FTK_CHECK(full == videoFrame.layers[0].bounds.value());
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }

            // Spatial::None ignores the coordinates even when they are there.
            try
            {
                const ftk::Path path(TLRENDER_SAMPLE_DATA, "SpatialCoordinates.otio");
                _print(ftk::Format("Path: {0}").arg(path.get()));
                Options options;
                options.spatial = Spatial::None;
                auto timeline = Timeline::create(_context, path, options);
                auto request = timeline->getVideo(OTIO_NS::RationalTime(0.0, 24.0));
                const VideoFrame videoFrame = request.future.get();
                FTK_CHECK(!videoFrame.canvasSize.isValid());
                for (const auto& layer : videoFrame.layers)
                {
                    FTK_CHECK(!layer.bounds.has_value());
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }

            // Only the first clip of this timeline has spatial coordinates.
            // The default leaves the second clip alone, so it is laid out at
            // its own resolution; Spatial::Normalize gives it the reference
            // size so that both clips are displayed at the same size.
            try
            {
                const ftk::Path path(TLRENDER_SAMPLE_DATA, "SpatialCoordinatesPartial.otio");
                _print(ftk::Format("Path: {0}").arg(path.get()));
                {
                    auto timeline = Timeline::create(_context, path);
                    auto request = timeline->getVideo(OTIO_NS::RationalTime(30.0, 24.0));
                    const VideoFrame videoFrame = request.future.get();
                    FTK_CHECK(!videoFrame.layers.empty());
                    FTK_CHECK(!videoFrame.layers[0].bounds.has_value());
                }
                {
                    Options options;
                    options.spatial = Spatial::Normalize;
                    auto timeline = Timeline::create(_context, path, options);
                    auto request = timeline->getVideo(OTIO_NS::RationalTime(30.0, 24.0));
                    const VideoFrame videoFrame = request.future.get();
                    FTK_CHECK(ftk::Size2I(1920, 1080) == videoFrame.canvasSize);
                    FTK_CHECK(!videoFrame.layers.empty());
                    FTK_CHECK(videoFrame.layers[0].bounds.has_value());
                    FTK_CHECK(full == videoFrame.layers[0].bounds.value());
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }
        }

        void TimelineTest::_enums()
        {
            FTK_TEST_ENUM(ImageSeqAudio);
            FTK_TEST_ENUM(Transition);
        }

        void TimelineTest::_options()
        {
            Options a;
            a.imageSeqAudio = ImageSeqAudio::FileName;
            FTK_CHECK(a == a);
            FTK_CHECK(a != Options());

            // The cache sizes are options rather than constants so that a
            // caller can ask for what it needs; comparing them is what keeps
            // a timeline from being reused with somebody else's sizes.
            Options cache;
            cache.readCacheMax = 1;
            FTK_CHECK(cache != Options());
            Options seq;
            seq.seqCacheMax = 1;
            FTK_CHECK(seq != Options());
        }

        void TimelineTest::_util()
        {
        }

        void TimelineTest::_transitions()
        {
            {
                FTK_CHECK(toTransition(std::string()) == Transition::None);
                FTK_CHECK(toTransition("SMPTE_Dissolve") == Transition::Dissolve);
            }
        }

        void TimelineTest::_videoData()
        {
            {
                VideoLayer a, b;
                FTK_CHECK(a == b);
                a.transition = Transition::Dissolve;
                FTK_CHECK(a != b);
            }
            {
                VideoData a, b;
                FTK_CHECK(a == b);
                a.time = OTIO_NS::RationalTime(1.0, 24.0);
                FTK_CHECK(a != b);
            }
        }

        void TimelineTest::_timeline()
        {
            // Test timelines.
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
                // Written to a stream, so every entry carries a data
                // descriptor between its data and the next header.
                ftk::Path(TLRENDER_SAMPLE_DATA, "StreamedSeq.otioz"),
                // Compressed entries between the stored ones, so an entry's
                // data does not end where the next usable entry begins.
                ftk::Path(TLRENDER_SAMPLE_DATA, "MixedSeq.otioz")
            };
            for (const auto& path : paths)
            {
                try
                {
                    _print(ftk::Format("Timeline: {0}").arg(path.get()));
                    auto timeline = Timeline::create(_context, path);
                    _timeline(timeline);
                }
                catch (const std::exception& e)
                {
                    _error(e.what());
                }
            }
        }

        void TimelineTest::_timeline(const std::shared_ptr<Timeline>& timeline)
        {
            // Get video from the timeline.
            const OTIO_NS::TimeRange& timeRange = timeline->getTimeRange();
            std::vector<VideoFrame> videoFrame;
            std::vector<VideoRequest> videoRequests;
            for (size_t i = 0; i < static_cast<size_t>(timeRange.duration().value()); ++i)
            {
                videoRequests.push_back(timeline->getVideo(OTIO_NS::RationalTime(i, 24.0)));
            }
            IOOptions ioOptions;
            ioOptions["Layer"] = "1";
            for (size_t i = 0; i < static_cast<size_t>(timeRange.duration().value()); ++i)
            {
                videoRequests.push_back(timeline->getVideo(OTIO_NS::RationalTime(i, 24.0), ioOptions));
            }
            while (videoFrame.size() < static_cast<size_t>(timeRange.duration().value()) * 2)
            {
                auto i = videoRequests.begin();
                while (i != videoRequests.end())
                {
                    if (i->future.valid() &&
                        i->future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                    {
                        videoFrame.push_back(i->future.get());
                        i = videoRequests.erase(i);
                    }
                    else
                    {
                        ++i;
                    }
                }
            }
            FTK_CHECK(videoRequests.empty());

            // Get audio from the timeline.
            std::vector<AudioFrame> audioFrame;
            std::vector<AudioRequest> audioRequests;
            for (size_t i = 0; i < static_cast<size_t>(timeRange.duration().rescaled_to(1.0).value()); ++i)
            {
                audioRequests.push_back(timeline->getAudio(i));
            }
            while (audioFrame.size() < static_cast<size_t>(timeRange.duration().rescaled_to(1.0).value()))
            {
                auto i = audioRequests.begin();
                while (i != audioRequests.end())
                {
                    if (i->future.valid() &&
                        i->future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                    {
                        audioFrame.push_back(i->future.get());
                        i = audioRequests.erase(i);
                    }
                    else
                    {
                        ++i;
                    }
                }
            }
            FTK_CHECK(audioRequests.empty());

            // Cancel requests.
            videoFrame.clear();
            videoRequests.clear();
            audioFrame.clear();
            audioRequests.clear();
            for (size_t i = 0; i < static_cast<size_t>(timeRange.duration().value()); ++i)
            {
                videoRequests.push_back(timeline->getVideo(OTIO_NS::RationalTime(i, 24.0)));
            }
            for (size_t i = 0; i < static_cast<size_t>(timeRange.duration().value()); ++i)
            {
                videoRequests.push_back(timeline->getVideo(OTIO_NS::RationalTime(i, 24.0), ioOptions));
            }
            for (size_t i = 0; i < static_cast<size_t>(timeRange.duration().rescaled_to(1.0).value()); ++i)
            {
                audioRequests.push_back(timeline->getAudio(i));
            }
            std::vector<uint64_t> ids;
            for (const auto& i : videoRequests)
            {
                ids.push_back(i.id);
            }
            for (const auto& i : audioRequests)
            {
                ids.push_back(i.id);
            }
            timeline->cancelRequests(ids);
        }

        void TimelineTest::_readers()
        {
            // What the split of the readers is for: a movie with no audio
            // costs one reader, not two. The count is of live I/O objects,
            // so it goes up by one per reader the timeline holds.
            auto writeSystem = _context->getSystem<WriteSystem>();
            auto readSystem = _context->getSystem<ReadSystem>();
            const ftk::Path silentPath(
                ftk::fromFileSystem(_getTempDir() / "TimelineSilent.mov"));
            const ftk::Path audioPath(
                ftk::fromFileSystem(_getTempDir() / "TimelineAudio.mov"));
            auto writePlugin = writeSystem->getPlugin(silentPath);
            if (!writePlugin || !readSystem->getPlugin(silentPath))
            {
                // A build with no movie plugin cannot write one or read it
                // back.
                return;
            }

            // Named codecs, since the container default is not in every
            // FFmpeg build; a plugin that does not know these options
            // ignores them.
            IOOptions writeOptions;
            writeOptions["FFmpeg/Codec"] = "mjpeg";
            writeOptions["FFmpeg/AudioCodec"] = "pcm_s16le";

            const size_t frameCount = 24;
            const AudioInfo audioInfo(2, AudioType::S16, 44100);
            const OTIO_NS::TimeRange videoTime(
                OTIO_NS::RationalTime(0.0, 24.0),
                OTIO_NS::RationalTime(static_cast<double>(frameCount), 24.0));
            const ftk::ImageInfo imageInfo = writePlugin->getInfo(
                ftk::ImageInfo(ftk::Size2I(80, 60), ftk::ImageType::RGB_U8),
                writeOptions);
            auto image = ftk::Image::create(imageInfo);
            image->zero();
            const auto writeMovie = [&](const ftk::Path& path, bool audio)
            {
                IOInfo info;
                info.video.push_back(imageInfo);
                info.videoTime = videoTime;
                if (audio)
                {
                    info.audio = audioInfo;
                    info.audioTime = OTIO_NS::TimeRange(
                        OTIO_NS::RationalTime(0.0, audioInfo.sampleRate),
                        OTIO_NS::RationalTime(
                            static_cast<double>(audioInfo.sampleRate),
                            audioInfo.sampleRate));
                }
                auto write = writePlugin->write(path, info, writeOptions);
                for (size_t i = 0; i < frameCount; ++i)
                {
                    write->writeVideo(
                        OTIO_NS::RationalTime(static_cast<double>(i), 24.0),
                        image);
                }
                if (audio)
                {
                    auto samples = Audio::create(
                        audioInfo, audioInfo.sampleRate);
                    samples->zero();
                    write->writeAudio(*info.audioTime, samples);
                }
                write->finish();
            };
            try
            {
                writeMovie(silentPath, false);
                writeMovie(audioPath, true);
            }
            catch (const std::exception& e)
            {
                // The build has a movie plugin that cannot write this; there
                // is nothing to count.
                _print(ftk::Format("Cannot write a movie: {0}").arg(e.what()));
                return;
            }

            Options options;
            options.threaded = false;
            const auto readerCount = [&](const ftk::Path& path)
            {
                const size_t before = IIO::getObjectCount();
                auto timeline = Timeline::create(_context, path, options);
                // Read a frame as well: a reader the timeline only needs to
                // play would be created here rather than at open.
                auto future = timeline->readMedia(
                    path, timeline->getTimeRange().start_time());
                if (future.valid())
                {
                    future.get();
                }
                return IIO::getObjectCount() - before;
            };

            const size_t silentCount = readerCount(silentPath);
            _print(ftk::Format("Silent movie readers: {0}").arg(silentCount));
            if (silentCount != 1)
            {
                _fail(ftk::Format(
                    "A movie with no audio should cost one reader, not {0}").
                    arg(silentCount));
            }
            const size_t audioCount = readerCount(audioPath);
            _print(ftk::Format("Movie with audio readers: {0}").arg(audioCount));
            if (audioCount != 2)
            {
                _fail(ftk::Format(
                    "A movie with audio should cost two readers, not {0}").
                    arg(audioCount));
            }

            // Closing the readers leaves the timeline open, and a read opens
            // the reader it needs again.
            const size_t before = IIO::getObjectCount();
            auto timeline = Timeline::create(_context, audioPath, options);
            const auto read = [&]
                {
                    auto future = timeline->readMedia(
                        audioPath, timeline->getTimeRange().start_time());
                    if (future.valid())
                    {
                        future.get();
                    }
                };
            read();
            FTK_CHECK(IIO::getObjectCount() - before == audioCount);
            timeline->closeReaders();
            FTK_CHECK(IIO::getObjectCount() == before);
            read();
            // Only the video reader: the audio one was opened with the
            // timeline, and after closing waits for something to be heard.
            FTK_CHECK(IIO::getObjectCount() - before == 1);
        }

        void TimelineTest::_memLifetime()
        {
            // A bundle's media is a range of bytes inside the archive, which
            // is mapped into memory once and read from there.
            const ftk::Path path(TLRENDER_SAMPLE_DATA, "SingleClipSeq.otioz");
            Options options;
            options.threaded = false;
            auto timeline = Timeline::create(_context, path, options);
            const auto clips = timeline->getOTIOTimeline()->find_clips();
            FTK_CHECK(!clips.empty());
            auto mediaReference = clips[0]->media_reference();
            const auto mediaPath = getPath(
                mediaReference,
                timeline->getPath().getDir(),
                ftk::PathOptions());
            const auto plugin =
                _context->getSystem<ReadSystem>()->getPlugin(mediaPath);
            if (!plugin)
            {
                _print("Skipped: no plugin reads the bundle's media");
                return;
            }
            const auto decode = plugin->decode(IOOptions());
            FTK_CHECK(decode);

            auto mem = timeline->getMem(mediaReference);
            FTK_CHECK(!mem.empty());
            auto seq = SeqDecode::create(mediaPath, mem, decode);
            const IOInfo info = seq->getInfo();
            FTK_CHECK(!info.video.empty());
            const auto time = info.videoTime->start_time();
            FTK_CHECK(seq->readVideo(time).image);

            // The decoder was handed the memory the frames live in, and each
            // of those keeps the mapping open, so nothing it needs belongs to
            // the timeline any more. Anything that holds readers beyond the
            // timeline that opened them -- a pool shared between timelines,
            // say -- rests on exactly this.
            //
            // Both of the other holders have to go first or this proves
            // nothing: the copy here would keep the archive mapped by itself,
            // which is how the first version of this test passed even with
            // the decoder's keepalive taken away.
            mem.clear();
            timeline.reset();
            const VideoData data = seq->readVideo(time);
            FTK_CHECK(data.image);
            FTK_CHECK(data.image->getSize() == info.video[0].size);

            _print("a decoder outlives the timeline that opened it");
        }

        void TimelineTest::_shutdown()
        {
            _print("Shutdown");
            // Destroying an idle timeline must wake its thread. The thread
            // waits for a request rather than polling for one, so a notify
            // that goes missing is not covered by the next poll: it costs
            // the whole logging interval, which is what this measures.
            auto timeline = Timeline::create(
                _context,
                ftk::Path(TLRENDER_SAMPLE_DATA, "MultipleClips.otio"));
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            const auto t0 = std::chrono::steady_clock::now();
            timeline.reset();
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t0).count();
            std::stringstream ss;
            ss << "Shutdown wake: " << elapsed << "ms";
            _print(ss.str());
            if (elapsed >= 1000)
            {
                _fail("Shutdown had to wait for the logging interval");
            }
        }

        void TimelineTest::_path()
        {
            // What a timeline was opened from, given back as it was given.
            // A sequence's range is the path's own state rather than part of
            // its name, so a path that goes out through a string comes back
            // naming one frame -- and callers reopen what getPath() gives
            // them.
            // Opening needs a reader, and the minimal configuration compiles
            // no image plugin at all.
            ftk::Path path(TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0001.png");
            if (!_context->getSystem<ReadSystem>()->getPlugin(path))
            {
                _print("Skipped: no plugin reads the fixture");
                return;
            }
            path.setFrames(ftk::RangeI64(1, 3));
            Options options;
            auto timeline = Timeline::create(_context, path, options);
            _print(ftk::Format("Path: {0}").arg(timeline->getPath().get()));
            FTK_CHECK(timeline->getPath().isSeq());
            FTK_CHECK(ftk::RangeI64(1, 3) == timeline->getPath().getFrames().value());
        }

        void TimelineTest::_seqOnDisk()
        {
            // A sequence opened again covers the frames that are there then,
            // not the ones that were there before. This is what reloading a
            // render in progress does, and what taking frames away does to
            // it.
            auto readSystem = _context->getSystem<ReadSystem>();
            auto writeSystem = _context->getSystem<WriteSystem>();
            const std::filesystem::path dir = _getTempDir() / "SeqOnDisk";
            std::filesystem::remove_all(dir);
            std::filesystem::create_directory(dir);
            const auto frameFile = [&dir](int frame)
                {
                    return ftk::Path(ftk::fromFileSystem(dir / ftk::Format("render.{0}.png").
                        arg(frame, 4, '0').str()));
                };
            auto writePlugin = writeSystem->getPlugin(frameFile(1));
            if (!writePlugin || !readSystem->getPlugin(frameFile(1)))
            {
                _print("Skipped: no plugin reads the fixture");
                return;
            }
            IOInfo writeInfo;
            writeInfo.video.push_back(writePlugin->getInfo(
                ftk::ImageInfo(ftk::Size2I(16, 16), ftk::ImageType::RGB_U8)));
            const auto writeFrames = [&](const std::vector<int>& frames)
                {
                    for (int frame : frames)
                    {
                        auto write = writeSystem->write(frameFile(frame), writeInfo);
                        write->writeVideo(
                            OTIO_NS::RationalTime(static_cast<double>(frame), 24.0),
                            ftk::Image::create(writeInfo.video[0]));
                    }
                };

            // Opened the way an application opens: gathering the frames is
            // getPaths()' job, and it is what goes and looks.
            ftk::DirListOptions dirListOptions;
            dirListOptions.seqExts = getExts(
                _context, static_cast<int>(FileType::Seq));
            const auto open = [&]
                {
                    const auto paths = getPaths(
                        _context, frameFile(1), dirListOptions);
                    FTK_CHECK(1 == paths.size());
                    return paths.front();
                };

            writeFrames({ 1, 2, 3 });
            {
                const ftk::Path path = open();
                FTK_CHECK(ftk::RangeI64(1, 3) == path.getFrames().value());
                auto timeline = Timeline::create(_context, path);
                FTK_CHECK(3 == timeline->getTimeRange().duration().value());
            }

            // Frames rendered since.
            writeFrames({ 4, 5, 6 });
            {
                const ftk::Path path = open();
                FTK_CHECK(ftk::RangeI64(1, 6) == path.getFrames().value());
                auto timeline = Timeline::create(_context, path);
                FTK_CHECK(6 == timeline->getTimeRange().duration().value());
            }

            // Frames taken away from the middle: the range still spans them,
            // and the holes are the sequence's own.
            std::filesystem::remove(
                ftk::toFileSystem(frameFile(3).get()));
            std::filesystem::remove(
                ftk::toFileSystem(frameFile(4).get()));
            {
                const ftk::Path path = open();
                _print("Frames on disk: " + ftk::getLabel(path.getSeq()));
                FTK_CHECK(path.isPartialSeq());
                FTK_CHECK("1-2,5-6" == ftk::getLabel(path.getSeq()));
                auto timeline = Timeline::create(_context, path);
                FTK_CHECK(6 == timeline->getTimeRange().duration().value());
            }

            // And taken away from the end, where they shorten it.
            std::filesystem::remove(
                ftk::toFileSystem(frameFile(5).get()));
            std::filesystem::remove(
                ftk::toFileSystem(frameFile(6).get()));
            {
                const ftk::Path path = open();
                FTK_CHECK(ftk::RangeI64(1, 2) == path.getFrames().value());
                auto timeline = Timeline::create(_context, path);
                FTK_CHECK(2 == timeline->getTimeRange().duration().value());
            }
        }

        void TimelineTest::_seqStartFrame()
        {
            // An image sequence reference's start frame is the file at the
            // start of its available range, which need not be the same
            // number: files 0001-0004 with an available range from zero has
            // file 0001 at time zero. Each file is written with its own
            // number in its pixels, so which file was read is what is seen.
            auto readSystem = _context->getSystem<ReadSystem>();
            auto writeSystem = _context->getSystem<WriteSystem>();
            const std::filesystem::path dir = _getTempDir() / "SeqStartFrame";
            std::filesystem::remove_all(dir);
            std::filesystem::create_directory(dir);
            const auto frameFile = [&dir](int frame)
                {
                    return ftk::Path(ftk::fromFileSystem(dir / ftk::Format("seq.{0}.png").
                        arg(frame, 4, '0').str()));
                };
            auto writePlugin = writeSystem->getPlugin(frameFile(1));
            if (!writePlugin || !readSystem->getPlugin(frameFile(1)))
            {
                _print("Skipped: no plugin reads the fixture");
                return;
            }
            IOInfo writeInfo;
            writeInfo.video.push_back(writePlugin->getInfo(
                ftk::ImageInfo(ftk::Size2I(4, 4), ftk::ImageType::RGB_U8)));
            for (int frame = 1; frame <= 4; ++frame)
            {
                auto image = ftk::Image::create(writeInfo.video[0]);
                std::memset(image->getData(), frame * 10, image->getByteCount());
                auto write = writeSystem->write(frameFile(frame), writeInfo);
                write->writeVideo(
                    OTIO_NS::RationalTime(static_cast<double>(frame), 24.0),
                    image);
            }

            for (const double availableStart : { 0.0, 1.0, 1001.0 })
            {
                _print(ftk::Format("Available range from {0}").arg(availableStart));
                auto otioClip = new OTIO_NS::Clip;
                auto reference = new OTIO_NS::ImageSequenceReference(
                    ftk::fromFileSystem(dir) + "/",
                    "seq.",
                    ".png",
                    1,
                    1,
                    24.0,
                    4);
                reference->set_available_range(OTIO_NS::TimeRange(
                    OTIO_NS::RationalTime(availableStart, 24.0),
                    OTIO_NS::RationalTime(4.0, 24.0)));
                otioClip->set_media_reference(reference);
                otioClip->set_source_range(OTIO_NS::TimeRange(
                    OTIO_NS::RationalTime(availableStart, 24.0),
                    OTIO_NS::RationalTime(4.0, 24.0)));
                auto otioTrack = new OTIO_NS::Track;
                otioTrack->append_child(otioClip);
                OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> otioTimeline(
                    new OTIO_NS::Timeline);
                otioTimeline->tracks()->append_child(otioTrack);
                auto timeline = Timeline::create(_context, otioTimeline);

                const double start = timeline->getTimeRange().start_time().value();
                for (int i = 0; i < 4; ++i)
                {
                    const OTIO_NS::RationalTime time(start + i, 24.0);
                    const VideoFrame videoFrame = timeline->getVideo(time).future.get();
                    FTK_CHECK(!videoFrame.layers.empty());
                    const auto& image = videoFrame.layers.front().image;
                    FTK_CHECK(image && image->isValid());
                    if (image && image->isValid())
                    {
                        FTK_CHECK((i + 1) * 10 == image->getData()[0]);
                    }

                    // And the media time it reports is the file's number.
                    const auto mediaTime = timeline->getMediaTime(time);
                    FTK_CHECK(mediaTime.has_value());
                    FTK_CHECK(i + 1 == static_cast<int>(mediaTime->value()));
                }
            }
        }

        void TimelineTest::_seqRate()
        {
            // An image sequence plays at the rate its reference gives it, not
            // the timeline's (#128): a 24 fps sequence after 30 fps media was
            // read at 30, and ran out of frames before its clip ended. The
            // same files at 12 fps as well, which needs a reader of its own,
            // and shows each frame held for the time it covers rather than
            // the nearest one taken. Each file has its number in its pixels.
            auto readSystem = _context->getSystem<ReadSystem>();
            auto writeSystem = _context->getSystem<WriteSystem>();
            const std::filesystem::path dir = _getTempDir() / "SeqRate";
            std::filesystem::remove_all(dir);
            std::filesystem::create_directory(dir);
            const ftk::Path firstFile(ftk::fromFileSystem(dir / "seq.0001.png"));
            auto writePlugin = writeSystem->getPlugin(firstFile);
            if (!writePlugin || !readSystem->getPlugin(firstFile))
            {
                _print("Skipped: no plugin reads the fixture");
                return;
            }
            IOInfo writeInfo;
            writeInfo.video.push_back(writePlugin->getInfo(
                ftk::ImageInfo(ftk::Size2I(4, 4), ftk::ImageType::RGB_U8)));
            for (int frame = 1; frame <= 4; ++frame)
            {
                auto image = ftk::Image::create(writeInfo.video[0]);
                std::memset(image->getData(), frame * 10, image->getByteCount());
                auto write = writeSystem->write(
                    ftk::Path(ftk::fromFileSystem(dir / ftk::Format("seq.{0}.png").
                        arg(frame, 4, '0').str())),
                    writeInfo);
                write->writeVideo(
                    OTIO_NS::RationalTime(static_cast<double>(frame), 24.0),
                    image);
            }

            auto otioTrack = new OTIO_NS::Track;
            // A second of 30 fps first, standing in for the movie in the
            // report, so the timeline is 30 fps.
            otioTrack->append_child(new OTIO_NS::Gap(OTIO_NS::TimeRange(
                OTIO_NS::RationalTime(0.0, 30.0),
                OTIO_NS::RationalTime(30.0, 30.0))));
            const std::vector<double> rates = { 24.0, 12.0 };
            for (const double rate : rates)
            {
                auto reference = new OTIO_NS::ImageSequenceReference(
                    ftk::fromFileSystem(dir) + "/",
                    "seq.",
                    ".png",
                    1,
                    1,
                    rate,
                    4);
                const OTIO_NS::TimeRange range(
                    OTIO_NS::RationalTime(1.0, rate),
                    OTIO_NS::RationalTime(4.0, rate));
                reference->set_available_range(range);
                auto otioClip = new OTIO_NS::Clip;
                otioClip->set_media_reference(reference);
                otioClip->set_source_range(range);
                otioTrack->append_child(otioClip);
            }
            OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> otioTimeline(
                new OTIO_NS::Timeline);
            otioTimeline->tracks()->append_child(otioTrack);
            auto timeline = Timeline::create(_context, otioTimeline);
            const OTIO_NS::TimeRange timeRange = timeline->getTimeRange();
            FTK_CHECK(30.0 == timeRange.duration().rate());
            // 30 frames of gap, 5 of the 24 fps clip, 10 of the 12 fps one.
            FTK_CHECK(45.0 == timeRange.duration().value());

            const std::vector<std::vector<int> > expected =
            {
                // A 24 fps frame lasts 1.25 timeline frames.
                { 1, 1, 2, 3, 4 },
                // A 12 fps frame lasts 2.5.
                { 1, 1, 1, 2, 2, 3, 3, 3, 4, 4 }
            };
            double start = timeRange.start_time().value() + 30.0;
            for (size_t i = 0; i < rates.size(); ++i)
            {
                std::vector<int> files;
                for (size_t j = 0; j < expected[i].size(); ++j)
                {
                    const OTIO_NS::RationalTime time(start + j, 30.0);
                    const VideoFrame videoFrame = timeline->getVideo(time).future.get();
                    int file = 0;
                    if (!videoFrame.layers.empty() &&
                        videoFrame.layers.front().image &&
                        videoFrame.layers.front().image->isValid())
                    {
                        file = videoFrame.layers.front().image->getData()[0] / 10;
                    }
                    files.push_back(file);

                    // The media time agrees with the file that was read, and
                    // going back from it lands on the first timeline frame
                    // that shows it.
                    const auto mediaFrame = timeline->getMediaFrame(time);
                    FTK_CHECK(mediaFrame.has_value());
                    FTK_CHECK(expected[i][j] == mediaFrame.value_or(0));
                    const auto back = timeline->getMediaFrameTime(
                        time, expected[i][j]);
                    FTK_CHECK(back.has_value());
                    size_t first = j;
                    while (first > 0 && expected[i][first - 1] == expected[i][j])
                    {
                        --first;
                    }
                    FTK_CHECK(back.has_value() &&
                        start + first == back->value());
                }
                _print(ftk::Format("{0} fps files: {1}").
                    arg(rates[i]).arg(ftk::join(
                        [&files]
                        {
                            std::vector<std::string> out;
                            for (const int f : files)
                                out.push_back(std::to_string(f));
                            return out;
                        }(), ' ')));
                FTK_CHECK(expected[i] == files);
                start += expected[i].size();
            }
            FTK_CHECK(0 == timeline->getReadErrorCount());
        }

        void TimelineTest::_detectCuts()
        {
            // The rule on its own. A cut over the threshold; one out of
            // black over the lower threshold; cuts close together are the
            // first of them; nothing on the first frame.
            {
                DetectCutsOptions options;
                std::vector<CutScore> scores(40, CutScore{ 0.F, .5F });
                scores[0] = CutScore{ 1.F, .5F };
                scores[10].score = .9F;
                scores[13].score = .9F;
                scores[20].luma = 0.F;
                scores[21].score = .2F;
                scores[30].score = .2F;
                FTK_CHECK(std::vector<size_t>({ 10, 21 }) == findCuts(scores, options));
                options.minLength = 1;
                FTK_CHECK(std::vector<size_t>({ 10, 13, 21 }) == findCuts(scores, options));
                options.blackThreshold = .3F;
                FTK_CHECK(std::vector<size_t>({ 10, 13 }) == findCuts(scores, options));
                FTK_CHECK(findCuts({}).empty());
            }
            {
                // A frame under the threshold that stands far above the
                // frames around it is a cut: two similar pictures. Flicker,
                // scoring as high frame after frame, is not.
                std::vector<CutScore> scores(100, CutScore{ .02F, .5F });
                scores[30].score = .2F;
                for (size_t i = 60; i < 80; ++i)
                {
                    scores[i].score = (i % 2) ? .26F : .2F;
                }
                FTK_CHECK(std::vector<size_t>({ 30 }) == findCuts(scores));
                DetectCutsOptions off;
                off.relativeRatio = 0.F;
                FTK_CHECK(findCuts(scores, off).empty());
                // Too faint to count, however quiet around it.
                scores[30].score = .08F;
                FTK_CHECK(findCuts(scores).empty());
            }

            // Through a timeline: thirty frames, gray, then black, then dim
            // with a flash in it. Gray to black is a cut on
            // any rule; black to dim scores about 0.24, a cut only by the
            // black rule; and the flash three frames on is too close to it.
            auto readSystem = _context->getSystem<ReadSystem>();
            auto writeSystem = _context->getSystem<WriteSystem>();
            const std::filesystem::path dir = _getTempDir() / "DetectCuts";
            std::filesystem::remove_all(dir);
            std::filesystem::create_directory(dir);
            const ftk::Path first(ftk::fromFileSystem(dir / "cuts.0000.png"));
            auto writePlugin = writeSystem->getPlugin(first);
            if (!writePlugin || !readSystem->getPlugin(first))
            {
                _print("Skipped: no plugin reads the fixture");
                return;
            }
            IOInfo writeInfo;
            writeInfo.video.push_back(writePlugin->getInfo(
                ftk::ImageInfo(ftk::Size2I(64, 36), ftk::ImageType::RGB_U8)));
            for (int frame = 0; frame < 30; ++frame)
            {
                uint8_t value = 120;
                if (frame >= 10 && frame < 20)
                    value = 16;
                else if (frame == 23)
                    value = 250;
                else if (frame >= 20)
                    value = 40;
                auto image = ftk::Image::create(writeInfo.video[0]);
                std::memset(image->getData(), value, image->getByteCount());
                auto write = writeSystem->write(
                    ftk::Path(ftk::fromFileSystem(dir / ftk::Format("cuts.{0}.png").
                        arg(frame, 4, '0').str())),
                    writeInfo);
                write->writeVideo(
                    OTIO_NS::RationalTime(static_cast<double>(frame), 24.0),
                    image);
            }
            ftk::Path seqPath(first);
            seqPath.setFrames(ftk::RangeI64(0, 29));
            auto timeline = Timeline::create(_context, seqPath);
            const OTIO_NS::TimeRange range = timeline->getTimeRange();
            FTK_CHECK(30.0 == range.duration().value());

            const auto scores = scoreFrames(timeline, range);
            FTK_CHECK(30 == scores.size());
            if (30 == scores.size())
            {
                _print(ftk::Format("Scores at the cuts: {0} {1} {2}").
                    arg(scores[10].score).arg(scores[20].score).arg(scores[23].score));
                FTK_CHECK(0.F == scores[5].score);
                FTK_CHECK(scores[10].score >= .9F);
                FTK_CHECK(scores[19].luma < 24.F / 255.F);
                FTK_CHECK(scores[20].score > .2F && scores[20].score < .3F);
            }
            const auto cuts = detectCuts(timeline, range);
            FTK_CHECK(2 == cuts.size());
            if (2 == cuts.size())
            {
                FTK_CHECK(range.start_time() + OTIO_NS::RationalTime(10.0, 24.0) == cuts[0]);
                FTK_CHECK(range.start_time() + OTIO_NS::RationalTime(20.0, 24.0) == cuts[1]);
            }

            // Without the black rule (or the relative one) the cut to dim is
            // not found, and the flash, alone, is.
            DetectCutsOptions noBlack;
            noBlack.blackThreshold = noBlack.threshold;
            noBlack.relativeRatio = 0.F;
            const auto flash = detectCuts(timeline, range, noBlack);
            FTK_CHECK(2 == flash.size() &&
                range.start_time() + OTIO_NS::RationalTime(23.0, 24.0) == flash[1]);

            // Stopped part way, nothing.
            FTK_CHECK(detectCuts(
                timeline,
                range,
                DetectCutsOptions(),
                [](size_t frame, size_t) { return frame < 5; }).empty());

            // A cut between pictures of different shapes, the same gray:
            // the difference cannot be taken across it, and had scored
            // nothing.
            for (const auto& shape : { std::make_pair(std::string("wide"), ftk::Size2I(64, 36)),
                                       std::make_pair(std::string("square"), ftk::Size2I(36, 36)) })
            {
                IOInfo shapeInfo;
                shapeInfo.video.push_back(writePlugin->getInfo(
                    ftk::ImageInfo(shape.second, ftk::ImageType::RGB_U8)));
                for (int frame = 0; frame < 10; ++frame)
                {
                    auto image = ftk::Image::create(shapeInfo.video[0]);
                    std::memset(image->getData(), 120, image->getByteCount());
                    auto write = writeSystem->write(
                        ftk::Path(ftk::fromFileSystem(dir / ftk::Format("{0}.{1}.png").
                            arg(shape.first).arg(frame, 4, '0').str())),
                        shapeInfo);
                    write->writeVideo(OTIO_NS::RationalTime(frame, 24.0), image);
                }
            }
            const auto range10 = std::string(
                "{ \"OTIO_SCHEMA\": \"TimeRange.1\","
                " \"start_time\": { \"OTIO_SCHEMA\": \"RationalTime.1\", \"rate\": 24.0, \"value\": 0.0 },"
                " \"duration\": { \"OTIO_SCHEMA\": \"RationalTime.1\", \"rate\": 24.0, \"value\": 10.0 } }");
            const auto clip = [&range10](const std::string& name)
            {
                return
                    "{ \"OTIO_SCHEMA\": \"Clip.1\", \"name\": \"" + name + "\","
                    " \"source_range\": " + range10 + ","
                    " \"media_reference\": { \"OTIO_SCHEMA\": \"ImageSequenceReference.1\","
                    " \"target_url_base\": \"\", \"name_prefix\": \"" + name + ".\","
                    " \"name_suffix\": \".png\", \"start_frame\": 0, \"frame_step\": 1,"
                    " \"rate\": 24.0, \"frame_zero_padding\": 4,"
                    " \"missing_frame_policy\": \"error\", \"available_range\": " + range10 + " } }";
            };
            const std::string otio =
                "{ \"OTIO_SCHEMA\": \"Timeline.1\", \"name\": \"shapes\","
                " \"tracks\": { \"OTIO_SCHEMA\": \"Stack.1\", \"children\": ["
                " { \"OTIO_SCHEMA\": \"Track.1\", \"kind\": \"Video\", \"children\": [ " +
                clip("wide") + ", " + clip("square") + " ] } ] } }";
            const std::filesystem::path otioPath = dir / "shapes.otio";
            {
                std::ofstream file(otioPath);
                file << otio;
            }
            auto shapes = Timeline::create(_context, ftk::Path(ftk::fromFileSystem(otioPath)));
            const OTIO_NS::TimeRange shapesRange = shapes->getTimeRange();
            const auto shapeScores = scoreFrames(shapes, shapesRange);
            FTK_CHECK(20 == shapeScores.size());
            if (20 == shapeScores.size())
            {
                FTK_CHECK(0.F == shapeScores[5].score);
                FTK_CHECK(1.F == shapeScores[10].score);
                FTK_CHECK(0.F == shapeScores[11].score);
            }
            const auto shapeCuts = detectCuts(shapes, shapesRange);
            FTK_CHECK(1 == shapeCuts.size() &&
                shapesRange.start_time() + OTIO_NS::RationalTime(10.0, 24.0) == shapeCuts[0]);
        }

        void TimelineTest::_separateAudio()
        {
#if defined(TLRENDER_FFMPEG_PLUGIN)
            try
            {
                const ftk::Path path(TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0001.jpg");
                const ftk::Path audioPath(TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.wav");
                auto timeline = Timeline::create(_context, path.get(), audioPath.get());
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }
            try
            {
                const ftk::Path path(TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0001.jpg");
                const ftk::Path audioPath(TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.wav");
                auto timeline = Timeline::create(_context, path, audioPath);
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }
            try
            {
                const ftk::Path path(TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0001.jpg");
                _print(ftk::Format("Path: {0}").arg(path.get()));
                Options options;
                options.imageSeqAudio = ImageSeqAudio::None;
                auto timeline = Timeline::create(_context, path, options);
                const ftk::Path& audioPath = timeline->getAudioPath();
                FTK_CHECK(audioPath.isEmpty());
                _print(ftk::Format("Audio path: {0}").arg(audioPath.get()));
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }
            try
            {
                // A sequence: audio is looked for beside one, and a path
                // naming a single frame names a single frame.
                ftk::Path path(TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0001.jpg");
                path.setFrames(ftk::RangeI64(1, 3));
                _print(ftk::Format("Path: {0}").arg(path.get()));
                Options options;
                options.imageSeqAudio = ImageSeqAudio::Ext;
                auto timeline = Timeline::create(_context, path, options);
                const ftk::Path& audioPath = timeline->getAudioPath();
                FTK_CHECK(!audioPath.isEmpty());
                _print(ftk::Format("Audio path: {0}").arg(audioPath.get()));
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }
            try
            {
                ftk::Path path(TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0001.jpg");
                path.setFrames(ftk::RangeI64(1, 3));
                _print(ftk::Format("Path: {0}").arg(path.get()));
                Options options;
                options.imageSeqAudio = ImageSeqAudio::FileName;
                options.imageSeqAudioFileName = ftk::Path(
                    TLRENDER_SAMPLE_DATA, "AudioToneStereo.wav").get();
                auto timeline = Timeline::create(_context, path, options);
                const ftk::Path& audioPath = timeline->getAudioPath();
                FTK_CHECK(!audioPath.isEmpty());
                _print(ftk::Format("Audio path: {0}").arg(audioPath.get()));
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }

            // The same, by a relative path that already carries its range,
            // which is what listing a directory gives. expandSeq() searches
            // only when there is no range yet, and it is the search that
            // makes the path absolute, so this one stays relative all the way
            // to the media reference.
            try
            {
                const std::filesystem::path relative = std::filesystem::relative(
                    ftk::toFileSystem(TLRENDER_SAMPLE_DATA),
                    std::filesystem::current_path());
                if (!relative.empty())
                {
                    ftk::Path path(
                        ftk::fromFileSystem(relative),
                        "Seq/BART_2021-02-07.0001.jpg");
                    path.setFrames(ftk::RangeI64(1, 3));
                    FTK_CHECK(path.isSeq());
                    _print(ftk::Format("Path: {0}").arg(path.get()));
                    Options options;
                    options.imageSeqAudio = ImageSeqAudio::Ext;
                    auto timeline = Timeline::create(_context, path, options);
                    FTK_CHECK(!timeline->getAudioPath().isEmpty());
                    for (const auto& mediaPath : timeline->getMediaPaths())
                    {
                        _print(ftk::Format("Media path: {0}").arg(mediaPath.get()));
                        FTK_CHECK(std::filesystem::exists(
                            ftk::toFileSystem(mediaPath.getFileName(true))));
                    }
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }
#endif // TLRENDER_FFMPEG_PLUGIN
        }

        void TimelineTest::_mediaReferences()
        {
            // Switching between media references is checked by the image that
            // comes back and the resolution it is laid out at, neither of
            // which a build without image formats can produce.
            if (!canRead(_context, "SpatialLarge.png"))
            {
                _print("Skipped: no plugin reads the media reference fixtures");
                return;
            }

            // A clip may carry several media references, for example a proxy
            // and a full resolution version of the same media.
            //
            // The first clip of this timeline has a "Proxy" and a "Full"
            // reference, both authored with the same spatial coordinates, and
            // is active on "Proxy". The second clip has only a default
            // reference, at the proxy resolution, and is there to exercise the
            // fallback.
            //
            // The timeline is deliberately active on the proxy, since the
            // canvas is built from the largest media reference rather than
            // from the active one; a timeline that opens on a proxy still
            // renders at the full resolution it can be switched to.
            const ftk::Size2I smallSize(640, 360);
            const ftk::Size2I largeSize(1920, 1080);
            const ftk::Size2I canvasSize(1920, 1080);
            try
            {
                const ftk::Path path(TLRENDER_SAMPLE_DATA, "MultipleMediaRefs.otio");
                _print(ftk::Format("Path: {0}").arg(path.get()));
                auto timeline = Timeline::create(_context, path);

                // Every key used anywhere in the timeline is listed, including
                // the default key of the clip that has a single reference.
                const auto keys = timeline->getMediaReferenceKeys();
                FTK_CHECK(3 == keys.size());
                FTK_CHECK(keys.end() != std::find(keys.begin(), keys.end(), "Full"));
                FTK_CHECK(keys.end() != std::find(keys.begin(), keys.end(), "Proxy"));
                FTK_CHECK(keys.end() != std::find(
                    keys.begin(), keys.end(), OTIO_NS::Clip::default_media_key));

                // Without a key the clips are read from the media reference
                // OTIO has active.
                FTK_CHECK(timeline->getMediaReferenceKey().empty());
                std::optional<ftk::Box2F> bounds;
                {
                    auto request = timeline->getVideo(OTIO_NS::RationalTime(0.0, 24.0));
                    const VideoFrame videoFrame = request.future.get();
                    FTK_CHECK(!videoFrame.layers.empty());
                    FTK_CHECK(videoFrame.layers[0].image);
                    FTK_CHECK(smallSize == videoFrame.layers[0].image->getSize());
                    // The proxy is being read, but the canvas is built for the
                    // full resolution reference that the clip can be switched
                    // to, so no resolution is lost by opening on the proxy.
                    FTK_CHECK(canvasSize == videoFrame.canvasSize);
                    bounds = videoFrame.layers[0].bounds;
                    FTK_CHECK(bounds.has_value());
                }

                // Switching to the full resolution reference changes the image
                // that is read. The canvas and the box the clip occupies
                // within it are unchanged, which is the point of the feature:
                // the resolution changes underneath a fixed layout.
                timeline->setMediaReferenceKey("Full");
                FTK_CHECK("Full" == timeline->getMediaReferenceKey());
                // The reported information follows the media reference being
                // read, so that it describes what is on screen.
                FTK_CHECK(!timeline->getIOInfo().video.empty());
                FTK_CHECK(largeSize == timeline->getIOInfo().video[0].size);
                {
                    auto request = timeline->getVideo(OTIO_NS::RationalTime(0.0, 24.0));
                    const VideoFrame videoFrame = request.future.get();
                    FTK_CHECK(!videoFrame.layers.empty());
                    FTK_CHECK(videoFrame.layers[0].image);
                    FTK_CHECK(largeSize == videoFrame.layers[0].image->getSize());
                    FTK_CHECK(canvasSize == videoFrame.canvasSize);
                    FTK_CHECK(bounds == videoFrame.layers[0].bounds);
                }

                // The second clip has no reference under this key, so it falls
                // back to the default media key and is left as it was.
                {
                    auto request = timeline->getVideo(OTIO_NS::RationalTime(30.0, 24.0));
                    const VideoFrame videoFrame = request.future.get();
                    FTK_CHECK(!videoFrame.layers.empty());
                    FTK_CHECK(videoFrame.layers[0].image);
                    FTK_CHECK(smallSize == videoFrame.layers[0].image->getSize());
                    FTK_CHECK(canvasSize == videoFrame.canvasSize);
                }

                // A key set for a single clip overrides the timeline wide key.
                const auto otioClips =
                    timeline->getOTIOTimeline().value->find_children<OTIO_NS::Clip>();
                FTK_CHECK(2 == otioClips.size());
                timeline->setMediaReferenceKey(otioClips[0], "Proxy");
                FTK_CHECK("Proxy" == timeline->getMediaReferenceKey(otioClips[0]));
                {
                    auto request = timeline->getVideo(OTIO_NS::RationalTime(0.0, 24.0));
                    const VideoFrame videoFrame = request.future.get();
                    FTK_CHECK(!videoFrame.layers.empty());
                    FTK_CHECK(videoFrame.layers[0].image);
                    FTK_CHECK(smallSize == videoFrame.layers[0].image->getSize());
                    FTK_CHECK(bounds == videoFrame.layers[0].bounds);
                }

                // Clearing the key for the clip returns it to the timeline
                // wide key.
                timeline->setMediaReferenceKey(otioClips[0], std::string());
                FTK_CHECK(timeline->getMediaReferenceKey(otioClips[0]).empty());
                {
                    auto request = timeline->getVideo(OTIO_NS::RationalTime(0.0, 24.0));
                    const VideoFrame videoFrame = request.future.get();
                    FTK_CHECK(!videoFrame.layers.empty());
                    FTK_CHECK(videoFrame.layers[0].image);
                    FTK_CHECK(largeSize == videoFrame.layers[0].image->getSize());
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }

            // The same timeline as a bundle. Every media reference is mapped
            // to the memory it occupies in the bundle, not just the active
            // one, so that the active reference can be changed without
            // re-reading the file.
            //
            // Note that nothing here can be read from disk: the media only
            // exists inside the bundle, and "media/SpatialLarge.png" does not
            // resolve next to the sample data. Reading it at all proves it
            // came from the mapped memory.
            try
            {
                const ftk::Path path(TLRENDER_SAMPLE_DATA, "MultipleMediaRefs.otioz");
                _print(ftk::Format("Path: {0}").arg(path.get()));
                auto timeline = Timeline::create(_context, path);
                const auto otioClips =
                    timeline->getOTIOTimeline().value->find_children<OTIO_NS::Clip>();
                FTK_CHECK(2 == otioClips.size());

                // Both of the first clip's references are mapped, including
                // the one that is not active.
                const auto mediaReferences = otioClips[0]->media_references();
                FTK_CHECK(2 == mediaReferences.size());
                for (const auto& i : mediaReferences)
                {
                    FTK_CHECK(!timeline->getMem(i.second).empty());
                }

                // The bundle opens on the proxy and switches to the full
                // resolution reference without re-reading the file.
                {
                    auto request = timeline->getVideo(OTIO_NS::RationalTime(0.0, 24.0));
                    const VideoFrame videoFrame = request.future.get();
                    FTK_CHECK(!videoFrame.layers.empty());
                    FTK_CHECK(videoFrame.layers[0].image);
                    FTK_CHECK(smallSize == videoFrame.layers[0].image->getSize());
                    FTK_CHECK(canvasSize == videoFrame.canvasSize);
                }
                timeline->setMediaReferenceKey("Full");
                {
                    auto request = timeline->getVideo(OTIO_NS::RationalTime(0.0, 24.0));
                    const VideoFrame videoFrame = request.future.get();
                    FTK_CHECK(!videoFrame.layers.empty());
                    FTK_CHECK(videoFrame.layers[0].image);
                    FTK_CHECK(largeSize == videoFrame.layers[0].image->getSize());
                    FTK_CHECK(canvasSize == videoFrame.canvasSize);
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }

            // A bundle carrying only the active media. It opens, since the
            // media it is playing is there, but the reference that is missing
            // cannot be used. It is not read from the file system: the bundle
            // names the media, so reading a file of that name from somewhere
            // else would not be the media the bundle describes.
            try
            {
                const ftk::Path path(TLRENDER_SAMPLE_DATA, "MissingMediaRef.otioz");
                _print(ftk::Format("Path: {0}").arg(path.get()));
                auto timeline = Timeline::create(_context, path);

                const auto otioClips =
                    timeline->getOTIOTimeline().value->find_children<OTIO_NS::Clip>();
                const auto mediaReferences = otioClips[0]->media_references();
                FTK_CHECK(2 == mediaReferences.size());
                FTK_CHECK(!timeline->getMem(mediaReferences.at("Proxy")).empty());
                FTK_CHECK(timeline->getMem(mediaReferences.at("Full")).empty());

                // The active reference still reads.
                {
                    auto request = timeline->getVideo(OTIO_NS::RationalTime(0.0, 24.0));
                    const VideoFrame videoFrame = request.future.get();
                    FTK_CHECK(!videoFrame.layers.empty());
                    FTK_CHECK(videoFrame.layers[0].image);
                    FTK_CHECK(smallSize == videoFrame.layers[0].image->getSize());
                }

                // The missing reference does not. Its path resolves to a file
                // that exists next to the sample data, so this would give an
                // image if the media were being taken from the file system.
                timeline->setMediaReferenceKey("Full");
                {
                    auto request = timeline->getVideo(OTIO_NS::RationalTime(0.0, 24.0));
                    const VideoFrame videoFrame = request.future.get();
                    FTK_CHECK(!videoFrame.layers.empty());
                    FTK_CHECK(!videoFrame.layers[0].image);
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }

            // A bundle whose sequence is missing frames. Its content.otio
            // still describes all ninety, since an image sequence reference
            // cannot express gaps, so the frames the bundle does hold have to
            // stay addressable by frame number rather than being packed
            // together.
            try
            {
                const ftk::Path path(TLRENDER_SAMPLE_DATA, "PartialSeq.otioz");
                _print(ftk::Format("Path: {0}").arg(path.get()));
                auto timeline = Timeline::create(_context, path);

                const auto otioClips =
                    timeline->getOTIOTimeline().value->find_children<OTIO_NS::Clip>();
                const auto mediaReference = otioClips[0]->media_reference();
                const auto mem = timeline->getMem(mediaReference);

                // Indexed by frame number over the whole range, not by how
                // many frames are present.
                FTK_CHECK(90 == mem.size());
                const std::vector<size_t> missing = { 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 49 };
                for (size_t i = 0; i < mem.size(); ++i)
                {
                    const bool present = std::find(
                        missing.begin(), missing.end(), i) == missing.end();
                    FTK_CHECK(present == (mem[i].p != nullptr));
                }

                // The frames the bundle holds are JPEG, which not every
                // configuration builds. What is above this does not decode
                // anything, so it is checked either way.
                if (_context->getSystem<ReadSystem>()->getPlugin(getPath(
                    mediaReference,
                    timeline->getPath().getDir(),
                    ftk::PathOptions())))
                {
                    // A frame the bundle holds reads. Frame 30 sits
                    // after the first gap, so it would come back as the
                    // wrong image if the frames had been packed.
                    for (double frame : { 0.0, 30.0, 89.0 })
                    {
                        auto request = timeline->getVideo(
                            OTIO_NS::RationalTime(frame, 30.0));
                        const VideoFrame videoFrame = request.future.get();
                        FTK_CHECK(!videoFrame.layers.empty());
                        FTK_CHECK(videoFrame.layers[0].image);
                    }

                    // A frame it does not hold follows the policy the
                    // bundle declares, which for this one is black. It is
                    // not read from the file system whatever the policy says.
                    {
                        auto request = timeline->getVideo(
                            OTIO_NS::RationalTime(12.0, 30.0));
                        const VideoFrame videoFrame = request.future.get();
                        FTK_CHECK(!videoFrame.layers.empty());
                        const auto& image = videoFrame.layers[0].image;
                        FTK_CHECK(image);
                        if (image)
                        {
                            std::vector<uint8_t> zero(image->getByteCount(), 0);
                            FTK_CHECK(0 == memcmp(
                                image->getData(), zero.data(), zero.size()));
                        }
                    }
                }
                else
                {
                    _print("Skipped: no plugin reads the bundle's media");
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }

            // A frame that will not read has to reach the timeline's error
            // count under the error policy, rather than arriving as a blank
            // frame with nothing said about it.
            try
            {
                auto writeSystem = _context->getSystem<WriteSystem>();
                const ftk::Path path(
                    ftk::fromFileSystem(_getTempDir() / "TimelineGap.0001.png"));
                if (auto writePlugin = writeSystem->getPlugin(path))
                {
                    IOInfo writeInfo;
                    writeInfo.video.push_back(writePlugin->getInfo(
                        ftk::ImageInfo(
                            ftk::Size2I(16, 16), ftk::ImageType::RGB_U8)));
                    auto write = writeSystem->write(path, writeInfo);
                    // Frames 1 and 2 only, so 3 is missing.
                    for (int64_t frame : { 1, 2 })
                    {
                        write->writeVideo(
                            OTIO_NS::RationalTime(
                                static_cast<double>(frame), 24.0),
                            ftk::Image::create(writeInfo.video[0]));
                    }
                    write.reset();

                    ftk::Path seqPath(path);
                    seqPath.setFrames(ftk::RangeI64(1, 3));

                    Options options;
                    options.ioOptions["SeqIO/MissingFrames"] =
                        to_string(MissingFrames::Error);
                    auto timeline = Timeline::create(_context, seqPath, options);
                    FTK_CHECK(0 == timeline->getReadErrorCount());
                    auto request = timeline->getVideo(
                        OTIO_NS::RationalTime(3.0, 24.0));
                    request.future.get();
                    FTK_CHECK(timeline->getReadErrorCount() > 0);
                    FTK_CHECK(!timeline->getReadError().empty());
                    _print("Read error: " + timeline->getReadError());

                    // A range stated beyond the frames that exist, which is
                    // how a render in progress is opened. Nothing on disk
                    // changes; the timeline is simply the length the sequence
                    // is meant to be.
                    std::shared_ptr<Timeline> wideTimeline;
                    {
                        ftk::Path wide(path);
                        wide.setFrames(ftk::RangeI64(1, 100));
                        Options wideOptions;
                        wideOptions.ioOptions["SeqIO/MissingFrames"] =
                            to_string(MissingFrames::Black);
                        wideTimeline = Timeline::create(
                            _context, wide, wideOptions);
                        const auto timeRange = wideTimeline->getTimeRange();
                        FTK_CHECK(100 == timeRange.duration().value());

                        // A frame that exists, and one that does not.
                        auto have = wideTimeline->getVideo(
                            OTIO_NS::RationalTime(1.0, 24.0));
                        FTK_CHECK(have.future.get().layers[0].image);
                        auto pending = wideTimeline->getVideo(
                            OTIO_NS::RationalTime(80.0, 24.0));
                        FTK_CHECK(pending.future.get().layers[0].image);
                        FTK_CHECK(0 == wideTimeline->getReadErrorCount());
                    }

                    // A range of one frame survives being opened, as does a
                    // path naming a single frame: opening reads what it is
                    // given and never goes looking for the rest.
                    {
                        ftk::Path one(path);
                        one.setFrames(ftk::RangeI64(1, 1));
                        auto oneTimeline = Timeline::create(_context, one);
                        FTK_CHECK(
                            1 == oneTimeline->getTimeRange().duration().value());

                        auto bare = Timeline::create(_context, ftk::Path(path));
                        FTK_CHECK(
                            1 == bare->getTimeRange().duration().value());
                    }

                    // A structural policy answers a sparse sequence by
                    // building a clip over each run of frames that are there.
                    // The frames deliberately have a hole in the middle: runs
                    // that start at the beginning and run together would let a
                    // wrong mapping look right.
                    {
                        const ftk::Path sparsePath(
                            ftk::fromFileSystem(_getTempDir() / "TimelineSparse.0001.png"));
                        auto sparseWrite = writeSystem->write(
                            sparsePath, writeInfo);
                        for (int64_t frame : { 1, 2, 5, 6 })
                        {
                            sparseWrite->writeVideo(
                                OTIO_NS::RationalTime(
                                    static_cast<double>(frame), 24.0),
                                ftk::Image::create(writeInfo.video[0]));
                        }
                        sparseWrite.reset();

                        // Runs of 1-2 and 5-6 inside a range of 1-8.
                        ftk::Path statedPath(sparsePath);
                        statedPath.setFrames(ftk::RangeI64(1, 8));

                        // Skip puts the runs end to end, so the timeline is as
                        // long as the frames it has.
                        Options skipOptions;
                        skipOptions.ioOptions["SeqIO/MissingFrames"] =
                            to_string(MissingFrames::Skip);
                        auto skipTimeline = Timeline::create(
                            _context, statedPath, skipOptions);
                        FTK_CHECK(4 ==
                            skipTimeline->getTimeRange().duration().value());

                        // Each position names the frame it stands for and reads
                        // it. This is what the frame counter shows.
                        const std::vector<std::pair<double, int64_t> > skipped =
                        {
                            { 1.0, 1 }, { 2.0, 2 }, { 3.0, 5 }, { 4.0, 6 }
                        };
                        for (const auto& i : skipped)
                        {
                            const OTIO_NS::RationalTime time(i.first, 24.0);
                            const auto frame =
                                skipTimeline->getMediaFrame(time);
                            FTK_CHECK(frame.has_value());
                            FTK_CHECK(i.second == frame.value());
                            auto request = skipTimeline->getVideo(time);
                            FTK_CHECK(request.future.get().layers[0].image);
                        }
                        FTK_CHECK(0 == skipTimeline->getReadErrorCount());

                        // And the way back, which is what typing a frame number
                        // needs. A frame in the second run has to be found there
                        // rather than in the clip being looked at.
                        for (const auto& i : skipped)
                        {
                            const auto time = skipTimeline->getTimelineTime(
                                OTIO_NS::RationalTime(1.0, 24.0),
                                OTIO_NS::RationalTime(
                                    static_cast<double>(i.second), 24.0));
                            FTK_CHECK(time.has_value());
                            FTK_CHECK(i.first == time.value().value());
                        }

                        // A frame that is not there snaps to the last one
                        // before it, and one before them all to the first.
                        const std::vector<std::pair<int64_t, int64_t> > snap =
                        {
                            { 3, 2 },   // in the hole, so back to 2
                            { 4, 2 },
                            { 8, 6 },   // past the frames rendered so far
                            { 0, 1 }    // before the first, so up to it
                        };
                        for (const auto& i : snap)
                        {
                            const auto time = skipTimeline->getTimelineTime(
                                OTIO_NS::RationalTime(1.0, 24.0),
                                OTIO_NS::RationalTime(
                                    static_cast<double>(i.first), 24.0));
                            FTK_CHECK(time.has_value());
                            const auto frame =
                                skipTimeline->getMediaFrame(time.value());
                            FTK_CHECK(frame.has_value());
                            FTK_CHECK(i.second == frame.value());
                        }

                        // Gaps leaves the holes in, so the timeline is the range
                        // asked for and every frame keeps the time it had. The
                        // counter needs no mapping at all in this one.
                        Options gapsOptions;
                        gapsOptions.ioOptions["SeqIO/MissingFrames"] =
                            to_string(MissingFrames::Gaps);
                        auto gapsTimeline = Timeline::create(
                            _context, statedPath, gapsOptions);
                        FTK_CHECK(8 ==
                            gapsTimeline->getTimeRange().duration().value());
                        for (int64_t frame : { 1, 2, 5, 6 })
                        {
                            const OTIO_NS::RationalTime time(
                                static_cast<double>(frame), 24.0);
                            const auto at = gapsTimeline->getMediaFrame(time);
                            FTK_CHECK(at.has_value());
                            FTK_CHECK(frame == at.value());
                            auto request = gapsTimeline->getVideo(time);
                            FTK_CHECK(request.future.get().layers[0].image);
                        }
                        FTK_CHECK(0 == gapsTimeline->getReadErrorCount());

                        // A hole has no media, so there is no frame to name
                        // there and nothing is read for it.
                        for (int64_t frame : { 3, 4, 7, 8 })
                        {
                            FTK_CHECK(!gapsTimeline->getMediaFrame(
                                OTIO_NS::RationalTime(
                                    static_cast<double>(frame), 24.0)).
                                has_value());
                        }

                        // Both are one media played through, in runs rather
                        // than in one piece, so the frame numbers keep
                        // increasing and are worth showing in place of the
                        // timeline's own time.
                        FTK_CHECK(skipTimeline->isMediaTimeContinuous());
                        FTK_CHECK(gapsTimeline->isMediaTimeContinuous());

                        // The whole correspondence, for keeping what is said
                        // about a frame with the frame: Skip's is the two
                        // runs end to end, and with the holes left in the
                        // times are the media's, so there is nothing to map.
                        const MediaTimeMap map = skipTimeline->getMediaTimeMap();
                        FTK_CHECK(!map.isIdentity());
                        FTK_CHECK(24.0 == map.rate);
                        FTK_CHECK(2 == map.pieces.size());
                        if (2 == map.pieces.size())
                        {
                            FTK_CHECK((MediaTimeMap::Piece{ 1, 1, 2 }) == map.pieces[0]);
                            FTK_CHECK((MediaTimeMap::Piece{ 3, 5, 2 }) == map.pieces[1]);
                        }
                        const auto time = [](double value)
                        {
                            return OTIO_NS::RationalTime(value, 24.0);
                        };
                        for (const auto& i : skipped)
                        {
                            FTK_CHECK(time(static_cast<double>(i.second)) ==
                                map.toMedia(time(i.first)));
                            FTK_CHECK(time(i.first) ==
                                map.fromMedia(time(static_cast<double>(i.second))));
                        }
                        // A frame left out is at the one showing before it;
                        // one off either end counts on from the end, and
                        // comes back as it was.
                        FTK_CHECK(time(2.0) == map.fromMedia(time(3.0)));
                        FTK_CHECK(time(2.0) == map.fromMedia(time(4.0)));
                        FTK_CHECK(time(7.0) == map.fromMedia(time(9.0)));
                        FTK_CHECK(time(9.0) == map.toMedia(time(7.0)));
                        FTK_CHECK(time(0.0) == map.fromMedia(time(0.0)));
                        FTK_CHECK(time(0.0) == map.toMedia(time(0.0)));
                        // A range, by its first and last frames: media 2-5 is
                        // the two frames either side of the hole.
                        FTK_CHECK(OTIO_NS::TimeRange(time(2.0), time(2.0)) ==
                            map.fromMedia(OTIO_NS::TimeRange(time(2.0), time(4.0))));
                        FTK_CHECK(OTIO_NS::TimeRange(time(2.0), time(4.0)) ==
                            map.toMedia(OTIO_NS::TimeRange(time(2.0), time(2.0))));
                        FTK_CHECK(gapsTimeline->getMediaTimeMap().isIdentity());
                        FTK_CHECK(wideTimeline->getMediaTimeMap().isIdentity());
                    }

                    // A frame step reads every so many frames of a sequence
                    // that has them all, and the frames between are missing
                    // though they are on disk.
                    {
                        const ftk::Path stepPath(
                            ftk::fromFileSystem(_getTempDir() / "TimelineStep.0001.png"));
                        auto stepWrite = writeSystem->write(stepPath, writeInfo);
                        for (int64_t frame = 1; frame <= 10; ++frame)
                        {
                            stepWrite->writeVideo(
                                OTIO_NS::RationalTime(
                                    static_cast<double>(frame), 24.0),
                                ftk::Image::create(writeInfo.video[0]));
                        }
                        stepWrite.reset();
                        ftk::Path statedPath(stepPath);
                        statedPath.setFrames(ftk::RangeI64(1, 10));
                        const auto time = [](double value)
                        {
                            return OTIO_NS::RationalTime(value, 24.0);
                        };

                        // With nothing said about the frames left out they
                        // are skipped rather than each being an error:
                        // frames 1, 4, 7 and 10, end to end.
                        for (const std::string policy : { "", "Error", "Skip" })
                        {
                            Options options;
                            options.ioOptions["SeqIO/Step"] = "3";
                            if (!policy.empty())
                            {
                                options.ioOptions["SeqIO/MissingFrames"] = policy;
                            }
                            auto timeline = Timeline::create(
                                _context, statedPath, options);
                            _print(ftk::Format("Frame step of 3 over 10 frames, policy \"{0}\": {1} frames").
                                arg(policy).
                                arg(timeline->getTimeRange().duration().value()));
                            FTK_CHECK(4 == timeline->getTimeRange().duration().value());
                            const std::vector<std::pair<double, int64_t> > kept =
                            {
                                { 1.0, 1 }, { 2.0, 4 }, { 3.0, 7 }, { 4.0, 10 }
                            };
                            for (const auto& i : kept)
                            {
                                const auto frame = timeline->getMediaFrame(time(i.first));
                                FTK_CHECK(frame.has_value());
                                FTK_CHECK(i.second == frame.value());
                                auto request = timeline->getVideo(time(i.first));
                                const auto video = request.future.get();
                                FTK_CHECK(video.layers[0].image);
                                FTK_CHECK(!video.layers[0].missing);
                            }
                            FTK_CHECK(0 == timeline->getReadErrorCount());
                        }

                        // Gaps keeps each frame at its own time.
                        {
                            Options options;
                            options.ioOptions["SeqIO/Step"] = "3";
                            options.ioOptions["SeqIO/MissingFrames"] =
                                to_string(MissingFrames::Gaps);
                            auto timeline = Timeline::create(
                                _context, statedPath, options);
                            FTK_CHECK(10 == timeline->getTimeRange().duration().value());
                            for (int64_t frame : { 1, 4, 7, 10 })
                            {
                                const auto at = timeline->getMediaFrame(
                                    time(static_cast<double>(frame)));
                                FTK_CHECK(at.has_value());
                                FTK_CHECK(frame == at.value());
                            }
                            for (int64_t frame : { 2, 3, 5, 6, 8, 9 })
                            {
                                FTK_CHECK(!timeline->getMediaFrame(
                                    time(static_cast<double>(frame))).has_value());
                            }
                        }

                        // Hold repeats the frame of the step before, and
                        // Black stands in, for a frame that is on disk.
                        {
                            Options options;
                            options.ioOptions["SeqIO/Step"] = "3";
                            options.ioOptions["SeqIO/MissingFrames"] =
                                to_string(MissingFrames::Hold);
                            auto timeline = Timeline::create(
                                _context, statedPath, options);
                            FTK_CHECK(10 == timeline->getTimeRange().duration().value());
                            const std::vector<std::pair<int64_t, int64_t> > held =
                            {
                                { 1, 1 }, { 2, 1 }, { 3, 1 }, { 4, 4 }, { 6, 4 },
                                { 7, 7 }, { 9, 7 }, { 10, 10 }
                            };
                            for (const auto& i : held)
                            {
                                auto request = timeline->getVideo(
                                    time(static_cast<double>(i.first)));
                                const auto video = request.future.get();
                                FTK_CHECK(video.layers[0].image);
                                FTK_CHECK((i.first != i.second) == video.layers[0].missing);
                                if (i.first != i.second)
                                {
                                    FTK_CHECK(video.layers[0].heldFrom.has_value());
                                    FTK_CHECK(i.second == video.layers[0].heldFrom.value());
                                }
                            }
                            FTK_CHECK(0 == timeline->getReadErrorCount());

                            options.ioOptions["SeqIO/MissingFrames"] =
                                to_string(MissingFrames::Black);
                            auto black = Timeline::create(
                                _context, statedPath, options);
                            auto kept = black->getVideo(time(4.0)).future.get();
                            FTK_CHECK(!kept.layers[0].missing);
                            auto left = black->getVideo(time(5.0)).future.get();
                            FTK_CHECK(left.layers[0].missing);
                            FTK_CHECK(!left.layers[0].heldFrom.has_value());
                            FTK_CHECK(0 == black->getReadErrorCount());
                        }

                        // The step counts from the first frame of the range
                        // that was asked for: 2, 6 and 10 of frames 2 to 10.
                        {
                            ftk::Path fromTwo(stepPath);
                            fromTwo.setFrames(ftk::RangeI64(2, 10));
                            Options options;
                            options.ioOptions["SeqIO/Step"] = "4";
                            auto timeline = Timeline::create(
                                _context, fromTwo, options);
                            FTK_CHECK(3 == timeline->getTimeRange().duration().value());
                            const auto frame = timeline->getMediaFrame(time(3.0));
                            FTK_CHECK(frame.has_value());
                            FTK_CHECK(6 == frame.value());
                        }

                        // A step of one, or none, reads every frame.
                        FTK_CHECK(1 == getStep(IOOptions()));
                        FTK_CHECK(1 == getStep({ { "SeqIO/Step", "0" } }));
                        FTK_CHECK(10 == getStep({ { "SeqIO/Step", "10" } }));
                        FTK_CHECK(isStepFrame(11, 1, 10));
                        FTK_CHECK(!isStepFrame(12, 1, 10));
                        FTK_CHECK(isStepFrame(12, 1, 1));
                    }

                    // Without a structural policy a timeline time is the frame
                    // number.
                    {
                        const auto frame = wideTimeline->getMediaFrame(
                            OTIO_NS::RationalTime(80.0, 24.0));
                        FTK_CHECK(frame.has_value());
                        FTK_CHECK(80 == frame.value());
                    }

                    // Skip over a sequence whose frames are all there.
                    // One run rather than several, so the timeline is the
                    // single clip a complete sequence gets rather than one
                    // clip per run, and it still covers every frame.
                    {
                        const ftk::Path wholePath(
                            TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0001.jpg");
                        Options wholeOptions;
                        wholeOptions.ioOptions["SeqIO/MissingFrames"] =
                            to_string(MissingFrames::Skip);
                        auto whole = Timeline::create(
                            _context, wholePath, wholeOptions);
                        const OTIO_NS::TimeRange range = whole->getTimeRange();
                        _print(ftk::Format("Whole sequence skipped: {0}").
                            arg(range));
                        FTK_CHECK(range.duration().value() > 0.0);
                        auto request = whole->getVideo(range.start_time());
                        const VideoFrame frame = request.future.get();
                        FTK_CHECK(!frame.layers.empty());
                        FTK_CHECK(frame.layers[0].image);
                        FTK_CHECK(0 == whole->getReadErrorCount());
                    }

                    // Holding is not an error: the policy dealt with it.
                    options.ioOptions["SeqIO/MissingFrames"] =
                        to_string(MissingFrames::Hold);
                    auto held = Timeline::create(_context, seqPath, options);
                    auto heldRequest = held->getVideo(
                        OTIO_NS::RationalTime(3.0, 24.0));
                    const VideoFrame heldFrame = heldRequest.future.get();
                    FTK_CHECK(!heldFrame.layers.empty());
                    FTK_CHECK(heldFrame.layers[0].image);
                    FTK_CHECK(0 == held->getReadErrorCount());
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }

            // Clips may carry a color, which the timeline widget uses to color
            // the clip. This checks that the color survives being read, since
            // the color is optional and clips without one keep the default.
#if TLRENDER_OTIO_ITEM_COLOR
            try
            {
                const ftk::Path path(TLRENDER_SAMPLE_DATA, "ClipColors.otio");
                _print(ftk::Format("Path: {0}").arg(path.get()));
                auto timeline = Timeline::create(_context, path);
                const auto otioClips =
                    timeline->getOTIOTimeline().value->find_children<OTIO_NS::Clip>();
                FTK_CHECK(2 == otioClips.size());

                const auto color = otioClips[0]->color();
                FTK_CHECK(color.has_value());
                FTK_CHECK(0.75 == color.value().r());
                FTK_CHECK(0.25 == color.value().g());
                FTK_CHECK(0.125 == color.value().b());
                FTK_CHECK(1.0 == color.value().a());

                FTK_CHECK(!otioClips[1]->color().has_value());
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }
#else // TLRENDER_OTIO_ITEM_COLOR
            _print("Skipped: this OpenTimelineIO has no item colors");
#endif // TLRENDER_OTIO_ITEM_COLOR

            // Media frame numbers are only a coordinate on the timeline when
            // the timeline is one media played through. These are the two ways
            // that fails, and a caller showing a frame number has to count the
            // timeline instead for both of them.
            try
            {
                // Different media in each clip, so the numbering restarts at
                // every cut. The first two clips also run at a different rate
                // than the timeline, which repeats a number from one frame to
                // the next.
                auto cuts = Timeline::create(
                    _context,
                    ftk::Path(TLRENDER_SAMPLE_DATA, "MultipleClips.otio"));
                FTK_CHECK(!cuts->isMediaTimeContinuous());

                // One media, but taken twice, so the numbering goes backwards
                // at the join.
                auto repeated = Timeline::create(
                    _context,
                    ftk::Path(TLRENDER_SAMPLE_DATA, "RepeatClip.otio"));
                FTK_CHECK(!repeated->isMediaTimeContinuous());

                // One media in one piece, which is the ordinary case.
                auto single = Timeline::create(
                    _context,
                    ftk::Path(TLRENDER_SAMPLE_DATA, "SingleClip.otio"));
                FTK_CHECK(single->isMediaTimeContinuous());

                // Nothing to map where media times are not continuous, and
                // times pass through.
                FTK_CHECK(cuts->getMediaTimeMap().isIdentity());
                FTK_CHECK(repeated->getMediaTimeMap().isIdentity());
                const OTIO_NS::RationalTime time(12.0, 24.0);
                FTK_CHECK(time == cuts->getMediaTimeMap().toMedia(time));
                FTK_CHECK(time == cuts->getMediaTimeMap().fromMedia(time));
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }
        }

        void TimelineTest::_synchronous()
        {
            // A timeline with no thread has to produce what a threaded one
            // produces; it is the same request path, run by the caller.
            const ftk::Path path(TLRENDER_SAMPLE_DATA, "SingleClipSeq.otioz");
            Options options;
            options.threaded = false;
            auto sync = Timeline::create(_context, path, options);
            auto threaded = Timeline::create(_context, path);
            FTK_CHECK(sync->getTimeRange() == threaded->getTimeRange());
            FTK_CHECK(sync->getIOInfo().video == threaded->getIOInfo().video);

            const size_t frameCount = std::min(
                static_cast<size_t>(sync->getTimeRange().duration().value()),
                size_t(5));
            for (size_t i = 0; i < frameCount; ++i)
            {
                const OTIO_NS::RationalTime time(i, 24.0);

                // The future is already resolved when there is no thread.
                auto request = sync->getVideo(time);
                FTK_CHECK(request.future.valid());
                FTK_CHECK(request.future.wait_for(std::chrono::seconds(0)) ==
                    std::future_status::ready);
                const VideoFrame a = request.future.get();

                auto other = threaded->getVideo(time);
                const VideoFrame b = other.future.get();

                FTK_CHECK(a.layers.size() == b.layers.size());
                for (size_t j = 0; j < a.layers.size(); ++j)
                {
                    const auto& imageA = a.layers[j].image;
                    const auto& imageB = b.layers[j].image;
                    FTK_CHECK(!imageA == !imageB);
                    if (imageA && imageB)
                    {
                        FTK_CHECK(imageA->getSize() == imageB->getSize());
                        FTK_CHECK(imageA->getByteCount() == imageB->getByteCount());
                        FTK_CHECK(0 == memcmp(
                            imageA->getData(),
                            imageB->getData(),
                            imageB->getByteCount()));
                    }
                }
            }
            _print("synchronous timeline matches the threaded one");
        }

        void TimelineTest::_media()
        {
            // Reading media named by path out of a bundle, which is what a
            // thumbnail needs: the frames are byte ranges, so opening the
            // media path directly would not find a file.
            const ftk::Path path(TLRENDER_SAMPLE_DATA, "SingleClipSeq.otioz");
            Options options;
            options.threaded = false;
            auto timeline = Timeline::create(_context, path, options);

            const auto mediaPaths = timeline->getMediaPaths();
            FTK_CHECK(!mediaPaths.empty());
            for (const auto& mediaPath : mediaPaths)
            {
                _print(ftk::Format("Media: {0}").arg(mediaPath.get()));

                IOInfo info;
                if (!timeline->getMediaInfo(mediaPath, info))
                {
                    // No plugin can read this media; a build without any
                    // image formats can read none of it.
                    continue;
                }
                if (info.video.empty())
                {
                    // A bundle carries its audio as media too.
                    continue;
                }

                auto future = timeline->readMedia(
                    mediaPath, info.videoTime->start_time());
                FTK_CHECK(future.valid());
                // No thread, so the read is already done.
                FTK_CHECK(future.wait_for(std::chrono::seconds(0)) ==
                    std::future_status::ready);
                const VideoData data = future.get();
                FTK_CHECK(data.image);
                FTK_CHECK(data.image->getSize() == info.video[0].size);
            }

            // Media that is not in the timeline.
            IOInfo info;
            FTK_CHECK(!timeline->getMediaInfo(
                ftk::Path("/nowhere/absent.exr"), info));
            FTK_CHECK(!timeline->readMedia(
                ftk::Path("/nowhere/absent.exr"),
                OTIO_NS::RationalTime(0.0, 24.0)).valid());

            // A plain file is a timeline of one clip, and its own path names
            // that clip's media. That is what lets a caller always ask by
            // (timeline, media) without knowing which it has.
            const ftk::Path seqPath(
                TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0001.jpg");
            // Making a timeline out of a plain file needs a plugin that
            // reads it; a build with no image formats cannot, and asking
            // throws rather than returning nothing.
            const bool seqReadable =
                canRead(_context, "Seq/BART_2021-02-07.0001.jpg");
            if (seqReadable)
            {
                auto seqTimeline = Timeline::create(_context, seqPath, options);
                const auto seqMedia = seqTimeline->getMediaPaths();
                for (const auto& i : seqMedia)
                {
                    _print(ftk::Format("Seq media: {0}").arg(i.get()));
                }
                // More than one: the sequence, and the audio file found
                // beside it. What matters is that the file's own path names
                // its media.
                const auto j = std::find_if(
                    seqMedia.begin(),
                    seqMedia.end(),
                    [&seqPath](const ftk::Path& i)
                    {
                        return i.get() == seqPath.get();
                    });
                FTK_CHECK(j != seqMedia.end());
                // Only a build with an image format can read it, but
                // whichever build this is, saying it read something and
                // returning nothing would be wrong.
                IOInfo seqInfo;
                if (seqTimeline->getMediaInfo(seqPath, seqInfo))
                {
                    FTK_CHECK(!seqInfo.video.empty());
                }
            }

            // The decoding thread count is configurable, and is read where
            // the pool is started rather than being a constant.
            // The bundle rather than the image sequence: what is being
            // checked is how the options reach the pool, which does not
            // depend on any format being readable.
            {
                Options threadOptions;
                threadOptions.readThreadCount = 3;
                auto t = Timeline::create(_context, path, threadOptions);
                FTK_CHECK(3 == t->getReadThreadCount());
                auto d = Timeline::create(_context, path);
                FTK_CHECK(d->getReadThreadCount() == getDefaultReadThreadCount());

                // How many requests are in flight follows the thread count,
                // so asking for more decoding threads is not undone by a
                // separate limit that nothing mentions. This used to stop at
                // sixteen whatever the thread count said.
                FTK_CHECK(6 == t->getVideoRequestMax());
                Options manyOptions;
                manyOptions.readThreadCount = 24;
                auto many = Timeline::create(_context, path, manyOptions);
                FTK_CHECK(24 == many->getReadThreadCount());
                FTK_CHECK(many->getVideoRequestMax() > 16);

                // Zero threads must not mean zero requests in flight: that
                // would leave a timeline without a thread waiting for a
                // request nothing was ever going to pick up.
                Options zeroOptions;
                zeroOptions.threaded = false;
                zeroOptions.readThreadCount = 0;
                auto zero = Timeline::create(_context, path, zeroOptions);
                FTK_CHECK(zero->getVideoRequestMax() > 0);
                auto zeroRequest = zero->getVideo(
                    zero->getTimeRange().start_time());
                FTK_CHECK(zeroRequest.future.valid());
                FTK_CHECK(zeroRequest.future.wait_for(std::chrono::seconds(0)) ==
                    std::future_status::ready);
            }

            _print("named media read from a bundle");
        }

        void TimelineTest::_requestPriority()
        {
            _requestPriority(false);
            _requestPriority(true);
        }

        void TimelineTest::_requestPriority(bool reverse)
        {
            // One thread, so the frames are read one at a time and the order
            // they are served in shows. Every frame of the sequence is asked
            // for, in order of time, with the priority set first.
            if (!canRead(_context, "Seq/BART_2021-02-07.0001.jpg"))
            {
                return;
            }
            Options options;
            options.readThreadCount = 1;
            auto timeline = Timeline::create(
                _context,
                ftk::expandSeq(ftk::Path(TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0001.jpg")),
                options);
            const OTIO_NS::TimeRange& timeRange = timeline->getTimeRange();
            const int count = static_cast<int>(timeRange.duration().value());
            FTK_CHECK(count >= 30);
            const int priority = reverse ? count / 3 : count * 2 / 3;
            const double rate = timeRange.duration().rate();
            timeline->setRequestPriority(
                timeRange.start_time() + OTIO_NS::RationalTime(priority, rate),
                reverse);
            std::vector<VideoRequest> requests;
            for (int i = 0; i < count; ++i)
            {
                requests.push_back(timeline->getVideo(
                    timeRange.start_time() + OTIO_NS::RationalTime(i, rate)));
            }

            // Which pass of looking each one was seen done in; those done
            // between two looks tie.
            std::vector<int> done(count, -1);
            int remaining = count;
            const auto start = std::chrono::steady_clock::now();
            for (int pass = 0;
                remaining > 0 &&
                std::chrono::steady_clock::now() - start < std::chrono::seconds(30);
                ++pass)
            {
                for (int i = 0; i < count; ++i)
                {
                    if (done[i] < 0 &&
                        requests[i].future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                    {
                        done[i] = pass;
                        --remaining;
                    }
                }
                std::this_thread::sleep_for(std::chrono::microseconds(100));
            }
            FTK_CHECK(0 == remaining);

            // Those the playhead reaches first are all done before any of the
            // others. The first two asked for can be taken before the rest
            // are asked for, and are left out.
            const auto first = [&](int i)
            {
                return reverse ? i <= priority : i >= priority;
            };
            int firstDone = -1;
            int othersDone = std::numeric_limits<int>::max();
            for (int i = 2; i < count; ++i)
            {
                if (first(i))
                {
                    firstDone = std::max(firstDone, done[i]);
                }
                else
                {
                    othersDone = std::min(othersDone, done[i]);
                }
            }
            _print(ftk::Format("Request priority {0}: first done by pass {1}, the others from pass {2}").
                arg(reverse ? "reverse" : "forward").
                arg(firstDone).
                arg(othersDone));
            FTK_CHECK(firstDone <= othersDone);
        }

        void TimelineTest::_pickRead()
        {
            // Frames by number, with the playhead at ten.
            const OTIO_NS::RationalTime playhead(10.0, 24.0);
            const auto candidates = [](const std::vector<int>& frames, bool wasAhead = true)
            {
                std::vector<ReadCandidate> out;
                for (const int frame : frames)
                {
                    out.push_back({ OTIO_NS::RationalTime(frame, 24.0), wasAhead, true });
                }
                return out;
            };
            const auto declined = [](const ReadPick& pick)
            {
                return std::set<size_t>(pick.declined.begin(), pick.declined.end());
            };

            // Stopped, the nearest ahead is next and nothing is declined,
            // however long frames take.
            ReadPick pick = pickRead(
                candidates({ 8, 14, 11, 12 }), &playhead, false, false, 5.0);
            FTK_CHECK(pick.next == 2);
            FTK_CHECK(pick.declined.empty());

            // Playing, those the playhead reaches before they are decoded
            // are declined, as are those it has passed.
            pick = pickRead(
                candidates({ 9, 10, 11, 12, 13, 14 }), &playhead, false, true, 3.0);
            FTK_CHECK(pick.next == 4);
            FTK_CHECK((declined(pick) == std::set<size_t>{ 0, 1, 2, 3 }));

            // A decode much shorter than a frame declines nothing.
            pick = pickRead(
                candidates({ 10, 11 }), &playhead, false, true, .4);
            FTK_CHECK(pick.next == 0);
            FTK_CHECK(pick.declined.empty());

            // With nothing that can make it, the furthest ahead is decoded
            // and the rest declined, to make room for frames that can.
            pick = pickRead(
                candidates({ 10, 12, 11 }), &playhead, false, true, 8.0);
            FTK_CHECK(pick.next == 1);
            FTK_CHECK((declined(pick) == std::set<size_t>{ 0, 2 }));

            // A frame that was behind when it was asked for is one a loop
            // comes to: kept, and decoded when nothing is ahead.
            pick = pickRead(
                candidates({ 1, 2 }, false), &playhead, false, true, 3.0);
            FTK_CHECK(pick.next == 0);
            FTK_CHECK(pick.declined.empty());

            // All passed: nothing is decoded.
            pick = pickRead(
                candidates({ 1, 2 }), &playhead, false, true, 3.0);
            FTK_CHECK(!pick.next);
            FTK_CHECK((declined(pick) == std::set<size_t>{ 0, 1 }));

            // In reverse, ahead is toward the start.
            pick = pickRead(
                candidates({ 11, 10, 9, 8, 7, 6 }), &playhead, true, true, 3.0);
            FTK_CHECK(pick.next == 4);
            FTK_CHECK((declined(pick) == std::set<size_t>{ 0, 1, 2, 3 }));

            // A frame that is not skippable is not given up on, and comes
            // before the rest while playing.
            std::vector<ReadCandidate> mixed = candidates({ 11, 14 });
            mixed.push_back({ OTIO_NS::RationalTime(9.0, 24.0), true, false });
            pick = pickRead(mixed, &playhead, false, true, 3.0);
            FTK_CHECK(pick.next == 2);
            FTK_CHECK((declined(pick) == std::set<size_t>{ 0 }));

            // Without a playhead, in the order asked.
            pick = pickRead(
                candidates({ 5, 4 }), nullptr, false, false, 0.0);
            FTK_CHECK(pick.next == 0);
            FTK_CHECK(!pickRead({}, &playhead, false, true, 0.0).next);
        }
}
}
