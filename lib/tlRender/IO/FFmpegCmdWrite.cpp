// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/IO/FFmpegCmdPrivate.h>

#include <tlRender/IO/FFmpegCmd.h>

#include <ftk/Core/Format.h>
#include <ftk/Core/LogSystem.h>
#include <ftk/Core/String.h>

#include <algorithm>
#include <map>
#include <sstream>

namespace tl
{
    namespace ffmpeg_cmd
    {
        namespace
        {
            //! The raw video format written to the pipe. Wider than the
            //! reader's map: the writer accepts every packed type the
            //! library writer does.
            std::string writePixelFormat(ftk::ImageType value)
            {
                std::string out;
                switch (value)
                {
                case ftk::ImageType::L_U8: out = "gray8"; break;
                case ftk::ImageType::L_U16: out = "gray16le"; break;
                case ftk::ImageType::RGB_U8: out = "rgb24"; break;
                case ftk::ImageType::RGB_U16: out = "rgb48le"; break;
                case ftk::ImageType::RGBA_U8: out = "rgba"; break;
                case ftk::ImageType::RGBA_U16: out = "rgba64le"; break;
                default: break;
                }
                return out;
            }
        }

        const std::vector<WritePreset>& getWritePresets()
        {
            // The settings are the guidelines': the encoders' own quality
            // defaults are lower than review wants, and ten bits band less
            // than eight at about the size. H.264 is the exception, at
            // eight bits: ten is a profile that hardware decoders and some
            // browsers do not play, and H.264 is the one chosen to play
            // everywhere.
            //
            // References:
            // https://academysoftwarefoundation.github.io/EncodingGuidelines/
            static const std::vector<WritePreset> presets =
            {
                { "H.264",
                    { "-codec:v", "libx264", "-preset", "slow", "-crf", "18",
                      "-pix_fmt", "yuv420p", "-movflags", "+faststart" } },
                { "H.265",
                    { "-codec:v", "libx265", "-preset", "slow", "-crf", "22",
                      "-pix_fmt", "yuv420p10le", "-tag:v", "hvc1",
                      "-movflags", "+faststart" } },
                { "VP9",
                    { "-codec:v", "libvpx-vp9", "-crf", "22", "-b:v", "0",
                      "-quality", "good", "-cpu-used", "2", "-row-mt", "1",
                      "-pix_fmt", "yuv420p10le" } },
                { "AV1",
                    { "-codec:v", "libsvtav1", "-crf", "18", "-preset", "5",
                      "-pix_fmt", "yuv420p10le" } }
            };
            return presets;
        }

        namespace
        {
            bool startsWith(const std::string& value, const std::string& prefix)
            {
                return 0 == value.compare(0, prefix.size(), prefix);
            }

            //! The planar format the conversion is asked for, which the
            //! application repacks into the encoder's where that is not
            //! planar: zscale gives planar formats only, and asked for
            //! another leaves the conversion to the scale filter after it.
            std::string getPlanarFormat(const std::string& value)
            {
                static const std::map<std::string, std::string> formats =
                {
                    { "nv12", "yuv420p" },
                    { "nv21", "yuv420p" },
                    { "nv16", "yuv422p" },
                    { "nv24", "yuv444p" },
                    { "uyvy422", "yuv422p" },
                    { "yuyv422", "yuv422p" },
                    { "p010le", "yuv420p10le" },
                    { "p012le", "yuv420p12le" },
                    { "p016le", "yuv420p16le" },
                    { "p210le", "yuv422p10le" },
                    { "p212le", "yuv422p12le" },
                    { "p216le", "yuv422p16le" },
                    { "p410le", "yuv444p10le" },
                    { "p412le", "yuv444p12le" },
                    { "p416le", "yuv444p16le" }
                };
                const auto i = formats.find(value);
                return i != formats.end() ? i->second : value;
            }

            //! Whether a pixel format is YUV: the conversion is for these,
            //! and RGB and gray are written as they are.
            bool isYUVFormat(const std::string& value)
            {
                return startsWith(getPlanarFormat(value), "yuv");
            }

