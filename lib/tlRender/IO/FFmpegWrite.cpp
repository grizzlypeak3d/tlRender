// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/IO/FFmpegPrivate.h>

#include <tlRender/Core/Quantize.h>

#include <ftk/Core/Format.h>
#include <ftk/Core/Path.h>
#include <ftk/Core/String.h>
#include <ftk/Core/LogSystem.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>

extern "C"
{
#include <libavcodec/avcodec.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/channel_layout.h>
#include <libavutil/imgutils.h>
#include <libavutil/macros.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswresample/swresample.h>
}

namespace tl
{
    namespace ffmpeg
    {
        struct Write::Private
        {
            std::string fileName;
            AVFormatContext* avFormatContext = nullptr;
            AVCodecContext* avCodecContext = nullptr;
            AVStream* avVideoStream = nullptr;
            AVPacket* avPacket = nullptr;
            AVFrame* avFrame = nullptr;
            AVPixelFormat avPixelFormatIn = AV_PIX_FMT_NONE;
            AVFrame* avFrame2 = nullptr;
            SwsContext* swsContext = nullptr;
            //! Whether the frames are reduced to a palette here: for an
            //! encoder that takes paletted frames, which is GIF. The scaler
            //! would do it with one fixed palette for every picture; this
            //! chooses the palette from what is in the picture, and keeps it
            //! from frame to frame while it fits.
            bool quantize = false;
            std::vector<uint8_t> quantizeRGB;
            //! Where the chroma of a 4:2:2 or 4:2:0 file is put.
            bool chromaSubsampled = false;
            ftk::ChromaLocation chromaLocation = ftk::ChromaLocation::Left;
            //! Sixteen bit RGB on its way to YUV; see writeVideo().
            bool rescale16 = false;
            std::vector<uint16_t> rescale16Data;
            Quantizer quantizer;
            //! The first frame's palette and the last frame's; see
            //! writeVideo().
            QuantizePalette quantizeFirst;
            QuantizePalette quantizeLast;
            bool quantizeStarted = false;

            AVCodecContext* avAudioCodecContext = nullptr;
            AVStream* avAudioStream = nullptr;
            AVPacket* avAudioPacket = nullptr;
            AVFrame* avAudioFrame = nullptr;
            AVSampleFormat avSampleFormatIn = AV_SAMPLE_FMT_NONE;
            SwrContext* swrContext = nullptr;
            AVAudioFifo* avAudioFifo = nullptr;
            int64_t audioSampleCount = 0;

            bool opened = false;
            //! Whether the file has been created, and so has to be removed
            //! if it is never written.
            bool created = false;
            bool finished = false;
        };

        namespace
        {
            //! The FFmpeg pixel format of the images the plugin accepts.
            AVPixelFormat toAVPixelFormat(ftk::ImageType value)
            {
                AVPixelFormat out = AV_PIX_FMT_NONE;
                switch (value)
                {
                case ftk::ImageType::L_U8:     out = AV_PIX_FMT_GRAY8;  break;
                case ftk::ImageType::RGB_U8:   out = AV_PIX_FMT_RGB24;  break;
                case ftk::ImageType::RGBA_U8:  out = AV_PIX_FMT_RGBA;   break;
                case ftk::ImageType::L_U16:    out = AV_PIX_FMT_GRAY16; break;
                case ftk::ImageType::RGB_U16:  out = AV_PIX_FMT_RGB48;  break;
                case ftk::ImageType::RGBA_U16: out = AV_PIX_FMT_RGBA64; break;
                default: break;
                }
                return out;
            }

            // What an encoder supports moved from the AVCodec fields to
            // avcodec_get_supported_config() in FFmpeg 7.1, and the fields
            // are deprecated from then on. Each list ends with its sentinel,
            // and a null list means the encoder does not say.
#if LIBAVCODEC_VERSION_INT >= AV_VERSION_INT(61, 13, 100)
            const void* getCodecConfig(const AVCodec* codec, AVCodecConfig config)
            {
                const void* out = nullptr;
                if (avcodec_get_supported_config(
                    nullptr,
                    codec,
                    config,
                    0,
                    &out,
                    nullptr) < 0)
                {
                    out = nullptr;
                }
                return out;
            }

            const AVPixelFormat* getCodecPixelFormats(const AVCodec* codec)
            {
                return static_cast<const AVPixelFormat*>(
                    getCodecConfig(codec, AV_CODEC_CONFIG_PIX_FORMAT));
            }

            const AVSampleFormat* getCodecSampleFormats(const AVCodec* codec)
            {
                return static_cast<const AVSampleFormat*>(
                    getCodecConfig(codec, AV_CODEC_CONFIG_SAMPLE_FORMAT));
            }

            const int* getCodecSampleRates(const AVCodec* codec)
            {
                return static_cast<const int*>(
                    getCodecConfig(codec, AV_CODEC_CONFIG_SAMPLE_RATE));
            }
#else // LIBAVCODEC_VERSION_INT
            const AVPixelFormat* getCodecPixelFormats(const AVCodec* codec)
            {
                return codec->pix_fmts;
            }

            const AVSampleFormat* getCodecSampleFormats(const AVCodec* codec)
            {
                return codec->sample_fmts;
            }

            const int* getCodecSampleRates(const AVCodec* codec)
            {
                return codec->supported_samplerates;
            }
#endif // LIBAVCODEC_VERSION_INT
        }

