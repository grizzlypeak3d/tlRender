// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/IO/FFmpegCmdPrivate.h>
#include <tlRender/IO/FFmpeg.h>

#include <ftk/Core/Format.h>
#include <ftk/Core/LogSystem.h>
#include <ftk/Core/OS.h>

#include <nlohmann/json.hpp>

#include <atomic>
#include <thread>

namespace tl
{
    namespace ffmpeg_cmd
    {
        struct VideoRead::Private
        {
            IOInfo info;
            //! Set once the open has filled the information, which
            //! never changes afterwards, so getInfo() can answer
            //! immediately instead of queueing behind the request
            //! being served.
            std::atomic<bool> infoValid{ false };

            struct InfoRequest
            {
                std::promise<IOInfo> promise;
            };

            struct VideoRequest
            {
                OTIO_NS::RationalTime time;
                IOOptions options;
                std::promise<VideoData> promise;
            };

            struct Mutex
            {
                std::list<std::shared_ptr<InfoRequest> > infoRequests;
                std::list<std::shared_ptr<VideoRequest> > videoRequests;
                std::string error;
                std::mutex mutex;
            };
            Mutex mutex;

            struct Thread
            {
                OTIO_NS::RationalTime time;
                std::shared_ptr<Pipe> pipe = nullptr;
                std::atomic<bool> running;
                std::condition_variable cv;
                std::thread thread;
            };
            Thread thread;
        };

        struct AudioRead::Private
        {
            IOInfo info;
            std::vector<int> audioStreams;
            //! See VideoRead::Private::infoValid.
            std::atomic<bool> infoValid{ false };

            struct InfoRequest
            {
                std::promise<IOInfo> promise;
            };

            struct AudioRequest
            {
                OTIO_NS::TimeRange timeRange;
                IOOptions options;
                std::promise<AudioData> promise;
            };

            struct Mutex
            {
                std::list<std::shared_ptr<InfoRequest> > infoRequests;
                std::list<std::shared_ptr<AudioRequest> > audioRequests;
                std::string error;
                std::mutex mutex;
            };
            Mutex mutex;

            struct Thread
            {
                OTIO_NS::RationalTime time;
                std::shared_ptr<Pipe> pipe = nullptr;
                std::atomic<bool> running;
                std::condition_variable cv;
                std::thread thread;
            };
            Thread thread;
        };

        void VideoRead::_init(
            const ftk::Path& path,
            const std::vector<ftk::MemFile>& mem,
            const IOOptions& options,
            const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            IRead::_init(path, mem, options, logSystem);
            FTK_P();
            p.thread.running = true;
            p.thread.thread = std::thread(
                [this, path, options]
                {
                    FTK_P();
                    ftk::setCurrentThreadName("tl:ffcmd-video");
                    std::string error;
                    p.info = getIOInfo(path, options, _logSystem.lock(), nullptr, &error);
                    {
                        std::unique_lock<std::mutex> lock(p.mutex.mutex);
                        p.mutex.error = error;
                    }
                    p.infoValid = true;
                    _run();
                });
        }

        VideoRead::VideoRead() :
            _p(new Private)
        {}

        VideoRead::~VideoRead()
        {
            FTK_P();

            // Stop the thread.
            p.thread.running = false;
            if (p.thread.thread.joinable())
            {
                p.thread.thread.join();
            }

            // Cancel the requests.
            for (auto& request : p.mutex.infoRequests)
            {
                request->promise.set_value(IOInfo());
            }
            for (auto& request : p.mutex.videoRequests)
            {
                request->promise.set_value(VideoData());
            }
        }

        std::shared_ptr<VideoRead> VideoRead::create(
            const ftk::Path& path,
            const IOOptions& options,
            const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            auto out = std::shared_ptr<VideoRead>(new VideoRead);
            out->_init(path, {}, options, logSystem);
            return out;
        }

