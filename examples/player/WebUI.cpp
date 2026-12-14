// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include "WebUI.h"

#include <tlRender/UI/ThumbnailSystem.h>

#include <tlRender/Timeline/Timeline.h>

#include <tlRender/Core/Audio.h>

#include <ftk/Core/Context.h>
#include <ftk/Core/Image.h>
#include <ftk/Core/Path.h>
#include <ftk/Core/Timer.h>

#include <opentimelineio/clip.h>
#include <opentimelineio/externalReference.h>
#include <opentimelineio/stack.h>
#include <opentimelineio/stackAlgorithm.h>
#include <opentimelineio/timeline.h>
#include <opentimelineio/track.h>

#include <nlohmann/json.hpp>

#include <emscripten.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <deque>
#include <list>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

namespace
{
    //! A clip as the timeline is seen: the video tracks flattened as
    //! OTIO's flatten_stack() flattens them, the highest track's clip
    //! winning wherever tracks overlap. A clip that a higher track's
    //! cuts into is seen more than once, and says so after the first.
    struct Clip
    {
        std::string name;
        double start = 0.0;
        double duration = 0.0;
        bool continued = false;
    };

    const char* clipIndexKey = "tlWebUI.clip";

    //! A clip or a nested stack: what plays on a track, gaps aside.
    bool isShown(const OTIO_NS::Composable* value)
    {
        return dynamic_cast<const OTIO_NS::Clip*>(value) ||
            dynamic_cast<const OTIO_NS::Stack*>(value);
    }

    std::string getName(const OTIO_NS::Item* item)
    {
        std::string out = item->name();
        if (out.empty())
        {
            if (auto clip = dynamic_cast<const OTIO_NS::Clip*>(item))
            {
                if (auto ref = dynamic_cast<OTIO_NS::ExternalReference*>(
                    clip->media_reference()))
                {
                    out = ftk::Path(ref->target_url()).getFileName();
                }
            }
        }
        return out;
    }

    std::vector<Clip> listClips(const std::shared_ptr<tl::Timeline>& timeline)
    {
        std::vector<Clip> out;
        const auto& otioTimeline = timeline->getOTIOTimeline();
        if (!otioTimeline)
            return out;

        // A copy of each enabled video track with its clips tagged, so
        // that a piece of the flattened track says which clip it is of.
        std::vector<std::string> names;
        std::vector<OTIO_NS::SerializableObject::Retainer<OTIO_NS::Track> > copies;
        std::vector<OTIO_NS::Track*> tracks;
        for (const auto& track : otioTimeline->video_tracks())
        {
            if (!track->enabled())
                continue;
            OTIO_NS::SerializableObject::Retainer<OTIO_NS::Track> copy(
                dynamic_cast<OTIO_NS::Track*>(track->clone()));
            if (!copy)
                continue;
            for (const auto& child : copy->children())
            {
                auto item = dynamic_cast<OTIO_NS::Item*>(child.value);
                if (item && isShown(item))
                {
                    item->metadata()[clipIndexKey] =
                        static_cast<int64_t>(names.size());
                    names.push_back(getName(item));
                }
            }
            copies.push_back(copy);
            tracks.push_back(copy);
        }
        if (tracks.empty())
            return out;

        OTIO_NS::ErrorStatus error;
        OTIO_NS::SerializableObject::Retainer<OTIO_NS::Track> flat(
            OTIO_NS::flatten_stack(tracks, &error));
        if (!flat || OTIO_NS::is_error(error))
            return out;
        std::vector<int64_t> indexes;
        for (const auto& child : flat->children())
        {
            auto item = dynamic_cast<OTIO_NS::Item*>(child.value);
            if (!item || !isShown(item))
                continue;
            const auto i = item->metadata().find(clipIndexKey);
            if (i == item->metadata().end() || !i->second.has_value())
                continue;
            int64_t index = -1;
            try
            {
                index = std::any_cast<int64_t>(i->second);
            }
            catch (const std::bad_any_cast&)
            {
                continue;
            }
            if (index < 0 || index >= static_cast<int64_t>(names.size()))
                continue;
            const auto range = item->trimmed_range_in_parent();
            if (!range.has_value() || range->duration().value() <= 0.0)
                continue;
            const double start = range->start_time().rescaled_to(1.0).value();
            const double duration = range->duration().rescaled_to(1.0).value();
            // Pieces of one clip that touch are one.
            if (!out.empty() &&
                indexes.back() == index &&
                std::abs(out.back().start + out.back().duration - start) < 1e-6)
            {
                out.back().duration += duration;
                continue;
            }
            Clip clip;
            clip.name = names[index];
            clip.start = start;
            clip.duration = duration;
            clip.continued =
                std::find(indexes.begin(), indexes.end(), index) !=
                indexes.end();
            out.push_back(clip);
            indexes.push_back(index);
        }
        return out;
    }