            //! How many luma samples a chroma sample of a pixel format
            //! covers, across and down.
            void getSubsampling(const std::string& value, int& w, int& h)
            {
                w = 1;
                h = 1;
                const std::string planar = getPlanarFormat(value);
                if (startsWith(planar, "yuv420") || startsWith(planar, "yuvj420") ||
                    startsWith(planar, "yuva420"))
                {
                    w = 2;
                    h = 2;
                }
                else if (startsWith(planar, "yuv422") || startsWith(planar, "yuvj422") ||
                    startsWith(planar, "yuva422"))
                {
                    w = 2;
                }
                else if (startsWith(planar, "yuv411") || startsWith(planar, "yuvj411"))
                {
                    w = 4;
                }
                else if (startsWith(planar, "yuv440") || startsWith(planar, "yuvj440"))
                {
                    h = 2;
                }
                else if (startsWith(planar, "yuv410"))
                {
                    w = 4;
                    h = 4;
                }
            }

            //! Whether a pixel format is 8-bit: a planar name that ends at
            //! the "p", with no depth after it.
            bool is8Bit(const std::string& value)
            {
                const std::string planar = getPlanarFormat(value);
                return !planar.empty() && 'p' == planar.back();
            }
        }

        std::string getWriteMatrix(
            const std::string& primaries,
            const std::string& pixelFormat,
            const ftk::Size2I& size)
        {
            // BT.2020's primaries are written with its matrix, which is
            // what HDR10 is, and the stream says so. Not JPEG's full range
            // formats, which are read as BT.601 whatever is said.
            if ("bt2020" == primaries && !startsWith(pixelFormat, "yuvj"))
            {
                return "bt2020nc";
            }
            return size.w >= 1280 || size.h > 576 ? "bt709" : "smpte170m";
        }

