// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/IO/FFmpegPrivate.h>
#include <tlRender/IO/FFmpegReadPrivate.h>

#include <tlRender/IO/FFmpegCmd.h>

#include <ftk/Core/Assert.h>
#include <ftk/Core/Format.h>
#include <ftk/Core/OS.h>
#include <ftk/Core/LogSystem.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif // __APPLE__

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/channel_layout.h>
#include <libavutil/dict.h>
#include <libavutil/display.h>
#include <libavutil/ffversion.h>
#include <libavutil/hdr_dynamic_metadata.h>
#include <libavutil/imgutils.h>
#include <libavutil/mastering_display_metadata.h>
}

#include <atomic>
#include <cstdlib>
#include <cstring>
#include <optional>

namespace tl
{
    namespace ffmpeg
    {
        std::string getSubfileName(const std::vector<ftk::MemFile>& memory)
        {
            std::string out;
            if (1 == memory.size() && !memory[0].path.empty())
            {
                out = ftk::Format("subfile,,start,{0},end,{1},,:{2}").
                    arg(memory[0].offset).
                    arg(memory[0].offset + memory[0].size).
                    arg(memory[0].path);
            }
            return out;
        }

        bool isWindow(const std::vector<ftk::MemFile>& memory)
        {
            return 1 == memory.size() && !memory[0].p && !memory[0].path.empty();
        }


        bool hasHWDecode()
        {
            const AVCodec* avCodec = nullptr;
            void* avCodecIterate = nullptr;
            while ((avCodec = av_codec_iterate(&avCodecIterate)))
            {
                if (av_codec_is_decoder(avCodec) &&
                    avcodec_get_hw_config(avCodec, 0))
                {
                    return true;
                }
            }
            return false;
        }

        IOOptions getOptions(const Options& value)
        {
            IOOptions out;
            out["FFmpeg/YUVToRGB"] = ftk::Format("{0}").arg(value.yuvToRgb);
            out["FFmpeg/HWAccel"] = ftk::Format("{0}").arg(value.hwAccel);
            out["FFmpeg/ThreadCount"] = ftk::Format("{0}").arg(value.threadCount);
            out["FFmpeg/AudioMerge"] = ftk::Format("{0}").arg(value.audioMerge);
            return out;
        }

        AVRational swap(AVRational value)
        {
            return AVRational({ value.den, value.num });
        }

        void toHDRData(
            AVFrameSideData** sideData,
            int size,
            AVColorTransferCharacteristic trc,
            HDRData& hdr)
        {
            // PQ, HDR10's transfer. HLG has no value of its own in HDR_EOTF
            // and stays SDR.
            if (AVCOL_TRC_SMPTE2084 == trc)
            {
                hdr.eotf = HDR_EOTF::ST2084;
            }
            for (int i = 0; i < size; ++i)
            {
                switch (sideData[i]->type)
                {
                case AV_FRAME_DATA_MASTERING_DISPLAY_METADATA:
                {
                    auto data = reinterpret_cast<AVMasteringDisplayMetadata*>(sideData[i]->data);
                    // Each only where the stream has it: what it does not
                    // have is zero over zero, which as a number is NaN.
                    if (data->has_primaries)
                    {
                        for (int j = 0; j < 3; ++j)
                        {
                            hdr.primaries[j] = ftk::V2F(
                                av_q2d(data->display_primaries[j][0]),
                                av_q2d(data->display_primaries[j][1]));
                        }
                        hdr.primaries[static_cast<size_t>(HDRPrimaries::White)] = ftk::V2F(
                            av_q2d(data->white_point[0]),
                            av_q2d(data->white_point[1]));
                    }
                    if (data->has_luminance)
                    {
                        // As a fraction: the minimum is a fraction of a nit,
                        // which an integer division made zero.
                        hdr.displayMasteringLuminance = ftk::RangeF(
                            av_q2d(data->min_luminance),
                            av_q2d(data->max_luminance));
                    }
                    break;
                }
                case AV_FRAME_DATA_CONTENT_LIGHT_LEVEL:
                {
                    auto data = reinterpret_cast<AVContentLightMetadata*>(sideData[i]->data);
                    hdr.maxCLL = data->MaxCLL;
                    hdr.maxFALL = data->MaxFALL;
                    break;
                }
                case AV_FRAME_DATA_DYNAMIC_HDR_PLUS:
                {
                    break;
                }
                default: break;
                }
            }
        }

        AudioType toAudioType(AVSampleFormat value)
        {
            AudioType out = AudioType::None;
            switch (value)
            {
            case AV_SAMPLE_FMT_S16:  out = AudioType::S16; break;
            case AV_SAMPLE_FMT_S32:  out = AudioType::S32; break;
            case AV_SAMPLE_FMT_FLT:  out = AudioType::F32; break;
            case AV_SAMPLE_FMT_DBL:  out = AudioType::F64; break;
            case AV_SAMPLE_FMT_S16P: out = AudioType::S16; break;
            case AV_SAMPLE_FMT_S32P: out = AudioType::S32; break;
            case AV_SAMPLE_FMT_FLTP: out = AudioType::F32; break;
            case AV_SAMPLE_FMT_DBLP: out = AudioType::F64; break;
            default: break;
            }
            return out;
        }