    //! The pixels as the page's canvas takes them: eight bit RGBA, the
    //! top row first.
    std::vector<uint8_t> toRGBA(const std::shared_ptr<ftk::Image>& image)
    {
        std::vector<uint8_t> out;
        const auto& info = image->getInfo();
        int channels = 0;
        switch (info.type)
        {
        case ftk::ImageType::L_U8: channels = 1; break;
        case ftk::ImageType::RGB_U8: channels = 3; break;
        case ftk::ImageType::RGBA_U8: channels = 4; break;
        default: break;
        }
        const uint8_t* data = image->getData();
        if (!channels || !data)
            return out;
        const int w = info.size.w;
        const int h = info.size.h;
        const int alignment = std::max(1, info.layout.alignment);
        const size_t rowBytes =
            (static_cast<size_t>(w) * channels + alignment - 1) /
            alignment * alignment;
        out.resize(static_cast<size_t>(w) * h * 4);
        for (int y = 0; y < h; ++y)
        {
            const uint8_t* in =
                data + rowBytes * (info.layout.mirror.y ? y : (h - 1 - y));
            uint8_t* o = out.data() + static_cast<size_t>(y) * w * 4;
            for (int x = 0; x < w; ++x, o += 4)
            {
                const int i = (info.layout.mirror.x ? (w - 1 - x) : x) * channels;
                o[0] = in[i];
                o[1] = in[channels > 1 ? i + 1 : i];
                o[2] = in[channels > 1 ? i + 2 : i];
                o[3] = 4 == channels ? in[i + 3] : 255;
            }
        }
        return out;
    }

    std::weak_ptr<WebUI> instance;
}

bool hasWebUI()
{
    return EM_ASM_INT({ return globalThis.tlUI ? 1 : 0; });
}

struct WebUI::Private
{
    std::weak_ptr<ftk::Context> context;
    std::shared_ptr<tl::ui::Viewport> viewport;
    std::shared_ptr<tl::ui::ThumbnailSystem> thumbnailSystem;
    std::shared_ptr<tl::Player> player;
    std::vector<Clip> clips;
    double rate = 24.0;

    std::map<int, tl::ui::ThumbnailRequest> thumbnails;

    //! The sound, for the page's waveform: read through a timeline of
    //! its own, so that the readers the picture plays from are not kept
    //! waiting, a second at a time and only a few short windows of each
    //! (see the reader's "WebCodecs/AudioWindows"), since the file is on
    //! a server and all of its sound is most of the file.
    struct Wave
    {
        std::thread thread;
        std::mutex mutex;
        std::shared_ptr<tl::Timeline> timeline;
    };
    std::shared_ptr<Wave> wave;
    struct WaveRead
    {
        int second = 0;
        //! Short windows of the second, so many; or, none, all of the
        //! second, told as so many columns.
        int windows = 0;
        int columns = 0;
        tl::AudioRequest request;
    };
    std::deque<WaveRead> waveQueue;
    std::list<WaveRead> waveReads;
    std::shared_ptr<ftk::Timer> thumbnailTimer;
    std::shared_ptr<ftk::Timer> statsTimer;