        std::vector<std::string> getWriteColorArgs(const WriteColor& value)
        {
            std::vector<std::string> out;
            const std::string setparams =
                (!value.primaries.empty() ? ":color_primaries=" + value.primaries : std::string()) +
                (!value.transfer.empty() ? ":color_trc=" + value.transfer : std::string());
            const auto flags = [&out, &value]
            {
                if (!value.primaries.empty())
                {
                    out.push_back("-color_primaries");
                    out.push_back(value.primaries);
                }
                if (!value.transfer.empty())
                {
                    out.push_back("-color_trc");
                    out.push_back(value.transfer);
                }
            };
            if (!value.pixelFormat.empty() && !isYUVFormat(value.pixelFormat))
            {
                // Not YUV: nothing to convert, and no matrix to name.
                if (!setparams.empty())
                {
                    out.push_back("-vf");
                    out.push_back("setparams=" + setparams.substr(1));
                }
                flags();
                return out;
            }

            // JPEG's pixel formats are full range, and JPEG's chroma is
            // centered, with no way to say otherwise.
            const bool full = startsWith(value.pixelFormat, "yuvj");
            int w = 1;
            int h = 1;
            getSubsampling(value.pixelFormat, w, h);
            const bool centered =
                full || "mjpeg" == value.codec || "ljpeg" == value.codec;
            // HDR10 from x265: BT.2020 puts the chroma of 4:2:0 on the top
            // left luma sample of each four, and x265 says so in the
            // stream, which a reader needs to find it there. Only where
            // the encoder is known to say it: H.264's is misread on macOS,
            // and the hardware HEVC encoders do not write it.
            const bool topLeft =
                !centered && w > 1 && h > 1 &&
                "libx265" == value.codec &&
                "smpte2084" == value.transfer;

            // What zscale calls the matrix, where it has it.
            static const std::map<std::string, std::string> zscaleMatrices =
            {
                { "bt709", "709" },
                { "bt470bg", "470bg" },
                { "smpte170m", "170m" },
                { "bt2020nc", "2020_ncl" },
                { "bt2020c", "2020_cl" }
            };
            // And what scale does: the two BT.601 ones are one to it.
            static const std::map<std::string, std::string> scaleMatrices =
            {
                { "bt709", "bt709" },
                { "bt470bg", "bt601" },
                { "smpte170m", "bt601" },
                { "bt2020nc", "bt2020" },
                { "bt2020c", "bt2020" }
            };
            const std::string range = full ? "pc" : "tv";
            std::string filter;
            const auto zscaleMatrix = zscaleMatrices.find(value.matrix);
            const auto scaleMatrix = scaleMatrices.find(value.matrix);
            if (value.zscale && zscaleMatrix != zscaleMatrices.end())
            {
                filter =
                    "zscale=matrix=" + zscaleMatrix->second +
                    ":range=" + (full ? "full" : "limited") +
                    ":filter=lanczos";
                if (centered && (w > 1 || h > 1))
                {
                    filter += ":chromal=center";
                }
                else if (w > 1 && h > 1)
                {
                    // Where zscale puts the chroma unasked, said as well:
                    // the frames then carry it, and a container that
                    // records one records this rather than a guess (VP9 in
                    // MP4 is otherwise marked as the top left). Not for
                    // 4:2:2, where "left" is recorded as a 4:2:0 position.
                    filter += topLeft ? ":chromal=topleft" : ":chromal=left";
                }
                if (value.input16 && is8Bit(value.pixelFormat))
                {
                    filter += ":dither=random";
                }
                if (!value.pixelFormat.empty())
                {
                    filter += ",format=" + getPlanarFormat(value.pixelFormat);
                }
                if (!setparams.empty())
                {
                    filter += ",setparams=" + setparams.substr(1);
                }
            }
            else if (scaleMatrix != scaleMatrices.end())
            {
                filter =
                    "scale=out_color_matrix=" + scaleMatrix->second +
                    ":out_range=" + range;
                if (!centered && (w > 1 || h > 1))
                {
                    // On the luma sample across, and for 4:2:0 between the
                    // rows, made from every pixel rather than from pairs.
                    filter += ":out_h_chr_pos=0";
                    if (h > 1)
                    {
                        filter += topLeft ? ":out_v_chr_pos=0" : ":out_v_chr_pos=128";
                    }
                    filter += ":flags=bicubic+accurate_rnd+full_chroma_inp";
                }
                // The matrix and range as well: before FFmpeg 7 the scale
                // filter does not say what it made.
                filter +=
                    ",setparams=colorspace=" + value.matrix +
                    ":range=" + range + setparams;
                if (topLeft)
                {
                    filter += ":chroma_location=topleft";
                }
            }
            else if (!setparams.empty())
            {
                filter = "setparams=" + setparams.substr(1);
            }
            if (!filter.empty())
            {
                out.push_back("-vf");
                out.push_back(filter);
            }
            out.push_back("-color_range");
            out.push_back(range);
            if (!value.matrix.empty())
            {
                out.push_back("-colorspace");
                out.push_back(value.matrix);
            }
            flags();
            return out;
        }

        struct Write::Private
        {
            std::shared_ptr<Pipe> pipe;
            std::vector<std::string> cmd;
            size_t rowByteCount = 0;
            size_t stride = 0;
            bool finished = false;
            std::shared_ptr<ftk::LogSystem> logSystem;
        };