        AVSampleFormat fromAudioType(AudioType value)
        {
            AVSampleFormat out = AV_SAMPLE_FMT_NONE;
            switch (value)
            {
            case AudioType::S16: out = AV_SAMPLE_FMT_S16; break;
            case AudioType::S32: out = AV_SAMPLE_FMT_S32; break;
            case AudioType::F32: out = AV_SAMPLE_FMT_FLT; break;
            case AudioType::F64: out = AV_SAMPLE_FMT_DBL; break;
            default: break;
            }
            return out;
        }

        namespace
        {
            std::string getBitRateLabel(int64_t value)
            {
                return value >= 1000000 ?
                    std::string(ftk::Format("{0} Mb/s").arg(value / 1000000.0, 1)) :
                    std::string(ftk::Format("{0} kb/s").arg(value / 1000.0, 0));
            }

            std::string getFieldOrderLabel(AVFieldOrder value)
            {
                switch (value)
                {
                case AV_FIELD_PROGRESSIVE: return "Progressive";
                case AV_FIELD_TT: return "Top field first";
                case AV_FIELD_BB: return "Bottom field first";
                case AV_FIELD_TB: return "Top field coded first, bottom shown first";
                case AV_FIELD_BT: return "Bottom field coded first, top shown first";
                default: break;
                }
                return std::string();
            }

            std::string getChromaticityLabel(const AVRational& x, const AVRational& y)
            {
                return ftk::Format("{0} {1}").arg(av_q2d(x), 4).arg(av_q2d(y), 4);
            }
        }

        void getStreamTags(
            AVFormatContext* avFormatContext,
            int stream,
            const std::string& prefix,
            ftk::ImageTags& tags)
        {
            if (stream < 0 || stream >= static_cast<int>(avFormatContext->nb_streams))
                return;
            const AVStream* avStream = avFormatContext->streams[stream];
            const AVCodecParameters* par = avStream->codecpar;

            if (const char* name = avcodec_profile_name(par->codec_id, par->profile))
            {
                tags[prefix + "Profile"] = name;
            }
            if (par->codec_tag != 0)
            {
                char buf[AV_FOURCC_MAX_STRING_SIZE] = {};
                av_fourcc_make_string(buf, par->codec_tag);
                tags[prefix + "Codec Tag"] = buf;
            }
            if (par->bit_rate > 0)
            {
                tags[prefix + "Bit Rate"] = getBitRateLabel(par->bit_rate);
            }
            if (par->bits_per_raw_sample > 0)
            {
                tags[prefix + "Bit Depth"] = ftk::Format("{0}").arg(par->bits_per_raw_sample);
            }

            if (AVMEDIA_TYPE_VIDEO == par->codec_type)
            {
                const std::string fieldOrder = getFieldOrderLabel(par->field_order);
                if (!fieldOrder.empty())
                {
                    tags[prefix + "Field Order"] = fieldOrder;
                }
                if (par->chroma_location != AVCHROMA_LOC_UNSPECIFIED)
                {
                    if (const char* name = av_chroma_location_name(par->chroma_location))
                    {
                        tags[prefix + "Chroma Location"] = name;
                    }
                }
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(60, 29, 100)
                if (const AVPacketSideData* sd = av_packet_side_data_get(
                    par->coded_side_data,
                    par->nb_coded_side_data,
                    AV_PKT_DATA_DISPLAYMATRIX))
                {
                    const double rotation = av_display_rotation_get(
                        reinterpret_cast<const int32_t*>(sd->data));
                    // Counterclockwise, as the display matrix gives it
                    // and ffprobe reports it.
                    if (!std::isnan(rotation) && std::abs(rotation) > .5)
                    {
                        tags[prefix + "Rotation"] = ftk::Format("{0} degrees {1}").
                            arg(std::abs(rotation), 0).
                            arg(rotation > 0.0 ? "counterclockwise" : "clockwise");
                    }
                }
                if (const AVPacketSideData* sd = av_packet_side_data_get(
                    par->coded_side_data,
                    par->nb_coded_side_data,
                    AV_PKT_DATA_MASTERING_DISPLAY_METADATA))
                {
                    const auto* data = reinterpret_cast<const AVMasteringDisplayMetadata*>(sd->data);
                    if (data->has_primaries)
                    {
                        tags[prefix + "Mastering Primaries"] = ftk::Format(
                            "R {0}, G {1}, B {2}, W {3}").
                            arg(getChromaticityLabel(data->display_primaries[0][0], data->display_primaries[0][1])).
                            arg(getChromaticityLabel(data->display_primaries[1][0], data->display_primaries[1][1])).
                            arg(getChromaticityLabel(data->display_primaries[2][0], data->display_primaries[2][1])).
                            arg(getChromaticityLabel(data->white_point[0], data->white_point[1]));
                    }
                    if (data->has_luminance)
                    {
                        tags[prefix + "Mastering Luminance"] = ftk::Format("{0} to {1} nits").
                            arg(av_q2d(data->min_luminance), 4).
                            arg(av_q2d(data->max_luminance), 0);
                    }
                }
                if (const AVPacketSideData* sd = av_packet_side_data_get(
                    par->coded_side_data,
                    par->nb_coded_side_data,
                    AV_PKT_DATA_CONTENT_LIGHT_LEVEL))
                {
                    const auto* data = reinterpret_cast<const AVContentLightMetadata*>(sd->data);
                    tags[prefix + "Max CLL"] = ftk::Format("{0} nits").arg(data->MaxCLL);
                    tags[prefix + "Max FALL"] = ftk::Format("{0} nits").arg(data->MaxFALL);
                }
#endif // LIBAVCODEC_VERSION_INT
            }
            else if (AVMEDIA_TYPE_AUDIO == par->codec_type)
            {
                char buf[256] = {};
                if (av_channel_layout_describe(&par->ch_layout, buf, sizeof(buf)) > 0)
                {
                    tags[prefix + "Channel Layout"] = buf;
                }
                if (0 == par->bits_per_raw_sample && par->bits_per_coded_sample > 0)
                {
                    tags[prefix + "Bit Depth"] = ftk::Format("{0}").arg(par->bits_per_coded_sample);
                }
            }

            // The stream's own metadata: the handler, the vendor, the
            // encoder, the language.
            AVDictionaryEntry* tag = nullptr;
            while ((tag = av_dict_get(avStream->metadata, "", tag, AV_DICT_IGNORE_SUFFIX)))
            {
                // A vendor of four zero bytes is none.
                if (0 == strcmp(tag->key, "vendor_id") &&
                    0 == strcmp(tag->value, "[0][0][0][0]"))
                    continue;
                tags[prefix + tag->key] = tag->value;
            }
        }