    std::shared_ptr<ftk::Observer<OTIO_NS::RationalTime> > timeObserver;
    //! The frames shown, watched for one that is earlier than the one
    //! before it while playing forwards: a hitch backwards, counted
    //! for the page's information panel. A step back of a second or
    //! more is a seek or the loop, not a hitch.
    std::shared_ptr<ftk::ListObserver<tl::VideoFrame> > videoObserver;
    double shownLast = -1.0;
    size_t shownBackwards = 0;
    //! And for one held much longer than a frame lasts, which the
    //! dropped frame count does not see when the frames after it are
    //! shown in a hurry: when the last one was shown, and how many
    //! were held for more than a frame and a half.
    double shownAt = 0.0;
    size_t shownLate = 0;
    std::shared_ptr<ftk::Observer<tl::Playback> > playbackObserver;
    std::shared_ptr<ftk::Observer<float> > volumeObserver;
    std::shared_ptr<ftk::Observer<bool> > muteObserver;
    std::shared_ptr<ftk::Observer<tl::Loop> > loopObserver;
    std::shared_ptr<ftk::Observer<tl::PlayerCacheInfo> > cacheObserver;

    //! Seconds from the start of the timeline, as a time on it, on a
    //! frame.
    OTIO_NS::RationalTime toTime(double seconds) const
    {
        const auto& range = player->getTimeRange();
        const double frames = std::round(seconds * rate);
        const double max = std::max(0.0, range.duration().value() - 1.0);
        return range.start_time() + OTIO_NS::RationalTime(
            std::clamp(frames, 0.0, max), rate);
    }

    double toSeconds(const OTIO_NS::RationalTime& value) const
    {
        return (value - player->getTimeRange().start_time()).
            rescaled_to(1.0).value();
    }

    void thumbnailsTick();
    void waveTick();

    ~Private()
    {
        if (wave && wave->thread.joinable())
        {
            wave->thread.join();
        }
    }
};

struct WebUIAccess
{
    static WebUI::Private* get()
    {
        auto ui = instance.lock();
        return ui && ui->_p->player ? ui->_p.get() : nullptr;
    }
};

WebUI::~WebUI()
{}

std::shared_ptr<WebUI> WebUI::create(
    const std::shared_ptr<ftk::Context>& context,
    const std::shared_ptr<tl::ui::Viewport>& viewport)
{
    auto out = std::shared_ptr<WebUI>(new WebUI);
    out->_p.reset(new Private);
    out->_p->context = context;
    out->_p->viewport = viewport;
    out->_p->thumbnailSystem = context->getSystem<tl::ui::ThumbnailSystem>();
    instance = out;
    return out;
}