        std::shared_ptr<VideoRead> VideoRead::create(
            const ftk::Path& path,
            const std::vector<ftk::MemFile>& mem,
            const IOOptions& options,
            const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            auto out = std::shared_ptr<VideoRead>(new VideoRead);
            out->_init(path, mem, options, logSystem);
            return out;
        }

        std::future<IOInfo> VideoRead::getInfo()
        {
            FTK_P();
            if (p.infoValid)
            {
                std::promise<IOInfo> promise;
                promise.set_value(p.info);
                return promise.get_future();
            }
            auto request = std::make_shared<Private::InfoRequest>();
            {
                std::unique_lock<std::mutex> lock(p.mutex.mutex);
                p.mutex.infoRequests.push_back(request);
            }
            p.thread.cv.notify_one();
            return request->promise.get_future();
        }

        std::future<VideoData> VideoRead::readVideo(
            const OTIO_NS::RationalTime& time,
            const IOOptions& options)
        {
            FTK_P();
            auto request = std::make_shared<Private::VideoRequest>();
            request->time = time;
            request->options = options;
            {
                std::unique_lock<std::mutex> lock(p.mutex.mutex);
                p.mutex.videoRequests.push_back(request);
            }
            p.thread.cv.notify_one();
            return request->promise.get_future();
        }

        std::string VideoRead::getError() const
        {
            FTK_P();
            std::unique_lock<std::mutex> lock(p.mutex.mutex);
            return p.mutex.error;
        }

        size_t VideoRead::getErrorCount() const
        {
            FTK_P();
            std::unique_lock<std::mutex> lock(p.mutex.mutex);
            return p.mutex.error.empty() ? 0 : 1;
        }

        void VideoRead::cancelRequests()
        {
            FTK_P();
            std::list<std::shared_ptr<Private::InfoRequest> > infoRequests;
            std::list<std::shared_ptr<Private::VideoRequest> > videoRequests;
            {
                std::unique_lock<std::mutex> lock(p.mutex.mutex);
                infoRequests = std::move(p.mutex.infoRequests);
                videoRequests = std::move(p.mutex.videoRequests);
            }
            for (auto& request : infoRequests)
            {
                request->promise.set_value(IOInfo());
            }
            for (auto& request : videoRequests)
            {
                request->promise.set_value(VideoData());
            }
        }

        void AudioRead::_init(
            const ftk::Path& path,
            const std::vector<ftk::MemFile>& mem,
            const IOOptions& options,
            const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            IRead::_init(path, mem, options, logSystem);
            FTK_P();
            p.thread.running = true;
            p.thread.thread = std::thread(
                [this, path, options]
                {
                    FTK_P();
                    ftk::setCurrentThreadName("tl:ffcmd-audio");
                    std::string error;
                    p.info = getIOInfo(path, options, _logSystem.lock(), &p.audioStreams, &error);
                    {
                        std::unique_lock<std::mutex> lock(p.mutex.mutex);
                        p.mutex.error = error;
                    }
                    p.infoValid = true;
                    _run();
                });
        }

        AudioRead::AudioRead() :
            _p(new Private)
        {}

        AudioRead::~AudioRead()
        {
            FTK_P();

            // Stop the thread.
            p.thread.running = false;
            if (p.thread.thread.joinable())
            {
                p.thread.thread.join();
            }

            // Cancel the requests.
            for (auto& request : p.mutex.infoRequests)
            {
                request->promise.set_value(IOInfo());
            }
            for (auto& request : p.mutex.audioRequests)
            {
                request->promise.set_value(AudioData());
            }
        }

        std::shared_ptr<AudioRead> AudioRead::create(
            const ftk::Path& path,
            const IOOptions& options,
            const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            auto out = std::shared_ptr<AudioRead>(new AudioRead);
            out->_init(path, {}, options, logSystem);
            return out;
        }

        std::shared_ptr<AudioRead> AudioRead::create(
            const ftk::Path& path,
            const std::vector<ftk::MemFile>& mem,
            const IOOptions& options,
            const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            auto out = std::shared_ptr<AudioRead>(new AudioRead);
            out->_init(path, mem, options, logSystem);
            return out;
        }