        void getFileTags(AVFormatContext* avFormatContext, ftk::ImageTags& tags)
        {
            if (avFormatContext->iformat && avFormatContext->iformat->long_name)
            {
                tags["File/Format"] = avFormatContext->iformat->long_name;
            }
            if (avFormatContext->bit_rate > 0)
            {
                tags["File/Bit Rate"] = getBitRateLabel(avFormatContext->bit_rate);
            }
            if (avFormatContext->pb)
            {
                const int64_t size = avio_size(avFormatContext->pb);
                if (size > 0)
                {
                    tags["File/Size"] = getByteSizeLabel(size);
                }
            }
            std::vector<std::string> streams;
            for (unsigned int i = 0; i < avFormatContext->nb_streams; ++i)
            {
                const AVCodecParameters* par = avFormatContext->streams[i]->codecpar;
                std::string s;
                if (const char* type = av_get_media_type_string(par->codec_type))
                {
                    s = type;
                }
                const char* codec = avcodec_get_name(par->codec_id);
                if (codec && AV_CODEC_ID_NONE != par->codec_id)
                {
                    s += std::string(s.empty() ? "" : " ") + "(" + codec + ")";
                }
                else if (par->codec_tag != 0)
                {
                    char buf[AV_FOURCC_MAX_STRING_SIZE] = {};
                    av_fourcc_make_string(buf, par->codec_tag);
                    s += std::string(s.empty() ? "" : " ") + "(" + buf + ")";
                }
                streams.push_back(s);
            }
            if (!streams.empty())
            {
                tags["File/Streams"] = ftk::join(streams, ", ");
            }
        }

        std::string getTimecode(AVFormatContext* avFormatContext)
        {
            // Where a movie keeps its start timecode depends on what wrote
            // it: on the video stream, on a timecode track (a data stream,
            // QuickTime's "tmcd"), or on the container. Every data stream is
            // looked at rather than only the first: a subtitle or chapter
            // track can come before the timecode track, and reading only
            // that one found nothing and started the movie at zero (DJV
            // #856).
            const auto find = [](AVDictionary* metadata)
            {
                std::string out;
                AVDictionaryEntry* tag = nullptr;
                while ((tag = av_dict_get(metadata, "", tag, AV_DICT_IGNORE_SUFFIX)))
                {
                    if (ftk::compare(
                        tag->key,
                        "timecode",
                        ftk::CaseCompare::Insensitive))
                    {
                        out = tag->value;
                        break;
                    }
                }
                return out;
            };
            std::string out;
            for (unsigned int i = 0; out.empty() && i < avFormatContext->nb_streams; ++i)
            {
                if (AVMEDIA_TYPE_VIDEO == avFormatContext->streams[i]->codecpar->codec_type)
                {
                    out = find(avFormatContext->streams[i]->metadata);
                }
            }
            for (unsigned int i = 0; out.empty() && i < avFormatContext->nb_streams; ++i)
            {
                if (AVMEDIA_TYPE_DATA == avFormatContext->streams[i]->codecpar->codec_type)
                {
                    out = find(avFormatContext->streams[i]->metadata);
                }
            }
            if (out.empty())
            {
                out = find(avFormatContext->metadata);
            }
            return out;
        }

        Packet::Packet()
        {
            p = av_packet_alloc();
        }

        Packet::~Packet()
        {
            av_packet_free(&p);
        }

        bool isFullRange(AVColorRange range, AVPixelFormat format)
        {
            switch (format)
            {
            case AV_PIX_FMT_YUVJ411P:
            case AV_PIX_FMT_YUVJ420P:
            case AV_PIX_FMT_YUVJ422P:
            case AV_PIX_FMT_YUVJ440P:
            case AV_PIX_FMT_YUVJ444P:
                return true;
            default: break;
            }
            return AVCOL_RANGE_JPEG == range;
        }

        ftk::YUVCoefficients toYUVCoefficients(
            AVColorSpace value,
            AVPixelFormat format,
            const ftk::Size2I& size)
        {
            switch (value)
            {
            case AVCOL_SPC_BT709:
                return ftk::YUVCoefficients::REC709;
            case AVCOL_SPC_BT470BG:
            case AVCOL_SPC_SMPTE170M:
                return ftk::YUVCoefficients::BT601;
            case AVCOL_SPC_BT2020_NCL:
            case AVCOL_SPC_BT2020_CL:
                return ftk::YUVCoefficients::BT2020;
            default: break;
            }
            if (isFullRange(AVCOL_RANGE_UNSPECIFIED, format))
            {
                return ftk::YUVCoefficients::BT601;
            }
            return size.w >= 1280 || size.h > 576 ?
                ftk::YUVCoefficients::REC709 :
                ftk::YUVCoefficients::BT601;
        }