        void Write::_init(
            const ftk::Path& path,
            const IOOptions& options,
            const IOInfo& info,
            const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            IWrite::_init(path, options, info, logSystem);
            FTK_P();
            p.logSystem = logSystem;

            if (info.video.empty())
            {
                throw std::runtime_error(
                    ftk::Format("No video: \"{0}\"").arg(path.get()));
            }
            const ftk::ImageInfo& imageInfo = info.video[0];
            const std::string pixelFormat = writePixelFormat(imageInfo.type);
            if (pixelFormat.empty())
            {
                throw std::runtime_error(
                    ftk::Format("Unsupported video: \"{0}\"").arg(path.get()));
            }

            const Options ffOptions(options);
            std::vector<std::string> cmd;
            cmd.push_back(ffOptions.ffmpegPath);
            cmd.push_back("-hide_banner");
            cmd.push_back("-nostats");
            cmd.push_back("-y");
            cmd.push_back("-f");
            cmd.push_back("rawvideo");
            cmd.push_back("-pix_fmt");
            cmd.push_back(pixelFormat);
            cmd.push_back("-video_size");
            cmd.push_back(ftk::Format("{0}x{1}").
                arg(imageInfo.size.w).
                arg(imageInfo.size.h));
            cmd.push_back("-framerate");
            {
                std::stringstream ss;
                ss << (info.videoTime.has_value() ?
                    info.videoTime->duration().rate() : 24.0);
                cmd.push_back(ss.str());
            }
            cmd.push_back("-i");
            cmd.push_back("pipe:0");

            // The encoding arguments: a preset by name, then whatever extra
            // arguments the caller adds, which come last on the command
            // line and so are the ones kept where they say the same thing.
            const auto& presets = getWritePresets();
            std::string presetName = presets.front().name;
            if (auto i = options.find("FFmpeg/WritePreset"); i != options.end())
            {
                presetName = i->second;
            }
            std::vector<std::string> presetArgs;
            for (const auto& preset : presets)
            {
                if (preset.name == presetName)
                {
                    presetArgs = preset.args;
                    break;
                }
            }
            std::vector<std::string> extraArgs;
            if (auto i = options.find("FFmpeg/WriteArgs"); i != options.end())
            {
                extraArgs = ftk::split(i->second, ' ');
            }
            cmd.insert(cmd.end(), presetArgs.begin(), presetArgs.end());

            // The conversion to YUV and what the file is said to be. The
            // tags carry the display's color encoding as FFmpeg's own
            // names. The matrix is the one a reader takes for the file --
            // the one the tags name, or else the one it guesses from the
            // size, as the library reader does. Left to itself the command
            // line converts with BT.601 and says nothing, which a reader
            // takes for BT.709 above standard definition.
            WriteColor color;
            if (auto i = info.tags.find("Color Primaries"); i != info.tags.end())
            {
                color.primaries = i->second;
            }
            if (auto i = info.tags.find("Color Transfer"); i != info.tags.end())
            {
                color.transfer = i->second;
            }
            for (const auto* args : { &presetArgs, &extraArgs })
            {
                for (size_t i = 0; i + 1 < args->size(); ++i)
                {
                    const std::string& arg = (*args)[i];
                    if ("-pix_fmt" == arg)
                    {
                        color.pixelFormat = (*args)[i + 1];
                    }
                    else if ("-codec:v" == arg || "-c:v" == arg || "-vcodec" == arg)
                    {
                        color.codec = (*args)[i + 1];
                    }
                }
            }
            if (auto i = info.tags.find("Color Matrix"); i != info.tags.end())
            {
                color.matrix = i->second;
            }
            else
            {
                color.matrix = getWriteMatrix(
                    color.primaries,
                    color.pixelFormat,
                    imageInfo.size);
            }
            color.input16 =
                ftk::ImageType::L_U16 == imageInfo.type ||
                ftk::ImageType::RGB_U16 == imageInfo.type ||
                ftk::ImageType::RGBA_U16 == imageInfo.type;
            {
                const auto filters = getFilters(options, logSystem);
                color.zscale =
                    std::find(filters.begin(), filters.end(), "zscale") != filters.end();
            }
            const auto colorArgs = getWriteColorArgs(color);
            cmd.insert(cmd.end(), colorArgs.begin(), colorArgs.end());
            // The start timecode, as the library writer gives it: a timecode
            // track in MP4 and QuickTime, a tag in Matroska and WebM (DJV
            // #996).
            if (auto i = info.tags.find("timecode"); i != info.tags.end() && !i->second.empty())
            {
                cmd.push_back("-timecode");
                cmd.push_back(i->second);
            }
            cmd.insert(cmd.end(), extraArgs.begin(), extraArgs.end());
            cmd.push_back(path.get());

            // Subsampled chroma covers the pixels in pairs (or fours), so the
            // size has to divide evenly: an odd width or height leaves the
            // last column or row without it, which some encoders reject and
            // others fill with black. Refused here, with the size to change,
            // as the library writer does, rather than left to the encoder's
            // own message. The output pixel format is the last one named
            // after the input, by the preset or the extra arguments.
            {
                const std::string& pixFmt = color.pixelFormat;
                int w = 1;
                int h = 1;
                getSubsampling(pixFmt, w, h);
                if (imageInfo.size.w % w || imageInfo.size.h % h)
                {
                    throw std::runtime_error(ftk::Format(
                        "The video size {0}x{1} must be divisible by {2}x{3} "
                        "for the pixel format \"{4}\": \"{5}\"").
                        arg(imageInfo.size.w).
                        arg(imageInfo.size.h).
                        arg(w).
                        arg(h).
                        arg(pixFmt).
                        arg(path.get()));
                }
            }

            p.rowByteCount = ftk::ImageInfo(
                ftk::Size2I(imageInfo.size.w, 1), imageInfo.type).getByteCount();
            p.stride = imageInfo.size.h > 0 ?
                imageInfo.getByteCount() / imageInfo.size.h : 0;
            p.cmd = cmd;
            if (p.logSystem)
            {
                p.logSystem->print(
                    "tl::ffmpeg_cmd::Write",
                    ftk::Format("Writing with the command line: {0}").
                    arg(ftk::join(cmd, ' ')));
            }
            p.pipe = std::make_shared<Pipe>(cmd);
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
                if (p.logSystem)
                {
                    p.logSystem->print(
                        "tl::ffmpeg_cmd::Write",
                        e.what(),
                        ftk::LogType::Error);
                }
            }
        }