        std::future<IOInfo> AudioRead::getInfo()
        {
            FTK_P();
            if (p.infoValid)
            {
                std::promise<IOInfo> promise;
                promise.set_value(p.info);
                return promise.get_future();
            }
            auto request = std::make_shared<Private::InfoRequest>();
            {
                std::unique_lock<std::mutex> lock(p.mutex.mutex);
                p.mutex.infoRequests.push_back(request);
            }
            p.thread.cv.notify_one();
            return request->promise.get_future();
        }

        std::future<AudioData> AudioRead::readAudio(
            const OTIO_NS::TimeRange& timeRange,
            const IOOptions& options)
        {
            FTK_P();
            auto request = std::make_shared<Private::AudioRequest>();
            request->timeRange = timeRange;
            request->options = options;
            {
                std::unique_lock<std::mutex> lock(p.mutex.mutex);
                p.mutex.audioRequests.push_back(request);
            }
            p.thread.cv.notify_one();
            return request->promise.get_future();
        }

        std::string AudioRead::getError() const
        {
            FTK_P();
            std::unique_lock<std::mutex> lock(p.mutex.mutex);
            return p.mutex.error;
        }

        size_t AudioRead::getErrorCount() const
        {
            FTK_P();
            std::unique_lock<std::mutex> lock(p.mutex.mutex);
            return p.mutex.error.empty() ? 0 : 1;
        }

        void AudioRead::cancelRequests()
        {
            FTK_P();
            std::list<std::shared_ptr<Private::InfoRequest> > infoRequests;
            std::list<std::shared_ptr<Private::AudioRequest> > audioRequests;
            {
                std::unique_lock<std::mutex> lock(p.mutex.mutex);
                infoRequests = std::move(p.mutex.infoRequests);
                audioRequests = std::move(p.mutex.audioRequests);
            }
            for (auto& request : infoRequests)
            {
                request->promise.set_value(IOInfo());
            }
            for (auto& request : audioRequests)
            {
                request->promise.set_value(AudioData());
            }
        }