        AVColorSpace fromYUVCoefficients(ftk::YUVCoefficients value)
        {
            AVColorSpace out = AVCOL_SPC_BT709;
            switch (value)
            {
            case ftk::YUVCoefficients::BT601: out = AVCOL_SPC_SMPTE170M; break;
            case ftk::YUVCoefficients::BT2020: out = AVCOL_SPC_BT2020_NCL; break;
            default: break;
            }
            return out;
        }

        ftk::ChromaLocation toChromaLocation(AVChromaLocation value, AVPixelFormat format)
        {
            switch (value)
            {
            case AVCHROMA_LOC_LEFT:
            case AVCHROMA_LOC_BOTTOMLEFT:
                return ftk::ChromaLocation::Left;
            case AVCHROMA_LOC_CENTER:
            case AVCHROMA_LOC_TOP:
            case AVCHROMA_LOC_BOTTOM:
                return ftk::ChromaLocation::Center;
            case AVCHROMA_LOC_TOPLEFT:
                return ftk::ChromaLocation::TopLeft;
            default: break;
            }
            return isFullRange(AVCOL_RANGE_UNSPECIFIED, format) ?
                ftk::ChromaLocation::Center :
                ftk::ChromaLocation::Left;
        }

        AVChromaLocation fromChromaLocation(ftk::ChromaLocation value)
        {
            AVChromaLocation out = AVCHROMA_LOC_LEFT;
            switch (value)
            {
            case ftk::ChromaLocation::Center: out = AVCHROMA_LOC_CENTER; break;
            case ftk::ChromaLocation::TopLeft: out = AVCHROMA_LOC_TOPLEFT; break;
            default: break;
            }
            return out;
        }

        void getSwsChromaPos(ftk::ChromaLocation value, int& h, int& v)
        {
            h = 0;
            v = 128;
            switch (value)
            {
            case ftk::ChromaLocation::Center: h = 128; break;
            case ftk::ChromaLocation::TopLeft: v = 0; break;
            default: break;
            }
        }

        int toSwsColorspace(ftk::YUVCoefficients value)
        {
            int out = SWS_CS_ITU709;
            switch (value)
            {
            case ftk::YUVCoefficients::BT601: out = SWS_CS_ITU601; break;
            case ftk::YUVCoefficients::BT2020: out = SWS_CS_BT2020; break;
            default: break;
            }
            return out;
        }

        std::string getErrorLabel(int r)
        {
            char buf[ftk::cStringSize];
            av_strerror(r, buf, ftk::cStringSize);
            return std::string(buf);
        }

        namespace
        {
            thread_local ErrorCapture* errorCapture = nullptr;
        }

        ErrorCapture::ErrorCapture() :
            _prev(errorCapture)
        {
            errorCapture = this;
        }

        ErrorCapture::~ErrorCapture()
        {
            errorCapture = _prev;
        }

        const std::string& ErrorCapture::getText() const
        {
            return _text;
        }

        void ErrorCapture::add(const std::string& value)
        {
            if (value.empty())
            {
                return;
            }
            if (!_text.empty())
            {
                _text += "; ";
            }
            _text += value;
        }

        ErrorCapture* getErrorCapture()
        {
            return errorCapture;
        }

        std::weak_ptr<ftk::LogSystem> ReadPlugin::_logSystemWeak;
        bool ReadPlugin::_logEnabled = false;
        std::atomic<size_t> ReadPlugin::_logCount(0);

        struct ReadPlugin::Private
        {
            std::vector<AVCodecID> codecIds;
            std::vector<std::string> codecNames;
        };