void WebUI::setPlayer(const std::shared_ptr<tl::Player>& player)
{
    auto& p = *_p;
    p.player = player;
    const auto& range = player->getTimeRange();
    p.rate = range.duration().rate();
    p.clips = listClips(player->getTimeline());

    nlohmann::json json;
    std::string name;
    if (const auto& otioTimeline = player->getTimeline()->getOTIOTimeline())
    {
        name = otioTimeline->name();
    }
    const std::string fileName = player->getPath().getFileName();
    json["name"] = !name.empty() ? name : fileName;
    json["file"] = fileName;
    json["start"] = range.start_time().rescaled_to(1.0).value();
    json["duration"] = range.duration().rescaled_to(1.0).value();
    json["rate"] = p.rate;
    const auto& ioInfo = player->getIOInfo();
    if (!ioInfo.video.empty())
    {
        const auto& video = ioInfo.video.front();
        json["width"] = video.size.w;
        json["height"] = video.size.h;
        json["aspect"] = video.getAspect();
    }
    if (ioInfo.audio.isValid())
    {
        json["audio"] = tl::getLabel(ioInfo.audio, true);
    }
    json["clips"] = nlohmann::json::array();
    for (const auto& clip : p.clips)
    {
        nlohmann::json j;
        j["name"] = clip.name;
        j["start"] = clip.start;
        j["duration"] = clip.duration;
        j["continued"] = clip.continued;
        json["clips"].push_back(j);
    }
    // A name can be any bytes; the page gets valid text either way.
    const std::string text = json.dump(
        -1, ' ', false, nlohmann::json::error_handler_t::replace);
    EM_ASM({ tlUI.opened(JSON.parse(UTF8ToString($0))); }, text.c_str());

    auto* pp = _p.get();
    p.timeObserver = ftk::Observer<OTIO_NS::RationalTime>::create(
        player->observeCurrentTime(),
        [pp](const OTIO_NS::RationalTime& value)
        {
            EM_ASM({ tlUI.time($0); }, pp->toSeconds(value));
        });
    p.videoObserver = ftk::ListObserver<tl::VideoFrame>::create(
        player->observeCurrentVideo(),
        [pp](const std::vector<tl::VideoFrame>& value)
        {
            if (!value.empty())
            {
                const double seconds = pp->toSeconds(value.front().time);
                const double now = emscripten_get_now();
                const bool forward =
                    tl::Playback::Forward == pp->player->getPlayback();
                if (forward &&
                    pp->shownLast >= 0.0 &&
                    seconds < pp->shownLast &&
                    pp->shownLast - seconds < 1.0)
                {
                    ++pp->shownBackwards;
                }
                // The frame before this one, held from then to now; a
                // step of more than a few frames is a seek.
                const double held = now - pp->shownAt;
                const double frames = (seconds - pp->shownLast) * pp->rate;
                if (forward && pp->shownAt > 0.0 &&
                    frames > 0.0 && frames < 4.5 &&
                    held > 1500.0 / pp->rate && held < 5000.0)
                {
                    ++pp->shownLate;
                    EM_ASM(
                        {
                            if (tlUI.held)
                            {
                                tlUI.held($0, $1, $2);
                            }
                        },
                        pp->shownLast,
                        held,
                        frames);
                }
                pp->shownLast = seconds;
                pp->shownAt = now;
            }
        });
    p.playbackObserver = ftk::Observer<tl::Playback>::create(
        player->observePlayback(),
        [](tl::Playback value)
        {
            EM_ASM({ tlUI.playback($0); }, static_cast<int>(value));
        });
    p.volumeObserver = ftk::Observer<float>::create(
        player->observeVolume(),
        [](float value)
        {
            EM_ASM({ tlUI.volume($0); }, value);
        });
    p.muteObserver = ftk::Observer<bool>::create(
        player->observeMute(),
        [](bool value)
        {
            EM_ASM({ tlUI.mute($0); }, value ? 1 : 0);
        });
    p.loopObserver = ftk::Observer<tl::Loop>::create(
        player->observeLoop(),
        [](tl::Loop value)
        {
            EM_ASM({ tlUI.loop($0); }, static_cast<int>(value));
        });
    p.cacheObserver = ftk::Observer<tl::PlayerCacheInfo>::create(
        player->observeCacheInfo(),
        [pp](const tl::PlayerCacheInfo& value)
        {
            // Pairs of seconds, the start and the end of each range.
            std::vector<double> ranges;
            for (const auto& range : value.video)
            {
                ranges.push_back(pp->toSeconds(range.start_time()));
                ranges.push_back(
                    pp->toSeconds(range.end_time_exclusive()));
            }
            EM_ASM(
                {
                    tlUI.cache(Array.from(
                        HEAPF64.subarray($0 >> 3, ($0 >> 3) + $1)));
                },
                ranges.data(),
                static_cast<int>(ranges.size()));
        });

    if (auto context = p.context.lock())
    {
        p.thumbnailTimer = ftk::Timer::create(context);
        p.thumbnailTimer->setRepeating(true);
        p.thumbnailTimer->start(
            std::chrono::milliseconds(50),
            [pp]
            {
                pp->thumbnailsTick();
                pp->waveTick();
            });

        if (player->getIOInfo().audio.isValid() && !p.wave)
        {
            // Opened off the main thread, as the player's is: opening
            // fetches, and the main thread cannot wait for one.
            p.wave = std::make_shared<Private::Wave>();
            auto wave = p.wave;
            tl::Options options = player->getTimeline()->getOptions();
            options.ioOptions.erase("Texture");
            // A reader a file is cheap here, and an edit can have many
            // files of sound.
            options.readCacheMax = 40;
            const ftk::Path path = player->getPath();
            wave->thread = std::thread(
                [wave, context, path, options]
                {
                    try
                    {
                        auto timeline = tl::Timeline::create(
                            context, path, options);
                        std::unique_lock<std::mutex> lock(wave->mutex);
                        wave->timeline = timeline;
                    }
                    catch (const std::exception&)
                    {}
                });
        }

        p.statsTimer = ftk::Timer::create(context);
        p.statsTimer->setRepeating(true);
        p.statsTimer->start(
            std::chrono::milliseconds(500),
            [pp]
            {
                EM_ASM(
                    { tlUI.stats($0, $1, $2, $3); },
                    pp->player->getActualSpeed(),
                    static_cast<double>(pp->player->getDroppedFrames()),
                    static_cast<double>(pp->shownBackwards),
                    static_cast<double>(pp->shownLate));
            });
    }
}