        IOInfo getIOInfo(
            const ftk::Path& path,
            const IOOptions& ioOptions,
            const std::shared_ptr<ftk::LogSystem>& logSystem,
            std::vector<int>* audioStreams,
            std::string* error)
        {
            IOInfo out;
            try
            {
                // Get audio conversion information.
                AudioInfo audioConvertInfo;
                bool audioMerge = ffmpeg::Options().audioMerge;
                {
                    if (auto i = ioOptions.find("FFmpeg/AudioMerge");
                        i != ioOptions.end())
                    {
                        std::stringstream ss(i->second);
                        ss >> audioMerge;
                    }
                    if (auto i = ioOptions.find("FFmpeg/AudioChannelCount");
                        i != ioOptions.end())
                    {
                        std::stringstream ss(i->second);
                        ss >> audioConvertInfo.channelCount;
                    }
                    if (auto i = ioOptions.find("FFmpeg/AudioType");
                        i != ioOptions.end())
                    {
                        from_string(i->second, audioConvertInfo.type);
                    }
                    if (auto i = ioOptions.find("FFmpeg/AudioSampleRate");
                        i != ioOptions.end())
                    {
                        std::stringstream ss(i->second);
                        ss >> audioConvertInfo.sampleRate;
                    }
                }

                // Read JSON information from ffprobe.
                const Options options(ioOptions);
                std::vector<std::string> cmd;
                cmd.push_back(options.ffprobePath);
                cmd.push_back("-v");
                cmd.push_back("error");
                cmd.push_back("-print_format");
                cmd.push_back("json");
                cmd.push_back("-show_streams");
                cmd.push_back("-show_format");
                cmd.push_back(path.get());
                Pipe pipe(cmd);
                const std::string probe = pipe.readAll();
                // A file ffprobe cannot open gets an empty object and an exit
                // code, not an error in the output: a truncated movie read
                // as blank frames with nothing to say why. Its standard
                // error says.
                if (pipe.finish() != 0)
                {
                    std::string errors = pipe.readAllErrors();
                    if (const auto i = errors.find_last_not_of("\r\n"); i != std::string::npos)
                    {
                        errors.erase(i + 1);
                    }
                    if (const auto i = errors.find_last_of('\n'); i != std::string::npos)
                    {
                        errors.erase(0, i + 1);
                    }
                    throw std::runtime_error(
                        ftk::Format("Cannot probe \"{0}\": {1}").
                        arg(path.get()).
                        arg(errors.empty() ? std::string("ffprobe failed") : errors));
                }
                nlohmann::json json = nlohmann::json::parse(probe);

                // Parse format information.
                double duration = 0.0;
                std::string timecode;
                std::string timeReference;
                if (auto i = json.find("format"); i != json.end())
                {
                    // Check for a duration.
                    if (auto j = i.value().find("duration");
                        j != i.value().end())
                    {
                        // Not atoi(): ffprobe gives this as a decimal, and
                        // truncating it to whole seconds would make the
                        // duration wrong for the files that have no frame
                        // count of their own to use instead.
                        duration = atof(j->get<std::string>().c_str());
                    }

                    // Get the metadata tags.
                    if (auto j = i.value().find("tags"); j != i.value().end())
                    {
                        for (const auto& k : j->items())
                        {
                            out.tags[k.key()] = k.value();

                            if (ftk::compare(
                                k.key(),
                                "timecode",
                                ftk::CaseCompare::Insensitive))
                            {
                                timecode = k.value();
                            }
                            else if (ftk::compare(
                                k.key(),
                                "time_reference",
                                ftk::CaseCompare::Insensitive))
                            {
                                timeReference = k.value();
                            }
                        }
                    }
                }

                // Parse stream information.
                if (auto i = json.find("streams"); i != json.end())
                {
                    // The start timecode, looked for where getTimecode() in
                    // FFmpeg.cpp looks: the video stream, then any data
                    // stream (a timecode track), then the container's tag
                    // read above. Not only the first data stream: a subtitle
                    // or chapter track can come before the timecode track.
                    const auto findTimecode = [](const nlohmann::json& stream)
                    {
                        std::string out;
                        auto k = stream.find("tags");
                        if (k != stream.end())
                        {
                            for (const auto& l : k.value().items())
                            {
                                if (ftk::compare(
                                    l.key(),
                                    "timecode",
                                    ftk::CaseCompare::Insensitive))
                                {
                                    out = l.value().get<std::string>();
                                    break;
                                }
                            }
                        }
                        return out;
                    };
                    std::string streamTimecode;
                    for (const std::string type : { "video", "data" })
                    {
                        for (const auto& j : i.value())
                        {
                            auto k = j.find("codec_type");
                            if (streamTimecode.empty() && k != j.end() && *k == type)
                            {
                                streamTimecode = findTimecode(j);
                            }
                        }
                    }
                    if (!streamTimecode.empty())
                    {
                        timecode = streamTimecode;
                    }
                    // Kept where a stream had it, for whether it is drop
                    // frame.
                    if (!timecode.empty())
                    {
                        out.tags["timecode"] = timecode;
                    }

                    // Find the first video stream.
                    double videoRate = 0;
                    for (const auto& j : i.value())
                    {
                        auto k = j.find("codec_type");
                        if (k != j.end() && "video" == *k)
                        {
                            ftk::ImageInfo info;
                            info.layout.mirror.y = true;

                            k = j.find("width");
                            if (k != j.end())
                            {
                                info.size.w = *k;
                            }
                            k = j.find("height");
                            if (k != j.end())
                            {
                                info.size.h = *k;
                            }
                            k = j.find("sample_aspect_ratio");
                            if (k != j.end())
                            {
                                const auto split = ftk::split(*k, ':');
                                if (2 == split.size())
                                {
                                    const double num = std::atof(split[0].c_str());
                                    const double den = std::atof(split[1].c_str());
                                    if (den > 0.0)
                                    {
                                        info.pixelAspectRatio = static_cast<float>(num / den);
                                    }
                                }
                                else
                                {
                                    info.pixelAspectRatio = std::atof(std::string(*k).c_str());
                                }
                            }
                            k = j.find("pix_fmt");
                            if (k != j.end())
                            {
                                info.type = toImageType(*k);
                            }
                            if (ftk::ImageType::None == info.type)
                            {
                                info.type = ftk::ImageType::RGB_U8;
                            }

                            // On whether a rate was given rather than on
                            // whether the field was there: ffprobe writes an
                            // average of "0/0" for a file it cannot average
                            // -- MXF among them -- so the field is present
                            // and says nothing, and the real rate is in
                            // r_frame_rate. Taking the zero left the speed at
                            // 0 FPS, and the start time and duration built on
                            // it came out as nonsense.
                            k = j.find("avg_frame_rate");
                            if (k != j.end())
                            {
                                videoRate = toDouble(toRational(*k));
                            }
                            if (videoRate <= 0.0)
                            {
                                k = j.find("r_frame_rate");
                                if (k != j.end())
                                {
                                    videoRate = toDouble(toRational(*k));
                                }
                            }

                            size_t frames = 0;
                            k = j.find("nb_frames");
                            if (k != j.end())
                            {
                                frames = atoi(k->get<std::string>().c_str());
                            }
                            else
                            {
                                k = j.find("duration");
                                if (k != j.end())
                                {
                                    const double d = atof(k->get<std::string>().c_str());
                                    if (d > 0.0 && videoRate > 0.0)
                                    {
                                        frames = d * videoRate;
                                    }
                                }
                                else
                                {
                                    frames = duration * videoRate;
                                }
                            }

                            OTIO_NS::RationalTime startTime(0.0, videoRate);
                            if (!timecode.empty())
                            {
                                opentime::ErrorStatus errorStatus;
                                const OTIO_NS::RationalTime time = OTIO_NS::RationalTime::from_timecode(
                                    timecode,
                                    videoRate,
                                    &errorStatus);
                                if (!opentime::is_error(errorStatus))
                                {
                                    startTime = time.floor();
                                }
                            }
                            out.videoTime = OTIO_NS::TimeRange(
                                startTime,
                                OTIO_NS::RationalTime(frames, videoRate));

                            out.video.push_back(info);

                            k = j.find("codec_name");
                            if (k != j.end())
                            {
                                out.videoSource.codec = k->get<std::string>();
                            }
                            k = j.find("pix_fmt");
                            if (k != j.end())
                            {
                                out.videoSource.pixelFormat = k->get<std::string>();
                            }
                            break;
                        }
                    }

                    // Find the first audio stream.
                    for (const auto& j : i.value())
                    {
                        auto k = j.find("codec_type");
                        if (k != j.end() && "audio" == *k)
                        {
                            int fileChannelCount = 0;
                            k = j.find("channels");
                            if (k != j.end())
                            {
                                fileChannelCount = *k;
                            }
                            AudioType fileAudioType = AudioType::None;
                            k = j.find("sample_fmt");
                            if (k != j.end())
                            {
                                fileAudioType = toAudioType(*k);
                            }
                            if (AudioType::None == fileAudioType)
                            {
                                fileAudioType = AudioType::S16;
                            }
                            int fileSampleRate = 0;
                            k = j.find("sample_rate");
                            if (k != j.end())
                            {
                                fileSampleRate = atoi(k->get<std::string>().c_str());
                            }

                            // A mono stream is taken with every other mono
                            // stream that matches it, as the channels of one
                            // track; see ffmpeg::ReadAudio.
                            std::vector<int> streams;
                            if (auto index = j.find("index"); index != j.end())
                            {
                                streams.push_back(*index);
                            }
                            if (audioMerge && 1 == fileChannelCount && !streams.empty())
                            {
                                for (const auto& other : i.value())
                                {
                                    auto index = other.find("index");
                                    auto type = other.find("codec_type");
                                    auto channels = other.find("channels");
                                    if (index != other.end() &&
                                        *index != streams.front() &&
                                        type != other.end() && "audio" == *type &&
                                        channels != other.end() && 1 == channels->get<int>() &&
                                        other.value("codec_name", "") == j.value("codec_name", "") &&
                                        other.value("sample_rate", "") == j.value("sample_rate", "") &&
                                        other.value("sample_fmt", "") == j.value("sample_fmt", ""))
                                    {
                                        streams.push_back(*index);
                                    }
                                }
                                fileChannelCount = streams.size();
                            }
                            if (audioStreams)
                            {
                                *audioStreams = streams;
                            }

                            size_t channelCount = fileChannelCount;
                            AudioType audioType = fileAudioType;
                            size_t sampleRate = fileSampleRate;
                            if (audioConvertInfo.isValid())
                            {
                                channelCount = audioConvertInfo.channelCount;
                                audioType = audioConvertInfo.type;
                                sampleRate = audioConvertInfo.sampleRate;
                            }
                            out.audio.channelCount = channelCount;
                            out.audio.type = audioType;
                            out.audio.sampleRate = sampleRate;

                            k = j.find("duration");
                            if (k != j.end())
                            {
                                duration = atof(k->get<std::string>().c_str());
                            }

                            OTIO_NS::RationalTime startTime(0.0, sampleRate);
                            if (!timecode.empty())
                            {
                                opentime::ErrorStatus errorStatus;
                                const OTIO_NS::RationalTime time = OTIO_NS::RationalTime::from_timecode(
                                    timecode,
                                    videoRate,
                                    &errorStatus);
                                if (!opentime::is_error(errorStatus))
                                {
                                    startTime = time.rescaled_to(sampleRate).floor();
                                }
                            }
                            else if (!timeReference.empty())
                            {
                                startTime = OTIO_NS::RationalTime(
                                    std::atoi(timeReference.c_str()),
                                    sampleRate);
                            }

                            out.audioTime = OTIO_NS::TimeRange(
                                startTime,
                                OTIO_NS::RationalTime(duration * sampleRate, sampleRate));

                            k = j.find("codec_name");
                            if (k != j.end())
                            {
                                out.audioSource.codec = k->get<std::string>();
                            }
                            out.audioSource.type = fileAudioType;
                            out.audioSource.channelCount = fileChannelCount;
                            out.audioSource.sampleRate = fileSampleRate;
                            break;
                        }
                    }
                }
            }
            catch (const CommandError&)
            {
                // No ffprobe to run. The file is one the library cannot
                // decode, or it would not have been handed here, so what
                // helps is saying what would read it.
                if (error)
                {
                    *error = ftk::Format(
                        "FFmpeg is needed to read \"{0}\": it has a codec that "
                        "is not built in. Install FFmpeg, or set where it is "
                        "in the settings.").
                        arg(path.get());
                }
            }
            catch (const std::exception& e)
            {
                // For whoever opened the file to report, as above, and not
                // logged here: a file browser's thumbnails ask every file
                // in a folder, a render still being written among them
                // (DJV #1005).
                if (error)
                {
                    *error = e.what();
                }
            }
            return out;
        }