        const std::vector<WritePreset>& getWritePresets()
        {
            static const std::vector<WritePreset> presets =
            {
                // The system's hardware encoders, where FFmpeg was built with
                // them (Apple's platforms). The pixel formats are named: the
                // encoders list the hardware's own first, which is not one a
                // picture in memory can be handed in. H.264 and HEVC write
                // at a bitrate sized to the picture (see below); ProRes
                // needs a chip with a ProRes engine and says so if there is
                // none.
                { "H.264 (VideoToolbox)",
                    { { "FFmpeg/Codec", "h264_videotoolbox" },
                      { "FFmpeg/PixelFormat", "yuv420p" } },
                    false,
                    { ".mp4", ".mov" } },
                // OpenH264, where a build has it: H.264 without a system
                // encoder or x264. Only in a build with an H.264 license.
                // The High profile, which it otherwise leaves for
                // Constrained Baseline and its weaker compression.
                { "H.264 (OpenH264)",
                    { { "FFmpeg/Codec", "libopenh264" },
                      { "FFmpeg/CodecOptions", "profile=high" },
                      { "FFmpeg/PixelFormat", "yuv420p" } },
                    false,
                    { ".mp4", ".mov" } },
                { "HEVC (VideoToolbox)",
                    { { "FFmpeg/Codec", "hevc_videotoolbox" },
                      { "FFmpeg/PixelFormat", "yuv420p" } },
                    false,
                    { ".mp4", ".mov" } },
                { "ProRes 422 HQ (VideoToolbox)",
                    { { "FFmpeg/Codec", "prores_videotoolbox" },
                      { "FFmpeg/CodecOptions", "profile=hq" },
                      { "FFmpeg/PixelFormat", "p210le" } },
                    false,
                    { ".mov" } },
                { "MJPEG",
                    { { "FFmpeg/Codec", "mjpeg" } },
                    false,
                    { ".mov", ".mp4" } },
                { "ProRes 422",
                    { { "FFmpeg/Codec", "prores_ks" },
                      { "FFmpeg/CodecOptions", "profile=hq" },
                      { "FFmpeg/PixelFormat", "yuv422p10le" } },
                    false,
                    { ".mov" } },
                { "ProRes 4444",
                    { { "FFmpeg/Codec", "prores_ks" },
                      { "FFmpeg/CodecOptions", "profile=4444" },
                      { "FFmpeg/PixelFormat", "yuv444p10le" } },
                    false,
                    { ".mov" } },
                // APV, through OpenAPV: FFmpeg's own "apv" codec reads and
                // does not write. The pixel format is named rather than left
                // to the encoder, which lists grayscale first and would
                // otherwise write the picture without its color. The profile
                // follows the pixel format on its own.
                //
                // The quantizer is named too. OpenAPV's own default, 32,
                // writes about 40% of what ProRes 422 HQ does from the same
                // frames, and these sit in one menu beside the ProRes
                // presets: an export named for its codec rather than for a
                // quality should not be the more compressed one by
                // surprise. 20 measured close to ProRes 422 HQ on 1080p
                // camera footage.
                { "APV 422",
                    { { "FFmpeg/Codec", "liboapv" },
                      { "FFmpeg/CodecOptions", "qp=20" },
                      { "FFmpeg/PixelFormat", "yuv422p10le" } },
                    false,
                    { ".mov", ".mp4" } },
                { "APV 444",
                    { { "FFmpeg/Codec", "liboapv" },
                      { "FFmpeg/CodecOptions", "qp=20" },
                      { "FFmpeg/PixelFormat", "yuv444p10le" } },
                    false,
                    { ".mov", ".mp4" } },
                // FFV1 to Matroska first of all: both are specified in
                // their own right (RFC 9043 and RFC 9559) and the pair is
                // what preservation work is handed, where FFV1 in "mov" is
                // read by less.
                { "FFV1 (lossless)",
                    { { "FFmpeg/Codec", "ffv1" },
                      { "FFmpeg/PixelFormat", "best" } },
                    false,
                    { ".mkv", ".mov", ".mp4" } },
                { "CineForm",
                    { { "FFmpeg/Codec", "cfhd" } },
                    false,
                    { ".mov" } },
                // The quality, speed and bit depth the Academy Software
                // Foundation encoding guidelines give: the encoder's own
                // default quality, 35, is lower than review wants, and ten
                // bits are in the profile every AV1 decoder plays.
                { "AV1",
                    { { "FFmpeg/Codec", "libsvtav1" },
                      { "FFmpeg/CodecOptions", "crf=18 preset=5" },
                      { "FFmpeg/PixelFormat", "yuv420p10le" } },
                    false,
                    { ".mp4", ".mkv", ".webm" } },
                // For where a movie cannot go: reference boards, design
                // tools, chat. 256 colors a frame, chosen for the frame.
                { "GIF",
                    { { "FFmpeg/Codec", "gif" },
                      { "FFmpeg/PixelFormat", "pal8" } },
                    false,
                    { ".gif" },
                    false },
                { "H.264 (ffmpeg command)",
                    { { "FFmpeg/WriteCommandLine", "1" },
                      { "FFmpeg/WritePreset", "H.264" } },
                    true,
                    { ".mp4", ".mov", ".mkv" } },
                { "HEVC (ffmpeg command)",
                    { { "FFmpeg/WriteCommandLine", "1" },
                      { "FFmpeg/WritePreset", "H.265" } },
                    true,
                    { ".mp4", ".mov", ".mkv" } },
                { "VP9 (ffmpeg command)",
                    { { "FFmpeg/WriteCommandLine", "1" },
                      { "FFmpeg/WritePreset", "VP9" } },
                    true,
                    { ".webm", ".mkv", ".mp4" } }
            };
            return presets;
        }