        void ReadPlugin::_init(const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            FTK_P();

            // Get codecs.
            const AVCodec* avCodec = nullptr;
            void* avCodecIterate = nullptr;
            while ((avCodec = av_codec_iterate(&avCodecIterate)))
            {
                if ((AVMEDIA_TYPE_VIDEO == avCodec->type || AVMEDIA_TYPE_AUDIO == avCodec->type) &&
                    av_codec_is_decoder(avCodec))
                {
                    p.codecIds.push_back(avCodec->id);
                    p.codecNames.push_back(avCodec->name);
                }
            }

            // Get formats.
            std::map<std::string, FileType> extensions;
            const AVInputFormat* avInputFormat = nullptr;
            void* avInputFormatIterate = nullptr;
            std::vector<std::string> formatLog;
            while ((avInputFormat = av_demuxer_iterate(&avInputFormatIterate)))
            {
                if (avInputFormat->extensions)
                {
                    for (auto extension : ftk::split(avInputFormat->extensions, ','))
                    {
                        if (!extension.empty() && extension[0] != '.')
                        {
                            extension.insert(0, ".");
                        }
                        extensions[extension] = FileType::Media;
                    }
                    formatLog.push_back(ftk::Format("{0} ({1})").arg(avInputFormat->name).arg(avInputFormat->extensions));
                }
            }
            // These extensions need to be added manually:
            extensions[".m4v"] = FileType::Media;
            extensions[".mxf"] = FileType::Media;
            extensions[".wav"] = FileType::Audio;
            // WebP's demuxers know it by its contents and name no extension.
            if (av_find_input_format("webp_anim") || av_find_input_format("webp_pipe"))
            {
                extensions[".webp"] = FileType::Media;
            }

            // The demuxers do not say what they carry, so the audio
            // extensions are named; the same list as the command line
            // plugin. Only what a demuxer claimed is reclassified, so the
            // extensions stay those of the FFmpeg that was built.
            for (const auto& audioExt :
                { ".aac", ".aiff", ".flac", ".mp3", ".m4a", ".ogg" })
            {
                const auto i = extensions.find(audioExt);
                if (i != extensions.end())
                {
                    i->second = FileType::Audio;
                }
            }

            // What the command line can open as well. The library's list is
            // whatever demuxers this build has, and a minimal build has
            // fewer of them, so claiming only those would stop offering
            // files the user's own ffmpeg could read -- which is what the
            // command line path is for.
            for (const auto& ext : {
                ".avi", ".avif", ".gif", ".mkv", ".mov", ".mp4", ".mxf",
                ".m4v", ".webm", ".y4m" })
            {
                if (extensions.find(ext) == extensions.end())
                {
                    extensions[ext] = FileType::Media;
                }
            }
            for (const auto& ext : {
                ".aac", ".aiff", ".flac", ".mp3", ".m4a", ".ogg", ".wav" })
            {
                if (extensions.find(ext) == extensions.end())
                {
                    extensions[ext] = FileType::Audio;
                }
            }

            IReadPlugin::_init("FFmpeg", extensions, logSystem);

            _logSystemWeak = logSystem;
            // FFmpeg's own commentary is off. What it says is written per
            // frame and per macroblock -- a damaged movie produced two
            // thousand lines in one second, and around ninety a second for
            // as long as it kept decoding -- and none of it is anything a
            // reader of the log can act on. The failures that matter are
            // the ones this plugin checks for itself, from the return of
            // every call it makes, and those are reported with a file name
            // and a reason.
            //
            // The callback stays installed rather than being left unset,
            // which would send all of it to the console instead: av_vlog()
            // hands every message to the callback whatever the level, and
            // it is av_log_default_callback() that writes to stderr and
            // that honors the level below.
            //
            // TLRENDER_FFMPEG_LOG in the environment puts it back, for
            // looking into a decode that is going wrong.
            _logEnabled = nullptr != std::getenv("TLRENDER_FFMPEG_LOG");
            av_log_set_level(_logEnabled ? AV_LOG_VERBOSE : AV_LOG_QUIET);
            av_log_set_callback(_logCallback);

            logSystem->print(
                "tl::ffmpeg::ReadPlugin",
                ftk::Format(
                    "\n"
                    "    * Codecs: {0}\n"
                    "    * Formats: {1}").
                arg(ftk::join(p.codecNames, ", ")).
                arg(ftk::join(formatLog, ", ")));
        }

        ReadPlugin::ReadPlugin() :
            _p(new Private)
        {}

        std::shared_ptr<ReadPlugin> ReadPlugin::create(
            const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            auto out = std::shared_ptr<ReadPlugin>(new ReadPlugin);
            out->_init(logSystem);
            return out;
        }

        namespace
        {
            //! Whether the command line reads this file rather than the
            //! library.
            //!
            //! What decides is whether this build has a decoder for the
            //! stream, not what the user prefers: the bundled FFmpeg is built
            //! small on purpose, and the command line is there for what it
            //! cannot decode. Asking the file means nobody has to know which
            //! of their files need which.
            bool useCommandLine(
                const ftk::Path& path,
                const std::vector<ftk::MemFile>& memory,
                const IOOptions& options,
                AVMediaType type)
            {
                if (auto i = options.find("FFmpeg/CommandLine");
                    i != options.end())
                {
                    if ("Always" == i->second)
                        return true;
                    if ("Never" == i->second)
                        return false;
                }

                bool out = false;
                // A window on a bundle is probed through the file, as the
                // library reads it.
                const bool window = isWindow(memory);
                const std::string fileName = window ?
                    getSubfileName(memory) :
                    (path.hasProtocol() ? path.get() : path.getFileName(true));
                AVFormatContext* avFormatContext = nullptr;
                AVIOBufferData avIOBufferData;
                AVIOContext* avIOContext = nullptr;
                if (!memory.empty() && !window)
                {
                    // Bundled media is probed from memory, the way the
                    // library reads it, not through the subfile URL the
                    // command line gets. FFmpeg's subfile protocol clips a
                    // seek to thirty-two bits (subfile_seek uses av_clip, in
                    // 8.1 and 9.0 alike), so a bundled movie whose moov atom
                    // sits past 2 GB does not open through it -- and probed
                    // that way, a file the library reads fine was handed to
                    // the command line, which cannot read it either.
                    avFormatContext = avformat_alloc_context();
                    if (!avFormatContext)
                    {
                        return false;
                    }
                    avIOBufferData = AVIOBufferData(memory[0].p, memory[0].size);
                    avIOContext = avio_alloc_context(
                        static_cast<uint8_t*>(av_malloc(avIOContextBufferSize)),
                        avIOContextBufferSize,
                        0,
                        &avIOBufferData,
                        &avIOBufferRead,
                        nullptr,
                        &avIOBufferSeek);
                    if (!avIOContext)
                    {
                        avformat_free_context(avFormatContext);
                        return false;
                    }
                    avFormatContext->pb = avIOContext;
                }
                if (avformat_open_input(
                    &avFormatContext,
                    (memory.empty() || window) ? fileName.c_str() : nullptr,
                    nullptr,
                    nullptr) == 0)
                {
                    if (avformat_find_stream_info(avFormatContext, nullptr) >= 0)
                    {
                        const int stream = av_find_best_stream(
                            avFormatContext, type, -1, -1, nullptr, 0);
                        if (stream >= 0)
                        {
                            // No decoder for what the file holds: this build
                            // can see the stream and cannot read it.
                            out = !avcodec_find_decoder(
                                avFormatContext->streams[stream]->codecpar->codec_id);
                        }
                    }
                    avformat_close_input(&avFormatContext);
                }
                else
                {
                    // Not something the library can even open, so the command
                    // line is the only one left to try.
                    out = true;
                }
                if (avIOContext)
                {
                    av_freep(&avIOContext->buffer);
                    avio_context_free(&avIOContext);
                }
                return out;
            }
        }