        void VideoRead::_run()
        {
            FTK_P();
            // Fixed by the probe, so it is read once here rather than per
            // request. Nothing is read when the file has no video stream, so
            // the empty range it falls back to is never used.
            const OTIO_NS::TimeRange videoTime =
                p.info.videoTime.value_or(OTIO_NS::TimeRange());
            p.thread.time = videoTime.start_time();
            IOOptions ioOptions;
            while (p.thread.running)
            {
                std::list<std::shared_ptr<Private::InfoRequest> > infoRequests;
                std::shared_ptr<Private::VideoRequest> videoRequest;
                {
                    std::unique_lock<std::mutex> lock(p.mutex.mutex);
                    if (p.thread.cv.wait_for(
                        lock,
                        std::chrono::milliseconds(10),
                        [this]
                        {
                            return
                                !_p->mutex.infoRequests.empty() ||
                                !_p->mutex.videoRequests.empty();
                        }))
                    {
                        infoRequests = std::move(p.mutex.infoRequests);
                        if (!p.mutex.videoRequests.empty())
                        {
                            videoRequest = p.mutex.videoRequests.front();
                            p.mutex.videoRequests.pop_front();
                        }
                    }
                }

                for (auto& request : infoRequests)
                {
                    request->promise.set_value(p.info);
                }

                if (videoRequest &&
                    !videoRequest->time.strictly_equal(p.thread.time))
                {
                    p.thread.time = videoRequest->time;
                    p.thread.pipe.reset();
                }

                if (videoRequest &&
                    !p.info.video.empty() &&
                    (!p.thread.pipe || videoRequest->options != ioOptions))
                {
                    ioOptions = videoRequest->options;
                    try
                    {
                        const Options options(merge(ioOptions, _options));
                        std::vector<std::string> cmd;
                        cmd.push_back(options.ffmpegPath);
                        cmd.push_back("-v");
                        cmd.push_back("quiet");
                        cmd.push_back("-ss");
                        const double s = (p.thread.time - videoTime.start_time()).to_seconds();
                        cmd.push_back(ftk::Format("{0}").arg(s));
                        cmd.push_back("-i");
                        cmd.push_back(_path.get());
                        cmd.push_back("-f");
                        cmd.push_back("rawvideo");
                        cmd.push_back("-pix_fmt");
                        cmd.push_back(fromImageType(p.info.video.front().type));
                        cmd.push_back("pipe:1");
                        p.thread.pipe = std::make_shared<Pipe>(cmd);
                    }
                    catch (const std::exception& e)
                    {
                        _logSystem.lock()->print("tl::ffmpeg_cmd::VideoRead", e.what(), ftk::LogType::Error);
                    }
                }

                if (videoRequest)
                {
                    VideoData video;
                    video.time = videoRequest->time;
                    if (!p.info.video.empty())
                    {
                        video.image = ftk::Image::create(p.info.video.front());
                        video.image->zero();
                        if (p.thread.pipe)
                        {
                            const size_t byteCount = video.image->getByteCount();
                            size_t r = 0;
                            try
                            {
                                r = p.thread.pipe->read(video.image->getData(), byteCount);
                            }
                            catch (const std::exception& e)
                            {
                                _logSystem.lock()->print("tl::ffmpeg_cmd::VideoRead", e.what(), ftk::LogType::Error);
                            }
                            if (r < byteCount)
                            {
                                // End of stream or a read failure: ffmpeg has
                                // stopped producing frames. Drop the pipe so the
                                // next request re-spawns it at the right time
                                // instead of repeatedly reading a dead process.
                                // The frame stays zero-filled (black).
                                p.thread.pipe.reset();
                            }
                        }
                    }
                    videoRequest->promise.set_value(video);
                    p.thread.time += OTIO_NS::RationalTime(1.0, videoTime.duration().rate());
                }
            }

            p.thread.pipe.reset();
        }