        void Write::_init(
            const ftk::Path& path,
            const IOInfo& info,
            const IOOptions& options,
            const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            IWrite::_init(path, options, info, logSystem);

            FTK_P();

            p.fileName = path.get();
            if (info.video.empty() || !info.videoTime.has_value())
            {
                throw std::runtime_error(ftk::Format("No video: \"{0}\"").arg(p.fileName));
            }

            int avProfile = AV_PROFILE_UNKNOWN;
            auto option = options.find("FFmpeg/Codec");
            std::string codec;
            if (option != options.end())
            {
                codec = option->second;
            }

            int r = avformat_alloc_output_context2(&p.avFormatContext, NULL, NULL, p.fileName.c_str());
            if (r < 0)
            {
                throw std::runtime_error(ftk::Format("{0}: \"{1}\"").arg(getErrorLabel(r)).arg(p.fileName));
            }
            const AVCodec* avCodec = avcodec_find_encoder_by_name(codec.c_str());
            if (!avCodec)
            {
                throw std::runtime_error(ftk::Format("Cannot find encoder \"{0}\": \"{1}\"").
                    arg(codec).
                    arg(p.fileName));
            }
            p.avCodecContext = avcodec_alloc_context3(avCodec);
            if (!p.avCodecContext)
            {
                throw std::runtime_error(ftk::Format("Cannot allocate context: \"{0}\"").arg(p.fileName));
            }
            p.avVideoStream = avformat_new_stream(p.avFormatContext, avCodec);
            if (!p.avVideoStream)
            {
                throw std::runtime_error(ftk::Format("Cannot allocate stream: \"{0}\"").arg(p.fileName));
            }
            const auto* pixFmts = getCodecPixelFormats(avCodec);
            if (!pixFmts)
            {
                throw std::runtime_error(ftk::Format("No pixel formats available: \"{0}\"").arg(p.fileName));
            }

            p.avCodecContext->codec_id = avCodec->id;
            p.avCodecContext->codec_type = AVMEDIA_TYPE_VIDEO;
            const auto& videoInfo = info.video[0];
            p.avCodecContext->width = videoInfo.size.w;
            p.avCodecContext->height = videoInfo.size.h;
            p.avCodecContext->sample_aspect_ratio = AVRational({ 1, 1 });
            p.avCodecContext->pix_fmt = pixFmts[0];
            // A pixel format for the preset to choose, rather than whichever
            // the encoder lists first: FFV1 lists 4:2:0 first, which is not
            // lossless, and ProRes lists 4:2:2 first whatever the profile.
            // "best" asks FFmpeg for the one of the encoder's formats that
            // loses the least of the image being written.
            if (auto i = options.find("FFmpeg/PixelFormat"); i != options.end())
            {
                AVPixelFormat avPixelFormat = AV_PIX_FMT_NONE;
                if ("best" == i->second)
                {
                    int loss = 0;
                    avPixelFormat = avcodec_find_best_pix_fmt_of_list(
                        pixFmts,
                        toAVPixelFormat(videoInfo.type),
                        0,
                        &loss);
                }
                else
                {
                    avPixelFormat = av_get_pix_fmt(i->second.c_str());
                }
                bool supported = false;
                for (const AVPixelFormat* j = pixFmts; *j != AV_PIX_FMT_NONE; ++j)
                {
                    if (*j == avPixelFormat)
                    {
                        supported = true;
                        break;
                    }
                }
                if (!supported)
                {
                    throw std::runtime_error(ftk::Format("Unsupported pixel format \"{0}\": \"{1}\"").
                        arg(i->second).
                        arg(p.fileName));
                }
                p.avCodecContext->pix_fmt = avPixelFormat;
            }
            // Subsampled chroma covers the pixels in pairs (or fours), so the
            // size has to divide evenly: an odd width or height leaves the
            // last column or row without it, which some encoders reject and
            // others fill with black. Refused here, with the size to change.
            if (const AVPixFmtDescriptor* avPixFmtDesc =
                av_pix_fmt_desc_get(p.avCodecContext->pix_fmt))
            {
                const int w = 1 << avPixFmtDesc->log2_chroma_w;
                const int h = 1 << avPixFmtDesc->log2_chroma_h;
                if (videoInfo.size.w % w || videoInfo.size.h % h)
                {
                    throw std::runtime_error(ftk::Format(
                        "The video size {0}x{1} must be divisible by {2}x{3} "
                        "for the pixel format \"{4}\": \"{5}\"").
                        arg(videoInfo.size.w).
                        arg(videoInfo.size.h).
                        arg(w).
                        arg(h).
                        arg(avPixFmtDesc->name).
                        arg(p.fileName));
                }
            }
            const auto rational = toRational(info.videoTime->duration().rate());
            p.avCodecContext->time_base = { rational.second, rational.first };
            p.avCodecContext->framerate = { rational.first, rational.second };
            p.avCodecContext->profile = avProfile;
            if (p.avFormatContext->oformat->flags & AVFMT_GLOBALHEADER)
            {
                p.avCodecContext->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
            }
            p.avCodecContext->thread_count = 0;
            p.avCodecContext->thread_type = FF_THREAD_FRAME;

            // The stream's color description, when the caller says what
            // the pixels are; the names are the ones FFmpeg itself uses,
            // the same as the reader produces. Set on the context before
            // it is opened so the muxer writes it; e.g., the "colr" atom.
            if (const auto i = info.tags.find("Color Primaries");
                i != info.tags.end())
            {
                const int v = av_color_primaries_from_name(i->second.c_str());
                if (v >= 0)
                {
                    p.avCodecContext->color_primaries = static_cast<AVColorPrimaries>(v);
                }
            }
            if (const auto i = info.tags.find("Color Transfer");
                i != info.tags.end())
            {
                const int v = av_color_transfer_from_name(i->second.c_str());
                if (v >= 0)
                {
                    p.avCodecContext->color_trc = static_cast<AVColorTransferCharacteristic>(v);
                }
            }
            if (const auto i = info.tags.find("Color Matrix");
                i != info.tags.end())
            {
                const int v = av_color_space_from_name(i->second.c_str());
                if (v >= 0)
                {
                    p.avCodecContext->colorspace = static_cast<AVColorSpace>(v);
                }
            }
            // The matrix the pixels are converted with: the one the caller
            // names, or else the one a reader takes for a file that names
            // none (see toYUVCoefficients()). QuickTime keeps a description
            // only when primaries, transfer, and matrix are all given, and
            // FFV1 and MJPEG have nowhere of their own to keep one, so the
            // tag may not reach the file; converting with the reader's guess
            // means the file reads back the way it was written either way.
            //
            // BT.2020's primaries are the exception: they are written with
            // BT.2020's matrix, which is what HDR10 is, and the encoders
            // that write it say so in the stream. Not JPEG's full range
            // formats, which are read as BT.601 whatever is said.
            const AVPixFmtDescriptor* outputDesc =
                av_pix_fmt_desc_get(p.avCodecContext->pix_fmt);
            const bool yuvOutput =
                outputDesc &&
                !(outputDesc->flags & AV_PIX_FMT_FLAG_RGB) &&
                outputDesc->nb_components >= 3;
            if (yuvOutput &&
                AVCOL_SPC_UNSPECIFIED == p.avCodecContext->colorspace &&
                AVCOL_PRI_BT2020 == p.avCodecContext->color_primaries &&
                !isFullRange(AVCOL_RANGE_UNSPECIFIED, p.avCodecContext->pix_fmt))
            {
                p.avCodecContext->colorspace = AVCOL_SPC_BT2020_NCL;
            }
            const ftk::YUVCoefficients yuvCoefficients = toYUVCoefficients(
                p.avCodecContext->colorspace,
                p.avCodecContext->pix_fmt,
                videoInfo.size);
            if (yuvOutput)
            {
                if (AVCOL_SPC_UNSPECIFIED == p.avCodecContext->colorspace)
                {
                    p.avCodecContext->colorspace = fromYUVCoefficients(yuvCoefficients);
                }
                p.avCodecContext->color_range = isFullRange(
                    AVCOL_RANGE_UNSPECIFIED,
                    p.avCodecContext->pix_fmt) ?
                    AVCOL_RANGE_JPEG :
                    AVCOL_RANGE_MPEG;
                // Where the chroma of 4:2:2 and 4:2:0 is put, and said to
                // be where the stream or the container has somewhere to say
                // it: where a reader takes it to be when nothing is said
                // (see toChromaLocation()), which is on the left luma
                // sample of each pair. JPEG is the exception, centered
                // whatever its pixel format, with no way to say otherwise.
                if (outputDesc->log2_chroma_w > 0 || outputDesc->log2_chroma_h > 0)
                {
                    p.chromaLocation =
                        (AV_CODEC_ID_MJPEG == avCodec->id || AV_CODEC_ID_LJPEG == avCodec->id) ?
                        ftk::ChromaLocation::Center :
                        toChromaLocation(AVCHROMA_LOC_UNSPECIFIED, p.avCodecContext->pix_fmt);
                    p.chromaSubsampled = true;
                    p.avCodecContext->chroma_sample_location =
                        fromChromaLocation(p.chromaLocation);
                }
            }

            // Codec-private options, e.g. "profile=hq" for ProRes: what the
            // presets use to say more than a codec name.
            AVDictionary* avCodecOptions = nullptr;
            if (auto i = options.find("FFmpeg/CodecOptions"); i != options.end())
            {
                for (const auto& kv : ftk::split(i->second, ' '))
                {
                    const auto eq = kv.find('=');
                    if (eq != std::string::npos)
                    {
                        av_dict_set(
                            &avCodecOptions,
                            kv.substr(0, eq).c_str(),
                            kv.substr(eq + 1).c_str(),
                            0);
                    }
                }
            }
            // The system's H.264 and HEVC encoders take a bitrate, and with
            // none choose one of their own that is too low for review. Sized
            // to the picture and the rate when the preset says nothing: bits
            // a pixel a frame, about 15 Mb/s for 1080p at 24 for H.264, a
            // third less for HEVC, which does as well with that much less.
            // Constant quality is a Mac-only feature of these encoders.
            // OpenH264 the same: it is a bitrate encoder too.
            const std::string codecName = avCodec->name ? avCodec->name : "";
            const bool sizedBitrate =
                "h264_videotoolbox" == codecName ||
                "hevc_videotoolbox" == codecName ||
                "libopenh264" == codecName;
            if (sizedBitrate && 0 == p.avCodecContext->bit_rate && !av_dict_get(avCodecOptions, "b", nullptr, 0))
            {
                const double fps =
                    p.avCodecContext->framerate.den > 0 ?
                    av_q2d(p.avCodecContext->framerate) :
                    24.0;
                const double bpp = "hevc_videotoolbox" == codecName ? .2 : .3;
                p.avCodecContext->bit_rate = static_cast<int64_t>(
                    videoInfo.size.w * static_cast<double>(videoInfo.size.h) * fps * bpp);
            }
            // Motion JPEG at a fixed quality, its best, when nothing else
            // is asked for, which is what the Academy Software Foundation
            // encoding guidelines give. Left alone the encoder aims at a
            // bit rate that a picture of any size overruns; it ends up at
            // the same quality, but only after the first frame, which came
            // out about five decibels below the rest.
            if (AV_CODEC_ID_MJPEG == avCodec->id &&
                !av_dict_get(avCodecOptions, "b", nullptr, 0) &&
                !av_dict_get(avCodecOptions, "global_quality", nullptr, 0) &&
                !av_dict_get(avCodecOptions, "qscale", nullptr, 0))
            {
                p.avCodecContext->flags |= AV_CODEC_FLAG_QSCALE;
                p.avCodecContext->global_quality = FF_QP2LAMBDA * 2;
            }
            // HEVC as "hvc1", which is the tag QuickTime and iOS play; the
            // muxers otherwise write "hev1", which they do not.
            if (AV_CODEC_ID_HEVC == avCodec->id)
            {
                p.avCodecContext->codec_tag = MKTAG('h', 'v', 'c', '1');
            }
            r = avcodec_open2(p.avCodecContext, avCodec, &avCodecOptions);
            av_dict_free(&avCodecOptions);
            if (r < 0)
            {
                throw std::runtime_error(ftk::Format("{0}: \"{1}\"").arg(getErrorLabel(r)).arg(p.fileName));
            }

            r = avcodec_parameters_from_context(p.avVideoStream->codecpar, p.avCodecContext);
            if (r < 0)
            {
                throw std::runtime_error(ftk::Format("{0}: \"{1}\"").arg(getErrorLabel(r)).arg(p.fileName));
            }

            p.avVideoStream->time_base = { rational.second, rational.first };
            p.avVideoStream->avg_frame_rate = { rational.first, rational.second };

            // Setup the audio stream.
            if (info.audio.isValid())
            {
                std::string audioCodec;
                option = options.find("FFmpeg/AudioCodec");
                if (option != options.end())
                {
                    audioCodec = option->second;
                }
                const AVCodec* avAudioCodec = nullptr;
                if (!audioCodec.empty())
                {
                    avAudioCodec = avcodec_find_encoder_by_name(audioCodec.c_str());
                    if (!avAudioCodec)
                    {
                        throw std::runtime_error(ftk::Format("Cannot find audio encoder \"{0}\": \"{1}\"").
                            arg(audioCodec).arg(p.fileName));
                    }
                }
                const bool containerHasAudio =
                    p.avFormatContext->oformat->audio_codec != AV_CODEC_ID_NONE;
                if (audioCodec.empty() && containerHasAudio)
                {
                    avAudioCodec = avcodec_find_encoder(p.avFormatContext->oformat->audio_codec);
                }
                if (!avAudioCodec)
                {
                    // Two different reasons to write no audio, worth telling
                    // apart: a container that has no place to put it, and a
                    // build without the encoder the container asks for. The
                    // second is what a minimal FFmpeg gives, where the codec
                    // a movie defaults to is left out over licensing, and it
                    // reads as a broken file rather than a missing feature.
                    std::string message =
                        ftk::Format("The output format does not support audio, "
                            "audio will not be written: \"{0}\"").
                        arg(p.fileName);
                    if (containerHasAudio)
                    {
                        message =
                            ftk::Format("This build has no encoder for the audio "
                                "codec \"{0}\" the output format uses, audio will "
                                "not be written: \"{1}\"").
                            arg(avcodec_get_name(
                                p.avFormatContext->oformat->audio_codec)).
                            arg(p.fileName);
                    }
                    if (logSystem)
                    {
                        logSystem->print(
                            "tl::ffmpeg::Write",
                            message,
                            ftk::LogType::Warning);
                    }
                }
                else
                {
                    p.avSampleFormatIn = fromAudioType(info.audio.type);
                    if (AV_SAMPLE_FMT_NONE == p.avSampleFormatIn)
                    {
                        throw std::runtime_error(ftk::Format("Incompatible audio type: \"{0}\"").arg(p.fileName));
                    }

                    p.avAudioCodecContext = avcodec_alloc_context3(avAudioCodec);
                    if (!p.avAudioCodecContext)
                    {
                        throw std::runtime_error(ftk::Format("Cannot allocate context: \"{0}\"").arg(p.fileName));
                    }
                    // FFmpeg's own Opus and Vorbis encoders are marked
                    // experimental, and they are the only audio WebM and
                    // Ogg can carry: without this a WebM export with sound
                    // fails. They are good enough for review audio, and the
                    // alternative is libopus, a dependency of its own.
                    if (avAudioCodec->capabilities & AV_CODEC_CAP_EXPERIMENTAL)
                    {
                        p.avAudioCodecContext->strict_std_compliance = FF_COMPLIANCE_EXPERIMENTAL;
                    }
                    p.avAudioStream = avformat_new_stream(p.avFormatContext, avAudioCodec);
                    if (!p.avAudioStream)
                    {
                        throw std::runtime_error(ftk::Format("Cannot allocate stream: \"{0}\"").arg(p.fileName));
                    }

                    // Pick a sample format supported by the encoder,
                    // preferring an exact match with the input.
                    AVSampleFormat avSampleFormat = p.avSampleFormatIn;
                    if (const AVSampleFormat* sampleFormats =
                        getCodecSampleFormats(avAudioCodec))
                    {
                        avSampleFormat = sampleFormats[0];
                        for (const AVSampleFormat* i = sampleFormats;
                            *i != AV_SAMPLE_FMT_NONE;
                            ++i)
                        {
                            if (*i == p.avSampleFormatIn)
                            {
                                avSampleFormat = *i;
                                break;
                            }
                        }
                    }

                    // Pick a sample rate supported by the encoder,
                    // preferring the closest to the input.
                    int sampleRate = info.audio.sampleRate;
                    if (const int* sampleRates = getCodecSampleRates(avAudioCodec))
                    {
                        int closest = sampleRates[0];
                        for (const int* i = sampleRates; *i; ++i)
                        {
                            if (std::abs(*i - sampleRate) < std::abs(closest - sampleRate))
                            {
                                closest = *i;
                            }
                        }
                        sampleRate = closest;
                    }

                    p.avAudioCodecContext->codec_id = avAudioCodec->id;
                    p.avAudioCodecContext->codec_type = AVMEDIA_TYPE_AUDIO;
                    p.avAudioCodecContext->sample_fmt = avSampleFormat;
                    p.avAudioCodecContext->sample_rate = sampleRate;
                    p.avAudioCodecContext->time_base = { 1, sampleRate };
                    av_channel_layout_default(
                        &p.avAudioCodecContext->ch_layout,
                        info.audio.channelCount);
                    if (p.avFormatContext->oformat->flags & AVFMT_GLOBALHEADER)
                    {
                        p.avAudioCodecContext->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
                    }

                    r = avcodec_open2(p.avAudioCodecContext, avAudioCodec, NULL);
                    if (r < 0)
                    {
                        throw std::runtime_error(ftk::Format("{0}: \"{1}\"").arg(getErrorLabel(r)).arg(p.fileName));
                    }
                    r = avcodec_parameters_from_context(
                        p.avAudioStream->codecpar,
                        p.avAudioCodecContext);
                    if (r < 0)
                    {
                        throw std::runtime_error(ftk::Format("{0}: \"{1}\"").arg(getErrorLabel(r)).arg(p.fileName));
                    }
                    p.avAudioStream->time_base = { 1, sampleRate };

                    // Setup the resampler for converting the input audio
                    // to the encoder format.
                    AVChannelLayout channelLayoutIn;
                    av_channel_layout_default(&channelLayoutIn, info.audio.channelCount);
                    r = swr_alloc_set_opts2(
                        &p.swrContext,
                        &p.avAudioCodecContext->ch_layout,
                        p.avAudioCodecContext->sample_fmt,
                        p.avAudioCodecContext->sample_rate,
                        &channelLayoutIn,
                        p.avSampleFormatIn,
                        info.audio.sampleRate,
                        0,
                        NULL);
                    av_channel_layout_uninit(&channelLayoutIn);
                    if (r < 0 || !p.swrContext)
                    {
                        throw std::runtime_error(ftk::Format("Cannot get context: \"{0}\"").arg(p.fileName));
                    }
                    swr_init(p.swrContext);

                    // The FIFO re-chunks incoming audio into the frame
                    // size required by the encoder.
                    p.avAudioFifo = av_audio_fifo_alloc(
                        p.avAudioCodecContext->sample_fmt,
                        p.avAudioCodecContext->ch_layout.nb_channels,
                        p.avAudioCodecContext->sample_rate);
                    if (!p.avAudioFifo)
                    {
                        throw std::runtime_error(ftk::Format("Cannot allocate FIFO: \"{0}\"").arg(p.fileName));
                    }

                    p.avAudioPacket = av_packet_alloc();
                    if (!p.avAudioPacket)
                    {
                        throw std::runtime_error(ftk::Format("Cannot allocate packet: \"{0}\"").arg(p.fileName));
                    }

                    const int frameSize = p.avAudioCodecContext->frame_size > 0 ?
                        p.avAudioCodecContext->frame_size :
                        1024;
                    p.avAudioFrame = av_frame_alloc();
                    if (!p.avAudioFrame)
                    {
                        throw std::runtime_error(ftk::Format("Cannot allocate frame: \"{0}\"").arg(p.fileName));
                    }
                    p.avAudioFrame->format = p.avAudioCodecContext->sample_fmt;
                    p.avAudioFrame->sample_rate = p.avAudioCodecContext->sample_rate;
                    p.avAudioFrame->nb_samples = frameSize;
                    r = av_channel_layout_copy(
                        &p.avAudioFrame->ch_layout,
                        &p.avAudioCodecContext->ch_layout);
                    if (r < 0)
                    {
                        throw std::runtime_error(ftk::Format("{0}: \"{1}\"").arg(getErrorLabel(r)).arg(p.fileName));
                    }
                    r = av_frame_get_buffer(p.avAudioFrame, 0);
                    if (r < 0)
                    {
                        throw std::runtime_error(ftk::Format("{0}: \"{1}\"").arg(getErrorLabel(r)).arg(p.fileName));
                    }
                }
            }

            // The file's own metadata only. The video and audio information
            // is kept out, so it does not land in the output as a set of
            // tags describing something that was read, not written. The
            // color description goes to the stream above, not here.
            for (const auto& i : info.tags)
            {
                if ("Color Primaries" == i.first ||
                    "Color Transfer" == i.first ||
                    "Color Matrix" == i.first ||
                    "hdr" == i.first ||
                    isSourceTag(i.first))
                {
                    continue;
                }
                av_dict_set(&p.avFormatContext->metadata, i.first.c_str(), i.second.c_str(), 0);
            }

            //av_dump_format(p.avFormatContext, 0, p.fileName.c_str(), 1);

            r = avio_open(&p.avFormatContext->pb, p.fileName.c_str(), AVIO_FLAG_WRITE);
            if (r < 0)
            {
                throw std::runtime_error(ftk::Format("{0}: \"{1}\"").arg(getErrorLabel(r)).arg(p.fileName));
            }
            // The file exists from here; what is left of it when something
            // goes wrong is nothing worth keeping, and a file of no bytes
            // beside the ones that worked reads as an export that half
            // happened (DJV #886).
            p.created = true;

            r = avformat_write_header(p.avFormatContext, NULL);
            if (r < 0)
            {
                // What a container says when it will not carry the codec:
                // "mov" holds AV1 in its mp4 flavor and not otherwise, and
                // "Invalid argument" is all it says of that. Asked here
                // rather than before the file is opened, since the muxers
                // answer avformat_query_codec() for less than they write --
                // FFV1 in "mov" is refused there and written fine (#886).
                throw std::runtime_error(AVERROR(EINVAL) == r ?
                    ftk::Format("The \"{0}\" format cannot hold \"{1}\" video: \"{2}\"").
                        arg(p.avFormatContext->oformat->name).
                        arg(avCodec->name).
                        arg(p.fileName).str() :
                    ftk::Format("{0}: \"{1}\"").arg(getErrorLabel(r)).arg(p.fileName).str());
            }

            p.avPacket = av_packet_alloc();
            if (!p.avPacket)
            {
                throw std::runtime_error(ftk::Format("Cannot allocate packet: \"{0}\"").arg(p.fileName));
            }

            p.avFrame = av_frame_alloc();
            if (!p.avFrame)
            {
                throw std::runtime_error(ftk::Format("Cannot allocate frame: \"{0}\"").arg(p.fileName));
            }
            p.avFrame->format = p.avVideoStream->codecpar->format;
            p.avFrame->width = p.avVideoStream->codecpar->width;
            p.avFrame->height = p.avVideoStream->codecpar->height;
            r = av_frame_get_buffer(p.avFrame, 0);
            if (r < 0)
            {
                throw std::runtime_error(ftk::Format("{0}: \"{1}\"").arg(getErrorLabel(r)).arg(p.fileName));
            }

            p.avFrame2 = av_frame_alloc();
            if (!p.avFrame2)
            {
                throw std::runtime_error(ftk::Format("Cannot allocate frame: \"{0}\"").arg(p.fileName));
            }
            p.avPixelFormatIn = toAVPixelFormat(videoInfo.type);
            if (AV_PIX_FMT_NONE == p.avPixelFormatIn)
            {
                throw std::runtime_error(ftk::Format("Incompatible pixel type: \"{0}\"").arg(p.fileName));
            }
            p.swsContext = sws_alloc_context();
            if (!p.swsContext)
            {
                throw std::runtime_error(ftk::Format("Cannot allocate context: \"{0}\"").arg(p.fileName));
            }
            av_opt_set_defaults(p.swsContext);
            r = av_opt_set_int(p.swsContext, "srcw", videoInfo.size.w, AV_OPT_SEARCH_CHILDREN);
            r = av_opt_set_int(p.swsContext, "srch", videoInfo.size.h, AV_OPT_SEARCH_CHILDREN);
            r = av_opt_set_int(p.swsContext, "src_format", p.avPixelFormatIn, AV_OPT_SEARCH_CHILDREN);
            r = av_opt_set_int(p.swsContext, "dstw", videoInfo.size.w, AV_OPT_SEARCH_CHILDREN);
            r = av_opt_set_int(p.swsContext, "dsth", videoInfo.size.h, AV_OPT_SEARCH_CHILDREN);
            p.quantize = AV_PIX_FMT_PAL8 == p.avCodecContext->pix_fmt;
            p.rescale16 =
                yuvOutput &&
                (ftk::ImageType::RGB_U16 == videoInfo.type ||
                    ftk::ImageType::RGBA_U16 == videoInfo.type);
            if (p.quantize)
            {
                p.quantizeRGB.resize(
                    static_cast<size_t>(videoInfo.size.w) * 3 * videoInfo.size.h);
            }
            r = av_opt_set_int(
                p.swsContext,
                "dst_format",
                p.quantize ? AV_PIX_FMT_RGB24 : p.avCodecContext->pix_fmt,
                AV_OPT_SEARCH_CHILDREN);
            int swsFlags = swsWriteFlags;
            if (p.chromaSubsampled && !p.quantize &&
                p.chromaLocation != ftk::ChromaLocation::Center)
            {
                // Chroma on the luma sample rather than between two, which
                // is where the scaler puts it left alone: half a pixel to
                // the right of where every reader of 4:2:2, and of 4:2:0
                // H.264, HEVC and AV1, takes it to be. The scaler also has
                // to be told to make it from every pixel of the picture:
                // from packed RGB it otherwise averages the pixels in pairs
                // first, and a pair has no left.
                int h = 0;
                int v = 0;
                getSwsChromaPos(p.chromaLocation, h, v);
                r = av_opt_set_int(p.swsContext, "dst_h_chr_pos", h, AV_OPT_SEARCH_CHILDREN);
                const AVPixFmtDescriptor* desc = av_pix_fmt_desc_get(p.avCodecContext->pix_fmt);
                if (desc && desc->log2_chroma_h > 0)
                {
                    r = av_opt_set_int(p.swsContext, "dst_v_chr_pos", v, AV_OPT_SEARCH_CHILDREN);
                }
                swsFlags |= SWS_FULL_CHR_H_INP;
            }
            r = av_opt_set_int(p.swsContext, "sws_flags", swsFlags, AV_OPT_SEARCH_CHILDREN);
            r = av_opt_set_int(p.swsContext, "threads", 0, AV_OPT_SEARCH_CHILDREN);
            r = sws_init_context(p.swsContext, nullptr, nullptr);
            if (r < 0)
            {
                throw std::runtime_error(ftk::Format("Cannot initialize sws context: \"{0}\"").arg(p.fileName));
            }
            if (yuvOutput)
            {
                // RGB in, so the source table goes unused; out, the matrix
                // and range chosen above rather than the scaler's BT.601.
                sws_setColorspaceDetails(
                    p.swsContext,
                    sws_getCoefficients(SWS_CS_DEFAULT),
                    1,
                    sws_getCoefficients(toSwsColorspace(yuvCoefficients)),
                    AVCOL_RANGE_JPEG == p.avCodecContext->color_range ? 1 : 0,
                    0,
                    1 << 16,
                    1 << 16);
            }

            p.opened = true;
        }