        std::shared_ptr<IVideoRead> ReadPlugin::videoRead(
            const ftk::Path& path,
            const IOOptions& options)
        {
            auto logSystem = _logSystem.lock();
            if (useCommandLine(path, {}, options, AVMEDIA_TYPE_VIDEO))
            {
                // Said out loud: which of the two read a file is the first
                // thing wanted when it is read wrongly, and it is otherwise
                // not visible from the outside.
                if (logSystem)
                {
                    logSystem->print(
                        "tl::ffmpeg::ReadPlugin",
                        ftk::Format("Reading video with the command line: \"{0}\"").
                        arg(path.get()));
                }
                return ffmpeg_cmd::VideoRead::create(path, options, logSystem);
            }
            return VideoRead::create(path, options, logSystem);
        }

        namespace
        {
        }

        std::shared_ptr<IVideoRead> ReadPlugin::videoRead(
            const ftk::Path& path,
            const std::vector<ftk::MemFile>& memory,
            const IOOptions& options)
        {
            if (memory.empty())
            {
                return videoRead(path, options);
            }
            auto logSystem = _logSystem.lock();
            const std::string subfile = getSubfileName(memory);
            if (!subfile.empty() &&
                useCommandLine(path, memory, options, AVMEDIA_TYPE_VIDEO))
            {
                if (logSystem)
                {
                    logSystem->print(
                        "tl::ffmpeg::ReadPlugin",
                        ftk::Format("Reading video with the command line: \"{0}\"").
                        arg(subfile));
                }
                return ffmpeg_cmd::VideoRead::create(
                    ftk::Path(subfile), options, logSystem);
            }
            return VideoRead::create(path, memory, options, logSystem);
        }

        std::shared_ptr<IAudioRead> ReadPlugin::audioRead(
            const ftk::Path& path,
            const IOOptions& options)
        {
            auto logSystem = _logSystem.lock();
            if (useCommandLine(path, {}, options, AVMEDIA_TYPE_AUDIO))
            {
                if (logSystem)
                {
                    logSystem->print(
                        "tl::ffmpeg::ReadPlugin",
                        ftk::Format("Reading audio with the command line: \"{0}\"").
                        arg(path.get()));
                }
                return ffmpeg_cmd::AudioRead::create(path, options, logSystem);
            }
            return AudioRead::create(path, options, logSystem);
        }

        std::shared_ptr<IAudioRead> ReadPlugin::audioRead(
            const ftk::Path& path,
            const std::vector<ftk::MemFile>& memory,
            const IOOptions& options)
        {
            if (memory.empty())
            {
                return audioRead(path, options);
            }
            auto logSystem = _logSystem.lock();
            const std::string subfile = getSubfileName(memory);
            if (!subfile.empty() &&
                useCommandLine(path, memory, options, AVMEDIA_TYPE_AUDIO))
            {
                if (logSystem)
                {
                    logSystem->print(
                        "tl::ffmpeg::ReadPlugin",
                        ftk::Format("Reading audio with the command line: \"{0}\"").
                        arg(subfile));
                }
                return ffmpeg_cmd::AudioRead::create(
                    ftk::Path(subfile), options, logSystem);
            }
            return AudioRead::create(path, memory, options, logSystem);
        }

        std::string ReadPlugin::getPluginInfo(const IOOptions& ioOptions) const
        {
            // Both, when there is a command line to ask: the two read
            // different files and it is worth seeing which versions are in
            // play.
            std::string out = FFMPEG_VERSION;
            const std::string cmd =
                ffmpeg_cmd::getVersion(ioOptions, _logSystem.lock());
            if (!cmd.empty())
            {
                out = ftk::Format("{0} (command line {1})").arg(out).arg(cmd);
            }
            return out;
        }