void WebUI::setError(const std::string& value)
{
    EM_ASM({ tlUI.failed(UTF8ToString($0)); }, value.c_str());
}

void WebUI::Private::thumbnailsTick()
{
    auto i = thumbnails.begin();
    while (i != thumbnails.end())
    {
        if (i->second.future.valid() &&
            i->second.future.wait_for(std::chrono::seconds(0)) ==
            std::future_status::ready)
        {
            bool sent = false;
            if (auto image = i->second.future.get())
            {
                const auto pixels = toRGBA(image);
                if (!pixels.empty())
                {
                    sent = true;
                    // Copied out of the wasm memory, which is shared:
                    // a canvas does not take shared pixels.
                    EM_ASM(
                        {
                            tlUI.thumbnail(
                                $0,
                                new Uint8ClampedArray(
                                    HEAPU8.subarray($1, $1 + $2 * $3 * 4)),
                                $2,
                                $3);
                        },
                        i->first,
                        pixels.data(),
                        image->getWidth(),
                        image->getHeight());
                }
            }
            if (!sent)
            {
                // The page is told of a picture that could not be
                // read too: it asks for a few at a time, and counts
                // them back.
                EM_ASM({ tlUI.thumbnail($0, null, 0, 0); }, i->first);
            }
            i = thumbnails.erase(i);
        }
        else
        {
            ++i;
        }
    }
}

namespace
{
    //! How many columns a window of the waveform is told as; the
    //! page's WAVE_SLICES.
    const size_t waveSlices = 4;
}