        Write::Write() :
            _p(new Private)
        {}

        Write::~Write()
        {
            FTK_P();

            try
            {
                finish();
            }
            catch (const std::exception& e)
            {
                // The destructor cannot throw; log the error instead.
                // Call finish() explicitly to have errors that occur
                // while finalizing the file reported as exceptions.
                if (auto logSystem = _logSystem.lock())
                {
                    logSystem->print(
                        "tl::ffmpeg::Write",
                        ftk::Format("Error finishing \"{0}\": {1}").
                            arg(p.fileName).arg(e.what()),
                        ftk::LogType::Error);
                }
            }

            if (p.avAudioFifo)
            {
                av_audio_fifo_free(p.avAudioFifo);
            }
            if (p.swrContext)
            {
                swr_free(&p.swrContext);
            }
            if (p.avAudioFrame)
            {
                av_frame_free(&p.avAudioFrame);
            }
            if (p.avAudioPacket)
            {
                av_packet_free(&p.avAudioPacket);
            }
            if (p.avAudioCodecContext)
            {
                avcodec_free_context(&p.avAudioCodecContext);
            }
            if (p.swsContext)
            {
                sws_freeContext(p.swsContext);
            }
            if (p.avFrame2)
            {
                av_frame_free(&p.avFrame2);
            }
            if (p.avFrame)
            {
                av_frame_free(&p.avFrame);
            }
            if (p.avPacket)
            {
                av_packet_free(&p.avPacket);
            }
            if (p.avCodecContext)
            {
                avcodec_free_context(&p.avCodecContext);
            }
            if (p.avFormatContext && p.avFormatContext->pb)
            {
                avio_closep(&p.avFormatContext->pb);
            }
            if (p.avFormatContext)
            {
                avformat_free_context(p.avFormatContext);
            }

            // A file that was created and never written to: the header could
            // not be written, or something else stopped the writer before it
            // began, and what is on disk is a file of no bytes that reads as
            // an export gone half way.
            if (p.created && !p.opened)
            {
                std::error_code ec;
                std::filesystem::remove(ftk::toFileSystem(p.fileName), ec);
            }
        }