        void ReadPlugin::_logCallback(void*, int level, const char* fmt, va_list vl)
        {
            // Errors go to a capture on this thread whether or not the
            // log is enabled: that is how a failure FFmpeg only explains
            // in its log reaches a warning.
            if (level <= AV_LOG_ERROR)
            {
                if (auto capture = getErrorCapture())
                {
                    va_list copy;
                    va_copy(copy, vl);
                    char buf[ftk::cStringSize];
                    vsnprintf(buf, ftk::cStringSize, fmt, copy);
                    va_end(copy);
                    std::string s(buf);
                    ftk::removeTrailingNewlines(s);
                    capture->add(s);
                }
            }
            if (!_logEnabled)
            {
                return;
            }
            switch (level)
            {
            case AV_LOG_PANIC:
            case AV_LOG_FATAL:
            case AV_LOG_ERROR:
            case AV_LOG_WARNING:
            case AV_LOG_INFO:
                break;
            default:
                return;
            }
            // Bounded even when it is asked for. The rate is set by the
            // damage in the media rather than by anything this application
            // does -- a corrupt movie wrote around ninety messages a second
            // for as long as it kept decoding -- and a session left running
            // against one would otherwise write until the disk filled.
            // Counted after the level, so the budget is spent on messages
            // that are logged rather than on ones FFmpeg merely offered.
            const size_t max = 1000;
            const size_t count = ++_logCount;
            if (count > max)
            {
                if (max + 1 == count)
                {
                    if (auto logSystem = _logSystemWeak.lock())
                    {
                        logSystem->print(
                            "tl::ffmpeg::ReadPlugin",
                            ftk::Format(
                                "{0} messages from FFmpeg; no more are logged "
                                "for the rest of this session").arg(max));
                    }
                }
                return;
            }
            if (auto logSystem = _logSystemWeak.lock())
            {
                char buf[ftk::cStringSize];
                vsnprintf(buf, ftk::cStringSize, fmt, vl);
                std::string s(buf);
                ftk::removeTrailingNewlines(s);
                logSystem->print("tl::ffmpeg::ReadPlugin", s);
            }
        }

        struct WritePlugin::Private
        {
            std::vector<AVCodecID> codecIds;
            std::vector<std::string> codecNames;
            std::vector<AVCodecID> audioCodecIds;
            std::vector<std::string> audioCodecNames;
        };

        void WritePlugin::_init(
            const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            FTK_P();

            // SVT-AV1 writes twenty lines about itself to stderr for each
            // encoder opened, where nothing else here writes and where a
            // person running the application never looks. Asked for
            // warnings and errors instead, before any encoder exists: the
            // library reads this once, when it first logs. A setting of
            // the user's own is left as it is.
            std::string svtLog;
            if (!ftk::getEnv("SVT_LOG", svtLog))
            {
                ftk::setEnv("SVT_LOG", "2");
            }

            // Get codecs.
            const AVCodec* avCodec = nullptr;
            void* avCodecIterate = nullptr;
            while ((avCodec = av_codec_iterate(&avCodecIterate)))
            {
                if (AVMEDIA_TYPE_VIDEO == avCodec->type && av_codec_is_encoder(avCodec))
                {
                    // The system's hardware encoders are built in whatever
                    // the hardware: a chip with no ProRes engine has the
                    // ProRes one, which fails with "Generic error in an
                    // external library" when it is opened. Opened once
                    // here instead, on a small picture, which is when the
                    // system makes its session; one that cannot is left
                    // out, and its presets with it.
                    if (avCodec->name && std::strstr(avCodec->name, "_videotoolbox"))
                    {
                        bool works = false;
                        if (AVCodecContext* avContext = avcodec_alloc_context3(avCodec))
                        {
                            avContext->width = 64;
                            avContext->height = 64;
                            avContext->time_base = { 1, 24 };
                            avContext->framerate = { 24, 1 };
                            avContext->pix_fmt = AV_PIX_FMT_YUV420P;
                            avContext->bit_rate = 1000000;
                            works = avcodec_open2(avContext, avCodec, nullptr) >= 0;
                            avcodec_free_context(&avContext);
                        }
                        if (!works)
                        {
                            continue;
                        }
                    }
                    p.codecIds.push_back(avCodec->id);
                    p.codecNames.push_back(avCodec->name);
                }
                else if (AVMEDIA_TYPE_AUDIO == avCodec->type && av_codec_is_encoder(avCodec))
                {
                    p.audioCodecIds.push_back(avCodec->id);
                    p.audioCodecNames.push_back(avCodec->name);
                }
            }

            // Get formats.
            std::map<std::string, FileType> extensions;
            const AVOutputFormat* avOutputFormat = nullptr;
            void* avOutputFormatIterate = nullptr;
            std::vector<std::string> formatLog;
            while ((avOutputFormat = av_muxer_iterate(&avOutputFormatIterate)))
            {
                if (avOutputFormat->extensions)
                {
                    for (auto extension : ftk::split(avOutputFormat->extensions, ','))
                    {
                        if (!extension.empty() && extension[0] != '.')
                        {
                            extension.insert(0, ".");
                        }                            
                        extensions[extension] = FileType::Media;
                    }
                    formatLog.push_back(ftk::Format("{0} ({1})").arg(avOutputFormat->name).arg(avOutputFormat->extensions));
                }
            }

            IWritePlugin::_init("FFmpeg", extensions, logSystem);

            logSystem->print(
                "tl::ffmpeg::WritePlugin",
                ftk::Format(
                    "\n"
                    "    * Codecs: {0}\n"
                    "    * Audio codecs: {1}\n"
                    "    * Formats: {2}").
                arg(ftk::join(p.codecNames, ", ")).
                arg(ftk::join(p.audioCodecNames, ", ")).
                arg(ftk::join(formatLog, ", ")));
        }

        WritePlugin::WritePlugin() :
            _p(new Private)
        {}

        std::shared_ptr<WritePlugin> WritePlugin::create(
            const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            auto out = std::shared_ptr<WritePlugin>(new WritePlugin);
            out->_init(logSystem);
            return out;
        }