        std::shared_ptr<Write> Write::create(
            const ftk::Path& path,
            const IOInfo& info,
            const IOOptions& options,
            const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            auto out = std::shared_ptr<Write>(new Write);
            out->_init(path, options, info, logSystem);
            return out;
        }

        void Write::writeVideo(
            const OTIO_NS::RationalTime&,
            const std::shared_ptr<ftk::Image>& image,
            const IOOptions&)
        {
            FTK_P();
            if (!p.pipe || p.finished)
            {
                throw std::runtime_error("Cannot write video: the process is not running");
            }
            // The frames arrive bottom-up, the way the library writer gets
            // them, so the rows go to the pipe in reverse.
            const auto& imageInfo = image->getInfo();
            const uint8_t* data = image->getData();
            for (int y = imageInfo.size.h - 1; y >= 0; --y)
            {
                if (!p.pipe->write(data + y * p.stride, p.rowByteCount))
                {
                    const std::string errors = p.pipe->readAllErrors();
                    p.finished = true;
                    p.pipe.reset();
                    _removeEmpty();
                    throw std::runtime_error(
                        ftk::Format("Cannot write video: {0}").
                        arg(errors.empty() ? std::string("the process exited") : errors));
                }
            }
        }

        void Write::_removeEmpty()
        {
            // What the command leaves of a file it could not write is a file
            // of no bytes, which reads as an export that half happened (DJV
            // #886). Both ways of finding out that it failed come through
            // here: the exit code, and the write that found the pipe closed
            // because the process had already gone (DJV #897).
            std::error_code ec;
            const std::filesystem::path path = ftk::toFileSystem(getPath().get());
            if (0 == std::filesystem::file_size(path, ec) && !ec)
            {
                std::filesystem::remove(path, ec);
            }
        }

        void Write::finish()
        {
            FTK_P();
            if (!p.pipe || p.finished)
            {
                return;
            }
            // Mark as finished up front so that a failed finish is not
            // retried by the destructor.
            p.finished = true;
            const int code = p.pipe->finish();
            if (code != 0)
            {
                const std::string errors = p.pipe->readAllErrors();
                p.pipe.reset();
                _removeEmpty();
                throw std::runtime_error(
                    ftk::Format("The command line exited with {0}: {1}").
                    arg(code).
                    arg(errors));
            }
            p.pipe.reset();
        }
    }
}