        std::shared_ptr<Write> Write::create(
            const ftk::Path& path,
            const IOInfo& info,
            const IOOptions& options,
            const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            auto out = std::shared_ptr<Write>(new Write);
            out->_init(path, info, options, logSystem);
            return out;
        }

        void Write::finish()
        {
            FTK_P();

            if (!p.opened || p.finished)
            {
                return;
            }
            // Mark as finished up front so that a failed finish is not
            // retried by the destructor.
            p.finished = true;

            // Flush the video encoder.
            _encodeVideo(nullptr);

            // Drain the audio resampler, then the FIFO (including a
            // final partial frame), then flush the audio encoder.
            if (p.avAudioCodecContext)
            {
                const int swrSamples = swr_get_out_samples(p.swrContext, 0);
                if (swrSamples > 0)
                {
                    uint8_t** swrData = nullptr;
                    int r = av_samples_alloc_array_and_samples(
                        &swrData,
                        nullptr,
                        p.avAudioCodecContext->ch_layout.nb_channels,
                        swrSamples,
                        p.avAudioCodecContext->sample_fmt,
                        0);
                    if (r >= 0)
                    {
                        const int converted = swr_convert(
                            p.swrContext,
                            swrData,
                            swrSamples,
                            nullptr,
                            0);
                        if (converted > 0)
                        {
                            av_audio_fifo_write(
                                p.avAudioFifo,
                                reinterpret_cast<void**>(swrData),
                                converted);
                        }
                        if (swrData)
                        {
                            av_freep(&swrData[0]);
                        }
                        av_freep(&swrData);
                    }
                }
                _drainAudioFifo(true);
                _encodeAudio(nullptr);
            }

            av_write_trailer(p.avFormatContext);
        }

