// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/TimelineTest/PlayerTest.h>

#include <tlRender/Timeline/Player.h>
#include <tlRender/Timeline/System.h>
#include <tlRender/Timeline/Util.h>

#include <tlRender/IO/System.h>

#include <ftk/Core/Context.h>
#include <ftk/Core/Memory.h>
#include <ftk/Core/Assert.h>
#include <ftk/Core/Format.h>
#include <ftk/Core/Time.h>

#include <opentimelineio/clip.h>
#include <opentimelineio/externalReference.h>
#include <opentimelineio/gap.h>
#include <opentimelineio/imageSequenceReference.h>
#include <opentimelineio/timeline.h>
#include <opentimelineio/track.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace tl
{
    namespace timeline_tests
    {
        namespace
        {
            // How long to let the playback thread run in each state. This is
            // spent waiting rather than working, and it is multiplied by the
            // number of timelines, loop modes, and playback states covered
            // below, so it dominates the time this test takes. Keep it short.
            const std::chrono::duration<float> playbackTime(0.25F);

            void waitForPlayback()
            {
                const auto t = std::chrono::steady_clock::now();
                std::chrono::duration<float> diff;
                do
                {
                    ftk::sleep(std::chrono::milliseconds(10));
                    diff = std::chrono::steady_clock::now() - t;
                } while (diff < playbackTime);
            }

            // Tick the players for the frame time the context has, in the
            // paced tests, which count frames against refreshes that are
            // given rather than waited for: the players' clocks then read
            // those times and not the wall clock.
            //
            // The system is ticked itself. Through the context it is
            // ticked at most once a millisecond by the wall clock, counted
            // from the context's own reading of it, so a test that waits a
            // millisecond and a quarter between ticks depends on nothing
            // holding it up for that quarter between its reading and the
            // context's: held up, the tick after is not made, the player
            // misses a refresh, and a frame is held and the next skipped
            // (seen on a CI runner, once in many runs).
            void tickPaced(const std::shared_ptr<ftk::Context>& context)
            {
                context->getSystem<System>()->tick();
            }

            // The frames a SlowDecode was asked for, and whether each was
            // to be decoded in parallel.
            struct ReadLog
            {
                std::mutex mutex;
                std::vector<std::pair<double, bool> > reads;
            };

            // A sequence that takes a while to decode, for _slowSeq() and
            // _slowSeqSeek().
            class SlowDecode : public IDecode
            {
            public:
                explicit SlowDecode(
                    std::chrono::milliseconds time,
                    const std::shared_ptr<ReadLog>& log = nullptr) :
                    _time(time),
                    _log(log)
                {}

                IOInfo getInfo(
                    const std::string&,
                    const ftk::MemFile*) override
                {
                    IOInfo out;
                    out.video.push_back(ftk::ImageInfo(16, 16, ftk::ImageType::RGB_U8));
                    return out;
                }

                VideoData readVideo(
                    const std::string&,
                    const ftk::MemFile*,
                    const OTIO_NS::RationalTime& time,
                    const IOOptions& options) override
                {
                    if (_log)
                    {
                        const auto i = options.find("SeqIO/Parallel");
                        std::unique_lock<std::mutex> lock(_log->mutex);
                        _log->reads.push_back(
                            { time.value(), i != options.end() && "1" == i->second });
                    }
                    ftk::sleep(_time);
                    return VideoData(
                        time,
                        0,
                        ftk::Image::create(ftk::ImageInfo(16, 16, ftk::ImageType::RGB_U8)));
                }

            private:
                std::chrono::milliseconds _time;
                std::shared_ptr<ReadLog> _log;
            };

            class SlowPlugin : public IReadPlugin
            {
            public:
                static std::shared_ptr<SlowPlugin> create(
                    std::chrono::milliseconds time,
                    const std::shared_ptr<ftk::LogSystem>& logSystem,
                    const std::shared_ptr<ReadLog>& log = nullptr)
                {
                    auto out = std::make_shared<SlowPlugin>();
                    out->_time = time;
                    out->_log = log;
                    out->_init("Slow", { { ".slowseq", FileType::Seq } }, logSystem);
                    return out;
                }

                std::shared_ptr<IDecode> decode(const IOOptions&) override
                {
                    return std::make_shared<SlowDecode>(_time, _log);
                }

            private:
                std::chrono::milliseconds _time;
                std::shared_ptr<ReadLog> _log;
            };

            // Empty files to stand for the frames of a SlowDecode sequence,
            // and the path of the first.
            ftk::Path slowSequence(const std::filesystem::path& dir, int count)
            {
                std::filesystem::create_directories(dir);
                for (int i = 1; i <= count; ++i)
                {
                    std::string number = std::to_string(i);
                    number.insert(0, 4 - number.size(), '0');
                    std::ofstream(dir / ("SlowSeq." + number + ".slowseq"));
                }
                return ftk::expandSeq(ftk::Path(
                    ftk::fromFileSystem(dir / "SlowSeq.0001.slowseq")));
            }
        }

        PlayerTest::PlayerTest(const std::shared_ptr<ftk::Context>& context) :
            ITest(context, "timeline_tests::PlayerTest")
        {}

        std::shared_ptr<PlayerTest> PlayerTest::create(const std::shared_ptr<ftk::Context>& context)
        {
            return std::shared_ptr<PlayerTest>(new PlayerTest(context));
        }

        void PlayerTest::run()
        {
            _enums();
            _player();
            _seqAndAudio();
            _compare();
            _compareMediaReferences();
            _readBehind();
            _preroll();
            _playEveryFrame();
            _outsideInOut();
            _jumps();
            _sameTick();
            _paced();
            _pacedSecondDisplay();
            _pacedSecondDisplayEdge();
            _pausedFrame();
            _pacedSwitch();
            _slowSeq();
            _slowSeqSeek();
            _parallelReads();
        }

        void PlayerTest::_enums()
        {
            FTK_TEST_ENUM(Playback);
            FTK_TEST_ENUM(Loop);
            FTK_TEST_ENUM(TimeAction);
        }

        void PlayerTest::_player()
        {
            // Test timeline players.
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
                ftk::Path(TLRENDER_SAMPLE_DATA, "SingleClipSeq.otioz")
            };
            for (const auto& path : paths)
            {
                try
                {
                    _print(ftk::Format("Timeline: {0}").arg(path.get()));
                    // Opened the way an application opens: gathering a frame
                    // into the sequence it belongs to is getPaths()' job, not
                    // the timeline's.
                    ftk::DirListOptions dirListOptions;
                    dirListOptions.seqExts = getExts(
                        _context, static_cast<int>(FileType::Seq));
                    const auto opened = getPaths(_context, path, dirListOptions);
                    auto timeline = Timeline::create(
                        _context, opened.empty() ? path : opened.front());
                    auto player = Player::create(_context, timeline);
                    FTK_CHECK(player->getTimeline());
                    _player(player);
                }
                catch (const std::exception& e)
                {
                    _error(e.what());
                }
            }
        }

        void PlayerTest::_player(const std::shared_ptr<Player>& player)
        {
            const ftk::Path& path = player->getPath();
            const ftk::Path& audioPath = player->getAudioPath();
            const Options options = player->getOptions();
            const OTIO_NS::TimeRange& timeRange = player->getTimeRange();
            const IOInfo& ioInfo = player->getIOInfo();
            const double defaultSpeed = player->getDefaultSpeed();
            double speed = player->getSpeed();
            _print(ftk::Format("Path: {0}").arg(path.get()));
            _print(ftk::Format("Audio path: {0}").arg(audioPath.get()));
            _print(ftk::Format("Time range: {0}").arg(timeRange));
            if (!ioInfo.video.empty())
            {
                _print(ftk::Format("Video: {0}").arg(ioInfo.video.size()));
            }
            if (ioInfo.audio.isValid())
            {
                _print(ftk::Format("Audio: {0} {1} {2}").
                    arg(ioInfo.audio.channelCount).
                    arg(ioInfo.audio.type).
                    arg(ioInfo.audio.sampleRate));
            }
            _print(ftk::Format("Default speed: {0}").arg(defaultSpeed));
            _print(ftk::Format("Speed: {0}").arg(speed));

            // Test the playback speed.
            auto speedObserver = ftk::Observer<double>::create(
                player->observeSpeed(),
                [&speed](double value)
                {
                    speed = value;
                });
            const double doubleSpeed = defaultSpeed * 2.0;
            player->setSpeed(doubleSpeed);
            FTK_CHECK(doubleSpeed == speed);
            player->setSpeed(defaultSpeed);

            // Test the playback mode.
            Playback playback = Playback::Stop;
            auto playbackObserver = ftk::Observer<Playback>::create(
                player->observePlayback(),
                [&playback](Playback value)
                {
                    playback = value;
                });
            player->setPlayback(Playback::Forward);
            FTK_CHECK(Playback::Forward == player->getPlayback());
            FTK_CHECK(Playback::Forward == playback);

            // Test the playback loop mode.
            Loop loop = Loop::Loop;
            auto loopObserver = ftk::Observer<Loop>::create(
                player->observeLoop(),
                [&loop](Loop value)
                {
                    loop = value;
                });
            player->setLoop(Loop::Once);
            FTK_CHECK(Loop::Once == player->getLoop());
            FTK_CHECK(Loop::Once == loop);

            // Test the current time.
            player->setPlayback(Playback::Stop);
            OTIO_NS::RationalTime currentTime;
            auto currentTimeObserver = ftk::Observer<OTIO_NS::RationalTime>::create(
                player->observeCurrentTime(),
                [&currentTime](const OTIO_NS::RationalTime& value)
                {
                    currentTime = value;
                });
            player->seek(timeRange.start_time());
            FTK_CHECK(timeRange.start_time() == player->getCurrentTime());
            FTK_CHECK(timeRange.start_time() == currentTime);
            const double rate = timeRange.duration().rate();
            player->seek(
                timeRange.start_time() + OTIO_NS::RationalTime(1.0, rate));
            FTK_CHECK(
                timeRange.start_time() + OTIO_NS::RationalTime(1.0, rate) ==
                currentTime);
            player->gotoEnd();
            FTK_CHECK(timeRange.end_time_inclusive() == currentTime);
            player->gotoStart();
            FTK_CHECK(timeRange.start_time() == currentTime);
            player->frameNext();
            FTK_CHECK(
                timeRange.start_time() + OTIO_NS::RationalTime(1.0, rate) ==
                currentTime);
            player->timeAction(TimeAction::FrameNextX10);
            player->timeAction(TimeAction::FrameNextX100);
            player->framePrev();
            player->timeAction(TimeAction::FramePrevX10);
            player->timeAction(TimeAction::FramePrevX100);
            player->timeAction(TimeAction::JumpForward1s);
            player->timeAction(TimeAction::JumpForward10s);
            player->timeAction(TimeAction::JumpBack1s);
            player->timeAction(TimeAction::JumpBack10s);

            // Test the in/out points.
            OTIO_NS::TimeRange inOutRange;
            auto inOutRangeObserver = ftk::Observer<OTIO_NS::TimeRange>::create(
                player->observeInOutRange(),
                [&inOutRange](const OTIO_NS::TimeRange& value)
                {
                    inOutRange = value;
                });
            player->setInOutRange(OTIO_NS::TimeRange(
                timeRange.start_time(),
                OTIO_NS::RationalTime(10.0, rate)));
            FTK_CHECK(OTIO_NS::TimeRange(
                timeRange.start_time(),
                OTIO_NS::RationalTime(10.0, rate)) == player->getInOutRange());
            FTK_CHECK(OTIO_NS::TimeRange(
                timeRange.start_time(),
                OTIO_NS::RationalTime(10.0, rate)) == inOutRange);
            player->seek(timeRange.start_time() + OTIO_NS::RationalTime(1.0, rate));
            player->setInPoint();
            player->seek(timeRange.start_time() + OTIO_NS::RationalTime(10.0, rate));
            player->setOutPoint();
            FTK_CHECK(OTIO_NS::TimeRange(
                timeRange.start_time() + OTIO_NS::RationalTime(1.0, rate),
                OTIO_NS::RationalTime(10.0, rate)) == inOutRange);
            player->resetInPoint();
            player->resetOutPoint();
            FTK_CHECK(OTIO_NS::TimeRange(timeRange.start_time(), timeRange.duration()) == inOutRange);

            // Test the I/O options.
            IOOptions ioOptions;
            auto ioOptionsObserver = ftk::Observer<IOOptions>::create(
                player->observeIOOptions(),
                [&ioOptions](const IOOptions& value)
                {
                    ioOptions = value;
                });
            IOOptions ioOptions2;
            ioOptions2["Layer"] = "1";
            player->setIOOptions(ioOptions2);
            FTK_CHECK(ioOptions2 == player->getIOOptions());
            FTK_CHECK(ioOptions2 == ioOptions);
            player->setIOOptions({});

            // Test the video layers.
            int videoLayer = 0;
            std::vector<int> compareVideoLayers;
            auto videoLayerObserver = ftk::Observer<int>::create(
                player->observeVideoLayer(),
                [&videoLayer](int value)
                {
                    videoLayer = value;
                });
            auto compareVideoLayersObserver = ftk::ListObserver<int>::create(
                player->observeCompareVideoLayers(),
                [&compareVideoLayers](const std::vector<int>& value)
                {
                    compareVideoLayers = value;
                });
            int videoLayer2 = 1;
            player->setVideoLayer(videoLayer2);
            FTK_CHECK(videoLayer2 == player->getVideoLayer());
            FTK_CHECK(videoLayer2 == videoLayer);
            std::vector<int> compareVideoLayers2 = { 2, 3 };
            player->setCompareVideoLayers(compareVideoLayers2);
            FTK_CHECK(compareVideoLayers2 == player->getCompareVideoLayers());
            FTK_CHECK(compareVideoLayers2 == compareVideoLayers);
            player->setVideoLayer(0);
            player->setCompareVideoLayers({});

            // Test audio.
            float volume = 1.F;
            auto volumeObserver = ftk::Observer<float>::create(
                player->observeVolume(),
                [&volume](float value)
                {
                    volume = value;
                });
            player->setVolume(.5F);
            FTK_CHECK(.5F == player->getVolume());
            FTK_CHECK(.5F == volume);
            player->setVolume(1.F);

            bool mute = false;
            auto muteObserver = ftk::Observer<bool>::create(
                player->observeMute(),
                [&mute](bool value)
                {
                    mute = value;
                });
            player->setMute(true);
            FTK_CHECK(player->isMuted());
            FTK_CHECK(mute);
            player->setMute(false);

            std::vector<bool> channelMute = { false, false };
            auto channelMuteObserver = ftk::ListObserver<bool>::create(
                player->observeChannelMute(),
                [&channelMute](const std::vector<bool>& value)
                {
                    channelMute = value;
                });
            player->setChannelMute({ true, true });
            FTK_CHECK(player->getChannelMute() == std::vector<bool>({ true, true }));
            FTK_CHECK(channelMute[0]);
            FTK_CHECK(channelMute[1]);
            player->setChannelMute({ false, false });

            double audioOffset = 0.0;
            auto audioOffsetObserver = ftk::Observer<double>::create(
                player->observeAudioOffset(),
                [&audioOffset](double value)
                {
                    audioOffset = value;
                });
            player->setAudioOffset(0.5);
            FTK_CHECK(0.5 == player->getAudioOffset());
            FTK_CHECK(0.5 == audioOffset);
            player->setAudioOffset(0.0);
            
            // Test frames.
            {
                PlayerCacheOptions cacheOptions;
                auto cacheOptionsObserver = ftk::Observer<PlayerCacheOptions>::create(
                    player->observeCacheOptions(),
                    [&cacheOptions](const PlayerCacheOptions& value)
                    {
                        cacheOptions = value;
                    });
                cacheOptions.videoGB = 1.F;
                player->setCacheOptions(cacheOptions);
                FTK_CHECK(cacheOptions == player->getCacheOptions());

                auto currentVideoObserver = ftk::ListObserver<VideoFrame>::create(
                    player->observeCurrentVideo(),
                    [this](const std::vector<VideoFrame>& value)
                    {
                        std::stringstream ss;
                        ss << "Video time: ";
                        if (!value.empty())
                        {
                            ss << value.front().time;
                        }
                        _print(ss.str());
                    });
                auto currentAudioObserver = ftk::ListObserver<AudioFrame>::create(
                    player->observeCurrentAudio(),
                    [this](const std::vector<AudioFrame>& value)
                    {
                        for (const auto& i : value)
                        {
                            std::stringstream ss;
                            ss << "Audio time: " << i.seconds;
                            _print(ss.str());
                        }
                    });
                auto cacheInfoObserver = ftk::Observer<PlayerCacheInfo>::create(
                    player->observeCacheInfo(),
                    [this](const PlayerCacheInfo& value)
                    {
                        {
                            std::stringstream ss;
                            ss << "Video/audio cached frames: " << value.video.size() << "/" << value.audio.size();
                            _print(ss.str());
                        }
                    });

                for (const auto& loop : getLoopEnums())
                {
                    player->seek(timeRange.start_time());
                    player->setLoop(loop);
                    player->setPlayback(Playback::Forward);
                    waitForPlayback();

                    player->seek(timeRange.end_time_inclusive());
                    waitForPlayback();

                    player->seek(timeRange.end_time_inclusive());
                    player->setPlayback(Playback::Reverse);
                    waitForPlayback();

                    player->seek(timeRange.start_time());
                    player->setSpeed(doubleSpeed);
                    waitForPlayback();
                    player->setSpeed(defaultSpeed);
                }
                player->setPlayback(Playback::Stop);
                player->clearCache();
            }
        }

        //! An image sequence with a separate audio file, which gives a player
        //! with both without depending on a codec: the frames are JPEG and
        //! the audio is PCM.
        void PlayerTest::_seqAndAudio()
        {
            try
            {
                auto timeline = Timeline::create(
                    _context,
                    ftk::Path(TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0001.jpg"),
                    ftk::Path(TLRENDER_SAMPLE_DATA, "AudioToneStereo.wav"));
                auto player = Player::create(_context, timeline);
                const IOInfo& ioInfo = player->getIOInfo();
                FTK_CHECK(!ioInfo.video.empty());
                if (ioInfo.audio.isValid())
                {
                    // The audio is in the directory above the sequence, so
                    // this only holds while the reference to it keeps the
                    // directory it was given.
                    FTK_CHECK(ioInfo.audio.channelCount > 0);
                    FTK_CHECK(ioInfo.audio.sampleRate > 0);
                    _print(ftk::Format("Sequence and audio: {0} {1}Hz, {2}").
                        arg(ioInfo.audio.channelCount).
                        arg(ioInfo.audio.sampleRate).
                        arg(player->getDuration()));
                }
                else
                {
                    // A build with no reader for the audio file, which the
                    // minimal configuration is. The rest of this still
                    // covers the player, which is what it is here for.
                    _print("Sequence and audio: no audio reader in this build");
                }

                // The playback the tool bar drives, rather than setPlayback.
                FTK_CHECK(player->isStopped());
                player->forward();
                FTK_CHECK(Playback::Forward == player->getPlayback());
                FTK_CHECK(!player->isStopped());
                waitForPlayback();
                player->togglePlayback();
                FTK_CHECK(player->isStopped());
                player->togglePlayback();
                FTK_CHECK(Playback::Forward == player->getPlayback());
                player->reverse();
                FTK_CHECK(Playback::Reverse == player->getPlayback());
                waitForPlayback();
                player->stop();
                FTK_CHECK(player->isStopped());

                // The speed multiplier, which is separate from the speed.
                double speedMult = 0.0;
                auto speedMultObserver = ftk::Observer<double>::create(
                    player->observeSpeedMult(),
                    [&speedMult](double value) { speedMult = value; });
                player->setSpeedMult(2.0);
                FTK_CHECK(2.0 == player->getSpeedMult());
                FTK_CHECK(2.0 == speedMult);
                FTK_CHECK(player->getActualSpeed() == player->getSpeed() * 2.0);
                auto actualSpeedObserver = ftk::Observer<double>::create(
                    player->observeActualSpeed(),
                    [](double) {});
                player->setSpeedMult(1.0);

                // Dropped frames, which only playback produces.
                auto droppedObserver = ftk::Observer<size_t>::create(
                    player->observeDroppedFrames(),
                    [](size_t) {});
                player->forward();
                waitForPlayback();
                player->stop();
                _print(ftk::Format("Dropped frames: {0}").
                    arg(player->getDroppedFrames()));

                // The media references of the clip, and the seek and audio
                // device observers, which nothing else here reaches.
                auto seekObserver = ftk::Observer<OTIO_NS::RationalTime>::create(
                    player->observeSeek(),
                    [](const OTIO_NS::RationalTime&) {});
                auto audioDeviceObserver = ftk::Observer<AudioDeviceID>::create(
                    player->observeAudioDevice(),
                    [](const AudioDeviceID&) {});
                auto keyObserver = ftk::Observer<std::string>::create(
                    player->observeMediaReferenceKey(),
                    [](const std::string&) {});
                const auto keys = player->getMediaReferenceKeys();
                _print(ftk::Format("Media reference keys: {0}").arg(keys.size()));
                if (!keys.empty())
                {
                    player->setMediaReferenceKey(keys.front());
                }
                player->setAudioDevice(AudioDeviceID());
                FTK_CHECK(player->getContext());
                _print(ftk::Format("Objects: {0}").arg(player->getObjectCount()));
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }
        }

        //! A player comparing one timeline with another, which is how the
        //! comparison reaches the player rather than the renderer.
        void PlayerTest::_compare()
        {
            try
            {
                const ftk::Path path(
                    TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0001.jpg");
                auto player = Player::create(
                    _context,
                    Timeline::create(_context, path));

                std::vector<std::shared_ptr<Timeline> > compare;
                auto compareObserver =
                    ftk::ListObserver<std::shared_ptr<Timeline> >::create(
                        player->observeCompare(),
                        [&compare](const std::vector<std::shared_ptr<Timeline> >& value)
                        {
                            compare = value;
                        });
                player->setCompare({ Timeline::create(_context, path) });
                FTK_CHECK(1 == compare.size());

                CompareTime compareTime = CompareTime::Relative;
                auto compareTimeObserver = ftk::Observer<CompareTime>::create(
                    player->observeCompareTime(),
                    [&compareTime](CompareTime value) { compareTime = value; });
                for (auto i : getCompareTimeEnums())
                {
                    player->setCompareTime(i);
                    FTK_CHECK(i == player->getCompareTime());
                    FTK_CHECK(i == compareTime);
                }

                player->setCompareVideoLayers({ 0 });
                player->forward();
                waitForPlayback();
                player->stop();

                // And with the comparison taken away again.
                player->setCompare({});
                FTK_CHECK(compare.empty());
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }
        }

        void PlayerTest::_compareMediaReferences()
        {
            // Each comparison timeline can be on a media reference of its
            // own, so that a proxy can be put against the full resolution
            // version; one without a key of its own follows the player's.
            try
            {
                const ftk::Path path(TLRENDER_SAMPLE_DATA, "MultipleMediaRefs.otio");
                auto player = Player::create(_context, Timeline::create(_context, path));
                auto b = Timeline::create(_context, path);
                auto c = Timeline::create(_context, path);

                std::vector<std::string> keys;
                auto keysObserver = ftk::ListObserver<std::string>::create(
                    player->observeCompareMediaReferenceKeys(),
                    [&keys](const std::vector<std::string>& value)
                    {
                        keys = value;
                    });

                player->setCompare({ b, c });
                player->setCompareMediaReferenceKeys({ "Full" });
                FTK_CHECK(std::vector<std::string>({ "Full" }) == keys);
                FTK_CHECK(player->getMediaReferenceKey().empty());
                FTK_CHECK("Full" == b->getMediaReferenceKey());
                FTK_CHECK(c->getMediaReferenceKey().empty());

                // The player's key reaches only the timeline without one.
                player->setMediaReferenceKey("Proxy");
                FTK_CHECK("Proxy" == player->getTimeline()->getMediaReferenceKey());
                FTK_CHECK("Full" == b->getMediaReferenceKey());
                FTK_CHECK("Proxy" == c->getMediaReferenceKey());

                // An empty key is kept as the authored reference rather than
                // taken for no key.
                player->setCompareMediaReferenceKeys({ "Full", "" });
                FTK_CHECK(c->getMediaReferenceKey().empty());

                // A new comparison takes the keys already set.
                auto d = Timeline::create(_context, path);
                player->setCompare({ d });
                FTK_CHECK("Full" == d->getMediaReferenceKey());

                // Without keys of their own they follow the player again.
                player->setCompareMediaReferenceKeys({});
                FTK_CHECK(keys.empty());
                FTK_CHECK("Proxy" == d->getMediaReferenceKey());
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }
        }

        void PlayerTest::_readBehind()
        {
            // Stopped at the start, with a cache that holds less than the
            // timeline, the frames from the start on are read, and the read
            // behind does not wrap around to read the end of the timeline.
            const ftk::Path path = ftk::expandSeq(
                ftk::Path(TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0001.jpg"));
            if (!_context->getSystem<ReadSystem>()->getPlugin(path))
            {
                return;
            }
            auto timeline = Timeline::create(_context, path);
            auto player = Player::create(_context, timeline);
            const IOInfo& ioInfo = player->getIOInfo();
            FTK_CHECK(!ioInfo.video.empty());
            PlayerCacheOptions cacheOptions;
            cacheOptions.videoGB = 24.F * ioInfo.video[0].getByteCount() / ftk::gigabyte;
            cacheOptions.readBehind = .5F;
            player->setCacheOptions(cacheOptions);
            const OTIO_NS::TimeRange& timeRange = player->getTimeRange();
            const double rate = timeRange.duration().rate();
            FTK_CHECK(timeRange.duration().value() > 24 + 2 * rate * cacheOptions.readBehind);

            const auto t = std::chrono::steady_clock::now();
            while (std::chrono::steady_clock::now() - t < std::chrono::seconds(2))
            {
                _context->tick();
                ftk::sleep(std::chrono::milliseconds(10));
            }

            const auto& cached = player->observeCacheInfo()->get().video;
            bool startCached = false;
            bool endCached = false;
            const OTIO_NS::RationalTime endStart =
                timeRange.end_time_inclusive() -
                OTIO_NS::RationalTime(rate * cacheOptions.readBehind, rate);
            for (const auto& range : cached)
            {
                startCached |= range.contains(timeRange.start_time());
                endCached |= range.end_time_inclusive() >= endStart;
                _print(ftk::Format("Read behind: cached {0}").arg(range));
            }
            FTK_CHECK(!cached.empty());
            FTK_CHECK(startCached);
            FTK_CHECK(!endCached);
        }

        void PlayerTest::_preroll()
        {
            // With a pre-roll, playback from an empty cache holds the
            // clock until the cache is ahead of the playhead, then runs.
            const ftk::Path path = ftk::expandSeq(
                ftk::Path(TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0001.jpg"));
            if (!_context->getSystem<ReadSystem>()->getPlugin(path))
            {
                return;
            }
            auto timeline = Timeline::create(_context, path);
            PlayerOptions playerOptions;
            playerOptions.preroll = .5F;
            auto player = Player::create(_context, timeline, playerOptions);
            const OTIO_NS::TimeRange& timeRange = player->getTimeRange();
            bool buffered = false;
            auto bufferingObserver = ftk::Observer<bool>::create(
                player->observeBuffering(),
                [&buffered](bool value)
                {
                    buffered |= value;
                });
            player->setPlayback(Playback::Forward);
            // The cache fills at the speed of the machine, so the wait is
            // for the release rather than a set time: a coverage build on a
            // CI runner took longer than the three seconds this once gave,
            // and the clock had not moved by the end of them.
            const auto t = std::chrono::steady_clock::now();
            while ((!buffered || player->isBuffering()) &&
                std::chrono::steady_clock::now() - t < std::chrono::seconds(30))
            {
                _context->tick();
                ftk::sleep(std::chrono::milliseconds(10));
            }
            // Then until the clock moves. Not a set time: the clock holds
            // while the frames it needs are not in the cache, and on a CI
            // runner decoding the sequence can take longer than the half
            // second this once allowed, with the clock still at the start
            // at the end of it.
            const auto t2 = std::chrono::steady_clock::now();
            while (player->getCurrentTime() <= timeRange.start_time() &&
                std::chrono::steady_clock::now() - t2 < std::chrono::seconds(30))
            {
                _context->tick();
                ftk::sleep(std::chrono::milliseconds(10));
            }
            const std::chrono::duration<double> waited = std::chrono::steady_clock::now() - t;
            _print(ftk::Format("Pre-roll: buffered {0}, time {1}, dropped {2}, cache {3}%, {4} seconds").
                arg(buffered).
                arg(player->getCurrentTime()).
                arg(player->getDroppedFrames()).
                arg(player->observeCacheInfo()->get().videoPercentage).
                arg(waited.count()));
            FTK_CHECK(buffered);
            FTK_CHECK(!player->isBuffering());
            FTK_CHECK(player->getCurrentTime() > timeRange.start_time());
            player->setPlayback(Playback::Stop);
        }

        void PlayerTest::_playEveryFrame()
        {
            // Played much faster than it can be read, a sequence shows every
            // frame in order when every frame is played, and drops none:
            // forward and in reverse, and with audio, whose clock gives way
            // to the wall clock that can wait.
            const ftk::Path path = ftk::expandSeq(
                ftk::Path(TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0001.jpg"));
            if (!_context->getSystem<ReadSystem>()->getPlugin(path))
            {
                return;
            }
            std::vector<std::pair<std::string, std::shared_ptr<Timeline> > > timelines;
            timelines.push_back({ "video", Timeline::create(_context, path) });
            timelines.push_back({
                "video and audio",
                Timeline::create(
                    _context,
                    path,
                    ftk::Path(TLRENDER_SAMPLE_DATA, "AudioToneStereo.wav")) });
            for (const auto& i : timelines)
            {
                for (const auto playback : { Playback::Forward, Playback::Reverse })
                {
                    auto player = Player::create(_context, i.second);
                    const OTIO_NS::TimeRange& timeRange = player->getTimeRange();
                    const double rate = timeRange.duration().rate();
                    FTK_CHECK(!player->isPlayEveryFrame());
                    bool changed = false;
                    auto playEveryFrameObserver = ftk::Observer<bool>::create(
                        player->observePlayEveryFrame(),
                        [&changed](bool value)
                        {
                            changed |= value;
                        });
                    player->setPlayEveryFrame(true);
                    FTK_CHECK(changed);
                    FTK_CHECK(player->isPlayEveryFrame());

                    std::vector<int64_t> shown;
                    auto videoObserver = ftk::ListObserver<VideoFrame>::create(
                        player->observeCurrentVideo(),
                        [&shown, rate](const std::vector<VideoFrame>& value)
                        {
                            if (!value.empty())
                            {
                                const int64_t frame = static_cast<int64_t>(
                                    value[0].time.rescaled_to(rate).floor().value());
                                if (shown.empty() || shown.back() != frame)
                                {
                                    shown.push_back(frame);
                                }
                            }
                        });
                    if (Playback::Reverse == playback)
                    {
                        player->seek(timeRange.end_time_inclusive());
                    }
                    player->setSpeed(1000.0);
                    player->setPlayback(playback);
                    const size_t count = std::min(
                        static_cast<size_t>(timeRange.duration().value()) - 1,
                        static_cast<size_t>(30));
                    const auto t = std::chrono::steady_clock::now();
                    while (shown.size() < count &&
                        std::chrono::steady_clock::now() - t < std::chrono::seconds(30))
                    {
                        _context->tick();
                        ftk::sleep(std::chrono::milliseconds(1));
                    }
                    player->setPlayback(Playback::Stop);
                    std::stringstream ss;
                    for (const auto frame : shown)
                    {
                        ss << frame << " ";
                    }
                    _print(ftk::Format("Play every frame, {0}, {1}: {2} shown, dropped {3}: {4}").
                        arg(i.first).
                        arg(playback).
                        arg(shown.size()).
                        arg(player->getDroppedFrames()).
                        arg(ss.str()));
                    FTK_CHECK(shown.size() >= count);
                    // From the second: the first is the frame shown before
                    // playback started, which a seek may not have replaced.
                    const int64_t step = Playback::Reverse == playback ? -1 : 1;
                    for (size_t j = 2; j < shown.size(); ++j)
                    {
                        FTK_CHECK(shown[j] == shown[j - 1] + step);
                    }
                    FTK_CHECK(0 == player->getDroppedFrames());

                    player->setPlayEveryFrame(false);
                    FTK_CHECK(!player->isPlayEveryFrame());
                }
            }
        }

        void PlayerTest::_jumps()
        {
            // A second's jump at 23.976 is 24 frames, the rate rounded as
            // timecode counts it, not 23 (DJV #720); a jump past the in or
            // out point stops there rather than wrapping (DJV #659).
            const double rate = 24000.0 / 1001.0;
            auto otioGap = new OTIO_NS::Gap(OTIO_NS::TimeRange(
                OTIO_NS::RationalTime(0.0, rate),
                OTIO_NS::RationalTime(600.0, rate)));
            auto otioTrack = new OTIO_NS::Track;
            otioTrack->append_child(otioGap);
            OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> otioTimeline(
                new OTIO_NS::Timeline);
            otioTimeline->tracks()->append_child(otioTrack);
            auto timeline = Timeline::create(_context, otioTimeline);
            auto player = Player::create(_context, timeline);
            const OTIO_NS::RationalTime start = player->getTimeRange().start_time();
            const auto frame = [player, start]
            {
                return static_cast<int>(std::round(
                    (player->getCurrentTime() - start).value()));
            };
            player->seek(start + OTIO_NS::RationalTime(100.0, rate));
            player->timeAction(TimeAction::JumpForward1s);
            FTK_CHECK(124 == frame());
            player->timeAction(TimeAction::JumpForward10s);
            FTK_CHECK(364 == frame());
            player->timeAction(TimeAction::JumpBack1s);
            FTK_CHECK(340 == frame());
            player->timeAction(TimeAction::JumpBack10s);
            FTK_CHECK(100 == frame());

            // In and out points 50 to 149: the jumps stop at them.
            player->setInOutRange(OTIO_NS::TimeRange(
                start + OTIO_NS::RationalTime(50.0, rate),
                OTIO_NS::RationalTime(100.0, rate)));
            player->seek(start + OTIO_NS::RationalTime(140.0, rate));
            player->timeAction(TimeAction::JumpForward10s);
            FTK_CHECK(149 == frame());
            player->seek(start + OTIO_NS::RationalTime(60.0, rate));
            player->timeAction(TimeAction::JumpBack10s);
            FTK_CHECK(50 == frame());
            player->timeAction(TimeAction::JumpBack1s);
            FTK_CHECK(50 == frame());

            // Playing in a loop, past the out point is the in point, the
            // frame the loop wraps to, and past the in point the out point;
            // playing once, the jump stops there as when stopped.
            player->setLoop(Loop::Loop);
            player->setPlayback(Playback::Forward);
            player->seek(start + OTIO_NS::RationalTime(140.0, rate));
            player->timeAction(TimeAction::JumpForward10s);
            FTK_CHECK(50 == frame());
            player->seek(start + OTIO_NS::RationalTime(60.0, rate));
            player->timeAction(TimeAction::JumpBack10s);
            FTK_CHECK(149 == frame());
            player->setLoop(Loop::Once);
            player->seek(start + OTIO_NS::RationalTime(140.0, rate));
            player->timeAction(TimeAction::JumpForward10s);
            FTK_CHECK(149 == frame());
            player->setPlayback(Playback::Stop);
        }

        void PlayerTest::_outsideInOut()
        {
            // A time before the in point shows its own frame, not the in
            // point's: scrubbing there to set a new in point (DJV #928).
            const ftk::Path path = ftk::expandSeq(
                ftk::Path(TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0001.jpg"));
            if (!_context->getSystem<ReadSystem>()->getPlugin(path))
            {
                return;
            }
            auto timeline = Timeline::create(_context, path);
            auto player = Player::create(_context, timeline);
            const OTIO_NS::TimeRange& timeRange = player->getTimeRange();
            const double rate = timeRange.duration().rate();
            const OTIO_NS::RationalTime start = timeRange.start_time();
            player->setInOutRange(OTIO_NS::TimeRange(
                start + OTIO_NS::RationalTime(10.0, rate),
                OTIO_NS::RationalTime(10.0, rate)));
            const auto shown = [this, player](const OTIO_NS::RationalTime& time)
            {
                player->seek(time);
                const auto t = std::chrono::steady_clock::now();
                while (std::chrono::steady_clock::now() - t < std::chrono::seconds(2))
                {
                    _context->tick();
                    const auto& video = player->getCurrentVideo();
                    if (!video.empty() && video.front().time == time)
                    {
                        return true;
                    }
                    ftk::sleep(std::chrono::milliseconds(10));
                }
                return false;
            };
            FTK_CHECK(shown(start + OTIO_NS::RationalTime(12.0, rate)));
            // Long enough for the frames read before the range was set to
            // leave the cache.
            const auto t = std::chrono::steady_clock::now();
            while (std::chrono::steady_clock::now() - t < std::chrono::seconds(1))
            {
                _context->tick();
                ftk::sleep(std::chrono::milliseconds(10));
            }
            FTK_CHECK(shown(start + OTIO_NS::RationalTime(3.0, rate)));

            // Nothing past the range on the other side is read: before the
            // in point, nothing after the out point.
            const OTIO_NS::TimeRange inOut = player->getInOutRange();
            const auto settle = [this]
            {
                const auto t = std::chrono::steady_clock::now();
                while (std::chrono::steady_clock::now() - t < std::chrono::seconds(1))
                {
                    _context->tick();
                    ftk::sleep(std::chrono::milliseconds(10));
                }
            };
            settle();
            bool inOutCached = false;
            for (const auto& range : player->observeCacheInfo()->get().video)
            {
                _print(ftk::Format("Before the in point: cached {0}").arg(range));
                FTK_CHECK(range.end_time_inclusive() <= inOut.end_time_inclusive());
                inOutCached |= range.contains(inOut.start_time());
            }
            FTK_CHECK(inOutCached);

            // After the out point, nothing before the in point.
            FTK_CHECK(shown(start + OTIO_NS::RationalTime(25.0, rate)));
            FTK_CHECK(start + OTIO_NS::RationalTime(25.0, rate) == player->getCurrentTime());
            settle();
            for (const auto& range : player->observeCacheInfo()->get().video)
            {
                _print(ftk::Format("After the out point: cached {0}").arg(range));
                FTK_CHECK(range.start_time() >= inOut.start_time());
            }

            // And back inside, only the range.
            FTK_CHECK(shown(start + OTIO_NS::RationalTime(14.0, rate)));
            settle();
            for (const auto& range : player->observeCacheInfo()->get().video)
            {
                _print(ftk::Format("Inside: cached {0}").arg(range));
                FTK_CHECK(range.start_time() >= inOut.start_time());
                FTK_CHECK(range.end_time_inclusive() <= inOut.end_time_inclusive());
            }
        }

        void PlayerTest::_sameTick()
        {
            // Stepping onto a cached frame shows it in the tick that moves
            // the time, not a tick later: a window that presents in between
            // shows the time changed and the picture not, and on a slow GPU
            // that present held the picture back a refresh.
            const ftk::Path path = ftk::expandSeq(
                ftk::Path(TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0001.jpg"));
            if (!_context->getSystem<ReadSystem>()->getPlugin(path))
            {
                return;
            }
            auto timeline = Timeline::create(_context, path);
            auto player = Player::create(_context, timeline);
            const auto wait = [this](const std::chrono::milliseconds& value)
            {
                const auto t = std::chrono::steady_clock::now();
                while (std::chrono::steady_clock::now() - t < value)
                {
                    _context->tick();
                    ftk::sleep(std::chrono::milliseconds(5));
                }
            };
            wait(std::chrono::milliseconds(500));
            for (const bool next : { true, true, true, false, false })
            {
                if (next)
                {
                    player->frameNext();
                }
                else
                {
                    player->framePrev();
                }
                _context->tick();
                const auto& video = player->getCurrentVideo();
                FTK_CHECK(!video.empty() && video.front().time == player->getCurrentTime());
                wait(std::chrono::milliseconds(100));
            }

            // Busy while playing, which keeps an application's loop from
            // idling between the frames.
            FTK_CHECK(!_context->isBusy());
            player->setPlayback(Playback::Forward);
            FTK_CHECK(_context->getSystem<System>()->isBusy());
            FTK_CHECK(_context->isBusy());
            player->setPlayback(Playback::Stop);
            FTK_CHECK(!_context->isBusy());
        }

        void PlayerTest::_paced()
        {
            // Paced to the display (ftk::Context::setFrameTime), the player
            // picks the frame for the refresh it will be shown at, so the
            // frames keep an even cadence: over any stretch of refreshes
            // the frames advanced are within one of the rate's share of
            // them (one a refresh for 60 fps on 60 Hz, each frame two for
            // 30, three and two in turn for 24). From the start, across
            // loops, after a seek, a scrub and a pause, forward and in
            // reverse, with the refresh estimate moving by
            // up to half a millisecond: frame boundaries on the refreshes
            // let movement that small flip a frame, a hundred hitches a
            // minute on the A4000. The clock is the refreshes alone, simulated
            // faster than they come.
            struct Case
            {
                double rate;
                double refresh;
                Playback playback = Playback::Forward;
            };
            const std::vector<Case> cases =
            {
                { 60.0, 60.0 },
                { 30.0, 60.0 },
                { 24.0, 60.0 },
                { 25.0, 60.0 },
                { 24000.0 / 1001.0, 60000.0 / 1001.0 },
                { 60.0, 50.0 },
                { 24.0, 120.0 },
                { 24.0, 60.0, Playback::Reverse },
                { 25.0, 60.0, Playback::Reverse }
            };
            for (const auto& c : cases)
            {
                const double duration = 48.0;
                auto otioGap = new OTIO_NS::Gap(OTIO_NS::TimeRange(
                    OTIO_NS::RationalTime(0.0, c.rate),
                    OTIO_NS::RationalTime(duration, c.rate)));
                auto otioTrack = new OTIO_NS::Track;
                otioTrack->append_child(otioGap);
                OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> otioTimeline(
                    new OTIO_NS::Timeline);
                otioTimeline->tracks()->append_child(otioTrack);
                auto player = Player::create(_context, Timeline::create(_context, otioTimeline));
                player->setLoop(Loop::Loop);
                const OTIO_NS::RationalTime start = player->getTimeRange().start_time();

                // The refreshes, and the estimate's movement: a fixed
                // sequence in [-0.5, 0.5] ms. They start when playback
                // does, which puts the frame boundaries of a clock started
                // then on the refreshes, the worst case. After a pause the
                // estimate can be out by a fraction of a refresh, drifted
                // while nothing presented or pulled by presents that went
                // straight through; it is corrected at the first mark when
                // late, and by 2% a refresh when early (see
                // ftk::Window::_presented()).
                const double period = 1.0 / c.refresh;
                auto base = std::chrono::steady_clock::now();
                uint32_t seed = 1;
                int resumed = 0;
                double resumeError = 0.0;
                bool resumeSnap = false;
                const auto refresh = [&](int k)
                {
                    seed = seed * 1664525U + 1013904223U;
                    const double jitter = ((seed >> 8) / 16777216.0 - 0.5) * 0.001;
                    const double error = resumeSnap ?
                        (k == resumed ? resumeError : 0.0) :
                        resumeError * std::pow(0.98, k - resumed);
                    return base + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                        std::chrono::duration<double>(k * period + jitter + error));
                };

                // Ticks once a refresh, the frames shown unwrapped across
                // loops; a stretch starts at a start, a seek or a resume,
                // with the frame it should show first.
                const double dir = Playback::Reverse == c.playback ? -1.0 : 1.0;
                std::vector<std::vector<std::pair<int, double> > > stretches;
                std::vector<double> firsts;
                double loops = 0.0;
                double prev = 0.0;
                const auto frame = [&]
                {
                    return (player->getCurrentTime() - start).rescaled_to(c.rate).value();
                };
                const auto stretch = [&](double first)
                {
                    stretches.push_back({});
                    firsts.push_back(first);
                    prev = first;
                    loops = 0.0;
                };
                const auto tickContext = [&]
                {
                    tickPaced(_context);
                };
                const auto tick = [&](int k)
                {
                    _context->setFrameTime(refresh(k), period);
                    tickContext();
                    const double f = frame();
                    if ((f - prev) * dir < -duration / 2.0)
                    {
                        loops += dir * duration;
                    }
                    prev = f;
                    stretches.back().push_back({ k, f + loops });
                };
                const auto unpaced = [&](int count)
                {
                    for (int i = 0; i < count; ++i)
                    {
                        _context->setFrameTime(std::nullopt);
                        tickContext();
                    }
                };
                const int second = static_cast<int>(c.refresh);
                int k = 0;
                unpaced(1);
                player->setPlayback(c.playback);
                base = std::chrono::steady_clock::now();
                stretch(0.0);
                for (const int end = k + second * 3; k < end; ++k)
                {
                    tick(k);
                }
                player->seek(start + OTIO_NS::RationalTime(10.0, c.rate));
                stretch(10.0);
                for (const int end = k + second * 3 / 2; k < end; ++k)
                {
                    tick(k);
                }

                // Paused and scrubbed, as the timeline does (stopped while
                // the button is held), and played again from where the
                // scrub ended; the estimate late at the resume.
                const double paused = frame();
                player->setPlayback(Playback::Stop);
                unpaced(5);
                FTK_CHECK(paused == frame());
                for (const double time : { 20.0, 25.0, 30.0 })
                {
                    player->seek(start + OTIO_NS::RationalTime(time, c.rate));
                    unpaced(5);
                }
                player->setPlayback(c.playback);
                k += second;
                resumed = k;
                resumeError = period / 3.0;
                resumeSnap = true;
                stretch(30.0);
                for (const int end = k + second * 3 / 2; k < end; ++k)
                {
                    tick(k);
                }

                // Paused and played again; the estimate early at the
                // resume.
                const double paused2 = frame();
                player->setPlayback(Playback::Stop);
                unpaced(10);
                player->setPlayback(c.playback);
                k += second;
                resumed = k;
                resumeError = -period / 3.0;
                resumeSnap = false;
                stretch(paused2);
                for (const int end = k + second * 3 / 2; k < end; ++k)
                {
                    tick(k);
                }
                player->setPlayback(Playback::Stop);
                _context->setFrameTime(std::nullopt);

                const double perRefresh = c.rate / c.refresh;
                for (size_t s = 0; s < stretches.size(); ++s)
                {
                    const auto& frames = stretches[s];
                    size_t bad = 0;
                    double worst = 0.0;
                    for (size_t i = 0; i < frames.size(); ++i)
                    {
                        for (size_t j = i + 1; j < frames.size(); ++j)
                        {
                            const double d =
                                (frames[j].second - frames[i].second) -
                                (frames[j].first - frames[i].first) * perRefresh * dir;
                            worst = std::max(worst, std::abs(d));
                            if (std::abs(d) >= 1.0 - 1e-9)
                            {
                                ++bad;
                            }
                        }
                    }
                    std::stringstream ss;
                    for (size_t i = 0; i < std::min(frames.size(), static_cast<size_t>(16)); ++i)
                    {
                        ss << frames[i].second << " ";
                    }
                    _print(ftk::Format("Paced {0} fps on {1} Hz, {2}, {3}: {4} refreshes, worst {5} frames, "
                        "{6} pairs off; first frames: {7}").
                        arg(c.rate, 3).
                        arg(c.refresh, 3).
                        arg(c.playback).
                        arg(std::vector<std::string>{ "from the start", "after a seek",
                            "after a scrub", "after a pause" }[s]).
                        arg(frames.size()).
                        arg(worst, 2).
                        arg(bad).
                        arg(ss.str()));
                    FTK_CHECK(0 == bad);
                    // The first frame, the start's or the seek's, is shown
                    // and for all of its refreshes.
                    FTK_CHECK(!frames.empty() && firsts[s] == frames.front().second);
                    size_t held = 0;
                    while (held < frames.size() && frames[held].second == frames.front().second)
                    {
                        ++held;
                    }
                    FTK_CHECK(static_cast<double>(held) >= std::floor(1.0 / perRefresh));
                }
            }
        }

        void PlayerTest::_pacedSecondDisplay()
        {
            // A window on another display than the one the clock follows
            // shows, at each of its own refreshes, the frame the clock
            // gives for that refresh (Player::getTimeAt()), so its frames
            // keep an even cadence as well: over any stretch of its
            // refreshes the frames advanced are within one of the rate's
            // share of them. The application goes round after each refresh
            // of either display, with the context's frame time the clock's
            // display's next refresh, and asks for the other window's frame
            // after its own. Across loops and after a seek, forward and in
            // reverse, the displays at 60 and 50 Hz either way round and a
            // little apart (60 and 59.94).
            struct Case
            {
                double rate;
                double clockRefresh;
                double refresh;
                Playback playback = Playback::Forward;
            };
            const std::vector<Case> cases =
            {
                { 60.0, 50.0, 60.0 },
                { 30.0, 50.0, 60.0 },
                { 25.0, 50.0, 60.0 },
                { 24.0, 50.0, 60.0 },
                { 50.0, 60.0, 50.0 },
                { 30.0, 60.0, 50.0 },
                { 25.0, 60.0, 50.0 },
                { 24.0, 60.0, 50.0 },
                { 24.0, 60.0, 60000.0 / 1001.0 },
                { 24.0, 50.0, 60.0, Playback::Reverse },
                { 25.0, 60.0, 50.0, Playback::Reverse }
            };
            for (const auto& c : cases)
            {
                const double duration = 48.0;
                auto otioGap = new OTIO_NS::Gap(OTIO_NS::TimeRange(
                    OTIO_NS::RationalTime(0.0, c.rate),
                    OTIO_NS::RationalTime(duration, c.rate)));
                auto otioTrack = new OTIO_NS::Track;
                otioTrack->append_child(otioGap);
                OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> otioTimeline(
                    new OTIO_NS::Timeline);
                otioTimeline->tracks()->append_child(otioTrack);
                auto player = Player::create(_context, Timeline::create(_context, otioTimeline));
                player->setLoop(Loop::Loop);
                const OTIO_NS::RationalTime start = player->getTimeRange().start_time();

                // Nothing to ask while stopped.
                FTK_CHECK(!player->getTimeAt(std::chrono::steady_clock::now()).has_value());

                // The two displays' refreshes, the second's a part of a
                // refresh after the clock's.
                const double clockPeriod = 1.0 / c.clockRefresh;
                const double period = 1.0 / c.refresh;
                const double phase = period * 0.37;
                auto base = std::chrono::steady_clock::now();
                const auto seconds = [](double value)
                {
                    return std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                        std::chrono::duration<double>(value));
                };
                const auto clockRefresh = [&](int k)
                {
                    return base + seconds(k * clockPeriod);
                };
                const auto refresh = [&](int j)
                {
                    return base + seconds(phase + j * period);
                };

                const double dir = Playback::Reverse == c.playback ? -1.0 : 1.0;
                std::vector<std::vector<std::pair<int, double> > > stretches;
                double loops = 0.0;
                double prev = 0.0;
                const auto stretch = [&](double first)
                {
                    stretches.push_back({});
                    prev = first;
                    loops = 0.0;
                };

                // Round after each refresh of either display, in the order
                // they come, for a number of the clock's refreshes.
                int k = 0;
                int j = 0;
                const auto run = [&](int count)
                {
                    const int end = k + count;
                    while (k < end)
                    {
                        const bool clock = k * clockPeriod <= phase + j * period;
                        if (clock)
                        {
                            // After the clock's display's refresh: the
                            // frame made now is for its next.
                            _context->setFrameTime(clockRefresh(k + 1), clockPeriod);
                            tickPaced(_context);
                            const auto time = player->getTimeAt(clockRefresh(k + 1));
                            FTK_CHECK(time.has_value());
                            if (time.has_value())
                            {
                                FTK_CHECK(*time == player->getCurrentTime());
                            }
                            ++k;
                        }
                        else
                        {
                            // After the second display's: the clock's
                            // frame time is as it was, and the window's
                            // frame is for its own next refresh.
                            _context->setFrameTime(clockRefresh(k), clockPeriod);
                            tickPaced(_context);
                            const auto time = player->getTimeAt(refresh(j + 1));
                            FTK_CHECK(time.has_value());
                            if (time.has_value())
                            {
                                const double f = (*time - start).rescaled_to(c.rate).value();
                                if ((f - prev) * dir < -duration / 2.0)
                                {
                                    loops += dir * duration;
                                }
                                prev = f;
                                stretches.back().push_back({ j + 1, f + loops });
                            }
                            ++j;
                        }
                    }
                };

                _context->setFrameTime(std::nullopt);
                tickPaced(_context);
                player->setPlayback(c.playback);
                base = std::chrono::steady_clock::now();
                stretch(0.0);
                run(static_cast<int>(c.clockRefresh) * 3);
                player->seek(start + OTIO_NS::RationalTime(10.0, c.rate));
                stretch(10.0);
                run(static_cast<int>(c.clockRefresh) * 2);
                player->setPlayback(Playback::Stop);
                _context->setFrameTime(std::nullopt);
                tickPaced(_context);
                FTK_CHECK(!player->getTimeAt(std::chrono::steady_clock::now()).has_value());

                const double perRefresh = c.rate / c.refresh;
                for (size_t s = 0; s < stretches.size(); ++s)
                {
                    // The first refreshes after a start or a seek are the
                    // clock settling to the refresh the current time is
                    // shown at, the same for both displays.
                    auto frames = stretches[s];
                    if (frames.size() > 4)
                    {
                        frames.erase(frames.begin(), frames.begin() + 4);
                    }
                    size_t bad = 0;
                    double worst = 0.0;
                    for (size_t a = 0; a < frames.size(); ++a)
                    {
                        for (size_t b = a + 1; b < frames.size(); ++b)
                        {
                            const double d =
                                (frames[b].second - frames[a].second) -
                                (frames[b].first - frames[a].first) * perRefresh * dir;
                            worst = std::max(worst, std::abs(d));
                            if (std::abs(d) >= 1.0 - 1e-9)
                            {
                                ++bad;
                            }
                        }
                    }
                    std::stringstream ss;
                    for (size_t i = 0; i < std::min(frames.size(), static_cast<size_t>(16)); ++i)
                    {
                        ss << frames[i].second << " ";
                    }
                    _print(ftk::Format("Second display {0} fps on {1} Hz, the clock's {2} Hz, {3}, {4}: "
                        "{5} refreshes, worst {6} frames, {7} pairs off; frames: {8}").
                        arg(c.rate, 3).
                        arg(c.refresh, 3).
                        arg(c.clockRefresh, 3).
                        arg(c.playback).
                        arg(std::vector<std::string>{ "from the start", "after a seek" }[s]).
                        arg(frames.size()).
                        arg(worst, 2).
                        arg(bad).
                        arg(ss.str()));
                    FTK_CHECK(!frames.empty());
                    FTK_CHECK(0 == bad);
                }
            }
        }

        void PlayerTest::_pacedSecondDisplayEdge()
        {
            // A second display's refreshes that fall at the edges of the
            // frames: 25 frames a second on a 60 Hz display beside the
            // clock's at 50 Hz, where twelve refreshes show five frames
            // and one refresh in twelve can sit at an edge for as long as
            // the displays' phase holds. The refresh times are reckoned,
            // so they waver, here by a third of a millisecond either way.
            // Asked for plainly the frame at such a refresh goes back and
            // forth between two; kept to one side of the edge
            // (getTimeAt() with a bias) every twelve refreshes show five
            // frames, but for the once the bias is taken up. Through the
            // phases a refresh can have against the frames, a third of a
            // millisecond apart.
            const double rate = 25.0;
            const double clockPeriod = 1.0 / 50.0;
            const double period = 1.0 / 60.0;
            const int cycle = 12;
            const double cycleFrames = 5.0;
            const double duration = 250.0;
            const auto seconds = [](double value)
            {
                return std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                    std::chrono::duration<double>(value));
            };
            size_t plainWorst = 0;
            size_t steadyWorst = 0;
            for (int step = 0; step < 12; ++step)
            {
                auto otioGap = new OTIO_NS::Gap(OTIO_NS::TimeRange(
                    OTIO_NS::RationalTime(0.0, rate),
                    OTIO_NS::RationalTime(duration, rate)));
                auto otioTrack = new OTIO_NS::Track;
                otioTrack->append_child(otioGap);
                OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> otioTimeline(
                    new OTIO_NS::Timeline);
                otioTimeline->tracks()->append_child(otioTrack);
                auto player = Player::create(_context, Timeline::create(_context, otioTimeline));
                player->setLoop(Loop::Loop);
                const OTIO_NS::RationalTime start = player->getTimeRange().start_time();

                const double phase = period * 0.37 + step * (1.0 / 300.0) / 12.0;
                _context->setFrameTime(std::nullopt);
                tickPaced(_context);
                player->setPlayback(Playback::Forward);
                const auto base = std::chrono::steady_clock::now();
                const auto clockRefresh = [&](int k)
                {
                    return base + seconds(k * clockPeriod);
                };
                // The waver: the same for both ways of asking.
                uint32_t random = 12345u + step;
                const auto refresh = [&](int j)
                {
                    random = random * 1664525u + 1013904223u;
                    const double waver = ((random >> 8) / 16777216.0 - 0.5) * 0.00066;
                    return base + seconds(phase + j * period + waver);
                };

                std::vector<double> plain;
                std::vector<double> steady;
                double bias = 0.0;
                int k = 0;
                int j = 0;
                while (k < 50 * 8)
                {
                    if (k * clockPeriod <= phase + j * period)
                    {
                        _context->setFrameTime(clockRefresh(k + 1), clockPeriod);
                        tickPaced(_context);
                        ++k;
                    }
                    else
                    {
                        _context->setFrameTime(clockRefresh(k), clockPeriod);
                        tickPaced(_context);
                        const auto t = refresh(j + 1);
                        const auto a = player->getTimeAt(t);
                        const auto b = player->getTimeAt(t, bias);
                        FTK_CHECK(a.has_value());
                        FTK_CHECK(b.has_value());
                        if (a.has_value() && b.has_value())
                        {
                            plain.push_back((*a - start).rescaled_to(rate).value());
                            steady.push_back((*b - start).rescaled_to(rate).value());
                        }
                        ++j;
                    }
                }
                player->setPlayback(Playback::Stop);
                _context->setFrameTime(std::nullopt);
                tickPaced(_context);

                // Five frames on, twelve refreshes on, once the clock has
                // settled.
                const auto count = [&](const std::vector<double>& frames)
                {
                    size_t out = 0;
                    for (size_t i = 2 * cycle; i + cycle < frames.size(); ++i)
                    {
                        if (std::abs(frames[i + cycle] - frames[i] - cycleFrames) > 1e-6)
                        {
                            ++out;
                        }
                    }
                    return out;
                };
                const size_t plainCount = count(plain);
                const size_t steadyCount = count(steady);
                plainWorst = std::max(plainWorst, plainCount);
                steadyWorst = std::max(steadyWorst, steadyCount);
                _print(ftk::Format("Second display at a frame's edge, phase {0}: "
                    "{1} refreshes, off the cycle {2} plainly, {3} kept to a side; bias {4} ms").
                    arg(step).
                    arg(steady.size()).
                    arg(plainCount).
                    arg(steadyCount).
                    arg(bias * 1000.0, 2));
                // The bias taken up moves one refresh's frame, which two
                // spans of twelve refreshes end at.
                FTK_CHECK(steadyCount <= 2);
            }
            // The plain way does go back and forth at one of the phases,
            // or this is not testing what it says.
            FTK_CHECK(plainWorst > 10);
        }

        void PlayerTest::_pausedFrame()
        {
            // Stopped, the picture stays on the last frame shown and does
            // not go back to one before it: what a pause shows. Played
            // paced, refreshes at 60 Hz in real time, and unpaced.
            const ftk::Path path = ftk::expandSeq(
                ftk::Path(TLRENDER_SAMPLE_DATA, "Seq/BART_2021-02-07.0001.jpg"));
            if (!_context->getSystem<ReadSystem>()->getPlugin(path))
            {
                return;
            }
            for (const bool paced : { true, false })
            {
                auto player = Player::create(_context, Timeline::create(_context, path));
                player->setLoop(Loop::Loop);
                const double period = 1.0 / 60.0;
                const auto base = std::chrono::steady_clock::now();
                std::optional<OTIO_NS::RationalTime> shown;
                bool back = false;
                const auto tick = [&](bool pacedTick)
                {
                    if (pacedTick)
                    {
                        const double t = std::chrono::duration<double>(
                            std::chrono::steady_clock::now() - base).count();
                        const double k = std::floor(t / period) + 1.0;
                        _context->setFrameTime(
                            base + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                std::chrono::duration<double>(k * period)),
                            period);
                    }
                    else
                    {
                        _context->setFrameTime(std::nullopt);
                    }
                    _context->tick();
                    const auto& video = player->getCurrentVideo();
                    if (!video.empty())
                    {
                        const OTIO_NS::RationalTime time = video.front().time;
                        // Back other than at a loop.
                        if (shown.has_value() && time < shown.value() &&
                            (shown.value() - time).value() < 10.0)
                        {
                            back = true;
                        }
                        shown = time;
                    }
                    ftk::sleep(std::chrono::milliseconds(2));
                };
                player->setPlayback(Playback::Forward);
                const auto t = std::chrono::steady_clock::now();
                while (std::chrono::steady_clock::now() - t < std::chrono::milliseconds(500))
                {
                    tick(paced);
                }
                const std::optional<OTIO_NS::RationalTime> lastPlaying = shown;
                player->setPlayback(Playback::Stop);
                const auto t2 = std::chrono::steady_clock::now();
                while (std::chrono::steady_clock::now() - t2 < std::chrono::milliseconds(250))
                {
                    tick(false);
                }
                _print(ftk::Format("Paused, {0}: last shown playing {1}, stopped {2}, current time {3}").
                    arg(paced ? "paced" : "unpaced").
                    arg(lastPlaying.has_value() ? lastPlaying->value() : -1.0).
                    arg(shown.has_value() ? shown->value() : -1.0).
                    arg(player->getCurrentTime().value()));
                FTK_CHECK(lastPlaying.has_value());
                FTK_CHECK(!back);
                FTK_CHECK(shown.has_value() && shown.value() == player->getCurrentTime());
            }
        }

        void PlayerTest::_pacedSwitch()
        {
            // Paced to one clock and then another while playing, as when a
            // video output starts: a window's 60 Hz, then a device's 25 fps
            // ticks, at phases across a tick and with the estimates moving
            // by up to half a millisecond. Nothing is skipped at the
            // change, the frame showing is held at most a tick longer, and
            // after it each tick shows the next frame: the clock follows
            // the frame times (see Player::_tick()), so the change is one
            // more move of them.
            const double rate = 25.0;
            for (int phase = 0; phase < 10; ++phase)
            {
                auto otioGap = new OTIO_NS::Gap(OTIO_NS::TimeRange(
                    OTIO_NS::RationalTime(0.0, rate),
                    OTIO_NS::RationalTime(500.0, rate)));
                auto otioTrack = new OTIO_NS::Track;
                otioTrack->append_child(otioGap);
                OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> otioTimeline(
                    new OTIO_NS::Timeline);
                otioTimeline->tracks()->append_child(otioTrack);
                auto player = Player::create(_context, Timeline::create(_context, otioTimeline));
                const OTIO_NS::RationalTime start = player->getTimeRange().start_time();
                const auto frame = [&]
                {
                    return (player->getCurrentTime() - start).rescaled_to(rate).value();
                };
                uint32_t seed = 1 + phase;
                const auto tick = [&](const std::chrono::steady_clock::time_point& t, double period)
                {
                    seed = seed * 1664525U + 1013904223U;
                    const double jitter = ((seed >> 8) / 16777216.0 - 0.5) * 0.001;
                    _context->setFrameTime(
                        t + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                            std::chrono::duration<double>(jitter)),
                        period);
                    tickPaced(_context);
                    return frame();
                };
                const auto at = [](const std::chrono::steady_clock::time_point& base, double seconds)
                {
                    return base + std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                        std::chrono::duration<double>(seconds));
                };
                player->setPlayback(Playback::Forward);
                const auto base = std::chrono::steady_clock::now();
                double last = 0.0;
                for (int k = 0; k < 60; ++k)
                {
                    last = tick(at(base, k / 60.0), 1.0 / 60.0);
                }
                // The device's ticks from just after the window's last, a
                // tenth of a tick further each time.
                std::vector<double> frames;
                const double device = 60 / 60.0 + (phase + 0.5) * 0.1 / rate;
                for (int k = 0; k < 60; ++k)
                {
                    frames.push_back(tick(at(base, device + k / rate), 1.0 / rate));
                }
                player->setPlayback(Playback::Stop);
                _context->setFrameTime(std::nullopt);

                size_t held = 0;
                while (held < frames.size() && frames[held] == frames.front())
                {
                    ++held;
                }
                size_t off = 0;
                for (size_t i = held + 1; i < frames.size(); ++i)
                {
                    if (frames[i] != frames[i - 1] + 1.0)
                    {
                        ++off;
                    }
                }
                std::stringstream ss;
                ss << last << " |";
                for (size_t i = 0; i < std::min(frames.size(), static_cast<size_t>(8)); ++i)
                {
                    ss << " " << frames[i];
                }
                _print(ftk::Format("Paced, the clock changed while playing, phase {0}: {1}; {2} off a frame a tick").
                    arg(phase).arg(ss.str()).arg(off));
                FTK_CHECK(!frames.empty());
                FTK_CHECK(frames.front() >= last && frames.front() <= last + 1.0);
                FTK_CHECK(held <= 2);
                FTK_CHECK(0 == off);
            }
        }

        void PlayerTest::_slowSeq()
        {
            // A sequence that decodes slower than it plays still shows
            // frames: the decoding threads work on those far enough ahead to
            // arrive in time, rather than on ones the playhead passes before
            // they are done. Four threads at a fifth of a second a frame
            // decode twenty a second, played at forty eight.
            const std::filesystem::path dir = _getTempDir() / "SlowSeq";
            const ftk::Path path = slowSequence(dir, 400);
            auto readSystem = _context->getSystem<ReadSystem>();
            auto plugin = SlowPlugin::create(
                std::chrono::milliseconds(200),
                _context->getLogSystem());
            readSystem->addPlugin(plugin);
            {
                Options options;
                options.readThreadCount = 4;
                auto timeline = Timeline::create(_context, path, options);
                auto player = Player::create(_context, timeline);
                player->setSpeed(48.0);

                std::set<double> shown;
                bool counting = false;
                auto observer = ftk::ListObserver<VideoFrame>::create(
                    player->observeCurrentVideo(),
                    [&shown, &counting](const std::vector<VideoFrame>& value)
                    {
                        if (counting &&
                            !value.empty() &&
                            !value[0].layers.empty() &&
                            value[0].layers[0].image)
                        {
                            shown.insert(value[0].time.value());
                        }
                    });
                player->setPlayback(Playback::Forward);
                const auto t = std::chrono::steady_clock::now();
                VideoRequest still;
                VideoRequest preview;
                while (std::chrono::steady_clock::now() - t < std::chrono::seconds(4))
                {
                    // Asked for once each, as for a still at the frame the
                    // playhead is on and for a preview behind it: not ones
                    // the player may give up, nor ones that wait for
                    // playback to end.
                    if (!still.future.valid() &&
                        std::chrono::steady_clock::now() - t > std::chrono::seconds(2))
                    {
                        const OTIO_NS::RationalTime time = player->getCurrentTime();
                        still = timeline->getVideo(time);
                        preview = timeline->getVideo(
                            time - OTIO_NS::RationalTime(20.0, time.rate()));
                    }
                    // The first second is not counted: the player has yet to
                    // find out how long a frame takes.
                    counting = std::chrono::steady_clock::now() - t > std::chrono::seconds(1);
                    _context->tick();
                    ftk::sleep(std::chrono::milliseconds(5));
                }
                player->setPlayback(Playback::Stop);
                _print(ftk::Format("Slow sequence: {0} frames shown").arg(shown.size()));
                // Without skipping ahead none arrive in time to be shown.
                FTK_CHECK(shown.size() >= 5);
                for (VideoRequest* request : { &still, &preview })
                {
                    const bool arrived = request->future.valid() &&
                        std::future_status::ready == request->future.wait_for(std::chrono::seconds(0));
                    FTK_CHECK(arrived);
                    if (arrived)
                    {
                        const VideoFrame frame = request->future.get();
                        FTK_CHECK(!frame.layers.empty() && frame.layers[0].image);
                    }
                }
            }
            readSystem->removePlugin(plugin);
            std::filesystem::remove_all(dir);
        }

        void PlayerTest::_parallelReads()
        {
            // Only the frame at a playhead standing still is decoded in
            // parallel: not the frames read ahead of it, and none while
            // playing.
            const std::filesystem::path dir = _getTempDir() / "ParallelReads";
            const ftk::Path path = slowSequence(dir, 400);
            auto readSystem = _context->getSystem<ReadSystem>();
            auto log = std::make_shared<ReadLog>();
            auto plugin = SlowPlugin::create(
                std::chrono::milliseconds(10),
                _context->getLogSystem(),
                log);
            readSystem->addPlugin(plugin);
            {
                Options options;
                options.readThreadCount = 2;
                auto timeline = Timeline::create(_context, path, options);
                auto player = Player::create(_context, timeline);
                PlayerCacheOptions cacheOptions;
                cacheOptions.videoGB = 32.F *
                    player->getIOInfo().video[0].getByteCount() / ftk::gigabyte;
                player->setCacheOptions(cacheOptions);

                const auto run = [this](std::chrono::milliseconds duration)
                {
                    const auto t = std::chrono::steady_clock::now();
                    while (std::chrono::steady_clock::now() - t < duration)
                    {
                        _context->tick();
                        ftk::sleep(std::chrono::milliseconds(5));
                    }
                };
                const auto take = [&log]
                {
                    std::unique_lock<std::mutex> lock(log->mutex);
                    std::set<double> parallel;
                    for (const auto& i : log->reads)
                    {
                        if (i.second)
                        {
                            parallel.insert(i.first);
                        }
                    }
                    log->reads.clear();
                    return parallel;
                };

                run(std::chrono::milliseconds(500));
                const std::set<double> first = take();
                FTK_CHECK(1 == first.size());

                player->seek(
                    player->getCurrentTime() +
                    OTIO_NS::RationalTime(200.0, player->getTimeRange().duration().rate()));
                run(std::chrono::milliseconds(500));
                const std::set<double> second = take();
                FTK_CHECK(1 == second.size());
                if (1 == first.size() && 1 == second.size())
                {
                    FTK_CHECK(*second.begin() == *first.begin() + 200.0);
                }

                // A timeline added to the comparison is told where the
                // playhead stands: its frame there and the first one's are
                // both decoded in parallel.
                player->setCompare({ Timeline::create(_context, path, options) });
                run(std::chrono::milliseconds(500));
                {
                    std::unique_lock<std::mutex> lock(log->mutex);
                    size_t parallel = 0;
                    for (const auto& i : log->reads)
                    {
                        parallel += i.second ? 1 : 0;
                    }
                    FTK_CHECK(2 == parallel);
                    log->reads.clear();
                }
                player->setCompare({});
                run(std::chrono::milliseconds(500));
                take();

                player->setPlayback(Playback::Forward);
                run(std::chrono::milliseconds(100));
                take();
                run(std::chrono::milliseconds(1000));
                FTK_CHECK(take().empty());

                // Nor with every frame played, where the frame a seek lands
                // on is waited for and the playhead moves on from it.
                player->setPlayback(Playback::Stop);
                player->setPlayEveryFrame(true);
                player->setPlayback(Playback::Forward);
                run(std::chrono::milliseconds(200));
                take();
                player->seek(
                    player->getCurrentTime() +
                    OTIO_NS::RationalTime(100.0, player->getTimeRange().duration().rate()));
                run(std::chrono::milliseconds(500));
                FTK_CHECK(take().empty());
                player->setPlayback(Playback::Stop);
            }
            readSystem->removePlugin(plugin);
            std::filesystem::remove_all(dir);
        }

        void PlayerTest::_slowSeqSeek()
        {
            // A sequence that decodes faster than it plays goes on doing so
            // after a seek while playing: the playhead moving during a
            // decode because of the seek says nothing about how long the
            // decode takes. Four threads at eighty milliseconds a frame
            // decode fifty a second, played at twenty four.
            const std::filesystem::path dir = _getTempDir() / "SlowSeqSeek";
            const ftk::Path path = slowSequence(dir, 400);
            auto readSystem = _context->getSystem<ReadSystem>();
            auto plugin = SlowPlugin::create(
                std::chrono::milliseconds(80),
                _context->getLogSystem());
            readSystem->addPlugin(plugin);
            {
                Options options;
                options.readThreadCount = 4;
                auto timeline = Timeline::create(_context, path, options);
                auto player = Player::create(_context, timeline);
                // A cache of about thirty frames, so that the seek is past
                // what is cached.
                PlayerCacheOptions cacheOptions;
                cacheOptions.videoGB = 32.F *
                    player->getIOInfo().video[0].getByteCount() / ftk::gigabyte;
                player->setCacheOptions(cacheOptions);

                std::set<double> shown;
                bool counting = false;
                auto observer = ftk::ListObserver<VideoFrame>::create(
                    player->observeCurrentVideo(),
                    [&shown, &counting](const std::vector<VideoFrame>& value)
                    {
                        if (counting &&
                            !value.empty() &&
                            !value[0].layers.empty() &&
                            value[0].layers[0].image)
                        {
                            shown.insert(value[0].time.value());
                        }
                    });
                const auto run = [this](std::chrono::milliseconds duration)
                {
                    const auto t = std::chrono::steady_clock::now();
                    while (std::chrono::steady_clock::now() - t < duration)
                    {
                        _context->tick();
                        ftk::sleep(std::chrono::milliseconds(5));
                    }
                };
                player->setPlayback(Playback::Forward);
                run(std::chrono::milliseconds(2000));
                player->seek(
                    player->getCurrentTime() +
                    OTIO_NS::RationalTime(60.0, player->getTimeRange().duration().rate()));
                counting = true;
                run(std::chrono::milliseconds(1000));
                player->setPlayback(Playback::Stop);
                _print(ftk::Format("Seek in a sequence: {0} frames shown").arg(shown.size()));
                FTK_CHECK(shown.size() >= 12);
            }
            readSystem->removePlugin(plugin);
            std::filesystem::remove_all(dir);
        }
    }
}