void WebUI::Private::waveTick()
{
    if (!wave)
    {
        return;
    }
    std::shared_ptr<tl::Timeline> timeline;
    {
        std::unique_lock<std::mutex> lock(wave->mutex);
        timeline = wave->timeline;
    }
    if (!timeline)
    {
        return;
    }

    auto i = waveReads.begin();
    while (i != waveReads.end())
    {
        if (i->request.future.valid() &&
            i->request.future.wait_for(std::chrono::seconds(0)) ==
            std::future_status::ready)
        {
            // The layers summed, as they play, and the loudest sample
            // of each part of the second.
            const tl::AudioFrame frame = i->request.future.get();
            std::vector<float> mix;
            size_t channels = 0;
            size_t rate = 0;
            for (const auto& layer : frame.layers)
            {
                if (!layer.audio ||
                    layer.audio->getType() != tl::AudioType::F32)
                {
                    continue;
                }
                const size_t count =
                    layer.audio->getSampleCount() *
                    layer.audio->getChannelCount();
                if (mix.empty())
                {
                    mix.resize(count, 0.F);
                    channels = layer.audio->getChannelCount();
                    rate = layer.audio->getSampleRate();
                }
                const float* data = reinterpret_cast<const float*>(
                    layer.audio->getData());
                for (size_t j = 0; j < std::min(count, mix.size()); ++j)
                {
                    mix[j] += data[j];
                }
            }
            // The lowest and the highest of each column. A window is a
            // thirtieth of a second read at the start of its part of
            // the second (see the reader), and is told as several
            // columns, a slice of it each: one, drawn as wide as the
            // windows are apart, was too coarse. All of the second is
            // told as the columns asked for.
            const size_t columns = i->windows > 0 ?
                i->windows * waveSlices :
                i->columns;
            std::vector<float> peaks(columns * 2, 0.F);
            if (channels > 0)
            {
                const size_t samples = mix.size() / channels;
                const size_t part = i->windows > 0 ?
                    std::max(samples / i->windows, static_cast<size_t>(1)) :
                    samples;
                const size_t window = std::max(
                    std::min(part, rate / 30), static_cast<size_t>(1));
                for (size_t j = 0; j < samples; ++j)
                {
                    size_t column = 0;
                    if (i->windows > 0)
                    {
                        const size_t w = std::min(
                            j / part, static_cast<size_t>(i->windows - 1));
                        // What a clip that covers part of the second
                        // put elsewhere in it is folded in.
                        column = w * waveSlices +
                            ((j - w * part) * waveSlices / window) %
                                waveSlices;
                    }
                    else
                    {
                        column = std::min(
                            j * columns / samples, columns - 1);
                    }
                    float& low = peaks[column * 2];
                    float& high = peaks[column * 2 + 1];
                    for (size_t c = 0; c < channels; ++c)
                    {
                        const float v = mix[j * channels + c];
                        low = std::min(low, v);
                        high = std::max(high, v);
                    }
                }
            }
            EM_ASM(
                {
                    tlUI.waveform(
                        $0,
                        new Float32Array(
                            HEAPF32.subarray($1 >> 2, ($1 >> 2) + $2)),
                        0 !== $3);
                },
                i->second,
                peaks.data(),
                static_cast<int>(peaks.size()),
                i->windows > 0 ? 0 : 1);
            i = waveReads.erase(i);
        }
        else
        {
            ++i;
        }
    }

    // One at a time while the picture plays, which wants the network
    // for itself.
    const size_t readsMax =
        player->getPlayback() != tl::Playback::Stop ? 1 : 3;
    while (waveReads.size() < readsMax && !waveQueue.empty())
    {
        WaveRead read = std::move(waveQueue.front());
        waveQueue.pop_front();
        tl::IOOptions options;
        if (read.windows > 0)
        {
            options["WebCodecs/AudioWindows"] = std::to_string(read.windows);
        }
        // The timeline's seconds are counted from zero, not from its
        // start, and the page's from its start: the second that holds
        // the start is the page's first, and the page allows for the
        // part of it before the start.
        const double start = std::floor(
            player->getTimeRange().start_time().rescaled_to(1.0).value());
        read.request = timeline->getAudio(start + read.second, options);
        waveReads.push_back(std::move(read));
    }
}