        const std::vector<std::string>& WritePlugin::getCodecs() const
        {
            return _p->codecNames;
        }

        const std::vector<std::string>& WritePlugin::getAudioCodecs() const
        {
            return _p->audioCodecNames;
        }

        namespace
        {
            // The encoder a command line preset hands the ffmpeg
            // application.
            std::string getCommandEncoder(const WritePreset& preset)
            {
                std::string out;
                const auto i = preset.options.find("FFmpeg/WritePreset");
                if (i != preset.options.end())
                {
                    for (const auto& cmdPreset : ffmpeg_cmd::getWritePresets())
                    {
                        if (cmdPreset.name == i->second)
                        {
                            const auto& args = cmdPreset.args;
                            const auto j = std::find(args.begin(), args.end(), "-codec:v");
                            if (j != args.end() && j + 1 != args.end())
                            {
                                out = *(j + 1);
                            }
                            break;
                        }
                    }
                }
                return out;
            }
        }

        std::vector<WritePreset> WritePlugin::getWritePresets(const IOOptions& ioOptions) const
        {
            FTK_P();
            std::vector<WritePreset> out;
            // Asked for only when there is a command line preset to offer.
            std::optional<std::vector<std::string> > cmdEncoders;
            for (const auto& preset : ffmpeg::getWritePresets())
            {
#if defined(__APPLE__) && TARGET_OS_IPHONE
                // The command line presets run an ffmpeg program, and iOS
                // has none to run, nor lets an application start one.
                if (preset.command)
                {
                    continue;
                }
#endif // TARGET_OS_IPHONE
                bool available = false;
                if (preset.command)
                {
                    // The application's encoders rather than this build's,
                    // which do not include these: offering one the
                    // application has not got only fails once the export
                    // starts.
                    if (!cmdEncoders)
                    {
                        cmdEncoders = ffmpeg_cmd::getEncoders(ioOptions, _logSystem.lock());
                    }
                    const std::string encoder = getCommandEncoder(preset);
                    available =
                        !encoder.empty() &&
                        std::find(cmdEncoders->begin(), cmdEncoders->end(), encoder) !=
                            cmdEncoders->end();
                }
                else
                {
                    const auto i = preset.options.find("FFmpeg/Codec");
                    available =
                        i != preset.options.end() &&
                        std::find(p.codecNames.begin(), p.codecNames.end(), i->second) !=
                            p.codecNames.end();
                }
                if (available)
                {
                    out.push_back(preset);
                }
            }
            return out;
        }

        ftk::ImageInfo WritePlugin::getInfo(
            const ftk::ImageInfo& info,
            const IOOptions& options) const
        {
            ftk::ImageInfo out;
            out.size = info.size;
            switch (info.type)
            {
            case ftk::ImageType::L_U8:
            case ftk::ImageType::L_U16:
            case ftk::ImageType::RGB_U8:
            case ftk::ImageType::RGB_U16:
            case ftk::ImageType::RGBA_U8:
            case ftk::ImageType::RGBA_U16:
                out.type = info.type;
                break;
            default:
                // A picture that is not written as it is, which is any YUV,
                // ten bit, or floating point one.
                out.type = getWriteType(info.type);
                break;
            }
            return out;
        }

        std::shared_ptr<IWrite> WritePlugin::write(
            const ftk::Path& path,
            const IOInfo& info,
            const IOOptions& options)
        {
            // Writing with the command line is an explicit choice, unlike
            // reading, which asks the file: the caller says which encoder
            // family does the work.
            if (auto i = options.find("FFmpeg/WriteCommandLine");
                i != options.end() && "1" == i->second)
            {
                auto logSystem = _logSystem.lock();
                if (logSystem)
                {
                    logSystem->print(
                        "tl::ffmpeg::WritePlugin",
                        ftk::Format("Writing video with the command line: \"{0}\"").
                        arg(path.get()));
                }
                return ffmpeg_cmd::Write::create(path, info, options, logSystem);
            }
            if (info.video.empty() || (!info.video.empty() && !_isCompatible(info.video[0], options)))
                throw std::runtime_error(ftk::Format("Unsupported video: \"{0}\"").
                    arg(path.get()));
            return Write::create(path, info, options, _logSystem.lock());
        }

        std::string WritePlugin::getPluginInfo(const IOOptions& ioOptions) const
        {
            // Both, as for reading: the command line presets write with the
            // ffmpeg application, the codecs this build has not got.
            std::string out = FFMPEG_VERSION;
            const std::string cmd =
                ffmpeg_cmd::getVersion(ioOptions, _logSystem.lock());
            if (!cmd.empty())
            {
                out = ftk::Format("{0} (command line {1})").arg(out).arg(cmd);
            }
            return out;
        }

        void to_json(nlohmann::json& json, const Options& value)
        {
            json["YUVToRGB"] = value.yuvToRgb;
            json["HWAccel"] = value.hwAccel;
            json["ThreadCount"] = value.threadCount;
            json["AudioMerge"] = value.audioMerge;
        }

        void from_json(const nlohmann::json& json, Options& value)
        {
            json.at("YUVToRGB").get_to(value.yuvToRgb);
            if (json.contains("HWAccel"))
            {
                json.at("HWAccel").get_to(value.hwAccel);
            }
            json.at("ThreadCount").get_to(value.threadCount);
            if (json.contains("AudioMerge"))
            {
                json.at("AudioMerge").get_to(value.audioMerge);
            }
        }
    }
}