        void AudioRead::_run()
        {
            FTK_P();
            // As with the video above: fixed by the probe, and unused when
            // the file has no audio.
            const OTIO_NS::TimeRange audioTime =
                p.info.audioTime.value_or(OTIO_NS::TimeRange());
            p.thread.time = audioTime.start_time();
            IOOptions ioOptions;
            while (p.thread.running)
            {
                std::list<std::shared_ptr<Private::InfoRequest> > infoRequests;
                std::shared_ptr<Private::AudioRequest> request;
                {
                    std::unique_lock<std::mutex> lock(p.mutex.mutex);
                    if (p.thread.cv.wait_for(
                        lock,
                        std::chrono::milliseconds(10),
                        [this]
                        {
                            return
                                !_p->mutex.infoRequests.empty() ||
                                !_p->mutex.audioRequests.empty();
                        }))
                    {
                        infoRequests = std::move(p.mutex.infoRequests);
                        if (!p.mutex.audioRequests.empty())
                        {
                            request = p.mutex.audioRequests.front();
                            p.mutex.audioRequests.pop_front();
                        }
                    }
                }

                for (auto& infoRequest : infoRequests)
                {
                    infoRequest->promise.set_value(p.info);
                }

                if (request &&
                    !request->timeRange.start_time().strictly_equal(p.thread.time))
                {
                    p.thread.time = request->timeRange.start_time();
                    p.thread.pipe.reset();
                }

                if (request &&
                    (!p.thread.pipe || request->options != ioOptions))
                {
                    ioOptions = request->options;
                    try
                    {
                        const Options options(merge(ioOptions, _options));
                        std::vector<std::string> cmd;
                        cmd.push_back(options.ffmpegPath);
                        cmd.push_back("-v");
                        cmd.push_back("quiet");
                        cmd.push_back("-ss");
                        const double s = (p.thread.time - audioTime.start_time()).to_seconds();
                        cmd.push_back(ftk::Format("{0}").arg(s));
                        cmd.push_back("-i");
                        cmd.push_back(_path.get());
                        if (p.audioStreams.size() > 1)
                        {
                            // Merged mono streams are interleaved by ffmpeg.
                            std::string filter;
                            for (int stream : p.audioStreams)
                            {
                                filter += ftk::Format("[0:{0}]").arg(stream);
                            }
                            filter += ftk::Format("amerge=inputs={0}").arg(p.audioStreams.size());
                            cmd.push_back("-filter_complex");
                            cmd.push_back(filter);
                            cmd.push_back("-vn");
                            cmd.push_back("-sn");
                            cmd.push_back("-dn");
                        }
                        // The pipe has to carry what the information
                        // promised, whatever the file holds.
                        cmd.push_back("-ac");
                        cmd.push_back(ftk::Format("{0}").arg(p.info.audio.channelCount));
                        cmd.push_back("-ar");
                        cmd.push_back(ftk::Format("{0}").arg(p.info.audio.sampleRate));
                        cmd.push_back("-f");
                        cmd.push_back(fromAudioType(p.info.audio.type));
                        cmd.push_back("pipe:1");
                        p.thread.pipe = std::make_shared<Pipe>(cmd);
                    }
                    catch (const std::exception& e)
                    {
                        _logSystem.lock()->print("tl::ffmpeg_cmd::AudioRead", e.what(), ftk::LogType::Error);
                    }
                }

                if (request)
                {
                    AudioData audio;
                    audio.time = request->timeRange.start_time();
                    audio.audio = Audio::create(
                        p.info.audio,
                        request->timeRange.duration().rescaled_to(1.0).value() * p.info.audio.sampleRate);
                    audio.audio->zero();
                    if (p.thread.pipe)
                    {
                        const size_t byteCount = audio.audio->getByteCount();
                        size_t r = 0;
                        try
                        {
                            r = p.thread.pipe->read(audio.audio->getData(), byteCount);
                        }
                        catch (const std::exception& e)
                        {
                            _logSystem.lock()->print("tl::ffmpeg_cmd::AudioRead", e.what(), ftk::LogType::Error);
                        }
                        if (r < byteCount)
                        {
                            // End of stream or a read failure: drop the pipe so
                            // the next request re-spawns ffmpeg at the right
                            // time. The remainder stays zero-filled (silence).
                            p.thread.pipe.reset();
                        }
                    }
                    request->promise.set_value(audio);
                    p.thread.time += request->timeRange.duration();
                }
            }

            p.thread.pipe.reset();
        }
    }
}