extern "C"
{
    //! Ask for the shape of a second of the timeline's sound: sampled,
    //! at so many short windows along it, or, with no windows, all of
    //! it, as so many columns. It arrives at the page's waveform().
    EMSCRIPTEN_KEEPALIVE void tlWaveform(int second, int windows, int columns)
    {
        auto p = WebUIAccess::get();
        if (p && p->wave && second >= 0 &&
            ((windows >= 1 && windows <= 32) ||
                (0 == windows && columns >= 1 && columns <= 4096)))
        {
            decltype(p->waveQueue)::value_type read;
            read.second = second;
            read.windows = windows;
            read.columns = columns;
            p->waveQueue.push_back(std::move(read));
        }
    }

    //! Forget what was asked for and has not been read yet.
    EMSCRIPTEN_KEEPALIVE void tlWaveformCancel()
    {
        if (auto p = WebUIAccess::get())
        {
            p->waveQueue.clear();
        }
    }

    //! 0 stops, 1 plays, 2 plays in reverse, -1 toggles.
    EMSCRIPTEN_KEEPALIVE void tlPlayback(int value)
    {
        if (auto p = WebUIAccess::get())
        {
            if (value < 0)
            {
                p->player->togglePlayback();
            }
            else if (value < static_cast<int>(tl::Playback::Count))
            {
                p->player->setPlayback(static_cast<tl::Playback>(value));
            }
        }
    }

    EMSCRIPTEN_KEEPALIVE void tlSeek(double seconds)
    {
        if (auto p = WebUIAccess::get())
        {
            p->player->seek(p->toTime(seconds));
        }
    }

    //! Step by frames, which stops playback.
    EMSCRIPTEN_KEEPALIVE void tlStep(int frames)
    {
        if (auto p = WebUIAccess::get())
        {
            for (int i = 0; i < std::abs(frames); ++i)
            {
                if (frames > 0)
                {
                    p->player->frameNext();
                }
                else
                {
                    p->player->framePrev();
                }
            }
        }
    }

    EMSCRIPTEN_KEEPALIVE void tlSetVolume(double value)
    {
        if (auto p = WebUIAccess::get())
        {
            p->player->setVolume(std::clamp(value, 0.0, 1.0));
        }
    }

    EMSCRIPTEN_KEEPALIVE void tlSetMute(int value)
    {
        if (auto p = WebUIAccess::get())
        {
            p->player->setMute(value);
        }
    }

    //! 0 loops, 1 plays once, 2 plays back and forth.
    EMSCRIPTEN_KEEPALIVE void tlSetLoop(int value)
    {
        if (auto p = WebUIAccess::get())
        {
            if (value >= 0 && value < static_cast<int>(tl::Loop::Count))
            {
                p->player->setLoop(static_cast<tl::Loop>(value));
            }
        }
    }

    //! Fit the picture to the view.
    EMSCRIPTEN_KEEPALIVE void tlFrameView()
    {
        if (auto p = WebUIAccess::get())
        {
            p->viewport->setFrameView(true);
        }
    }

    //! Loop a part of the timeline, from a time to another in seconds;
    //! nothing to loop is the whole of it again.
    EMSCRIPTEN_KEEPALIVE void tlSetInOut(double start, double end)
    {
        if (auto p = WebUIAccess::get())
        {
            if (end > start)
            {
                // The last frame that starts before the end.
                const OTIO_NS::RationalTime first = p->toTime(start);
                const OTIO_NS::RationalTime last = p->toTime(
                    end - .5 / p->rate);
                p->player->setInOutRange(
                    OTIO_NS::TimeRange::range_from_start_end_time_inclusive(
                        first, std::max(first, last)));
            }
            else
            {
                p->player->resetInPoint();
                p->player->resetOutPoint();
            }
        }
    }

    //! Ask for the picture at a time, so many pixels high; it arrives
    //! at the page's thumbnail() under the number given here.
    EMSCRIPTEN_KEEPALIVE void tlThumbnail(int id, double seconds, int height)
    {
        auto p = WebUIAccess::get();
        if (p &&
            height > 0 &&
            p->thumbnails.find(id) == p->thumbnails.end())
        {
            p->thumbnails[id] = p->thumbnailSystem->getThumbnail(
                p->player->getPath(),
                height,
                p->toTime(seconds));
        }
    }

    EMSCRIPTEN_KEEPALIVE void tlThumbnailCancel(int id)
    {
        if (auto p = WebUIAccess::get())
        {
            const auto i = p->thumbnails.find(id);
            if (i != p->thumbnails.end())
            {
                p->thumbnailSystem->cancelRequests({ i->second.id });
                p->thumbnails.erase(i);
            }
        }
    }
}