        void Write::writeVideo(
            const OTIO_NS::RationalTime& time,
            const std::shared_ptr<ftk::Image>& image,
            const IOOptions&)
        {
            FTK_P();

            const auto& info = image->getInfo();
            const uint8_t* imageData = image->getData();
            if (p.rescale16)
            {
                // The scaler takes sixteen bit RGB to YUV as though white
                // were 65280, 255 shifted up, where it is 65535: everything
                // came out 0.39% high, and white above where white is.
                // Eight bit RGB is taken exactly. So the color is brought
                // down by that much first, and comes out where it should.
                // Measured in uncompressed v210: a grey ramp's luma was
                // 119, 285, 505, 726, 874, 943 where it is 119, 284, 504,
                // 724, 871, 940. Alpha is not scaled by the scaler, and is
                // not here.
                const size_t count = image->getByteCount() / sizeof(uint16_t);
                p.rescale16Data.resize(count);
                const uint16_t* in = reinterpret_cast<const uint16_t*>(image->getData());
                uint16_t* out = p.rescale16Data.data();
                if (ftk::ImageType::RGBA_U16 == info.type)
                {
                    for (size_t i = 0; i + 3 < count; i += 4)
                    {
                        out[i] = static_cast<uint16_t>((in[i] * 65280U + 32767U) / 65535U);
                        out[i + 1] = static_cast<uint16_t>((in[i + 1] * 65280U + 32767U) / 65535U);
                        out[i + 2] = static_cast<uint16_t>((in[i + 2] * 65280U + 32767U) / 65535U);
                        out[i + 3] = in[i + 3];
                    }
                }
                else
                {
                    for (size_t i = 0; i < count; ++i)
                    {
                        out[i] = static_cast<uint16_t>((in[i] * 65280U + 32767U) / 65535U);
                    }
                }
                imageData = reinterpret_cast<const uint8_t*>(out);
            }
            av_image_fill_arrays(
                p.avFrame2->data,
                p.avFrame2->linesize,
                imageData,
                p.avPixelFormatIn,
                info.size.w,
                info.size.h,
                info.layout.alignment);

            // Flip the image vertically.
            switch (info.type)
            {
            case ftk::ImageType::L_U8:
            case ftk::ImageType::L_U16:
            case ftk::ImageType::RGB_U8:
            case ftk::ImageType::RGB_U16:
            case ftk::ImageType::RGBA_U8:
            case ftk::ImageType::RGBA_U16:
            {
                // Every type the plugin accepts is packed -- GRAY8, GRAY16,
                // RGB24, RGB48, RGBA, RGBA64 -- so the pixels are all in the
                // first plane whatever the depth, and that is the only one
                // there is to turn over.
                p.avFrame2->data[0] += p.avFrame2->linesize[0] * (info.size.h - 1);
                p.avFrame2->linesize[0] = -p.avFrame2->linesize[0];
                break;
            }
            case ftk::ImageType::YUV_420P_U8:
            case ftk::ImageType::YUV_422P_U8:
            case ftk::ImageType::YUV_444P_U8:
            case ftk::ImageType::YUV_420P_U16:
            case ftk::ImageType::YUV_422P_U16:
            case ftk::ImageType::YUV_444P_U16:
            {
                // Flip each plane by its own height. Chroma is vertically
                // subsampled (half height) only for 4:2:0; full height
                // otherwise.
                const bool halfChromaH =
                    ftk::ImageType::YUV_420P_U8  == info.type ||
                    ftk::ImageType::YUV_420P_U16 == info.type;
                const int planeH[3] = {
                    static_cast<int>(info.size.h),
                    static_cast<int>(halfChromaH ? info.size.h / 2 : info.size.h),
                    static_cast<int>(halfChromaH ? info.size.h / 2 : info.size.h) };
                for (int i = 0; i < 3; ++i)
                {
                    if (p.avFrame2->data[i] && p.avFrame2->linesize[i])
                    {
                        p.avFrame2->data[i] += p.avFrame2->linesize[i] * (planeH[i] - 1);
                        p.avFrame2->linesize[i] = -p.avFrame2->linesize[i];
                    }
                }
                break;
            }
            default: break;
            }

            // The encoder keeps a reference to each frame it is given rather
            // than a copy, and with frame threading it still holds several
            // when the next one arrives. Writing into the same buffer would
            // change the pictures it has not encoded yet -- each frame came
            // out as one a few frames later, and the last ones repeated --
            // so the frame gets a buffer of its own whenever the encoder
            // still has the old one. An empty buffer rather than
            // av_frame_make_writable, which copies the picture the encoder
            // is holding into it: the conversion below writes over every
            // pixel of it anyway.
            if (!av_frame_is_writable(p.avFrame))
            {
                av_frame_unref(p.avFrame);
                p.avFrame->format = p.avVideoStream->codecpar->format;
                p.avFrame->width = p.avVideoStream->codecpar->width;
                p.avFrame->height = p.avVideoStream->codecpar->height;
                const int r = av_frame_get_buffer(p.avFrame, 0);
                if (r < 0)
                {
                    throw std::runtime_error(ftk::Format("{0}: \"{1}\"").arg(getErrorLabel(r)).arg(p.fileName));
                }
            }
            if (p.quantize)
            {
                const int w = p.avVideoStream->codecpar->width;
                const int h = p.avVideoStream->codecpar->height;
                uint8_t* rgbData[4] = { p.quantizeRGB.data(), nullptr, nullptr, nullptr };
                const int rgbLinesize[4] = { w * 3, 0, 0, 0 };
                sws_scale(
                    p.swsContext,
                    (uint8_t const* const*)p.avFrame2->data,
                    p.avFrame2->linesize,
                    0,
                    h,
                    rgbData,
                    rgbLinesize);
                // The palette is the frame's second plane: 256 colors of 32
                // bits each, in the byte order of the machine.
                QuantizePalette palette;
                p.quantizer.quantize(
                    p.quantizeRGB.data(),
                    w * 3,
                    w,
                    h,
                    p.avFrame->data[0],
                    p.avFrame->linesize[0],
                    palette);
                // The GIF encoder keeps the first frame's palette for the
                // file, and of a frame with that palette writes only the
                // pixels whose indices differ from the frame's before. It
                // does not ask whether the frame before had that palette:
                // after a frame with another, the same index is another
                // color, and where the indices agreed the earlier picture
                // was left showing -- all of it, for a black frame after
                // one flat color in a movie that started on black. The
                // palette's transparent entry has no color to keep, so
                // there such a frame's palette is made to differ from the
                // first, and the encoder writes the frame whole.
                const bool first = !p.quantizeStarted;
                if (first)
                {
                    p.quantizeFirst = palette;
                    p.quantizeStarted = true;
                }
                const bool whole =
                    !first &&
                    palette == p.quantizeFirst &&
                    p.quantizeLast != p.quantizeFirst;
                p.quantizeLast = palette;
                if (whole)
                {
                    palette[quantizeColorsMax - 1] ^= 0x00000001;
                }
                memcpy(p.avFrame->data[1], palette.data(), palette.size() * sizeof(uint32_t));
            }
            else
            {
                sws_scale(
                    p.swsContext,
                    (uint8_t const* const*)p.avFrame2->data,
                    p.avFrame2->linesize,
                    0,
                    p.avVideoStream->codecpar->height,
                    p.avFrame->data,
                    p.avFrame->linesize);
            }

            const auto timeRational = toRational(time.rate());
            // What the pixels are, on the frame as well as the stream: an
            // encoder that keeps a description of its own takes it from
            // the frames it is given. ProRes writes one into each frame's
            // header, which otherwise said nothing while the container
            // said what the stream is.
            p.avFrame->color_primaries = p.avCodecContext->color_primaries;
            p.avFrame->color_trc = p.avCodecContext->color_trc;
            p.avFrame->colorspace = p.avCodecContext->colorspace;
            p.avFrame->color_range = p.avCodecContext->color_range;
            p.avFrame->chroma_location = p.avCodecContext->chroma_sample_location;

            p.avFrame->pts = av_rescale_q(
                (time - _info.videoTime->start_time()).value(),
                { timeRational.second, timeRational.first },
                p.avVideoStream->time_base);
            _encodeVideo(p.avFrame);
        }

        void Write::writeAudio(
            const OTIO_NS::TimeRange&,
            const std::shared_ptr<Audio>& audio,
            const IOOptions&)
        {
            FTK_P();

            if (!p.avAudioCodecContext || !audio || !audio->isValid())
            {
                return;
            }

            // Convert the input audio to the encoder format.
            const int sampleCount = audio->getSampleCount();
            const uint8_t* data = audio->getData();
            const int swrSamples = swr_get_out_samples(p.swrContext, sampleCount);
            uint8_t** swrData = nullptr;
            int r = av_samples_alloc_array_and_samples(
                &swrData,
                nullptr,
                p.avAudioCodecContext->ch_layout.nb_channels,
                swrSamples,
                p.avAudioCodecContext->sample_fmt,
                0);
            if (r < 0)
            {
                throw std::runtime_error(ftk::Format("{0}: \"{1}\"").arg(getErrorLabel(r)).arg(p.fileName));
            }
            const int converted = swr_convert(
                p.swrContext,
                swrData,
                swrSamples,
                &data,
                sampleCount);
            if (converted > 0)
            {
                av_audio_fifo_write(
                    p.avAudioFifo,
                    reinterpret_cast<void**>(swrData),
                    converted);
            }
            if (swrData)
            {
                av_freep(&swrData[0]);
            }
            av_freep(&swrData);
            if (converted < 0)
            {
                throw std::runtime_error(ftk::Format("{0}: \"{1}\"").arg(getErrorLabel(converted)).arg(p.fileName));
            }

            _drainAudioFifo(false);
        }

        void Write::_drainAudioFifo(bool flush)
        {
            FTK_P();

            const int frameSize = p.avAudioCodecContext->frame_size > 0 ?
                p.avAudioCodecContext->frame_size :
                1024;
            while (av_audio_fifo_size(p.avAudioFifo) >= frameSize ||
                (flush && av_audio_fifo_size(p.avAudioFifo) > 0))
            {
                const int size = std::min(av_audio_fifo_size(p.avAudioFifo), frameSize);
                int r = av_frame_make_writable(p.avAudioFrame);
                if (r < 0)
                {
                    throw std::runtime_error(ftk::Format("{0}: \"{1}\"").arg(getErrorLabel(r)).arg(p.fileName));
                }
                p.avAudioFrame->nb_samples = size;
                r = av_audio_fifo_read(
                    p.avAudioFifo,
                    reinterpret_cast<void**>(p.avAudioFrame->data),
                    size);
                if (r < size)
                {
                    throw std::runtime_error(ftk::Format("Cannot read FIFO: \"{0}\"").arg(p.fileName));
                }
                p.avAudioFrame->pts = p.audioSampleCount;
                p.audioSampleCount += size;
                _encodeAudio(p.avAudioFrame);
            }
        }

        void Write::_encodeAudio(AVFrame* frame)
        {
            FTK_P();

            int r = avcodec_send_frame(p.avAudioCodecContext, frame);
            if (r < 0)
            {
                throw std::runtime_error(ftk::Format("Cannot write audio: \"{0}\"").arg(p.fileName));
            }

            while (r >= 0)
            {
                r = avcodec_receive_packet(p.avAudioCodecContext, p.avAudioPacket);
                if (r == AVERROR(EAGAIN) || r == AVERROR_EOF)
                {
                    return;
                }
                else if (r < 0)
                {
                    throw std::runtime_error(ftk::Format("Cannot write audio: \"{0}\"").arg(p.fileName));
                }
                p.avAudioPacket->stream_index = p.avAudioStream->index;
                av_packet_rescale_ts(
                    p.avAudioPacket,
                    p.avAudioCodecContext->time_base,
                    p.avAudioStream->time_base);
                r = av_interleaved_write_frame(p.avFormatContext, p.avAudioPacket);
                if (r < 0)
                {
                    throw std::runtime_error(ftk::Format("Cannot write audio: \"{0}\"").arg(p.fileName));
                }
                av_packet_unref(p.avAudioPacket);
            }
        }

        void Write::_encodeVideo(AVFrame* frame)
        {
            FTK_P();

            int r = avcodec_send_frame(p.avCodecContext, frame);
            if (r < 0)
            {
                throw std::runtime_error(ftk::Format("Cannot write frame: \"{0}\"").arg(p.fileName));
            }

            while (r >= 0)
            {
                r = avcodec_receive_packet(p.avCodecContext, p.avPacket);
                if (r == AVERROR(EAGAIN) || r == AVERROR_EOF)
                {
                    return;
                }
                else if (r < 0)
                {
                    throw std::runtime_error(ftk::Format("Cannot write frame: \"{0}\"").arg(p.fileName));
                }
                p.avPacket->stream_index = p.avVideoStream->index;
                r = av_interleaved_write_frame(p.avFormatContext, p.avPacket);
                if (r < 0)
                {
                    throw std::runtime_error(ftk::Format("Cannot write frame: \"{0}\"").arg(p.fileName));
                }
                av_packet_unref(p.avPacket);
            }
        }
    }
}
