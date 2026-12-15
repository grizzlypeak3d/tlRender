// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/IOTest/FFmpegTest.h>

#include <tlRender/IO/FFmpeg.h>
#include <tlRender/IO/FFmpegCmd.h>
#include <tlRender/IO/FFmpegPrivate.h>
#include <tlRender/IO/System.h>

extern "C"
{
#include <libavutil/mastering_display_metadata.h>
}

#include <ftk/Core/Assert.h>
#include <ftk/Core/Context.h>
#include <ftk/Core/FileIO.h>
#include <ftk/Core/Format.h>
#include <ftk/Core/Path.h>

#include <algorithm>
#include <cstring>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <array>
#include <chrono>
#include <cmath>
#include <random>
#include <future>
#include <sstream>
#include <thread>

namespace tl
{
    namespace io_tests
    {
        FFmpegTest::FFmpegTest(const std::shared_ptr<ftk::Context>& context) :
            ITest(context, "io_tests::FFmpegTest")
        {}

        std::shared_ptr<FFmpegTest> FFmpegTest::create(const std::shared_ptr<ftk::Context>& context)
        {
            return std::shared_ptr<FFmpegTest>(new FFmpegTest(context));
        }

        void FFmpegTest::run()
        {
            _convert();
            _io();
            _audio();
            _audioMerge();
            _split();
            _findCommand();
            _commandLine();
            _commandLineTimecode();
            _presetsTimecode();
            _commandMissing();
            _gif();
            _gifRate();
            _webp();
            _subfileSeek();
            _pixelAspectRatio();
            _streamTags();
            _hdrData();
            _hdrWrite();
            _pulldown();
            _droppedFrames();
            _presets();
            _frameOrder();
            _decoderLimit();
            _packedRows();
            _conversionEdges();
            _chromaSiting();
            _writeColorArgs();
            _writeType();
            _conversionColor();
            _conversionDepth();
            _conversionRead();
            _errorCapture();
        }

        void FFmpegTest::_errorCapture()
        {
            // FFmpeg's errors reach a capture on this thread even though
            // the plugin keeps its log quiet; the read plugin installs the
            // callback that does it.
            FTK_CHECK(_context->getSystem<ReadSystem>()->getPlugin<ffmpeg::ReadPlugin>());
            FTK_CHECK(!ffmpeg::getErrorCapture());
            {
                ffmpeg::ErrorCapture capture;
                av_log(nullptr, AV_LOG_ERROR, "first\n");
                av_log(nullptr, AV_LOG_WARNING, "only a warning\n");
                {
                    ffmpeg::ErrorCapture inner;
                    av_log(nullptr, AV_LOG_ERROR, "inner\n");
                    FTK_CHECK("inner" == inner.getText());
                }
                av_log(nullptr, AV_LOG_FATAL, "second %d\n", 2);
                FTK_CHECK("first; second 2" == capture.getText());

                // Another thread's errors are its own.
                std::thread([] { av_log(nullptr, AV_LOG_ERROR, "elsewhere\n"); }).join();
                FTK_CHECK("first; second 2" == capture.getText());
            }
            FTK_CHECK(!ffmpeg::getErrorCapture());
        }

        void FFmpegTest::_conversionRead()
        {
            // YUV deeper than eight bits is read as sixteen bit RGB at the
            // level it was written at, where the reader converts it: asked
            // to, or because the picture has alpha, which there are no
            // planes for. The scaler puts sixteen bit white at 65280, so
            // such a picture was read 0.39% low. Written from eight bit
            // RGB, which the scaler takes exactly, so what is off is the
            // reading.
            auto writePlugin = _context->getSystem<WriteSystem>()->getPlugin<ffmpeg::WritePlugin>();
            const auto& codecs = writePlugin->getCodecs();
            if (std::find(codecs.begin(), codecs.end(), "ffv1") == codecs.end())
            {
                _print("Skipped: no FFV1 encoder");
                return;
            }
            const ftk::Size2I size(256, 16);
            const ftk::ImageInfo imageInfo(size, ftk::ImageType::RGBA_U8);
            auto image = ftk::Image::create(imageInfo);
            for (int y = 0; y < size.h; ++y)
            {
                for (int x = 0; x < size.w; ++x)
                {
                    uint8_t* p = image->getData() + (static_cast<size_t>(y) * size.w + x) * 4;
                    p[0] = p[1] = p[2] = static_cast<uint8_t>(x);
                    p[3] = 255;
                }
            }
            IOInfo info;
            info.video.push_back(imageInfo);
            info.videoTime = OTIO_NS::TimeRange(
                OTIO_NS::RationalTime(0.0, 24.0),
                OTIO_NS::RationalTime(1.0, 24.0));
            for (const std::string pixelFormat :
                {
                    "yuv444p10le",
                    "yuv444p16le",
                    "yuv422p10le",
                    "yuva444p10le",
                    "yuva444p16le"
                })
            {
                const ftk::Path path(ftk::fromFileSystem(
                    _getTempDir() / ("FFmpegConversionReadTest-" + pixelFormat + ".mov")));
                {
                    IOOptions options;
                    options["FFmpeg/Codec"] = "ffv1";
                    options["FFmpeg/PixelFormat"] = pixelFormat;
                    auto write = writePlugin->write(path, info, options);
                    write->writeVideo(OTIO_NS::RationalTime(0.0, 24.0), image);
                    write->finish();
                }
                IOOptions options;
                options["FFmpeg/YUVToRGB"] = "1";
                auto readPlugin = _context->getSystem<ReadSystem>()->getPlugin(path);
                auto read = readPlugin->videoRead(path, options);
                FTK_CHECK(read);
                const auto data = read->readVideo(OTIO_NS::RationalTime(0.0, 24.0)).get();
                FTK_CHECK(data.image);
                if (!data.image)
                {
                    continue;
                }
                const auto& outInfo = data.image->getInfo();
                FTK_CHECK(16 == ftk::getBitDepth(outInfo.type));
                const int channels = ftk::getChannelCount(outInfo.type);
                const uint16_t* p = reinterpret_cast<const uint16_t*>(data.image->getData());
                const auto px = [&](int x, int c)
                {
                    return static_cast<int>(
                        p[(static_cast<size_t>(size.h / 2) * size.w + x) * channels + c]);
                };
                _print(ftk::Format("{0}: {1}, grey at 16, 128, 235, 255 of 255: {2} {3} {4} {5}").
                    arg(pixelFormat).
                    arg(outInfo.type).
                    arg(px(16, 1)).arg(px(128, 1)).arg(px(235, 1)).arg(px(255, 1)));
                // Within a ten bit level, which is 75, of what was written.
                int max = 0;
                for (int x = 0; x < size.w; ++x)
                {
                    for (int c = 0; c < 3; ++c)
                    {
                        max = std::max(max, std::abs(px(x, c) - x * 257));
                    }
                }
                FTK_CHECK(max <= 80);
                if (4 == channels)
                {
                    // Opaque is opaque, to within what eight bits of it
                    // come to in sixteen.
                    _print(ftk::Format("{0}: alpha {1}").arg(pixelFormat).arg(px(128, 3)));
                    FTK_CHECK(px(128, 3) >= 65530);
                }
            }
        }

        void FFmpegTest::_conversionColor()
        {
            // A color is read as RGB the color it was written, with chroma
            // on either side of the middle: FFmpeg 9.1's scaler takes Cb
            // or Cr below it for far above it from 4:2:0 to sixteen bit
            // RGB, and greens were read as zero. Gray, which the other
            // conversion tests use, does not show it.
            auto writePlugin = _context->getSystem<WriteSystem>()->getPlugin<ffmpeg::WritePlugin>();
            const auto& codecs = writePlugin->getCodecs();
            if (std::find(codecs.begin(), codecs.end(), "ffv1") == codecs.end())
            {
                _print("Skipped: no FFV1 encoder");
                return;
            }
            const ftk::Size2I size(64, 32);
            const ftk::ImageInfo imageInfo(size, ftk::ImageType::RGB_U16);
            IOInfo info;
            info.video.push_back(imageInfo);
            info.videoTime = OTIO_NS::TimeRange(
                OTIO_NS::RationalTime(0.0, 24.0),
                OTIO_NS::RationalTime(1.0, 24.0));
            const uint16_t colors[][3] =
            {
                { 48000, 12000, 20000 },
                { 12000, 20000, 48000 },
                { 20000, 48000, 12000 }
            };
            for (const std::string pixelFormat :
                {
                    "yuv420p",
                    "yuv420p10le",
                    "yuv420p16le",
                    "yuv422p10le",
                    "yuv444p10le",
                    "yuva420p10le"
                })
            {
                int max = 0;
                for (const auto& color : colors)
                {
                    auto image = ftk::Image::create(imageInfo);
                    for (size_t i = 0; i < static_cast<size_t>(size.w) * size.h; ++i)
                    {
                        for (int c = 0; c < 3; ++c)
                        {
                            reinterpret_cast<uint16_t*>(image->getData())[i * 3 + c] = color[c];
                        }
                    }
                    const ftk::Path path(ftk::fromFileSystem(
                        _getTempDir() / ("FFmpegConversionColorTest-" + pixelFormat + ".mkv")));
                    {
                        IOOptions options;
                        options["FFmpeg/Codec"] = "ffv1";
                        options["FFmpeg/PixelFormat"] = pixelFormat;
                        auto write = writePlugin->write(path, info, options);
                        write->writeVideo(OTIO_NS::RationalTime(0.0, 24.0), image);
                        write->finish();
                    }
                    IOOptions options;
                    options["FFmpeg/YUVToRGB"] = "1";
                    auto readPlugin = _context->getSystem<ReadSystem>()->getPlugin(path);
                    auto read = readPlugin->videoRead(path, options);
                    FTK_CHECK(read);
                    const auto data = read->readVideo(OTIO_NS::RationalTime(0.0, 24.0)).get();
                    FTK_CHECK(data.image);
                    if (!data.image)
                    {
                        continue;
                    }
                    const auto& outInfo = data.image->getInfo();
                    const int channels = ftk::getChannelCount(outInfo.type);
                    const bool deep = 16 == ftk::getBitDepth(outInfo.type);
                    // Every row: the rows of 4:2:0 mix the chroma two
                    // ways.
                    for (int y = 0; y < size.h; ++y)
                    {
                        const size_t i = (static_cast<size_t>(y) * size.w + size.w / 2) * channels;
                        for (int c = 0; c < 3; ++c)
                        {
                            const int v = deep ?
                                reinterpret_cast<const uint16_t*>(data.image->getData())[i + c] :
                                data.image->getData()[i + c] * 257;
                            max = std::max(max, std::abs(v - static_cast<int>(color[c])));
                        }
                    }
                }
                _print(ftk::Format("{0}: read within {1} of 65535 of the colors written").
                    arg(pixelFormat).
                    arg(max));
                // Within two levels of the file's depth.
                FTK_CHECK(max <= ("yuv420p" == pixelFormat ? 600 : 150));
            }
        }

        void FFmpegTest::_conversionDepth()
        {
            // Sixteen bit RGB is written as the same YUV that eight bit RGB
            // of the same values is. The scaler took sixteen bit white for
            // 65280, so a picture written from sixteen bits came out 0.39%
            // high and its white above the top of the legal range, where
            // one written from eight bits was exact. The planes are read as
            // they are, with no conversion back, so what is compared is
            // what the writer wrote.
            auto writePlugin = _context->getSystem<WriteSystem>()->getPlugin<ffmpeg::WritePlugin>();
            const auto& codecs = writePlugin->getCodecs();
            if (std::find(codecs.begin(), codecs.end(), "ffv1") == codecs.end())
            {
                _print("Skipped: no FFV1 encoder");
                return;
            }
            const ftk::Size2I size(256, 16);
            std::vector<std::vector<int> > luma;
            for (const ftk::ImageType type :
                {
                    ftk::ImageType::RGB_U8,
                    ftk::ImageType::RGB_U16,
                    ftk::ImageType::RGBA_U16
                })
            {
                // A grey ramp, every eight bit level, and the same levels
                // in sixteen bits.
                const ftk::ImageInfo imageInfo(size, type);
                auto image = ftk::Image::create(imageInfo);
                const int channels = ftk::getChannelCount(type);
                for (int y = 0; y < size.h; ++y)
                {
                    for (int x = 0; x < size.w; ++x)
                    {
                        for (int c = 0; c < channels; ++c)
                        {
                            const size_t i = (static_cast<size_t>(y) * size.w + x) * channels + c;
                            if (ftk::ImageType::RGB_U8 == type)
                            {
                                image->getData()[i] = static_cast<uint8_t>(x);
                            }
                            else
                            {
                                reinterpret_cast<uint16_t*>(image->getData())[i] =
                                    static_cast<uint16_t>(3 == c ? 65535 : x * 257);
                            }
                        }
                    }
                }
                std::stringstream ss;
                ss << "FFmpegConversionDepthTest-" << static_cast<int>(type) << ".mov";
                const ftk::Path path(ftk::fromFileSystem(_getTempDir() / ss.str()));
                {
                    IOInfo info;
                    info.video.push_back(imageInfo);
                    info.videoTime = OTIO_NS::TimeRange(
                        OTIO_NS::RationalTime(0.0, 24.0),
                        OTIO_NS::RationalTime(1.0, 24.0));
                    IOOptions options;
                    options["FFmpeg/Codec"] = "ffv1";
                    options["FFmpeg/PixelFormat"] = "yuv444p10le";
                    auto write = writePlugin->write(path, info, options);
                    write->writeVideo(OTIO_NS::RationalTime(0.0, 24.0), image);
                    write->finish();
                }
                IOOptions options;
                options["FFmpeg/YUVToRGB"] = "0";
                auto readPlugin = _context->getSystem<ReadSystem>()->getPlugin(path);
                auto read = readPlugin->videoRead(path, options);
                FTK_CHECK(read);
                const auto data = read->readVideo(OTIO_NS::RationalTime(0.0, 24.0)).get();
                FTK_CHECK(data.image);
                if (!data.image)
                {
                    return;
                }
                FTK_CHECK(ftk::ImageType::YUV_444P_U16 == data.image->getInfo().type);
                // Kept as the 10-bit values the file holds, with the depth
                // for the renderers to scale by.
                FTK_CHECK(10 == data.image->getInfo().depth);
                // The first plane is the luma, a row from the middle of it.
                const uint16_t* plane = reinterpret_cast<const uint16_t*>(data.image->getData());
                std::vector<int> row;
                for (int x = 0; x < size.w; ++x)
                {
                    row.push_back(plane[static_cast<size_t>(size.h / 2) * size.w + x]);
                }
                luma.push_back(row);
                _print(ftk::Format("{0}: luma at 16, 128, 235, 255 of 255: {1} {2} {3} {4}").
                    arg(type).
                    arg(row[16]).arg(row[128]).arg(row[235]).arg(row[255]));
            }
            if (3 == luma.size())
            {
                // Within one ten bit level of each other, at every level:
                // a level is what white is, over the 940 it should be.
                const double level = luma[0][255] / 940.0;
                // Ten bit white, as the file has it.
                FTK_CHECK(luma[0][255] >= 938 && luma[0][255] <= 942);
                for (size_t i = 1; i < luma.size(); ++i)
                {
                    int max = 0;
                    for (int x = 0; x < size.w; ++x)
                    {
                        max = std::max(max, std::abs(luma[i][x] - luma[0][x]));
                    }
                    FTK_CHECK(max <= level * 1.5);
                }
            }
        }

        namespace
        {
            //! A gray picture with a one pixel blue line down it.
            std::shared_ptr<ftk::Image> chromaSitingImage(
                const ftk::Size2I& size,
                ftk::ImageType type,
                int lineX)
            {
                auto out = ftk::Image::create(ftk::ImageInfo(size, type));
                const bool u16 = ftk::ImageType::RGB_U16 == type;
                for (int y = 0; y < size.h; ++y)
                {
                    for (int x = 0; x < size.w; ++x)
                    {
                        for (int c = 0; c < 3; ++c)
                        {
                            const bool line = x == lineX && 2 == c;
                            const size_t i = (static_cast<size_t>(y) * size.w + x) * 3 + c;
                            if (u16)
                            {
                                reinterpret_cast<uint16_t*>(out->getData())[i] = line ? 65535 : 32768;
                            }
                            else
                            {
                                out->getData()[i] = line ? 255 : 128;
                            }
                        }
                    }
                }
                return out;
            }

            //! Where the color of the line is, less where the line is: the
            //! center of what a row of values has over its background.
            double chromaSitingOffset(const std::vector<double>& row, double step, int lineX)
            {
                const double background = row.front();
                double sum = 0.0;
                double weighted = 0.0;
                for (size_t i = 0; i < row.size(); ++i)
                {
                    const double d = row[i] - background;
                    sum += d;
                    weighted += d * i * step;
                }
                return sum != 0.0 ? (weighted / sum - lineX) : 1000.0;
            }
        }

        void FFmpegTest::_chromaSiting()
        {
            // The chroma of a 4:2:2 or 4:2:0 file is written on the left
            // luma sample of each pair, and read from there. The scaler
            // left to itself puts it between the two, half a pixel to the
            // right of where a reader of anything but JPEG takes it to be,
            // and the reader took it to be there as well: a file made here
            // came back as it went, and one made anywhere else, or read
            // anywhere else, had its color half a pixel off the picture.
            // A one pixel line on an even column and on an odd one, which
            // only come out alike when the chroma is on the luma sample.
            // The planes are read as they are, so what is measured is what
            // the writer wrote; then converted to RGB here, which measures
            // the reader.
            auto writePlugin = _context->getSystem<WriteSystem>()->getPlugin<ffmpeg::WritePlugin>();
            const auto& codecs = writePlugin->getCodecs();
            if (std::find(codecs.begin(), codecs.end(), "ffv1") == codecs.end())
            {
                _print("Skipped: no FFV1 encoder");
                return;
            }
            const ftk::Size2I size(64, 16);
            struct Case
            {
                std::string codec;
                std::string pixelFormat;
                std::string ext;
                ftk::ImageType type;
                ftk::ChromaLocation location;
                bool lossless;
            };
            std::vector<Case> cases =
            {
                { "ffv1", "yuv422p10le", ".mkv", ftk::ImageType::RGB_U16, ftk::ChromaLocation::Left, true },
                { "ffv1", "yuv420p10le", ".mkv", ftk::ImageType::RGB_U16, ftk::ChromaLocation::Left, true },
                { "ffv1", "yuv420p", ".mkv", ftk::ImageType::RGB_U8, ftk::ChromaLocation::Left, true }
            };
            if (std::find(codecs.begin(), codecs.end(), "mjpeg") != codecs.end())
            {
                // JPEG's chroma is centered, and stays so.
                cases.push_back({ "mjpeg", "yuvj422p", ".mov", ftk::ImageType::RGB_U8, ftk::ChromaLocation::Center, false });
            }
            for (const auto& c : cases)
            {
                double written = 0.0;
                double read = 0.0;
                for (const int lineX : { 20, 41 })
                {
                    std::stringstream ss;
                    ss << "FFmpegChromaSitingTest-" << c.codec << "-" << c.pixelFormat << "-" << lineX << c.ext;
                    const ftk::Path path(ftk::fromFileSystem(_getTempDir() / ss.str()));
                    const auto image = chromaSitingImage(size, c.type, lineX);
                    {
                        IOInfo info;
                        info.video.push_back(image->getInfo());
                        info.videoTime = OTIO_NS::TimeRange(
                            OTIO_NS::RationalTime(0.0, 24.0),
                            OTIO_NS::RationalTime(1.0, 24.0));
                        IOOptions options;
                        options["FFmpeg/Codec"] = c.codec;
                        options["FFmpeg/PixelFormat"] = c.pixelFormat;
                        auto write = writePlugin->write(path, info, options);
                        write->writeVideo(OTIO_NS::RationalTime(0.0, 24.0), image);
                        write->finish();
                    }
                    auto readPlugin = _context->getSystem<ReadSystem>()->getPlugin(path);
                    {
                        // The planes: the second is the Cb, half as wide.
                        IOOptions options;
                        options["FFmpeg/YUVToRGB"] = "0";
                        options["FFmpeg/CommandLine"] = "Never";
                        auto reader = readPlugin->videoRead(path, options);
                        FTK_CHECK(reader);
                        const auto data = reader->readVideo(OTIO_NS::RationalTime(0.0, 24.0)).get();
                        FTK_CHECK(data.image);
                        if (!data.image)
                        {
                            return;
                        }
                        const auto& info = data.image->getInfo();
                        FTK_CHECK(c.location == info.chromaLocation);
                        const ftk::Size2I subsampling = ftk::getChromaSubsampling(info.type);
                        FTK_CHECK(2 == subsampling.w);
                        const bool u16 = 16 == ftk::getBitDepth(info.type);
                        const size_t lumaSamples = static_cast<size_t>(size.w) * size.h;
                        const int chromaW = size.w / subsampling.w;
                        const int chromaH = size.h / subsampling.h;
                        std::vector<double> row;
                        for (int x = 0; x < chromaW; ++x)
                        {
                            const size_t i = lumaSamples + static_cast<size_t>(chromaH / 2) * chromaW + x;
                            row.push_back(u16 ?
                                reinterpret_cast<const uint16_t*>(data.image->getData())[i] :
                                data.image->getData()[i]);
                        }
                        written += chromaSitingOffset(row, 2.0, lineX) / 2.0;
                    }
                    {
                        // As RGB: blue less green is the chroma's alone.
                        IOOptions options;
                        options["FFmpeg/YUVToRGB"] = "1";
                        options["FFmpeg/CommandLine"] = "Never";
                        auto reader = readPlugin->videoRead(path, options);
                        FTK_CHECK(reader);
                        const auto data = reader->readVideo(OTIO_NS::RationalTime(0.0, 24.0)).get();
                        FTK_CHECK(data.image);
                        if (!data.image)
                        {
                            return;
                        }
                        const auto& info = data.image->getInfo();
                        const int channels = ftk::getChannelCount(info.type);
                        FTK_CHECK(channels >= 3);
                        const bool u16 = 16 == ftk::getBitDepth(info.type);
                        std::vector<double> row;
                        for (int x = 0; x < size.w; ++x)
                        {
                            const size_t i = (static_cast<size_t>(size.h / 2) * size.w + x) * channels;
                            const double g = u16 ?
                                reinterpret_cast<const uint16_t*>(data.image->getData())[i + 1] :
                                data.image->getData()[i + 1];
                            const double b = u16 ?
                                reinterpret_cast<const uint16_t*>(data.image->getData())[i + 2] :
                                data.image->getData()[i + 2];
                            row.push_back(b - g);
                        }
                        read += chromaSitingOffset(row, 1.0, lineX) / 2.0;
                    }
                }
                _print(ftk::Format("{0} {1}: chroma written {2} pixels from the line, read {3}").
                    arg(c.codec).
                    arg(c.pixelFormat).
                    arg(written, 2).
                    arg(read, 2));
                // On the line as written, or half a pixel short of it for
                // JPEG, whose samples are numbered here as though they
                // were on the luma; and on the line as read back, either
                // way.
                const double expected = ftk::ChromaLocation::Center == c.location ? -.5 : 0.0;
                const double tolerance = c.lossless ? .05 : .2;
                FTK_CHECK(std::abs(written - expected) <= tolerance);
                FTK_CHECK(std::abs(read) <= tolerance);
            }

            // The command line writer the same, with the encoders it has.
            if (ffmpeg_cmd::getVersion(IOOptions(), nullptr).empty())
            {
                _print("Skipped: no FFmpeg command line");
                return;
            }
            const auto encoders = ffmpeg_cmd::getEncoders(IOOptions(), nullptr);
            if (std::find(encoders.begin(), encoders.end(), "ffv1") == encoders.end())
            {
                _print("Skipped: the FFmpeg command line has no FFV1 encoder");
                return;
            }
            const auto filters = ffmpeg_cmd::getFilters(IOOptions(), nullptr);
            const bool zscale = std::find(filters.begin(), filters.end(), "zscale") != filters.end();
            _print(ftk::Format("Command line: zscale {0}").arg(zscale ? "found" : "not found"));
            for (const std::string pixelFormat : { "yuv422p10le", "yuv420p10le" })
            {
                double written = 0.0;
                int white = 0;
                for (const int lineX : { 20, 41 })
                {
                    std::stringstream ss;
                    ss << "FFmpegChromaSitingTest-cmd-" << pixelFormat << "-" << lineX << ".mkv";
                    const ftk::Path path(ftk::fromFileSystem(_getTempDir() / ss.str()));
                    auto image = chromaSitingImage(size, ftk::ImageType::RGB_U16, lineX);
                    // White in the first column, to measure its level.
                    for (int y = 0; y < size.h; ++y)
                    {
                        for (int ch = 0; ch < 3; ++ch)
                        {
                            for (int x = 0; x < 4; ++x)
                            {
                                reinterpret_cast<uint16_t*>(image->getData())[
                                    (static_cast<size_t>(y) * size.w + x) * 3 + ch] = 65535;
                            }
                        }
                    }
                    {
                        IOInfo info;
                        info.video.push_back(image->getInfo());
                        info.videoTime = OTIO_NS::TimeRange(
                            OTIO_NS::RationalTime(0.0, 24.0),
                            OTIO_NS::RationalTime(1.0, 24.0));
                        info.tags["Color Matrix"] = "bt709";
                        info.tags["Color Primaries"] = "bt709";
                        info.tags["Color Transfer"] = "iec61966-2-1";
                        IOOptions options;
                        options["FFmpeg/WriteCommandLine"] = "1";
                        options["FFmpeg/WriteArgs"] = "-codec:v ffv1 -pix_fmt " + pixelFormat;
                        auto write = writePlugin->write(path, info, options);
                        write->writeVideo(OTIO_NS::RationalTime(0.0, 24.0), image);
                        write->finish();
                    }
                    auto readPlugin = _context->getSystem<ReadSystem>()->getPlugin(path);
                    IOOptions options;
                    options["FFmpeg/YUVToRGB"] = "0";
                    options["FFmpeg/CommandLine"] = "Never";
                    auto reader = readPlugin->videoRead(path, options);
                    FTK_CHECK(reader);
                    const auto data = reader->readVideo(OTIO_NS::RationalTime(0.0, 24.0)).get();
                    FTK_CHECK(data.image);
                    if (!data.image)
                    {
                        return;
                    }
                    // What the pixels are said to be reaches the file: from
                    // FFmpeg 7.1 the flags that name the primaries and the
                    // transfer function are ignored, and a file written
                    // with them alone said nothing.
                    {
                        const IOInfo readInfo = reader->getInfo().get();
                        const auto primaries = readInfo.tags.find("Color Primaries");
                        const auto transfer = readInfo.tags.find("Color Transfer");
                        FTK_CHECK(primaries != readInfo.tags.end() && "bt709" == primaries->second);
                        FTK_CHECK(transfer != readInfo.tags.end() && "iec61966-2-1" == transfer->second);
                    }
                    const auto& info = data.image->getInfo();
                    const ftk::Size2I subsampling = ftk::getChromaSubsampling(info.type);
                    const uint16_t* samples = reinterpret_cast<const uint16_t*>(data.image->getData());
                    const size_t lumaSamples = static_cast<size_t>(size.w) * size.h;
                    const int chromaW = size.w / subsampling.w;
                    const int chromaH = size.h / subsampling.h;
                    std::vector<double> row;
                    // From past the white, which is gray to the chroma too.
                    for (int x = 4; x < chromaW; ++x)
                    {
                        row.push_back(samples[lumaSamples + static_cast<size_t>(chromaH / 2) * chromaW + x]);
                    }
                    written += chromaSitingOffset(row, 2.0, lineX - 8) / 2.0;
                    white = samples[static_cast<size_t>(size.h / 2) * size.w + 1];
                }
                _print(ftk::Format("Command line {0}: chroma written {1} pixels from the line, white {2}").
                    arg(pixelFormat).
                    arg(written, 2).
                    arg(white));
                FTK_CHECK(std::abs(written) <= .05);
                if (zscale)
                {
                    // Ten bit white, to the level: the scale filter writes
                    // 943 from sixteen bits.
                    FTK_CHECK(940 == white);
                }
            }
        }

        void FFmpegTest::_writeColorArgs()
        {
            const auto vf = [](const ffmpeg_cmd::WriteColor& color)
            {
                const auto args = ffmpeg_cmd::getWriteColorArgs(color);
                const auto i = std::find(args.begin(), args.end(), "-vf");
                return i != args.end() && i + 1 != args.end() ? *(i + 1) : std::string();
            };
            const auto has = [](const ffmpeg_cmd::WriteColor& color, const std::string& a, const std::string& b)
            {
                const auto args = ffmpeg_cmd::getWriteColorArgs(color);
                for (size_t i = 0; i + 1 < args.size(); ++i)
                {
                    if (a == args[i] && b == args[i + 1])
                    {
                        return true;
                    }
                }
                return false;
            };
            ffmpeg_cmd::WriteColor color;
            color.matrix = "bt709";
            color.primaries = "bt709";
            color.transfer = "iec61966-2-1";
            color.pixelFormat = "yuv420p";
            color.codec = "libx264";
            color.zscale = true;
            // The conversion by zscale, to the encoder's format, and the
            // primaries and transfer function on the frames: the flags
            // alone are ignored from FFmpeg 7.1.
            FTK_CHECK(
                "zscale=matrix=709:range=limited:filter=lanczos:chromal=left,"
                "format=yuv420p,"
                "setparams=color_primaries=bt709:color_trc=iec61966-2-1" == vf(color));
            FTK_CHECK(has(color, "-colorspace", "bt709"));
            FTK_CHECK(has(color, "-color_range", "tv"));
            FTK_CHECK(has(color, "-color_primaries", "bt709"));
            FTK_CHECK(has(color, "-color_trc", "iec61966-2-1"));
            // Dithered to eight bits from sixteen, and not to ten.
            color.input16 = true;
            FTK_CHECK(vf(color).find(":dither=random") != std::string::npos);
            color.pixelFormat = "yuv420p10le";
            FTK_CHECK(vf(color).find("dither") == std::string::npos);
            // 4:2:2 is not labelled, and a format zscale does not give is
            // asked for as the planar one it is repacked from.
            color.pixelFormat = "p210le";
            FTK_CHECK(
                "zscale=matrix=709:range=limited:filter=lanczos,"
                "format=yuv422p10le,"
                "setparams=color_primaries=bt709:color_trc=iec61966-2-1" == vf(color));
            // HDR10 from x265 is on the top left luma sample, and nothing
            // else is: not SDR, and not another encoder.
            color.pixelFormat = "yuv420p10le";
            color.codec = "libx265";
            color.matrix = "bt2020nc";
            color.primaries = "bt2020";
            color.transfer = "smpte2084";
            FTK_CHECK(0 == vf(color).find("zscale=matrix=2020_ncl:range=limited:filter=lanczos:chromal=topleft,"));
            color.zscale = false;
            FTK_CHECK(vf(color).find(":out_h_chr_pos=0:out_v_chr_pos=0:") != std::string::npos);
            FTK_CHECK(vf(color).find(":chroma_location=topleft") != std::string::npos);
            color.zscale = true;
            color.codec = "hevc_videotoolbox";
            FTK_CHECK(vf(color).find(":chromal=left,") != std::string::npos);
            color.codec = "libx265";
            color.transfer = "iec61966-2-1";
            FTK_CHECK(vf(color).find(":chromal=left,") != std::string::npos);
            color.pixelFormat = "yuv422p10le";
            color.transfer = "smpte2084";
            FTK_CHECK(vf(color).find("chromal") == std::string::npos);
            color.matrix = "bt709";
            color.primaries = "bt709";
            color.transfer = "iec61966-2-1";
            // JPEG: full range, and centered.
            color.input16 = false;
            color.matrix = "bt470bg";
            color.pixelFormat = "yuvj420p";
            color.codec = "mjpeg";
            FTK_CHECK(0 == vf(color).find("zscale=matrix=470bg:range=full:filter=lanczos:chromal=center,"));
            FTK_CHECK(has(color, "-color_range", "pc"));
            // Without zscale: the scale filter, told where the chroma goes,
            // and saying everything it made.
            color = ffmpeg_cmd::WriteColor();
            color.matrix = "smpte170m";
            color.primaries = "bt709";
            color.transfer = "bt709";
            color.pixelFormat = "yuv420p";
            FTK_CHECK(
                "scale=out_color_matrix=bt601:out_range=tv:out_h_chr_pos=0:out_v_chr_pos=128:"
                "flags=bicubic+accurate_rnd+full_chroma_inp,"
                "setparams=colorspace=smpte170m:range=tv:color_primaries=bt709:color_trc=bt709" == vf(color));
            color.pixelFormat = "yuv444p10le";
            color.primaries.clear();
            color.transfer.clear();
            FTK_CHECK(
                "scale=out_color_matrix=bt601:out_range=tv,"
                "setparams=colorspace=smpte170m:range=tv" == vf(color));
            // The matrix when none is named: BT.2020's with its
            // primaries, or else by the size.
            FTK_CHECK("bt2020nc" == ffmpeg_cmd::getWriteMatrix("bt2020", "yuv420p10le", ftk::Size2I(1920, 1080)));
            FTK_CHECK("bt709" == ffmpeg_cmd::getWriteMatrix("bt709", "yuv420p10le", ftk::Size2I(1920, 1080)));
            FTK_CHECK("smpte170m" == ffmpeg_cmd::getWriteMatrix("", "yuv420p", ftk::Size2I(720, 480)));
            FTK_CHECK("bt709" == ffmpeg_cmd::getWriteMatrix("bt2020", "yuvj420p", ftk::Size2I(1920, 1080)));
            // RGB is written as it is.
            color.pixelFormat = "gbrp10le";
            color.zscale = true;
            FTK_CHECK(vf(color).empty());
            FTK_CHECK(!has(color, "-colorspace", "smpte170m"));
            color.primaries = "bt709";
            FTK_CHECK("setparams=color_primaries=bt709" == vf(color));
        }

        void FFmpegTest::_writeType()
        {
            // A picture the writer does not take as it is is written from
            // sixteen bits where it has more than eight: every YUV type is
            // one, and so is anything floating point.
            auto plugin = _context->getSystem<WriteSystem>()->getPlugin<ffmpeg::WritePlugin>();
            const auto get = [plugin](ftk::ImageType type)
            {
                return plugin->getInfo(ftk::ImageInfo(16, 16, type)).type;
            };
            FTK_CHECK(get(ftk::ImageType::RGB_U8) == ftk::ImageType::RGB_U8);
            FTK_CHECK(get(ftk::ImageType::RGBA_U16) == ftk::ImageType::RGBA_U16);
            FTK_CHECK(get(ftk::ImageType::YUV_420P_U8) == ftk::ImageType::RGBA_U8);
            FTK_CHECK(get(ftk::ImageType::YUV_420P_U16) == ftk::ImageType::RGB_U16);
            FTK_CHECK(get(ftk::ImageType::YUV_444P_U16) == ftk::ImageType::RGB_U16);
            FTK_CHECK(get(ftk::ImageType::RGB_U10) == ftk::ImageType::RGB_U16);
            FTK_CHECK(get(ftk::ImageType::RGB_F16) == ftk::ImageType::RGB_U16);
            FTK_CHECK(get(ftk::ImageType::RGBA_F32) == ftk::ImageType::RGBA_U16);
            FTK_CHECK(get(ftk::ImageType::L_F32) == ftk::ImageType::L_U16);
            FTK_CHECK(get(ftk::ImageType::LA_U8) == ftk::ImageType::RGBA_U8);
        }

        void FFmpegTest::_conversionEdges()
        {
            // A one pixel line survives the conversion to YUV and back. The
            // writer's scaler took a conversion at the same size for a
            // resample and interpolated the chroma, so a red line in a 4:4:4
            // file came back smeared across three pixels (DJV #876). FFV1 is
            // lossless and in every build, so anything lost here is the
            // conversion's, not the codec's. 4:4:4 only: 4:2:2 and 4:2:0
            // halve the chroma by design, and a saturated line loses its
            // color there whatever the scaler does.
            auto writePlugin = _context->getSystem<WriteSystem>()->getPlugin<ffmpeg::WritePlugin>();
            const auto& codecs = writePlugin->getCodecs();
            if (std::find(codecs.begin(), codecs.end(), "ffv1") == codecs.end())
            {
                _print("Skipped: no FFV1 encoder");
                return;
            }
            const ftk::ImageInfo imageInfo(64, 32, ftk::ImageType::RGB_U8);
            auto image = ftk::Image::create(imageInfo);
            std::memset(image->getData(), 0, image->getByteCount());
            const int redX = 20;
            const int whiteX = 41;
            for (int y = 0; y < imageInfo.size.h; ++y)
            {
                uint8_t* row = image->getData() + y * imageInfo.size.w * 3;
                row[redX * 3 + 0] = 255;
                row[whiteX * 3 + 0] = 255;
                row[whiteX * 3 + 1] = 255;
                row[whiteX * 3 + 2] = 255;
            }
            IOInfo info;
            info.video.push_back(imageInfo);
            info.videoTime = OTIO_NS::TimeRange(
                OTIO_NS::RationalTime(0.0, 24.0),
                OTIO_NS::RationalTime(1.0, 24.0));
            for (const std::string pixelFormat : { "yuv444p", "yuv444p10le" })
            {
                const ftk::Path path(ftk::fromFileSystem(
                    _getTempDir() / ("FFmpegConversionEdgesTest-" + pixelFormat + ".mov")));
                {
                    IOOptions options;
                    options["FFmpeg/Codec"] = "ffv1";
                    options["FFmpeg/PixelFormat"] = pixelFormat;
                    auto write = writePlugin->write(path, info, options);
                    write->writeVideo(OTIO_NS::RationalTime(0.0, 24.0), image);
                    write->finish();
                }
                IOOptions options;
                options["FFmpeg/YUVToRGB"] = "1";
                auto readPlugin = _context->getSystem<ReadSystem>()->getPlugin(path);
                auto read = readPlugin->videoRead(path, options);
                FTK_CHECK(read);
                const auto data = read->readVideo(OTIO_NS::RationalTime(0.0, 24.0)).get();
                FTK_CHECK(data.image);
                if (!data.image)
                {
                    continue;
                }
                const auto& outInfo = data.image->getInfo();
                const int channels = ftk::getChannelCount(outInfo.type);
                const int bytes = ftk::getBitDepth(outInfo.type) / 8;
                const int y = imageInfo.size.h / 2;
                // As eight bits, whatever the reader gave back.
                const auto px = [&](int x, int c)
                {
                    const size_t i = (y * outInfo.size.w + x) * channels + c;
                    const uint8_t* p = data.image->getData();
                    return 2 == bytes ?
                        static_cast<int>(reinterpret_cast<const uint16_t*>(p)[i] >> 8) :
                        static_cast<int>(p[i]);
                };
                _print(ftk::Format("{0}: red line {1} {2} {3}, white line {4} {5} {6}").
                    arg(pixelFormat).
                    arg(px(redX - 1, 0)).arg(px(redX, 0)).arg(px(redX + 1, 0)).
                    arg(px(whiteX - 1, 0)).arg(px(whiteX, 0)).arg(px(whiteX + 1, 0)));
                // Within a few levels: YUV cannot hold every RGB value
                // exactly, but a line is either there or it has spread.
                FTK_CHECK(px(redX, 0) > 240);
                FTK_CHECK(px(redX - 1, 0) < 15);
                FTK_CHECK(px(redX + 1, 0) < 15);
                FTK_CHECK(px(whiteX, 1) > 240);
                FTK_CHECK(px(whiteX - 1, 1) < 15);
                FTK_CHECK(px(whiteX + 1, 1) < 15);
            }
        }

        void FFmpegTest::_frameOrder()
        {
            // Each frame written is the frame read back. The writer once
            // handed the encoder the same buffer every frame, and an encoder
            // that keeps references to its frames -- QuickTime Animation
            // diffs against the last one, ProRes and PNG queue several on
            // threads -- saw later pictures in place of earlier ones. The
            // frames here are each a different flat level, so any frame
            // carrying another one's picture shows. QuickTime Animation is
            // lossless and in every build, and it gets it wrong every time
            // rather than when the threads happen to.
            auto writePlugin = _context->getSystem<WriteSystem>()->getPlugin<ffmpeg::WritePlugin>();
            const auto& codecs = writePlugin->getCodecs();
            if (std::find(codecs.begin(), codecs.end(), "qtrle") == codecs.end())
            {
                _print("Skipped: no QuickTime Animation encoder");
                return;
            }
            const ftk::Path path(
                ftk::fromFileSystem(_getTempDir() / "FFmpegFrameOrderTest.mov"));
            const ftk::ImageInfo imageInfo(64, 64, ftk::ImageType::RGB_U8);
            const int frames = 24;
            IOInfo info;
            info.video.push_back(imageInfo);
            info.videoTime = OTIO_NS::TimeRange(
                OTIO_NS::RationalTime(0.0, 24.0),
                OTIO_NS::RationalTime(frames, 24.0));
            {
                IOOptions options;
                options["FFmpeg/Codec"] = "qtrle";
                auto write = writePlugin->write(path, info, options);
                for (int i = 0; i < frames; ++i)
                {
                    auto image = ftk::Image::create(imageInfo);
                    std::memset(image->getData(), i * 10, image->getByteCount());
                    write->writeVideo(OTIO_NS::RationalTime(i, 24.0), image);
                }
                write->finish();
            }

            IOOptions options;
            options["FFmpeg/YUVToRGB"] = "1";
            auto readPlugin = _context->getSystem<ReadSystem>()->getPlugin(path);
            auto read = readPlugin->videoRead(path, options);
            FTK_CHECK(read);
            for (int i = 0; i < frames; ++i)
            {
                const auto data = read->readVideo(OTIO_NS::RationalTime(i, 24.0)).get();
                FTK_CHECK(data.image);
                if (!data.image)
                {
                    // A check does not stop the test, and the level below
                    // would be read through a null pointer: say what the
                    // reader has to say for itself instead.
                    _print(ftk::Format("Frame {0}: no image: {1}").
                        arg(i).arg(read->getError()));
                    continue;
                }
                const int level = data.image->getData()[0];
                if (level != i * 10)
                {
                    _print(ftk::Format("Frame {0}: level {1}, expected {2}").
                        arg(i).arg(level).arg(i * 10));
                }
                FTK_CHECK(level == i * 10);
            }
        }

        void FFmpegTest::_decoderLimit()
        {
            // No more decoders open at once than the limit: a reader that
            // needs one asks an idle reader for its own, and reads on: an
            // iPad ran out of memory with a dozen 4K decoders open at once.
            // The reader that gave its decoder up opens it again when asked
            // for a frame.
            auto writePlugin = _context->getSystem<WriteSystem>()->getPlugin<ffmpeg::WritePlugin>();
            const auto& codecs = writePlugin->getCodecs();
            if (std::find(codecs.begin(), codecs.end(), "qtrle") == codecs.end())
            {
                _print("Skipped: no QuickTime Animation encoder");
                return;
            }
            const ftk::Path path(
                ftk::fromFileSystem(_getTempDir() / "FFmpegDecoderLimitTest.mov"));
            const ftk::ImageInfo imageInfo(64, 64, ftk::ImageType::RGB_U8);
            IOInfo info;
            info.video.push_back(imageInfo);
            info.videoTime = OTIO_NS::TimeRange(
                OTIO_NS::RationalTime(0.0, 24.0),
                OTIO_NS::RationalTime(4, 24.0));
            {
                IOOptions options;
                options["FFmpeg/Codec"] = "qtrle";
                auto write = writePlugin->write(path, info, options);
                for (int i = 0; i < 4; ++i)
                {
                    auto image = ftk::Image::create(imageInfo);
                    std::memset(image->getData(), i * 10, image->getByteCount());
                    write->writeVideo(OTIO_NS::RationalTime(i, 24.0), image);
                }
                write->finish();
            }

            const size_t max = ffmpeg::getDecoderMax();
            FTK_CHECK(max >= 2 && max <= 16);
            const size_t count = ffmpeg::getDecoderCount();
            auto waitFor = [](const std::function<bool(void)>& value)
            {
                const auto t0 = std::chrono::steady_clock::now();
                while (!value() &&
                    std::chrono::steady_clock::now() - t0 < std::chrono::seconds(5))
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(10));
                }
                return value();
            };

            ffmpeg::setDecoderMax(count + 2);
            auto readPlugin = _context->getSystem<ReadSystem>()->getPlugin(path);
            std::vector<std::shared_ptr<IVideoRead> > reads;
            for (int i = 0; i < 3; ++i)
            {
                reads.push_back(readPlugin->videoRead(path, IOOptions()));
                FTK_CHECK(reads.back());
            }
            for (int i = 0; i < 3; ++i)
            {
                const auto data = reads[i]->readVideo(OTIO_NS::RationalTime(i, 24.0)).get();
                FTK_CHECK(data.image);
                FTK_CHECK(ffmpeg::getDecoderCount() <= count + 2);
            }
            // The first, used least lately, gave its decoder up, and opens
            // it again for a frame, the next in line giving up its own.
            const auto data = reads[0]->readVideo(OTIO_NS::RationalTime(3, 24.0)).get();
            FTK_CHECK(data.image);
            FTK_CHECK(ffmpeg::getDecoderCount() <= count + 2);

            // Closed with their readers.
            reads.clear();
            FTK_CHECK(waitFor([count] { return ffmpeg::getDecoderCount() == count; }));

            // No limit.
            ffmpeg::setDecoderMax(0);
            for (int i = 0; i < 3; ++i)
            {
                reads.push_back(readPlugin->videoRead(path, IOOptions()));
                FTK_CHECK(reads.back()->readVideo(OTIO_NS::RationalTime(0.0, 24.0)).get().image);
            }
            FTK_CHECK(ffmpeg::getDecoderCount() == count + 3);
            reads.clear();
            FTK_CHECK(waitFor([count] { return ffmpeg::getDecoderCount() == count; }));
            ffmpeg::setDecoderMax(max);
        }

        void FFmpegTest::_packedRows()
        {
            // Each row read back is the row written. Packed RGB and RGBA
            // frames are copied straight into the image, and the copy once
            // stepped through the frame three (or four) rows at a time: the
            // picture was every third row, then whatever lay past the end of
            // the frame, which crashed on Windows. Each row here has its own
            // level, so a row from anywhere else shows.
            auto writePlugin = _context->getSystem<WriteSystem>()->getPlugin<ffmpeg::WritePlugin>();
            const auto& codecs = writePlugin->getCodecs();
            struct Test
            {
                std::string codec;
                std::string pixelFormat;
                ftk::ImageType type;
            };
            const std::vector<Test> tests =
            {
                { "png", "rgb24", ftk::ImageType::RGB_U8 },
                { "png", "rgba", ftk::ImageType::RGBA_U8 }
            };
            for (const auto& test : tests)
            {
                if (std::find(codecs.begin(), codecs.end(), test.codec) == codecs.end())
                {
                    _print(ftk::Format("Skipped: no {0} encoder").arg(test.codec));
                    continue;
                }
                const ftk::Path path(ftk::fromFileSystem(
                    _getTempDir() / ftk::Format("FFmpegPackedRowsTest_{0}.mov").arg(test.pixelFormat).str()));
                const ftk::ImageInfo imageInfo(64, 48, test.type);
                const int frames = 2;
                IOInfo info;
                info.video.push_back(imageInfo);
                info.videoTime = OTIO_NS::TimeRange(
                    OTIO_NS::RationalTime(0.0, 24.0),
                    OTIO_NS::RationalTime(frames, 24.0));
                {
                    IOOptions options;
                    options["FFmpeg/Codec"] = test.codec;
                    options["FFmpeg/PixelFormat"] = test.pixelFormat;
                    auto write = writePlugin->write(path, info, options);
                    for (int i = 0; i < frames; ++i)
                    {
                        auto image = ftk::Image::create(imageInfo);
                        const std::size_t rowBytes = image->getByteCount() / imageInfo.size.h;
                        for (int y = 0; y < imageInfo.size.h; ++y)
                        {
                            std::memset(image->getData() + rowBytes * y, y * 5 + i, rowBytes);
                        }
                        write->writeVideo(OTIO_NS::RationalTime(i, 24.0), image);
                    }
                    write->finish();
                }

                auto readPlugin = _context->getSystem<ReadSystem>()->getPlugin(path);
                auto read = readPlugin->videoRead(path, IOOptions());
                FTK_CHECK(read);
                for (int i = 0; i < frames; ++i)
                {
                    const auto data = read->readVideo(OTIO_NS::RationalTime(i, 24.0)).get();
                    FTK_CHECK(data.image);
                    if (!data.image)
                    {
                        _print(ftk::Format("{0} frame {1}: no image: {2}").
                            arg(test.pixelFormat).arg(i).arg(read->getError()));
                        continue;
                    }
                    const auto& readInfo = data.image->getInfo();
                    FTK_CHECK(readInfo.size == imageInfo.size);
                    FTK_CHECK(readInfo.type == imageInfo.type);
                    const std::size_t rowBytes = data.image->getByteCount() / readInfo.size.h;
                    // The reader keeps the rows bottom up, and says so.
                    int wrong = 0;
                    for (int y = 0; y < readInfo.size.h; ++y)
                    {
                        const uint8_t* row = data.image->getData() + rowBytes * y;
                        const int written = readInfo.layout.mirror.y ? readInfo.size.h - 1 - y : y;
                        for (std::size_t x = 0; x < rowBytes; ++x)
                        {
                            wrong += row[x] != static_cast<uint8_t>(written * 5 + i) ? 1 : 0;
                        }
                    }
                    if (wrong > 0)
                    {
                        _print(ftk::Format("{0} frame {1} ({2}): {3} bytes wrong").
                            arg(test.pixelFormat).arg(i).arg(readInfo.type).arg(wrong));
                    }
                    FTK_CHECK(0 == wrong);
                }
                _print(ftk::Format("Packed rows: {0} {1}").arg(test.codec).arg(test.pixelFormat));
            }
        }

        void FFmpegTest::_presets()
        {
            auto writePlugin = _context->getSystem<WriteSystem>()->getPlugin<ffmpeg::WritePlugin>();
            const auto& all = ffmpeg::getWritePresets();
            const auto available = writePlugin->getWritePresets();
            const auto& codecs = writePlugin->getCodecs();
            const auto hasName = [](const std::vector<ffmpeg::WritePreset>& presets, const std::string& name)
            {
                for (const auto& preset : presets)
                {
                    if (preset.name == name)
                        return true;
                }
                return false;
            };
            FTK_CHECK(available.size() <= all.size());
            for (const auto& preset : available)
            {
                FTK_CHECK(hasName(all, preset.name));
                if (!preset.command)
                {
                    // Offered only with the encoder it names.
                    const auto i = preset.options.find("FFmpeg/Codec");
                    FTK_CHECK(i != preset.options.end());
                    bool found = false;
                    for (const auto& codec : codecs)
                    {
                        found |= codec == i->second;
                    }
                    FTK_CHECK(found);
                }
            }
            // The command line ones depend on the ffmpeg application's
            // encoders, not on the ones built in: offered with an application
            // that has the encoder, and not otherwise.
            const auto cmdEncoders = ffmpeg_cmd::getEncoders(IOOptions(), nullptr);
            _print(ftk::Format("Command line encoders: {0}").arg(cmdEncoders.size()));
            for (const auto& preset : all)
            {
                if (preset.command)
                {
                    std::string encoder;
                    const auto i = preset.options.find("FFmpeg/WritePreset");
                    FTK_CHECK(i != preset.options.end());
                    for (const auto& cmdPreset : ffmpeg_cmd::getWritePresets())
                    {
                        if (cmdPreset.name == i->second)
                        {
                            const auto j = std::find(cmdPreset.args.begin(), cmdPreset.args.end(), "-codec:v");
                            FTK_CHECK(j != cmdPreset.args.end() && j + 1 != cmdPreset.args.end());
                            encoder = *(j + 1);
                        }
                    }
                    FTK_CHECK(!encoder.empty());
                    const bool has = std::find(cmdEncoders.begin(), cmdEncoders.end(), encoder) !=
                        cmdEncoders.end();
                    _print(ftk::Format("{0}: {1}").arg(preset.name).arg(has ? "offered" : "not offered"));
                    FTK_CHECK(has == hasName(available, preset.name));
                }
            }
            // The file types a preset names have to be ones this build
            // writes. A preset that lists an extension no muxer provides
            // gives an export that reports success and leaves nothing
            // behind, which is how the Matroska muxer being left out was
            // found. The command line presets are not checked: what they
            // can write is the ffmpeg application's business, not ours.
            const auto& exts = writePlugin->getExts();
            for (const auto& preset : available)
            {
                if (preset.command)
                    continue;
                for (const auto& ext : preset.exts)
                {
                    FTK_CHECK(exts.find(ext) != exts.end());
                }
            }
            // MJPEG is in every build, the minimal one included.
            FTK_CHECK(hasName(available, "MJPEG"));
        }

        void FFmpegTest::_webp()
        {
            // WebP, read only: a still, a lossless still with alpha (the
            // left half opaque, the right half a quarter), and an
            // animation of five frames (five ANMF chunks; the encoder was
            // asked for six and wrote five). Made with an ffmpeg that has
            // libwebp; FFmpeg's own decoder reads them.
            auto readPlugin = _context->getSystem<ReadSystem>()->getPlugin<ffmpeg::ReadPlugin>();
            const auto& exts = readPlugin->getExts();
            if (exts.find(".webp") == exts.end())
            {
                _print("Skipped: no WebP demuxer");
                return;
            }
            // FFmpeg's own decoder, not an installed ffmpeg, which may be
            // older than the animated WebP decoder.
            IOOptions options;
            options["FFmpeg/CommandLine"] = "Never";
            try
            {
                const ftk::Path path(TLRENDER_SAMPLE_DATA, "WebP.webp");
                auto read = readPlugin->videoRead(path, options);
                const auto info = read->getInfo().get();
                FTK_CHECK(1 == info.video.size());
                FTK_CHECK(info.videoTime.has_value());
                FTK_CHECK(ftk::Size2I(64, 48) == info.video[0].size);
                const auto data = read->readVideo(info.videoTime->start_time()).get();
                FTK_CHECK(data.image);
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }
            try
            {
                const ftk::Path path(TLRENDER_SAMPLE_DATA, "WebPAlpha.webp");
                auto read = readPlugin->videoRead(path, options);
                const auto info = read->getInfo().get();
                FTK_CHECK(1 == info.video.size());
                FTK_CHECK(info.videoTime.has_value());
                FTK_CHECK(4 == ftk::getChannelCount(info.video[0].type));
                const auto data = read->readVideo(info.videoTime->start_time()).get();
                FTK_CHECK(data.image);
                if (data.image && ftk::ImageType::RGBA_U8 == data.image->getInfo().type)
                {
                    const int w = data.image->getWidth();
                    const uint8_t* p = data.image->getData();
                    FTK_CHECK(255 == p[3]);
                    FTK_CHECK(64 == p[(w - 1) * 4 + 3]);
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }
            try
            {
                const ftk::Path path(TLRENDER_SAMPLE_DATA, "WebPAnim.webp");
                auto read = readPlugin->videoRead(path, options);
                const auto info = read->getInfo().get();
                FTK_CHECK(1 == info.video.size());
                FTK_CHECK(info.videoTime.has_value());
                const int frames = static_cast<int>(info.videoTime->duration().value());
                _print(ftk::Format("WebP animation: {0} frames at {1}").
                    arg(frames).arg(info.videoTime->duration().rate()));
                FTK_CHECK(5 == frames);
                const auto first = read->readVideo(info.videoTime->start_time()).get();
                const auto last = read->readVideo(
                    info.videoTime->start_time() +
                    OTIO_NS::RationalTime(frames - 1, info.videoTime->duration().rate())).get();
                FTK_CHECK(first.image && last.image);
                if (first.image && last.image)
                {
                    FTK_CHECK(0 != std::memcmp(
                        first.image->getData(),
                        last.image->getData(),
                        first.image->getByteCount()));
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }
        }

        void FFmpegTest::_gifRate()
        {
            // A GIF stores each frame's delay in hundredths of a second, so
            // two frames made at 6 frames a second hold 17/100 each and
            // read back at that rate, 100/17, rather than at the 100 of the
            // delays' clock (DJV #992); two made at 24 hold 4/100 each, the
            // same file as two made at 25. With more frames the delays say
            // the rate, 4, 4, 5, ... at 24, and the GIF reads back at the
            // rate it was made at, a frame for each written (DJV #998).
            auto writePlugin = _context->getSystem<WriteSystem>()->getPlugin<ffmpeg::WritePlugin>();
            IOOptions options;
            bool available = false;
            for (const auto& preset : writePlugin->getWritePresets())
            {
                if ("GIF" == preset.name)
                {
                    options = preset.options;
                    available = true;
                }
            }
            if (!available)
            {
                _print("Skipped: no GIF encoder in this build");
                return;
            }
            struct Rate
            {
                double made = 0.0;
                int frameCount = 0;
                double read = 0.0;
            };
            const ftk::ImageInfo imageInfo(32, 24, ftk::ImageType::RGB_U8);
            int index = 0;
            for (const auto& rates : std::vector<Rate>{
                { 3.0, 2, 100.0 / 33.0 },
                { 6.0, 2, 100.0 / 17.0 },
                { 12.0, 2, 12.5 },
                { 24.0, 2, 25.0 },
                { 6.0, 12, 6.0 },
                { 12.0, 7, 12.0 },
                { 15.0, 4, 15.0 },
                { 24.0, 4, 24.0 },
                { 24.0, 7, 24.0 },
                { 24.0, 48, 24.0 },
                { 25.0, 50, 25.0 },
                { 30.0, 10, 30.0 },
                { 60.0, 9, 60.0 },
                { 24000.0 / 1001.0, 600, 24000.0 / 1001.0 },
                { 30000.0 / 1001.0, 600, 30000.0 / 1001.0 } })
            {
                const ftk::Path path(ftk::fromFileSystem(
                    _getTempDir() / ftk::Format("FFmpegGIFRateTest{0}.gif").arg(index++).str()));
                const int frameCount = rates.frameCount;
                IOInfo info;
                info.video.push_back(imageInfo);
                info.videoTime = OTIO_NS::TimeRange(
                    OTIO_NS::RationalTime(0.0, rates.made),
                    OTIO_NS::RationalTime(frameCount, rates.made));
                {
                    auto write = writePlugin->write(path, info, options);
                    for (int i = 0; i < frameCount; ++i)
                    {
                        // A color for each frame, far from its neighbors'.
                        // They come round again after 256 frames, so the
                        // longer GIFs have frames with the first frame's
                        // palette after a frame with another: written
                        // whole, where the encoder left the frame before
                        // showing.
                        auto image = ftk::Image::create(imageInfo);
                        uint8_t* p = image->getData();
                        for (size_t j = 0; j < image->getByteCount(); j += 3)
                        {
                            p[j] = (i * 97) % 256;
                            p[j + 1] = (i * 61) % 256;
                            p[j + 2] = (i * 29) % 256;
                        }
                        write->writeVideo(OTIO_NS::RationalTime(i, rates.made), image);
                    }
                }
                auto readPlugin = _context->getSystem<ReadSystem>()->getPlugin(path);
                if (!readPlugin)
                {
                    _print("Skipped reading: no plugin reads the fixture");
                    std::filesystem::remove(ftk::toFileSystem(path.get()));
                    continue;
                }
                {
                    IOOptions readOptions;
                    readOptions["FFmpeg/CommandLine"] = "Never";
                    auto read = readPlugin->videoRead(path, readOptions);
                    const IOInfo readInfo = read->getInfo().get();
                    if (readInfo.video.empty())
                    {
                        _print("Skipped reading: no GIF decoder in this build");
                    }
                    else
                    {
                        FTK_CHECK(readInfo.videoTime.has_value());
                        if (readInfo.videoTime.has_value())
                        {
                            const double rate = readInfo.videoTime->duration().rate();
                            const double frames = readInfo.videoTime->duration().value();
                            int wrong = 0;
                            for (int i = 0; i < frameCount; ++i)
                            {
                                const auto video = read->readVideo(
                                    readInfo.videoTime->start_time() +
                                    OTIO_NS::RationalTime(i, rate)).get();
                                if (!video.image ||
                                    std::abs(video.image->getData()[0] - (i * 97) % 256) > 12 ||
                                    std::abs(video.image->getData()[1] - (i * 61) % 256) > 12 ||
                                    std::abs(video.image->getData()[2] - (i * 29) % 256) > 12)
                                {
                                    ++wrong;
                                }
                            }
                            _print(ftk::Format("GIF of {0} frames made at {1}: {2} frames at {3}, {4} wrong").
                                arg(frameCount).
                                arg(rates.made).
                                arg(frames).
                                arg(rate).
                                arg(wrong));
                            FTK_CHECK(std::abs(rate - rates.read) / rates.read < .0001);
                            FTK_CHECK(frameCount == static_cast<int>(std::round(frames)));
                            FTK_CHECK(0 == wrong);
                        }
                    }
                }
                std::filesystem::remove(ftk::toFileSystem(path.get()));
            }
        }

        void FFmpegTest::_gif()
        {
            // A GIF holds 256 colors a frame. The writer chooses them for
            // each frame from what is in it, so a picture of a few flat
            // colors comes back as those colors; the scaler's fixed palette
            // gave the nearest of its own instead.
            auto readSystem = _context->getSystem<ReadSystem>();
            auto writePlugin = _context->getSystem<WriteSystem>()->getPlugin<ffmpeg::WritePlugin>();
            IOOptions options;
            bool available = false;
            for (const auto& preset : writePlugin->getWritePresets())
            {
                if ("GIF" == preset.name)
                {
                    options = preset.options;
                    available = true;
                    FTK_CHECK(!preset.audio);
                    FTK_CHECK(!preset.command);
                }
            }
            if (!available)
            {
                _print("Skipped: no GIF encoder in this build");
                return;
            }

            const ftk::Path path(
                ftk::fromFileSystem(_getTempDir() / "FFmpegGIFTest.gif"));
            const ftk::ImageInfo imageInfo(64, 48, ftk::ImageType::RGB_U8);
            const int frameCount = 6;
            IOInfo info;
            info.video.push_back(imageInfo);
            info.videoTime = OTIO_NS::TimeRange(
                OTIO_NS::RationalTime(0.0, 25.0),
                OTIO_NS::RationalTime(frameCount, 25.0));
            const auto color = [](int frame, int x, int y, uint8_t* out)
            {
                const uint8_t colors[4][3] =
                {
                    { static_cast<uint8_t>(40 * frame), 0, 0 },
                    { 0, static_cast<uint8_t>(255 - 40 * frame), 0 },
                    { 0, 0, 255 },
                    { 200, 180, 30 }
                };
                const uint8_t* c = colors[(x >= 32 ? 1 : 0) + (y >= 24 ? 2 : 0)];
                out[0] = c[0];
                out[1] = c[1];
                out[2] = c[2];
            };
            {
                auto write = writePlugin->write(path, info, options);
                for (int i = 0; i < frameCount; ++i)
                {
                    auto image = ftk::Image::create(imageInfo);
                    for (int y = 0; y < imageInfo.size.h; ++y)
                    {
                        // The images are stored bottom row first.
                        uint8_t* p = image->getData() +
                            (imageInfo.size.h - 1 - y) * imageInfo.size.w * 3;
                        for (int x = 0; x < imageInfo.size.w; ++x)
                        {
                            color(i, x, y, p + x * 3);
                        }
                    }
                    write->writeVideo(OTIO_NS::RationalTime(i, 25.0), image);
                }
            }

            // The file itself: a GIF of the size written, that repeats.
            {
                std::vector<uint8_t> data;
                if (FILE* f = fopen(ftk::fromFileSystem(_getTempDir() / "FFmpegGIFTest.gif").c_str(), "rb"))
                {
                    data.resize(4096);
                    data.resize(fread(data.data(), 1, data.size(), f));
                    fclose(f);
                }
                FTK_CHECK(data.size() > 13);
                if (data.size() > 13)
                {
                    FTK_CHECK(0 == memcmp(data.data(), "GIF89a", 6));
                    FTK_CHECK(imageInfo.size.w == data[6] + data[7] * 256);
                    FTK_CHECK(imageInfo.size.h == data[8] + data[9] * 256);
                    const std::string text(data.begin(), data.end());
                    FTK_CHECK(text.find("NETSCAPE2.0") != std::string::npos);
                }
            }

            // And read back, where this build reads GIFs: every frame, with
            // the colors that were written.
            auto readPlugin = readSystem->getPlugin(path);
            if (!readPlugin)
            {
                _print("Skipped reading: no plugin reads the fixture");
                std::filesystem::remove(ftk::toFileSystem(path.get()));
                return;
            }
            {
                IOOptions readOptions;
                readOptions["FFmpeg/CommandLine"] = "Never";
                auto read = readPlugin->videoRead(path, readOptions);
                const IOInfo readInfo = read->getInfo().get();
                if (readInfo.video.empty())
                {
                    _print("Skipped reading: no GIF decoder in this build");
                }
                else
                {
                    FTK_CHECK(readInfo.video[0].size == imageInfo.size);
                    FTK_CHECK(ftk::ImageType::RGBA_U8 == readInfo.video[0].type);
                    FTK_CHECK(readInfo.videoTime.has_value());
                    if (readInfo.videoTime.has_value())
                    {
                        const double rate = readInfo.videoTime->duration().rate();
                        const double frames = readInfo.videoTime->duration().value();
                        _print(ftk::Format("GIF read back: {0} frames at {1}").arg(frames).arg(rate));
                        FTK_CHECK(std::abs(frames / rate - frameCount / 25.0) < 0.05);
                        bool same = true;
                        for (int i = 0; i < frameCount; ++i)
                        {
                            const auto video = read->readVideo(
                                readInfo.videoTime->start_time() +
                                OTIO_NS::RationalTime(i * rate / 25.0, rate)).get();
                            FTK_CHECK(video.image);
                            if (!video.image)
                                continue;
                            const auto& readImageInfo = video.image->getInfo();
                            const int points[4][2] = { { 8, 8 }, { 50, 8 }, { 8, 40 }, { 50, 40 } };
                            for (const auto& point : points)
                            {
                                uint8_t expected[3];
                                color(i, point[0], point[1], expected);
                                // The reader says which way up it gives
                                // the rows.
                                const int row = readImageInfo.layout.mirror.y ?
                                    point[1] :
                                    (readImageInfo.size.h - 1 - point[1]);
                                const uint8_t* p = video.image->getData() +
                                    (row * readImageInfo.size.w + point[0]) * 4;
                                same &=
                                    p[0] == expected[0] &&
                                    p[1] == expected[1] &&
                                    p[2] == expected[2];
                            }
                        }
                        FTK_CHECK(same);
                    }
                }
            }
            std::filesystem::remove(ftk::toFileSystem(path.get()));
        }

        void FFmpegTest::_subfileSeek()
        {
            // FFmpeg's subfile protocol clipped a seek to thirty-two bits, so
            // a movie whose moov atom sits past 2 GB did not open through
            // it, until FFmpeg 9.1; this checks the library has the fix. The
            // fixture is a small movie with a 3 GB hole for its mdat, which
            // puts the moov atom past 2 GB and costs no disk: the moov is
            // what opens the file, and opening is all that is asked.
#if defined(_WINDOWS)
            // A hole needs asking for on NTFS.
            _print("Skipped: needs a sparse file");
            return;
#else
            auto readSystem = _context->getSystem<ReadSystem>();
            auto writeSystem = _context->getSystem<WriteSystem>();
            const ftk::Path path(
                ftk::fromFileSystem(_getTempDir() / "FFmpegSubfileSeekTest.mov"));
            auto readPlugin = readSystem->getPlugin(path);
            auto writePlugin = writeSystem->getPlugin(path);
            if (!readPlugin || !writePlugin)
            {
                _print("Skipped: no plugin reads or writes the fixture");
                return;
            }
            const ftk::ImageInfo imageInfo(16, 16, ftk::ImageType::RGB_U8);
            IOInfo info;
            info.video.push_back(imageInfo);
            info.videoTime = OTIO_NS::TimeRange(
                OTIO_NS::RationalTime(0.0, 24.0),
                OTIO_NS::RationalTime(24.0, 24.0));
            {
                IOOptions writeOptions;
                writeOptions["FFmpeg/Codec"] = "mjpeg";
                auto write = writePlugin->write(path, info, writeOptions);
                for (int i = 0; i < 24; ++i)
                {
                    write->writeVideo(
                        OTIO_NS::RationalTime(i, 24.0),
                        ftk::Image::create(imageInfo));
                }
                write->finish();
            }

            // Walk the top level atoms, and lay them out again around the hole.
            std::vector<uint8_t> data;
            {
                auto io = ftk::FileIO::create(
                    ftk::toFileSystem(path.get()), ftk::FileMode::Read);
                data.resize(io->getSize());
                io->read(data.data(), data.size());
            }
            std::vector<uint8_t> ftyp;
            std::vector<uint8_t> moov;
            for (size_t pos = 0; pos + 8 <= data.size();)
            {
                uint64_t size =
                    (static_cast<uint64_t>(data[pos]) << 24) |
                    (static_cast<uint64_t>(data[pos + 1]) << 16) |
                    (static_cast<uint64_t>(data[pos + 2]) << 8) |
                    static_cast<uint64_t>(data[pos + 3]);
                const std::string type(data.begin() + pos + 4, data.begin() + pos + 8);
                if (1 == size && pos + 16 <= data.size())
                {
                    size = 0;
                    for (size_t i = 0; i < 8; ++i)
                    {
                        size = (size << 8) | data[pos + 8 + i];
                    }
                }
                if (0 == size || pos + size > data.size())
                {
                    break;
                }
                if ("ftyp" == type)
                {
                    ftyp.assign(data.begin() + pos, data.begin() + pos + size);
                }
                else if ("moov" == type)
                {
                    moov.assign(data.begin() + pos, data.begin() + pos + size);
                }
                pos += size;
            }
            FTK_CHECK(!ftyp.empty());
            FTK_CHECK(!moov.empty());
            if (ftyp.empty() || moov.empty())
            {
                return;
            }
            const uint64_t mdatSize = 3000ULL * 1024 * 1024;
            const std::filesystem::path bigPath =
                _getTempDir() / "FFmpegSubfileSeekTest.big.mov";
            {
                FILE* f = fopen(bigPath.string().c_str(), "wb");
                FTK_CHECK(f);
                if (!f)
                {
                    return;
                }
                fwrite(ftyp.data(), 1, ftyp.size(), f);
                const uint8_t mdat[16] =
                {
                    0, 0, 0, 1, 'm', 'd', 'a', 't',
                    static_cast<uint8_t>(mdatSize >> 56),
                    static_cast<uint8_t>(mdatSize >> 48),
                    static_cast<uint8_t>(mdatSize >> 40),
                    static_cast<uint8_t>(mdatSize >> 32),
                    static_cast<uint8_t>(mdatSize >> 24),
                    static_cast<uint8_t>(mdatSize >> 16),
                    static_cast<uint8_t>(mdatSize >> 8),
                    static_cast<uint8_t>(mdatSize)
                };
                fwrite(mdat, 1, sizeof(mdat), f);
                fseeko(f, ftyp.size() + mdatSize, SEEK_SET);
                fwrite(moov.data(), 1, moov.size(), f);
                fclose(f);
            }
            const uint64_t bigSize = ftyp.size() + mdatSize + moov.size();

            IOOptions options;
            options["FFmpeg/CommandLine"] = "Never";
            auto reader = readPlugin->videoRead(
                ftk::Path(ftk::Format("subfile,,start,0,end,{0},,:{1}").
                    arg(bigSize).
                    arg(ftk::fromFileSystem(bigPath))),
                {},
                options);
            FTK_CHECK(!std::dynamic_pointer_cast<ffmpeg_cmd::VideoRead>(reader));
            const IOInfo bigInfo = reader->getInfo().get();
            FTK_CHECK(!bigInfo.video.empty());
            if (!bigInfo.video.empty())
            {
                FTK_CHECK(bigInfo.video[0].size == imageInfo.size);
            }
            std::filesystem::remove(bigPath);
#endif
        }

        void FFmpegTest::_commandLineTimecode()
        {
            // A movie written by the command line keeps its start timecode,
            // as one written by the library does (DJV #996). The first
            // preset whose encoder the ffmpeg application has; VP9 is left
            // out, since QuickTime does not take it.
            if (ffmpeg_cmd::getVersion(IOOptions(), nullptr).empty())
            {
                _print("Skipped: no FFmpeg command line");
                return;
            }
            const auto encoders = ffmpeg_cmd::getEncoders(IOOptions(), nullptr);
            std::string presetName;
            for (const auto& preset : ffmpeg_cmd::getWritePresets())
            {
                const auto i = std::find(preset.args.begin(), preset.args.end(), "-codec:v");
                if (i != preset.args.end() && i + 1 != preset.args.end() &&
                    *(i + 1) != "libvpx-vp9" &&
                    std::find(encoders.begin(), encoders.end(), *(i + 1)) != encoders.end())
                {
                    presetName = preset.name;
                    break;
                }
            }
            if (presetName.empty())
            {
                _print("Skipped: no command line preset's encoder");
                return;
            }
            _print(ftk::Format("Preset: {0}").arg(presetName));
            const ftk::Path path(
                ftk::fromFileSystem(_getTempDir() / "FFmpegCommandLineTimecodeTest.mov"));
            auto readPlugin = _context->getSystem<ReadSystem>()->getPlugin(path);
            auto writePlugin = _context->getSystem<WriteSystem>()->getPlugin(path);
            if (!readPlugin || !writePlugin)
            {
                _print("Skipped: no plugin reads or writes the fixture");
                return;
            }
            const ftk::ImageInfo imageInfo(16, 16, ftk::ImageType::RGB_U8);
            IOInfo info;
            info.video.push_back(imageInfo);
            info.videoTime = OTIO_NS::TimeRange(
                OTIO_NS::RationalTime(0.0, 24.0),
                OTIO_NS::RationalTime(12.0, 24.0));
            info.tags["timecode"] = "01:00:00:10";
            {
                IOOptions options;
                options["FFmpeg/WriteCommandLine"] = "1";
                options["FFmpeg/WritePreset"] = presetName;
                auto write = writePlugin->write(path, info, options);
                for (int i = 0; i < 12; ++i)
                {
                    write->writeVideo(
                        OTIO_NS::RationalTime(i, 24.0),
                        ftk::Image::create(imageInfo));
                }
                write->finish();
            }
            IOOptions options;
            options["FFmpeg/CommandLine"] = "Never";
            auto reader = readPlugin->videoRead(path, options);
            FTK_CHECK(reader);
            const IOInfo readInfo = reader->getInfo().get();
            const auto i = readInfo.tags.find("timecode");
            FTK_CHECK(i != readInfo.tags.end());
            FTK_CHECK("01:00:00:10" == i->second);
            FTK_CHECK(readInfo.videoTime.has_value());
            FTK_CHECK(OTIO_NS::RationalTime(86410.0, 24.0) == readInfo.videoTime->start_time());
        }

        void FFmpegTest::_presetsTimecode()
        {
            // Every built-in preset keeps the start timecode, in each
            // container it lists: a timecode track in QuickTime and MP4, a
            // tag in Matroska and WebM. The writer gives the timecode to the
            // container, whatever the codec, so this is what checks that no
            // codec and container drops it (DJV #996). GIF has nowhere to
            // put one.
            auto readSystem = _context->getSystem<ReadSystem>();
            auto writePlugin = _context->getSystem<WriteSystem>()->getPlugin<ffmpeg::WritePlugin>();
            const ftk::ImageInfo imageInfo(64, 64, ftk::ImageType::RGB_U8);
            IOInfo info;
            info.video.push_back(imageInfo);
            info.videoTime = OTIO_NS::TimeRange(
                OTIO_NS::RationalTime(0.0, 24.0),
                OTIO_NS::RationalTime(12.0, 24.0));
            info.tags["timecode"] = "01:00:00:10";
            size_t count = 0;
            for (const auto& preset : writePlugin->getWritePresets())
            {
                if (preset.command)
                    continue;
                for (const auto& ext : preset.exts)
                {
                    if (ext != ".mov" && ext != ".mp4" && ext != ".mkv" && ext != ".webm")
                        continue;
                    const ftk::Path path(ftk::fromFileSystem(
                        _getTempDir() / ("FFmpegPresetTimecodeTest " + preset.name + ext)));
                    auto readPlugin = readSystem->getPlugin(path);
                    if (!readPlugin)
                        continue;
                    {
                        auto write = writePlugin->write(path, info, preset.options);
                        for (int i = 0; i < 12; ++i)
                        {
                            write->writeVideo(
                                OTIO_NS::RationalTime(i, 24.0),
                                ftk::Image::create(imageInfo));
                        }
                        write->finish();
                    }
                    IOOptions options;
                    options["FFmpeg/CommandLine"] = "Never";
                    auto reader = readPlugin->videoRead(path, options);
                    FTK_CHECK(reader);
                    const IOInfo readInfo = reader->getInfo().get();
                    const auto i = readInfo.tags.find("timecode");
                    const std::string timecode = i != readInfo.tags.end() ? i->second : std::string();
                    _print(ftk::Format("{0} {1}: {2}").
                        arg(preset.name).
                        arg(ext).
                        arg(!timecode.empty() ? timecode : std::string("none")));
                    FTK_CHECK("01:00:00:10" == timecode);
                    FTK_CHECK(readInfo.videoTime.has_value());
                    FTK_CHECK(OTIO_NS::RationalTime(86410.0, 24.0) == readInfo.videoTime->start_time());
                    ++count;
                }
            }
            // MJPEG is in every build, the minimal one included.
            FTK_CHECK(count > 0);
        }

        void FFmpegTest::_commandMissing()
        {
            // A file the library cannot decode is handed to the command line,
            // and with no FFmpeg installed there is none. The reader then
            // has nothing to give but says why, for whoever opened the file
            // to report; it logged an error itself before, for every movie a
            // file browser made a thumbnail of.
            const ftk::Path path(TLRENDER_SAMPLE_DATA, "Anamorphic.mov");
            auto readSystem = _context->getSystem<ReadSystem>();
            auto plugin = readSystem->getPlugin(path);
            if (!plugin)
            {
                _print("Skipped: no plugin reads the fixture");
                return;
            }
            IOOptions options;
            options["FFmpeg/CommandLine"] = "Always";
            options["FFmpeg/FFmpegPath"] = "tlRender-no-such-ffmpeg";
            options["FFmpeg/FFprobePath"] = "tlRender-no-such-ffprobe";
            {
                auto read = plugin->videoRead(path, options);
                FTK_CHECK(std::dynamic_pointer_cast<ffmpeg_cmd::VideoRead>(read));
                const IOInfo info = read->getInfo().get();
                FTK_CHECK(info.video.empty());
                const std::string error = read->getError();
                _print(error);
                FTK_CHECK(error.find("FFmpeg is needed to read") != std::string::npos);
                FTK_CHECK(error.find("Anamorphic.mov") != std::string::npos);
            }
            {
                auto read = plugin->audioRead(path, options);
                FTK_CHECK(std::dynamic_pointer_cast<ffmpeg_cmd::AudioRead>(read));
                const IOInfo info = read->getInfo().get();
                FTK_CHECK(!info.audio.isValid());
                FTK_CHECK(read->getError().find("FFmpeg is needed to read") != std::string::npos);
            }
            {
                // No command line to name in the system information.
                auto writePlugin = _context->getSystem<WriteSystem>()->getPlugin<ffmpeg::WritePlugin>();
                const std::string info = writePlugin->getPluginInfo(options);
                FTK_CHECK(!info.empty());
                FTK_CHECK(info.find("command line") == std::string::npos);

                // Nor any command line preset to export with.
                FTK_CHECK(ffmpeg_cmd::getEncoders(options, nullptr).empty());
                for (const auto& preset : writePlugin->getWritePresets(options))
                {
                    FTK_CHECK(!preset.command);
                }
            }
        }

        void FFmpegTest::_pixelAspectRatio()
        {
            // An anamorphic movie: 2:1 pixels, so it is shown twice as wide
            // as it is stored. A QuickTime carries that in its "pasp" atom,
            // which reaches the stream and not the codec parameters, and
            // reading it from the parameters gave square pixels and an image
            // squeezed to half its width.
            const ftk::Path path(TLRENDER_SAMPLE_DATA, "Anamorphic.mov");
            auto readSystem = _context->getSystem<ReadSystem>();
            auto plugin = readSystem->getPlugin(path);
            if (!plugin)
            {
                _print("Skipped: no plugin reads the fixture");
                return;
            }
            auto read = plugin->videoRead(path);
            if (!read)
            {
                _print("Skipped: no reader for the fixture");
                return;
            }
            const IOInfo info = read->getInfo().get();
            FTK_CHECK(!info.video.empty());
            _print(ftk::Format("Pixel aspect ratio: {0}").
                arg(info.video[0].pixelAspectRatio));
            FTK_CHECK(2.0F == info.video[0].pixelAspectRatio);
        }

        void FFmpegTest::_hdrData()
        {
            // An HDR10 frame: PQ, with its mastering display and light
            // levels, which the Blackmagic output sends "from file".
            {
                AVFrame* frame = av_frame_alloc();
                AVMasteringDisplayMetadata* m = av_mastering_display_metadata_create_side_data(frame);
                m->has_primaries = 1;
                m->display_primaries[0][0] = av_make_q(68, 100);
                m->display_primaries[0][1] = av_make_q(32, 100);
                m->display_primaries[1][0] = av_make_q(265, 1000);
                m->display_primaries[1][1] = av_make_q(69, 100);
                m->display_primaries[2][0] = av_make_q(15, 100);
                m->display_primaries[2][1] = av_make_q(6, 100);
                m->white_point[0] = av_make_q(3127, 10000);
                m->white_point[1] = av_make_q(329, 1000);
                m->has_luminance = 1;
                m->min_luminance = av_make_q(1, 200);
                m->max_luminance = av_make_q(1000, 1);
                AVContentLightMetadata* l = av_content_light_metadata_create_side_data(frame);
                l->MaxCLL = 800;
                l->MaxFALL = 300;
                HDRData hdr;
                ffmpeg::toHDRData(frame->side_data, frame->nb_side_data, AVCOL_TRC_SMPTE2084, hdr);
                FTK_CHECK(HDR_EOTF::ST2084 == hdr.eotf);
                FTK_CHECK(std::fabs(hdr.primaries[0].x - .68F) < .0001F);
                FTK_CHECK(std::fabs(hdr.primaries[1].y - .69F) < .0001F);
                FTK_CHECK(std::fabs(hdr.primaries[3].x - .3127F) < .0001F);
                FTK_CHECK(std::fabs(hdr.displayMasteringLuminance.min() - .005F) < .0001F);
                FTK_CHECK(1000.F == hdr.displayMasteringLuminance.max());
                FTK_CHECK(800.F == hdr.maxCLL);
                FTK_CHECK(300.F == hdr.maxFALL);
                av_frame_free(&frame);
            }
            // A mastering display without luminance keeps the default
            // rather than reading zero over zero, and SDR stays SDR.
            {
                AVFrame* frame = av_frame_alloc();
                AVMasteringDisplayMetadata* m = av_mastering_display_metadata_create_side_data(frame);
                m->has_primaries = 0;
                m->has_luminance = 0;
                HDRData hdr;
                ffmpeg::toHDRData(frame->side_data, frame->nb_side_data, AVCOL_TRC_BT709, hdr);
                const HDRData defaults;
                FTK_CHECK(HDR_EOTF::SDR == hdr.eotf);
                FTK_CHECK(defaults.displayMasteringLuminance == hdr.displayMasteringLuminance);
                FTK_CHECK(defaults.primaries == hdr.primaries);
                av_frame_free(&frame);
            }
        }

        void FFmpegTest::_hdrWrite()
        {
            // A picture said to be BT.2020 and PQ is written with BT.2020's
            // matrix, which the file says, and reads back the colors it
            // was given: with the matrix guessed from the size it was
            // BT.709's.
            auto writePlugin = _context->getSystem<WriteSystem>()->getPlugin<ffmpeg::WritePlugin>();
            const auto& codecs = writePlugin->getCodecs();
            if (std::find(codecs.begin(), codecs.end(), "ffv1") == codecs.end())
            {
                _print("Skipped: no FFV1 encoder");
                return;
            }
            const ftk::Size2I size(64, 32);
            const ftk::ImageInfo imageInfo(size, ftk::ImageType::RGB_U16);
            auto image = ftk::Image::create(imageInfo);
            const uint16_t color[3] = { 48000, 12000, 20000 };
            for (size_t i = 0; i < static_cast<size_t>(size.w) * size.h; ++i)
            {
                for (int c = 0; c < 3; ++c)
                {
                    reinterpret_cast<uint16_t*>(image->getData())[i * 3 + c] = color[c];
                }
            }
            IOInfo info;
            info.video.push_back(imageInfo);
            info.videoTime = OTIO_NS::TimeRange(
                OTIO_NS::RationalTime(0.0, 24.0),
                OTIO_NS::RationalTime(1.0, 24.0));
            info.tags["Color Primaries"] = "bt2020";
            info.tags["Color Transfer"] = "smpte2084";
            const auto check = [this, &size, &color](
                const ftk::Path& path,
                const std::string& name,
                int tolerance,
                ftk::ChromaLocation chromaLocation)
            {
                auto readPlugin = _context->getSystem<ReadSystem>()->getPlugin(path);
                {
                    IOOptions options;
                    options["FFmpeg/CommandLine"] = "Never";
                    options["FFmpeg/YUVToRGB"] = "0";
                    auto read = readPlugin->videoRead(path, options);
                    FTK_CHECK(read);
                    const IOInfo readInfo = read->getInfo().get();
                    const auto matrix = readInfo.tags.find("Color Matrix");
                    FTK_CHECK(matrix != readInfo.tags.end() && "bt2020nc" == matrix->second);
                    const auto data = read->readVideo(OTIO_NS::RationalTime(0.0, 24.0)).get();
                    FTK_CHECK(data.image);
                    if (data.image)
                    {
                        FTK_CHECK(ftk::YUVCoefficients::BT2020 == data.image->getInfo().yuvCoefficients);
                        FTK_CHECK(chromaLocation == data.image->getInfo().chromaLocation);
                        const uint16_t* yuv = reinterpret_cast<const uint16_t*>(data.image->getData());
                        const size_t luma = static_cast<size_t>(size.w) * size.h;
                        const size_t chroma = luma / 4;
                        const size_t c = static_cast<size_t>(size.h / 4) * (size.w / 2) + size.w / 4;
                        _print(ftk::Format("{0}: {1}, Y {2} Cb {3} Cr {4}").
                            arg(name).
                            arg(data.image->getInfo().type).
                            arg(yuv[luma / 2 + size.w / 2]).
                            arg(yuv[luma + c]).
                            arg(yuv[luma + chroma + c]));
                    }
                }
                IOOptions options;
                options["FFmpeg/CommandLine"] = "Never";
                options["FFmpeg/YUVToRGB"] = "1";
                auto read = readPlugin->videoRead(path, options);
                FTK_CHECK(read);
                const auto data = read->readVideo(OTIO_NS::RationalTime(0.0, 24.0)).get();
                FTK_CHECK(data.image);
                if (!data.image)
                {
                    return;
                }
                const auto& outInfo = data.image->getInfo();
                FTK_CHECK(16 == ftk::getBitDepth(outInfo.type));
                const int channels = ftk::getChannelCount(outInfo.type);
                const uint16_t* p = reinterpret_cast<const uint16_t*>(data.image->getData()) +
                    (static_cast<size_t>(size.h / 2) * size.w + size.w / 2) * channels;
                _print(ftk::Format("{0}: {1} {2} {3} written, {4} {5} {6} read").
                    arg(name).
                    arg(color[0]).arg(color[1]).arg(color[2]).
                    arg(p[0]).arg(p[1]).arg(p[2]));
                for (int c = 0; c < 3; ++c)
                {
                    FTK_CHECK(std::abs(static_cast<int>(p[c]) - static_cast<int>(color[c])) <= tolerance);
                }
            };
            {
                const ftk::Path path(ftk::fromFileSystem(_getTempDir() / "FFmpegHDRWriteTest.mkv"));
                {
                    IOOptions options;
                    options["FFmpeg/Codec"] = "ffv1";
                    options["FFmpeg/PixelFormat"] = "yuv420p10le";
                    auto write = writePlugin->write(path, info, options);
                    write->writeVideo(OTIO_NS::RationalTime(0.0, 24.0), image);
                    write->finish();
                }
                // Within two ten bit levels.
                check(path, "ffv1 yuv420p10le, BT.2020 PQ", 150, ftk::ChromaLocation::Left);
            }

            // The command line writer the same, and HDR10 from x265 with
            // its chroma on the top left luma sample, said in the stream.
            const auto encoders = ffmpeg_cmd::getEncoders(IOOptions(), nullptr);
            if (std::find(encoders.begin(), encoders.end(), "libx265") == encoders.end())
            {
                _print("Skipped: the FFmpeg command line has no x265 encoder");
                return;
            }
            const ftk::Path path(ftk::fromFileSystem(_getTempDir() / "FFmpegHDRWriteTest-cmd.mp4"));
            {
                IOOptions options;
                options["FFmpeg/WriteCommandLine"] = "1";
                options["FFmpeg/WritePreset"] = "H.265";
                options["FFmpeg/WriteArgs"] = "-pix_fmt yuv420p10le -x265-params log-level=error";
                auto write = writePlugin->write(path, info, options);
                write->writeVideo(OTIO_NS::RationalTime(0.0, 24.0), image);
                write->finish();
            }
            check(path, "Command line H.265, BT.2020 PQ", 600, ftk::ChromaLocation::TopLeft);
        }

        void FFmpegTest::_streamTags()
        {
            FTK_CHECK(isSourceTag("File/Format"));
            FTK_CHECK(isSourceTag("Video/Profile"));
            FTK_CHECK(isSourceTag("Audio/Bit Rate"));
            FTK_CHECK(!isSourceTag("title"));
            FTK_CHECK(!isSourceTag("Video"));

            // The details of the file and its video stream.
            const ftk::Path path(TLRENDER_SAMPLE_DATA, "Anamorphic.mov");
            auto readSystem = _context->getSystem<ReadSystem>();
            auto readPlugin = readSystem->getPlugin<ffmpeg::ReadPlugin>();
            if (!readPlugin)
            {
                _print("Skipped: no plugin reads the fixture");
                return;
            }
            const auto tag = [](const ftk::ImageTags& tags, const std::string& key)
            {
                const auto i = tags.find(key);
                return i != tags.end() ? i->second : std::string("<none>");
            };
            {
                auto read = readPlugin->videoRead(path);
                const IOInfo info = read->getInfo().get();
                FTK_CHECK("QuickTime / MOV" == tag(info.tags, "File/Format"));
                FTK_CHECK(0 == tag(info.tags, "File/Streams").find("video (prores)"));
                // How large the file is.
                FTK_CHECK(
                    getByteSizeLabel(std::filesystem::file_size(ftk::toFileSystem(path.get()))) ==
                    tag(info.tags, "File/Size"));
                FTK_CHECK("Proxy" == tag(info.tags, "Video/Profile"));
                FTK_CHECK("apco" == tag(info.tags, "Video/Codec Tag"));
                FTK_CHECK("Progressive" == tag(info.tags, "Video/Field Order"));
                // And each frame has them too.
                const auto data = read->readVideo(info.videoTime->start_time()).get();
                FTK_CHECK(data.image);
                FTK_CHECK("Proxy" == tag(data.image->getTags(), "Video/Profile"));
            }

            // What was read is not written into another file: the file
            // written has details of its own.
            auto writePlugin = _context->getSystem<WriteSystem>()->getPlugin<ffmpeg::WritePlugin>();
            const ftk::Path writePath(ftk::fromFileSystem(_getTempDir() / "FFmpegStreamTags.mov"));
            const ftk::ImageInfo imageInfo = writePlugin->getInfo(
                ftk::ImageInfo(16, 16, ftk::ImageType::RGB_U8));
            auto image = ftk::Image::create(imageInfo);
            image->zero();
            IOOptions options;
            options["FFmpeg/Codec"] = "mjpeg";
            try
            {
                write(
                    writePlugin,
                    image,
                    writePath,
                    imageInfo,
                    {
                        { "title", "title" },
                        { "File/Format", "fake" },
                        { "Video/Profile", "fake" }
                    },
                    OTIO_NS::RationalTime(1.0, 24.0),
                    options);
                auto read = readPlugin->videoRead(writePath);
                const IOInfo info = read->getInfo().get();
                FTK_CHECK("title" == tag(info.tags, "title"));
                FTK_CHECK("QuickTime / MOV" == tag(info.tags, "File/Format"));
                FTK_CHECK("fake" != tag(info.tags, "Video/Profile"));
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }
        }

        void FFmpegTest::_pulldown()
        {
            // Film with 3:2 pulldown kept in the timestamps, as a DVD
            // remuxed into MP4 has it: 23.976 frames a second, each lasting
            // three fields and then two, so the frames are 50 and 33
            // milliseconds apart in turn, and the stream's nominal rate is
            // the field rate, 59.94. The video starts a field and a half
            // in, which puts the frames at .6 and .4 of a tick, as in the
            // DVD this came from: rounded to the nearest tick, each pair
            // of frames landed on one tick and every other frame was lost.
            // Before that, the rate was the nominal one, the frame times
            // were taken at one rate and labelled with another, and a
            // seek in an open GOP landed past the frame asked for. Each of
            // the 120 frames is a flat level from its number,
            // 16 + (n mod 28) * 8, and made with:
            //
            //     ffmpeg -f lavfi -i "nullsrc=s=64x64:r=24000/1001:d=5.005,
            //         format=yuv420p,geq=lum='16+mod(N\\,28)*8':cb=128:cr=128"
            //         -vf "settb=1001/120000,setpts='floor(N*5/2)*2+3'"
            //         -fps_mode passthrough -enc_time_base 1001/120000
            //         -c:v mpeg2video -q:v 2 -g 12 -bf 2
            //         -video_track_timescale 16000 Pulldown.mp4
            //
            // Frame n is then shown at tick n + 1, and the first tick shows
            // the first frame. The last frame is decoded but not shown: the
            // container marks it so, and the movie ends at tick 120.
            const ftk::Path path(TLRENDER_SAMPLE_DATA, "Pulldown.mp4");
            auto readPlugin = _context->getSystem<ReadSystem>()->getPlugin(path);
            if (!readPlugin)
            {
                _print("Skipped: no plugin reads the fixture");
                return;
            }
            const int ticks = 120;
            const auto frameFor = [](int tick)
            {
                return std::max(tick - 1, 0);
            };
            const auto check = [this, &frameFor](
                const std::shared_ptr<IVideoRead>& read,
                const OTIO_NS::TimeRange& range,
                int tick)
            {
                const auto data = read->readVideo(
                    range.start_time() + OTIO_NS::RationalTime(tick, range.duration().rate())).get();
                FTK_CHECK(data.image);
                if (!data.image)
                {
                    _print(ftk::Format("Tick {0}: no image: {1}").
                        arg(tick).arg(read->getError()));
                    return;
                }
                // The first byte is luma: the reader hands YUV through.
                const int expected = 16 + (frameFor(tick) % 28) * 8;
                const int value = data.image->getData()[0];
                if (std::abs(value - expected) > 3)
                {
                    _print(ftk::Format("Tick {0}: level {1}, expected {2}").
                        arg(tick).arg(value).arg(expected));
                }
                FTK_CHECK(std::abs(value - expected) <= 3);
            };

            // The rate of the film, not of the fields, and every frame on
            // a tick of its own.
            OTIO_NS::TimeRange range;
            {
                auto read = readPlugin->videoRead(path);
                const IOInfo info = read->getInfo().get();
                FTK_CHECK(info.videoTime.has_value());
                if (!info.videoTime.has_value())
                {
                    return;
                }
                range = info.videoTime.value();
                _print(ftk::Format("Pulldown: {0} ticks at {1}").
                    arg(range.duration().value()).arg(range.duration().rate()));
                FTK_CHECK(std::abs(range.duration().rate() - 24000.0 / 1001.0) < 0.001);
                FTK_CHECK(ticks == static_cast<int>(range.duration().value()));
                for (int i = 0; i < ticks; ++i)
                {
                    check(read, range, i);
                }
            }

            // And the same frames after seeks, forward and back, and while
            // scrubbing: short steps either way, which walk on or seek,
            // and jumps.
            {
                auto read = readPlugin->videoRead(path);
                for (int i : { 60, 61, 62, 63, 64, 65, 90, 30, 31, 32, 33, 117, 118, 119, 5, 6, 1, 0 })
                {
                    check(read, range, i);
                }
                std::mt19937 random(1);
                int tick = ticks / 2;
                for (int i = 0; i < 300; ++i)
                {
                    const int r = random() % 10;
                    tick += r < 4 ? 1 + random() % 6 : r < 7 ? -1 - static_cast<int>(random() % 4) : 0;
                    if (r >= 7)
                    {
                        tick = random() % ticks;
                    }
                    tick = std::max(0, std::min(ticks - 1, tick));
                    check(read, range, tick);
                }
            }
        }

        void FFmpegTest::_droppedFrames()
        {
            // A movie that skips frames, as a phone's or a screen
            // recording does: 101 frames at 30 a second over 110 ticks,
            // one missing after every ten. Each frame is a flat level from
            // its number, 16 + (n mod 28) * 8, and made with:
            //
            //     ffmpeg -f lavfi -i "nullsrc=s=64x64:r=30:d=3.334,
            //         format=yuv420p,geq=lum='16+mod(N\,28)*8':cb=128:cr=128"
            //         -vf "settb=1/30,setpts='N+floor(N/10)'"
            //         -fps_mode passthrough -enc_time_base 1/30
            //         -c:v libx264 -g 15 -bf 2 -preset fast -crf 10
            //         -video_track_timescale 30 DroppedFrames.mp4
            //
            // Read straight through, the reader handed out the next frame
            // for each tick and ran a tick further ahead at every gap,
            // while a seek found frames by their times: playing and
            // scrubbing showed different frames for the same tick, and
            // the picture drifted from the sound. And the length was the
            // count of frames, which cut off the end.
            const ftk::Path path(TLRENDER_SAMPLE_DATA, "DroppedFrames.mp4");
            auto readPlugin = _context->getSystem<ReadSystem>()->getPlugin(path);
            if (!readPlugin)
            {
                _print("Skipped: no plugin reads the fixture");
                return;
            }
            constexpr int frames = 101;
            const int ticks = 110;
            // The frame for a tick is the first at or after it.
            const auto frameFor = [](int tick)
            {
                for (int n = 0; n < frames; ++n)
                {
                    if (n + n / 10 >= tick)
                    {
                        return n;
                    }
                }
                return frames - 1;
            };
            const auto check = [this, &frameFor](
                const std::shared_ptr<IVideoRead>& read,
                int tick)
            {
                const auto data = read->readVideo(OTIO_NS::RationalTime(tick, 30.0)).get();
                FTK_CHECK(data.image);
                if (!data.image)
                {
                    _print(ftk::Format("Tick {0}: no image: {1}").
                        arg(tick).arg(read->getError()));
                    return;
                }
                const int expected = 16 + (frameFor(tick) % 28) * 8;
                const int value = data.image->getData()[0];
                if (std::abs(value - expected) > 3)
                {
                    _print(ftk::Format("Tick {0}: level {1}, expected {2}").
                        arg(tick).arg(value).arg(expected));
                }
                FTK_CHECK(std::abs(value - expected) <= 3);
            };

            {
                auto read = readPlugin->videoRead(path);
                const IOInfo info = read->getInfo().get();
                FTK_CHECK(info.videoTime.has_value());
                if (!info.videoTime.has_value())
                {
                    return;
                }
                FTK_CHECK(30.0 == info.videoTime->duration().rate());
                FTK_CHECK(ticks == static_cast<int>(info.videoTime->duration().value()));
                for (int i = 0; i < ticks; ++i)
                {
                    check(read, i);
                }
            }
            {
                auto read = readPlugin->videoRead(path);
                for (int i : { 50, 51, 52, 53, 54, 55, 20, 21, 22, 23, 9, 10, 11, 100, 101, 102, 3 })
                {
                    check(read, i);
                }
                std::mt19937 random(1);
                int tick = ticks / 2;
                for (int i = 0; i < 300; ++i)
                {
                    const int r = random() % 10;
                    tick += r < 4 ? 1 + random() % 6 : r < 7 ? -1 - static_cast<int>(random() % 4) : 0;
                    if (r >= 7)
                    {
                        tick = random() % ticks;
                    }
                    tick = std::max(0, std::min(ticks - 1, tick));
                    check(read, tick);
                }
            }
        }

        void FFmpegTest::_findCommand()
        {
            // What the settings show a person about whether they have the
            // command at all (DJV #893): where it was found, or nothing.
            FTK_CHECK(ffmpeg_cmd::findCommand(std::string()).empty());
            FTK_CHECK(ffmpeg_cmd::findCommand(
                "tl-no-such-command-9a3f").empty());
            FTK_CHECK(ffmpeg_cmd::findCommand(
                ftk::fromFileSystem(_getTempDir() / "no-such-command")).empty());

            // A command the machine has: found, and found somewhere.
#if defined(_WIN32)
            const std::string name = "cmd";
#else // _WIN32
            const std::string name = "sh";
#endif // _WIN32
            const std::string found = ffmpeg_cmd::findCommand(name);
            _print(ftk::Format("Found \"{0}\": \"{1}\"").arg(name).arg(found));
            FTK_CHECK(!found.empty());
            // Given a location of its own, that location is what comes back.
            FTK_CHECK(found == ffmpeg_cmd::findCommand(found));

            // The paths in the options are taken whole, spaces and all.
            {
                IOOptions options;
                options["FFmpeg/FFmpegPath"] = "C:/Program Files/ffmpeg/bin/ffmpeg.exe";
                options["FFmpeg/FFprobePath"] = "/Applications/My Tools/ffprobe";
                const ffmpeg_cmd::Options value(options);
                FTK_CHECK("C:/Program Files/ffmpeg/bin/ffmpeg.exe" == value.ffmpegPath);
                FTK_CHECK("/Applications/My Tools/ffprobe" == value.ffprobePath);
                FTK_CHECK(options == value.getIOOptions());
            }
        }

        void FFmpegTest::_commandLine()
        {
            // The library and the command line read the same file, so they
            // have to say the same things about it. They are one plugin now
            // and which of them answers is decided per file, so a reader
            // cannot tell which it got -- and the two disagreeing is what the
            // last two bugs here were.
            if (ffmpeg_cmd::getVersion(IOOptions(), nullptr).empty())
            {
                _print("Skipped: no FFmpeg command line to compare against");
                return;
            }
            auto readSystem = _context->getSystem<ReadSystem>();
            auto writeSystem = _context->getSystem<WriteSystem>();
            {
                // System information says which ffmpeg both read and write:
                // the command line presets write with it too.
                const std::string cmd =
                    "(command line " + ffmpeg_cmd::getVersion(IOOptions(), nullptr) + ")";
                const std::string readInfo =
                    readSystem->getPlugin<ffmpeg::ReadPlugin>()->getPluginInfo();
                const std::string writeInfo =
                    writeSystem->getPlugin<ffmpeg::WritePlugin>()->getPluginInfo();
                _print(readInfo);
                _print(writeInfo);
                FTK_CHECK(readInfo.find(cmd) != std::string::npos);
                FTK_CHECK(writeInfo.find(cmd) != std::string::npos);
            }
            const ftk::Path path(
                ftk::fromFileSystem(_getTempDir() / "FFmpegCommandLineTest.mov"));
            auto readPlugin = readSystem->getPlugin(path);
            auto writePlugin = writeSystem->getPlugin(path);
            if (!readPlugin || !writePlugin)
            {
                _print("Skipped: no plugin reads or writes the fixture");
                return;
            }

            const ftk::ImageInfo imageInfo(16, 16, ftk::ImageType::RGB_U8);
            IOInfo info;
            info.video.push_back(imageInfo);
            info.videoTime = OTIO_NS::TimeRange(
                OTIO_NS::RationalTime(0.0, 24.0),
                OTIO_NS::RationalTime(24.0, 24.0));
            {
                IOOptions writeOptions;
                writeOptions["FFmpeg/Codec"] = "mjpeg";
                auto write = writePlugin->write(path, info, writeOptions);
                for (int i = 0; i < 24; ++i)
                {
                    write->writeVideo(
                        OTIO_NS::RationalTime(i, 24.0),
                        ftk::Image::create(imageInfo));
                }
                write->finish();
            }

            const auto read = [this, readPlugin, path](const std::string& which)
                {
                    IOOptions options;
                    options["FFmpeg/CommandLine"] = which;
                    auto reader = readPlugin->videoRead(path, options);
                    FTK_CHECK(reader);
                    return reader->getInfo().get();
                };
            const IOInfo library = read("Never");
            const IOInfo command = read("Always");

            _print(ftk::Format("Library: {0} {1}").
                arg(library.videoTime->start_time().value()).
                arg(library.videoTime->duration().value()));
            _print(ftk::Format("Command line: {0} {1}").
                arg(command.videoTime->start_time().value()).
                arg(command.videoTime->duration().value()));

            FTK_CHECK(library.videoTime.has_value());
            FTK_CHECK(command.videoTime.has_value());
            FTK_CHECK(library.videoTime->duration().rate() ==
                command.videoTime->duration().rate());
            FTK_CHECK(library.videoTime->start_time() ==
                command.videoTime->start_time());
            FTK_CHECK(library.videoTime->duration() ==
                command.videoTime->duration());
            FTK_CHECK(!library.video.empty() && !command.video.empty());
            FTK_CHECK(library.video[0].size == command.video[0].size);

            // The timeline creates its readers through the memory overload
            // with an empty vector, so the fallback has to apply there too.
            {
                IOOptions options;
                options["FFmpeg/CommandLine"] = "Always";
                auto videoReader = readPlugin->videoRead(path, {}, options);
                FTK_CHECK(std::dynamic_pointer_cast<ffmpeg_cmd::VideoRead>(
                    videoReader));
                auto audioReader = readPlugin->audioRead(path, {}, options);
                FTK_CHECK(std::dynamic_pointer_cast<ffmpeg_cmd::AudioRead>(
                    audioReader));
            }

            // Memory with a disk address -- media stored in a bundle --
            // reaches the command line through the subfile protocol. The
            // fixture is the movie inside a padded container file, the way
            // an OTIOZ bundle holds it, and the proof is the command line
            // reading the same information out of the byte range as it
            // reads from the file itself.
            {
                const ftk::Path bundlePath(
                    ftk::fromFileSystem(_getTempDir() / "FFmpegSubfileTest.bin"));
                const size_t offset = 128;
                std::vector<uint8_t> bundleData;
                {
                    auto io = ftk::FileIO::create(
                        ftk::toFileSystem(path.get()), ftk::FileMode::Read);
                    bundleData.resize(offset + io->getSize());
                    io->read(bundleData.data() + offset, io->getSize());
                }
                {
                    auto io = ftk::FileIO::create(
                        ftk::toFileSystem(bundlePath.get()), ftk::FileMode::Write);
                    io->write(bundleData.data(), bundleData.size());
                }
                ftk::MemFile memFile(
                    nullptr,
                    bundleData.data() + offset,
                    bundleData.size() - offset);
                memFile.path = bundlePath.get();
                memFile.offset = offset;

                IOOptions options;
                options["FFmpeg/CommandLine"] = "Always";
                auto reader = readPlugin->videoRead(path, { memFile }, options);
                FTK_CHECK(std::dynamic_pointer_cast<ffmpeg_cmd::VideoRead>(
                    reader));
                const IOInfo subfileInfo = reader->getInfo().get();
                FTK_CHECK(subfileInfo.videoTime.has_value());
                FTK_CHECK(subfileInfo.videoTime == command.videoTime);
                FTK_CHECK(!subfileInfo.video.empty());
                FTK_CHECK(subfileInfo.video[0].size == command.video[0].size);

                // And a frame decodes: the information came from ffprobe,
                // the pixels come from ffmpeg, and both have to read the
                // range.
                const VideoData videoData = reader->readVideo(
                    OTIO_NS::RationalTime(0.0, 24.0)).get();
                FTK_CHECK(videoData.image);
                if (videoData.image)
                {
                    FTK_CHECK(videoData.image->getSize() ==
                        command.video[0].size);
                }

                // Memory with no disk address stays with the library.
                ftk::MemFile plainMemFile(
                    nullptr,
                    bundleData.data() + offset,
                    bundleData.size() - offset);
                auto plainReader = readPlugin->videoRead(
                    path, { plainMemFile }, options);
                FTK_CHECK(!std::dynamic_pointer_cast<ffmpeg_cmd::VideoRead>(
                    plainReader));
            }

            // Writing through the command line finishes however much ffmpeg
            // writes to its standard error. Unread, the pipe filled and
            // ffmpeg stopped reading its input, so the writer blocked for
            // good; the pipe is only 4096 bytes on Windows, where the
            // progress output alone was enough. The log is turned up here to
            // fill a larger pipe too, and the write runs on a thread so a
            // hang fails the test instead of stopping it.
            {
                const ftk::Path writePath(
                    ftk::fromFileSystem(_getTempDir() / "FFmpegCommandLineWrite.mp4"));
                const ftk::ImageInfo writeImageInfo(32, 32, ftk::ImageType::RGB_U8);
                const int frames = 240;
                IOInfo writeInfo;
                writeInfo.video.push_back(writeImageInfo);
                writeInfo.videoTime = OTIO_NS::TimeRange(
                    OTIO_NS::RationalTime(0.0, 24.0),
                    OTIO_NS::RationalTime(frames, 24.0));
                IOOptions writeOptions;
                writeOptions["FFmpeg/WriteCommandLine"] = "1";
                writeOptions["FFmpeg/WriteArgs"] =
                    "-loglevel trace -stats_period 0.001 -codec:v mpeg4";
                auto writePlugin2 = writeSystem->getPlugin(writePath);
                FTK_CHECK(writePlugin2);
                if (writePlugin2)
                {
                    auto promise = std::make_shared<std::promise<bool> >();
                    auto future = promise->get_future();
                    std::thread(
                        [writePlugin2, writePath, writeInfo, writeOptions,
                            writeImageInfo, promise]
                        {
                            bool out = false;
                            try
                            {
                                auto write = writePlugin2->write(
                                    writePath, writeInfo, writeOptions);
                                for (int i = 0; i < frames; ++i)
                                {
                                    write->writeVideo(
                                        OTIO_NS::RationalTime(i, 24.0),
                                        ftk::Image::create(writeImageInfo));
                                }
                                write->finish();
                                // The command line wrote it, not the
                                // library, which has no such pipe.
                                out = std::dynamic_pointer_cast<ffmpeg_cmd::Write>(
                                    write) != nullptr;
                            }
                            catch (const std::exception&)
                            {}
                            promise->set_value(out);
                        }).detach();
                    const bool done =
                        future.wait_for(std::chrono::seconds(60)) ==
                        std::future_status::ready;
                    FTK_CHECK(done);
                    if (done)
                    {
                        FTK_CHECK(future.get());
                        auto reader = readPlugin->videoRead(writePath, IOOptions());
                        FTK_CHECK(reader);
                        const IOInfo writtenInfo = reader->getInfo().get();
                        FTK_CHECK(writtenInfo.videoTime.has_value());
                        FTK_CHECK(!writtenInfo.video.empty() &&
                            writtenInfo.video[0].size == writeImageInfo.size);
                    }
                }
            }
        }

        void FFmpegTest::write(
            const std::shared_ptr<IWritePlugin>& plugin,
            const std::shared_ptr<ftk::Image>& image,
            const ftk::Path& path,
            const ftk::ImageInfo& imageInfo,
            const ftk::ImageTags& tags,
            const OTIO_NS::RationalTime& duration,
            const IOOptions& options)
        {
            IOInfo info;
            info.video.push_back(imageInfo);
            info.videoTime = OTIO_NS::TimeRange(OTIO_NS::RationalTime(0.0, 24.0), duration);
            info.tags = tags;
            auto write = plugin->write(path, info, options);
            for (size_t i = 0; i < static_cast<size_t>(duration.value()); ++i)
            {
                write->writeVideo(OTIO_NS::RationalTime(i, 24.0), image);
            }
            write->finish();
        }

        void FFmpegTest::read(
            const std::shared_ptr<IReadPlugin>& plugin,
            const std::shared_ptr<ftk::Image>& image,
            const ftk::Path& path,
            bool memoryIO,
            const ftk::ImageTags& tags,
            const OTIO_NS::RationalTime& duration,
            const IOOptions& options)
        {
            std::vector<uint8_t> memoryData;
            std::vector<ftk::MemFile> memory;
            std::shared_ptr<IVideoRead> read;
            if (memoryIO)
            {
                auto fileIO = ftk::FileIO::create(path.get(), ftk::FileMode::Read);
                memoryData.resize(fileIO->getSize());
                fileIO->read(memoryData.data(), memoryData.size());
                memory.push_back(ftk::MemFile(nullptr, memoryData.data(), memoryData.size()));
                read = plugin->videoRead(path, memory, options);
            }
            else
            {
                read = plugin->videoRead(path, options);
            }
            const auto ioInfo = read->getInfo().get();
            FTK_CHECK(!ioInfo.video.empty());
            for (size_t i = 0; i < static_cast<size_t>(duration.value()); ++i)
            {
                const auto videoData = read->readVideo(OTIO_NS::RationalTime(i, 24.0)).get();
                FTK_CHECK(videoData.image);
                FTK_CHECK(videoData.image->getSize() == image->getSize());
                const auto frameTags = videoData.image->getTags();
                for (const auto& j : tags)
                {
                    const auto k = frameTags.find(j.first);
                    FTK_CHECK(k != frameTags.end());
                    FTK_CHECK(k->second == j.second);
                }
            }
            for (size_t i = 0; i < static_cast<size_t>(duration.value()); ++i)
            {
                const auto videoData = read->readVideo(OTIO_NS::RationalTime(i, 24.0)).get();
            }
        }

        void FFmpegTest::readError(
            const std::shared_ptr<IReadPlugin>& plugin,
            const std::shared_ptr<ftk::Image>& image,
            const ftk::Path& path,
            bool memoryIO,
            const IOOptions& options)
        {
            {
                auto fileIO = ftk::FileIO::create(path.get(), ftk::FileMode::Read);
                const size_t size = fileIO->getSize();
                fileIO.reset();
                ftk::truncateFile(path.get(), size / 2);
            }
            std::vector<uint8_t> memoryData;
            std::vector<ftk::MemFile> memory;
            if (memoryIO)
            {
                auto fileIO = ftk::FileIO::create(path.get(), ftk::FileMode::Read);
                memoryData.resize(fileIO->getSize());
                fileIO->read(memoryData.data(), memoryData.size());
                memory.push_back(ftk::MemFile(nullptr, memoryData.data(), memoryData.size()));
            }
            auto read = plugin->videoRead(path, memory, options);
            // This previously hung on truncated files (suspected cause:
            // the avIOBufferSeek() whence/return bug, since fixed). Use
            // a watchdog rather than a bare get() so a regression fails
            // the test instead of hanging the suite. Any result --
            // including empty -- is acceptable; completing is what
            // matters.
            auto future = read->readVideo(OTIO_NS::RationalTime(0.0, 24.0));
            if (future.wait_for(std::chrono::seconds(30)) !=
                std::future_status::ready)
            {
                throw std::runtime_error(
                    "Timeout reading a truncated file");
            }
            const auto videoData = future.get();
            // The truncated file must record a queryable error;
            // silently returning empty data is not acceptable.
            if (read->getError().empty() || 0 == read->getErrorCount())
            {
                throw std::runtime_error(
                    "Expected an error reading a truncated file");
            }
        }

        void FFmpegTest::_io()
        {
            auto readSystem = _context->getSystem<ReadSystem>();
            auto readPlugin = readSystem->getPlugin<ffmpeg::ReadPlugin>();
            auto writeSystem = _context->getSystem<WriteSystem>();
            auto writePlugin = writeSystem->getPlugin<ffmpeg::WritePlugin>();

            const ftk::ImageTags tags =
            {
                { "artist", "artist" },
                { "comment", "comment" },
                { "title", "title" }
            };
            const std::vector<std::string> fileNames =
            {
                "FFmpegTest",
                "大平原"
            };
            const std::vector<bool> memoryIOList =
            {
                false,
                true
            };
            const std::vector<ftk::Size2I> sizes =
            {
                // Large enough to encode as more than one macroblock, which
                // is what distinguishes this from the small size below.
                // Every pixel here is encoded and decoded again for each
                // pixel type and option, so the resolution sets how long
                // this test takes.
                ftk::Size2I(160, 120),
                ftk::Size2I(80, 60),
                ftk::Size2I(0, 0)
            };
            const std::vector<std::pair<std::string, std::string> > options =
            {
                { "FFmpeg/YUVToRGB", "1" },
                { "FFmpeg/ThreadCount", "1" },
                { "FFmpeg/RequestTimeout", "1" },
                { "FFmpeg/VideoBufferSize", "1" },
                { "FFmpeg/AudioBufferSize", "1/1" },
                { "FFmpeg/Codec", "mjpeg" },
                // Not v410: FFmpeg 9 removed its encoder, and the row only
                // logged the failure to find one.
                { "FFmpeg/Codec", "v210" }
            };

            for (const auto& fileName : fileNames)
            {
                for (const bool memoryIO : memoryIOList)
                {
                    for (const auto& size : sizes)
                    {
                        for (const auto pixelType : ftk::getImageTypeEnums())
                        {
                            for (const auto& option : options)
                            {
                                IOOptions options;
                                // The writer intentionally has no default
                                // video codec, so every row needs one;
                                // rows that test a codec override it.
                                options["FFmpeg/Codec"] = "mjpeg";
                                options[option.first] = option.second;
                                const std::string codec = options["FFmpeg/Codec"];
                                // MP4 cannot tag the uncompressed v210
                                // codec; it requires MOV.
                                const std::string extension =
                                    "v210" == codec ?
                                    ".mov" :
                                    ".mp4";
                                const auto imageInfo = writePlugin->getInfo(ftk::ImageInfo(size, pixelType));
                                if (imageInfo.isValid())
                                {
                                    ftk::Path path;
                                    {
                                        std::stringstream ss;
                                        ss << fileName << ' ' << size << ' ' <<
                                            pixelType << ' ' << codec << extension;
                                        _print(ss.str());
                                        path = ftk::Path(ftk::fromFileSystem(_getTempDir() / ss.str()));
                                    }
                                    auto image = ftk::Image::create(imageInfo);
                                    image->zero();
                                    image->setTags(tags);
                                    const OTIO_NS::RationalTime duration(24.0, 24.0);
                                    try
                                    {
                                        write(writePlugin, image, path, imageInfo, tags, duration, options);
                                        read(readPlugin, image, path, memoryIO, tags, duration, options);
                                        readError(readPlugin, image, path, memoryIO, options);
                                    }
                                    catch (const std::exception& e)
                                    {
                                        _error(e.what());
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }

        void FFmpegTest::_convert()
        {
            // Round-trip known colors through the writer and back through the
            // reader, then check the pixels. Stripes, invariant under the
            // reader's y-mirror, rather than a zeroed image: black survives
            // every color bug. The configurations cover the matrix taken for a
            // file's size (BT.601 for standard definition, BT.709 above), the
            // full range JPEG pixel formats, and the pixel formats the presets
            // choose. The tolerance sits above codec rounding on a flat stripe
            // and below a wrong matrix, which moves a primary by a tenth.
            auto readSystem = _context->getSystem<ReadSystem>();
            auto readPlugin = readSystem->getPlugin<ffmpeg::ReadPlugin>();
            auto writeSystem = _context->getSystem<WriteSystem>();
            auto writePlugin = writeSystem->getPlugin<ffmpeg::WritePlugin>();

            // Expected stripe colors, full-range RGB (16-bit). Primaries near
            // saturation plus near-black and near-white exercise the matrix and
            // the limited/full range handling.
            const std::array<std::array<uint16_t, 3>, 6> stripes =
            {{
                {{ 60000,  2000,  2000 }},  // red
                {{  2000, 60000,  2000 }},  // green
                {{  2000,  2000, 60000 }},  // blue
                {{ 32768, 32768, 32768 }},  // mid gray
                {{  4000,  4000,  4000 }},  // near black
                {{ 61000, 61000, 61000 }}   // near white
            }};

            // Sample a pixel as normalized [0,1] RGB, tolerating whatever bit
            // depth the conversion produced (8- or 16-bit RGB).
            auto sample = [](
                const std::shared_ptr<ftk::Image>& img,
                int x, int y) -> std::array<float, 3>
            {
                const int w = img->getSize().w;
                const uint8_t* const d = img->getData();
                std::array<float, 3> out = {{ 0.f, 0.f, 0.f }};
                switch (img->getInfo().type)
                {
                case ftk::ImageType::RGB_U16:
                {
                    const uint16_t* const px =
                        reinterpret_cast<const uint16_t*>(d) +
                        (static_cast<size_t>(y) * w + x) * 3;
                    for (int c = 0; c < 3; ++c) out[c] = px[c] / 65535.f;
                    break;
                }
                case ftk::ImageType::RGB_U8:
                {
                    const uint8_t* const px =
                        d + (static_cast<size_t>(y) * w + x) * 3;
                    for (int c = 0; c < 3; ++c) out[c] = px[c] / 255.f;
                    break;
                }
                default: break;
                }
                return out;
            };

            auto createImage = [&stripes](const ftk::Size2I& size)
            {
                auto image = ftk::Image::create(ftk::ImageInfo(size, ftk::ImageType::RGB_U16));
                const int stripeW = size.w / static_cast<int>(stripes.size());
                uint16_t* p = reinterpret_cast<uint16_t*>(image->getData());
                for (int y = 0; y < size.h; ++y)
                {
                    for (int x = 0; x < size.w; ++x)
                    {
                        const size_t s = std::min<size_t>(
                            x / stripeW, stripes.size() - 1);
                        *p++ = stripes[s][0];
                        *p++ = stripes[s][1];
                        *p++ = stripes[s][2];
                    }
                }
                return image;
            };

            if (!writePlugin->getInfo(ftk::ImageInfo(ftk::Size2I(360, 240), ftk::ImageType::RGB_U16)).isValid())
            {
                _print("_convert: writer does not support RGB_U16; skipping");
                return;
            }

            struct Config
            {
                std::string codec;
                std::string pixelFormat;
                ftk::Size2I size;
                bool yuv = true;
                ftk::YUVCoefficients yuvCoefficients = ftk::YUVCoefficients::REC709;
                ftk::VideoLevels videoLevels = ftk::VideoLevels::LegalRange;
                float tolerance = .03F;
            };
            const std::vector<Config> configs =
            {
                { "mjpeg", "", ftk::Size2I(360, 240), true,
                    ftk::YUVCoefficients::BT601, ftk::VideoLevels::FullRange, .03F },
                // JPEG is BT.601 whatever the size.
                { "mjpeg", "", ftk::Size2I(1280, 720), true,
                    ftk::YUVCoefficients::BT601, ftk::VideoLevels::FullRange, .03F },
                { "ffv1", "best", ftk::Size2I(360, 240), false,
                    ftk::YUVCoefficients::REC709, ftk::VideoLevels::FullRange, .002F },
                { "prores_ks", "yuv422p10le", ftk::Size2I(1280, 720), true,
                    ftk::YUVCoefficients::REC709, ftk::VideoLevels::LegalRange, .03F },
                { "prores_ks", "yuv444p10le", ftk::Size2I(360, 240), true,
                    ftk::YUVCoefficients::BT601, ftk::VideoLevels::LegalRange, .03F },
                // APV, where OpenAPV was built: skipped like any other
                // codec this FFmpeg has no encoder for.
                { "liboapv", "yuv422p10le", ftk::Size2I(1280, 720), true,
                    ftk::YUVCoefficients::REC709, ftk::VideoLevels::LegalRange, .03F },
                { "liboapv", "yuv444p10le", ftk::Size2I(360, 240), true,
                    ftk::YUVCoefficients::BT601, ftk::VideoLevels::LegalRange, .03F }
            };
            const ftk::Path path(ftk::fromFileSystem(_getTempDir() / "FFmpegConvertTest.mov"));
            for (const auto& config : configs)
            {
                const std::string name = ftk::Format("{0} {1} {2}x{3}").
                    arg(config.codec).
                    arg(config.pixelFormat).
                    arg(config.size.w).
                    arg(config.size.h);
                if (!avcodec_find_encoder_by_name(config.codec.c_str()))
                {
                    _print(ftk::Format("_convert: no {0} encoder; skipping").arg(config.codec));
                    continue;
                }
                try
                {
                    const auto image = createImage(config.size);
                    IOInfo info;
                    info.video.push_back(image->getInfo());
                    info.videoTime = OTIO_NS::TimeRange(
                        OTIO_NS::RationalTime(0.0, 24.0),
                        OTIO_NS::RationalTime(1.0, 24.0));
                    {
                        IOOptions writeOptions;
                        writeOptions["FFmpeg/Codec"] = config.codec;
                        if (!config.pixelFormat.empty())
                        {
                            writeOptions["FFmpeg/PixelFormat"] = config.pixelFormat;
                        }
                        auto write = writePlugin->write(path, info, writeOptions);
                        write->writeVideo(OTIO_NS::RationalTime(0.0, 24.0), image);
                        write->finish();
                    }

                    // What the display is told about the pixels, when they
                    // are handed to it as YUV.
                    if (config.yuv)
                    {
                        auto read = readPlugin->videoRead(path, IOOptions());
                        const auto ioInfo = read->getInfo().get();
                        FTK_CHECK(!ioInfo.video.empty());
                        if (ioInfo.video[0].yuvCoefficients != config.yuvCoefficients)
                        {
                            _fail(ftk::Format("{0}: YUV coefficients {1}, expected {2}").
                                arg(name).
                                arg(ioInfo.video[0].yuvCoefficients).
                                arg(config.yuvCoefficients));
                        }
                        if (ioInfo.video[0].videoLevels != config.videoLevels)
                        {
                            _fail(ftk::Format("{0}: video levels {1}, expected {2}").
                                arg(name).
                                arg(ioInfo.video[0].videoLevels).
                                arg(config.videoLevels));
                        }
                    }

                    // The pixels, converted to RGB by the reader.
                    IOOptions readOptions;
                    readOptions["FFmpeg/YUVToRGB"] = "1";
                    auto read = readPlugin->videoRead(path, readOptions);
                    const auto videoData =
                        read->readVideo(OTIO_NS::RationalTime(0.0, 24.0)).get();
                    FTK_CHECK(videoData.image);
                    const ftk::ImageType type = videoData.image->getInfo().type;
                    if (type != ftk::ImageType::RGB_U16 &&
                        type != ftk::ImageType::RGB_U8)
                    {
                        _fail(ftk::Format("{0}: unexpected output type {1}").arg(name).arg(type));
                        continue;
                    }
                    const int stripeW = config.size.w / static_cast<int>(stripes.size());
                    const int yMid = videoData.image->getSize().h / 2;
                    for (size_t i = 0; i < stripes.size(); ++i)
                    {
                        const int xMid = static_cast<int>(i) * stripeW + stripeW / 2;
                        const auto got = sample(videoData.image, xMid, yMid);
                        for (int c = 0; c < 3; ++c)
                        {
                            const float want = stripes[i][c] / 65535.f;
                            if (std::fabs(got[c] - want) > config.tolerance)
                            {
                                std::stringstream ss;
                                ss << name << ": stripe " << i << " channel " << c <<
                                    ": expected " << want << " got " << got[c];
                                _fail(ss.str());
                            }
                        }
                    }
                }
                catch (const std::exception& e)
                {
                    _error(name + ": " + e.what());
                }
            }

            // A size the pixel format's chroma does not divide is refused
            // before anything is written, with the size in the message.
            if (avcodec_find_encoder_by_name("mjpeg"))
            {
                const auto image = createImage(ftk::Size2I(361, 240));
                IOInfo info;
                info.video.push_back(image->getInfo());
                info.videoTime = OTIO_NS::TimeRange(
                    OTIO_NS::RationalTime(0.0, 24.0),
                    OTIO_NS::RationalTime(1.0, 24.0));
                IOOptions writeOptions;
                writeOptions["FFmpeg/Codec"] = "mjpeg";
                std::string message;
                try
                {
                    writePlugin->write(path, info, writeOptions);
                }
                catch (const std::exception& e)
                {
                    message = e.what();
                }
                _print(ftk::Format("_convert: odd size: {0}").arg(message));
                FTK_CHECK(message.find("361x240") != std::string::npos);
            }
        }

        namespace
        {
            // Deterministic 440Hz sine, amplitude .5, S16 interleaved. The
            // sample offset keeps the phase continuous across chunks so the
            // written signal is identical no matter how it is chunked.
            std::shared_ptr<Audio> makeSine(
                const AudioInfo& info,
                size_t sampleCount,
                size_t sampleOffset)
            {
                auto out = Audio::create(info, sampleCount);
                int16_t* data = reinterpret_cast<int16_t*>(out->getData());
                const double pi = 3.14159265358979323846;
                for (size_t i = 0; i < sampleCount; ++i)
                {
                    const double t = (sampleOffset + i) /
                        static_cast<double>(info.sampleRate);
                    const int16_t v = static_cast<int16_t>(
                        std::sin(2.0 * pi * 440.0 * t) * .5 * 32767.0);
                    for (int c = 0; c < info.channelCount; ++c)
                    {
                        *data++ = v;
                    }
                }
                return out;
            }
        }

        void FFmpegTest::_audio()
        {
            // Exercise the audio write path: a lossless PCM round trip that
            // must be sample-accurate, a lossy round trip with the container
            // default codec (checking structure and signal energy), error
            // handling for a bad codec name, and graceful skipping when the
            // container cannot hold audio.
            auto readSystem = _context->getSystem<ReadSystem>();
            auto readPlugin = readSystem->getPlugin<ffmpeg::ReadPlugin>();
            auto writeSystem = _context->getSystem<WriteSystem>();
            auto writePlugin = writeSystem->getPlugin<ffmpeg::WritePlugin>();

            const AudioInfo audioInfo(2, AudioType::S16, 44100);
            const size_t sampleCount = 66150; // 1.5 seconds
            const size_t frameCount = 36;     // 1.5 seconds at 24 FPS
            const auto imageInfo = writePlugin->getInfo(
                ftk::ImageInfo(ftk::Size2I(80, 60), ftk::ImageType::RGB_U8));
            auto image = ftk::Image::create(imageInfo);
            image->zero();

            // Write a movie with video and audio, interleaving one second
            // audio chunks with the video frames like BakeApp. The final
            // chunk is a half second to exercise trimming and the encoder
            // FIFO flush.
            auto writeMovie = [&](const ftk::Path& path, const IOOptions& options)
            {
                IOInfo info;
                info.video.push_back(imageInfo);
                info.videoTime = OTIO_NS::TimeRange(
                    OTIO_NS::RationalTime(0.0, 24.0),
                    OTIO_NS::RationalTime(
                        static_cast<double>(frameCount), 24.0));
                info.audio = audioInfo;
                info.audioTime = OTIO_NS::TimeRange(
                    OTIO_NS::RationalTime(0.0, audioInfo.sampleRate),
                    OTIO_NS::RationalTime(
                        static_cast<double>(sampleCount),
                        audioInfo.sampleRate));
                auto write = writePlugin->write(path, info, options);
                size_t samplesWritten = 0;
                for (size_t frame = 0; frame < frameCount; ++frame)
                {
                    write->writeVideo(
                        OTIO_NS::RationalTime(
                            static_cast<double>(frame), 24.0),
                        image);
                    const double videoSeconds = (frame + 1) / 24.0;
                    while (samplesWritten < sampleCount &&
                        samplesWritten < static_cast<size_t>(
                            videoSeconds * audioInfo.sampleRate))
                    {
                        const size_t chunk = std::min<size_t>(
                            audioInfo.sampleRate,
                            sampleCount - samplesWritten);
                        write->writeAudio(
                            OTIO_NS::TimeRange(
                                OTIO_NS::RationalTime(
                                    static_cast<double>(samplesWritten),
                                    audioInfo.sampleRate),
                                OTIO_NS::RationalTime(
                                    static_cast<double>(chunk),
                                    audioInfo.sampleRate)),
                            makeSine(audioInfo, chunk, samplesWritten));
                        samplesWritten += chunk;
                    }
                }
                write->finish();
                // finish() is idempotent; a second call is a no-op.
                write->finish();
            };

            // Lossless round trip: PCM audio must survive sample-exactly,
            // proving the resampler, FIFO chunking, flush, and pts handling
            // do not drop, duplicate, or reorder samples.
            try
            {
                _print("_audio: PCM round trip");
                const ftk::Path path(
                    ftk::fromFileSystem(_getTempDir() / "FFmpegAudioPCM.mov"));
                IOOptions options;
                options["FFmpeg/Codec"] = "mjpeg";
                options["FFmpeg/AudioCodec"] = "pcm_s16le";
                writeMovie(path, options);

                auto read = readPlugin->audioRead(path);
                const auto ioInfo = read->getInfo().get();
                if (!ioInfo.audio.isValid() ||
                    ioInfo.audio.channelCount != audioInfo.channelCount ||
                    ioInfo.audio.type != AudioType::S16 ||
                    ioInfo.audio.sampleRate != audioInfo.sampleRate)
                {
                    _fail("PCM: unexpected audio info");
                }
                const int64_t readSampleCount = static_cast<int64_t>(
                    ioInfo.audioTime->duration().
                        rescaled_to(audioInfo.sampleRate).value());
                if (std::abs(
                    readSampleCount - static_cast<int64_t>(sampleCount)) > 64)
                {
                    std::stringstream ss;
                    ss << "PCM: unexpected sample count: " << readSampleCount <<
                        ", expected: " << sampleCount;
                    _fail(ss.str());
                }

                size_t mismatches = 0;
                size_t offset = 0;
                const size_t compareCount = std::min(
                    sampleCount,
                    static_cast<size_t>(std::max(
                        static_cast<int64_t>(0), readSampleCount)));
                while (offset < compareCount)
                {
                    const size_t chunk = std::min<size_t>(
                        audioInfo.sampleRate, compareCount - offset);
                    const auto audioData = read->readAudio(
                        OTIO_NS::TimeRange(
                            ioInfo.audioTime->start_time() +
                                OTIO_NS::RationalTime(
                                    static_cast<double>(offset),
                                    audioInfo.sampleRate),
                            OTIO_NS::RationalTime(
                                static_cast<double>(chunk),
                                audioInfo.sampleRate))).get();
                    if (!audioData.audio ||
                        audioData.audio->getSampleCount() != chunk ||
                        audioData.audio->getType() != AudioType::S16)
                    {
                        _fail("PCM: unexpected audio data");
                        break;
                    }
                    const auto expected = makeSine(audioInfo, chunk, offset);
                    const int16_t* a = reinterpret_cast<const int16_t*>(
                        audioData.audio->getData());
                    const int16_t* b = reinterpret_cast<const int16_t*>(
                        expected->getData());
                    for (size_t i = 0;
                        i < chunk * audioInfo.channelCount;
                        ++i)
                    {
                        if (std::abs(a[i] - b[i]) > 1)
                        {
                            ++mismatches;
                        }
                    }
                    offset += chunk;
                }
                if (mismatches > 0)
                {
                    std::stringstream ss;
                    ss << "PCM: " << mismatches << " samples do not match";
                    _fail(ss.str());
                }

                // A request expressed at a different rate than the sample
                // rate (here: seconds) must still be allocated and copied
                // in samples.
                const auto audioData = read->readAudio(
                    OTIO_NS::TimeRange(
                        OTIO_NS::RationalTime(0.0, 1.0),
                        OTIO_NS::RationalTime(1.0, 1.0))).get();
                if (!audioData.audio ||
                    audioData.audio->getSampleCount() !=
                        static_cast<size_t>(audioInfo.sampleRate))
                {
                    std::stringstream ss;
                    ss << "PCM: seconds-based request returned " <<
                        (audioData.audio ?
                            audioData.audio->getSampleCount() : 0) <<
                        " samples, expected " << audioInfo.sampleRate;
                    _fail(ss.str());
                }
                else
                {
                    const auto expected = makeSine(audioInfo, 1000, 0);
                    const int16_t* a = reinterpret_cast<const int16_t*>(
                        audioData.audio->getData());
                    const int16_t* b = reinterpret_cast<const int16_t*>(
                        expected->getData());
                    size_t secondsMismatches = 0;
                    for (size_t i = 0;
                        i < static_cast<size_t>(1000 * audioInfo.channelCount);
                        ++i)
                    {
                        if (std::abs(a[i] - b[i]) > 1)
                        {
                            ++secondsMismatches;
                        }
                    }
                    if (secondsMismatches > 0)
                    {
                        std::stringstream ss;
                        ss << "PCM: seconds-based request: " <<
                            secondsMismatches << " samples do not match";
                        _fail(ss.str());
                    }
                }

                // A clean file must not record any errors.
                if (!read->getError().empty() || read->getErrorCount() > 0)
                {
                    std::stringstream ss;
                    ss << "PCM: unexpected read errors: " <<
                        read->getErrorCount() << ": " << read->getError();
                    _fail(ss.str());
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }

            // Lossy round trip with the container default codec (AAC in
            // MOV): the exact samples will not survive, so check the
            // structure and that the signal energy is preserved. The RMS
            // window spans the one second chunk boundary, so dropped or
            // doubled samples at the FIFO seam would show up here. A .5
            // amplitude sine has an RMS of .5/sqrt(2) ~= .354; the bounds
            // allow roughly +/-4dB of codec variance.
            //
            // The container default is a lossy codec, which a minimal FFmpeg
            // does not carry -- see the licensing note in BuildFFmpeg.cmake.
            // Without an encoder the movie is written without audio, which is
            // what this build is rather than something it got wrong.
            const AVOutputFormat* avFormat = av_guess_format("mov", nullptr, nullptr);
            const AVCodecID avAudioCodecID =
                avFormat ? avFormat->audio_codec : AV_CODEC_ID_NONE;
            const bool defaultAudioEncoder =
                avAudioCodecID != AV_CODEC_ID_NONE &&
                avcodec_find_encoder(avAudioCodecID);
            if (!defaultAudioEncoder)
            {
                // Named, so that a skip for the reason above can be told from
                // a skip because the lookup itself came back with nothing.
                _print(ftk::Format("_audio: default codec round trip skipped, "
                    "no encoder for \"{0}\"").
                    arg(avcodec_get_name(avAudioCodecID)));
            }
            else
            {
                try
                {
                    _print("_audio: default codec round trip");
                    const ftk::Path path(
                        ftk::fromFileSystem(_getTempDir() / "FFmpegAudioDefault.mov"));
                    IOOptions options;
                    options["FFmpeg/Codec"] = "mjpeg";
                    writeMovie(path, options);

                    auto read = readPlugin->audioRead(path);
                    const auto ioInfo = read->getInfo().get();
                    if (!ioInfo.audio.isValid() ||
                        ioInfo.audio.channelCount != audioInfo.channelCount ||
                        ioInfo.audio.sampleRate != audioInfo.sampleRate)
                    {
                        _fail("Default codec: unexpected audio info");
                    }
                    const int64_t readSampleCount = static_cast<int64_t>(
                        ioInfo.audioTime->duration().
                            rescaled_to(audioInfo.sampleRate).value());
                    if (std::abs(
                        readSampleCount - static_cast<int64_t>(sampleCount)) >
                        4096)
                    {
                        std::stringstream ss;
                        ss << "Default codec: unexpected sample count: " <<
                            readSampleCount << ", expected: " << sampleCount;
                        _fail(ss.str());
                    }

                    // RMS over the middle second, [.25s, 1.25s).
                    const size_t rmsOffset = 11025;
                    const size_t rmsCount = 44100;
                    const auto audioData = read->readAudio(
                        OTIO_NS::TimeRange(
                            ioInfo.audioTime->start_time() +
                                OTIO_NS::RationalTime(
                                    static_cast<double>(rmsOffset),
                                    audioInfo.sampleRate),
                            OTIO_NS::RationalTime(
                                static_cast<double>(rmsCount),
                                audioInfo.sampleRate))).get();
                    if (!audioData.audio)
                    {
                        _fail("Default codec: no audio data");
                    }
                    else
                    {
                        double sum = 0.0;
                        const size_t count =
                            audioData.audio->getSampleCount() *
                            audioData.audio->getChannelCount();
                        switch (audioData.audio->getType())
                        {
                        case AudioType::F32:
                        {
                            const float* data = reinterpret_cast<const float*>(
                                audioData.audio->getData());
                            for (size_t i = 0; i < count; ++i)
                            {
                                sum += data[i] * data[i];
                            }
                            break;
                        }
                        case AudioType::S16:
                        {
                            const int16_t* data =
                                reinterpret_cast<const int16_t*>(
                                    audioData.audio->getData());
                            for (size_t i = 0; i < count; ++i)
                            {
                                const double v = data[i] / 32767.0;
                                sum += v * v;
                            }
                            break;
                        }
                        default:
                            _fail("Default codec: unexpected audio type");
                            break;
                        }
                        if (count > 0)
                        {
                            const double rms = std::sqrt(sum / count);
                            if (rms < .2 || rms > .5)
                            {
                                std::stringstream ss;
                                ss << "Default codec: unexpected RMS: " << rms;
                                _fail(ss.str());
                            }
                        }
                    }
                }
                catch (const std::exception& e)
                {
                    _error(e.what());
                }
            }

            // WebM: AV1 with the container's own audio codec, Opus, which is
            // all WebM carries besides Vorbis. The AV1 preset offers .webm.
            if (writePlugin->getCodecs().end() == std::find(
                writePlugin->getCodecs().begin(),
                writePlugin->getCodecs().end(),
                "libsvtav1"))
            {
                _print("_audio: WebM skipped, no AV1 encoder");
            }
            else
            {
                try
                {
                    _print("_audio: WebM");
                    const ftk::Path path(
                        ftk::fromFileSystem(_getTempDir() / "FFmpegAudio.webm"));
                    IOOptions options;
                    options["FFmpeg/Codec"] = "libsvtav1";
                    writeMovie(path, options);

                    auto audioRead = readPlugin->audioRead(path);
                    const auto audioIOInfo = audioRead->getInfo().get();
                    FTK_CHECK(audioIOInfo.audio.isValid());
                    FTK_CHECK(audioIOInfo.audio.sampleRate == audioInfo.sampleRate);
                    auto videoRead = readPlugin->videoRead(path);
                    const auto videoIOInfo = videoRead->getInfo().get();
                    FTK_CHECK(!videoIOInfo.video.empty());
                    const auto videoData = videoRead->readVideo(
                        OTIO_NS::RationalTime(0.0, 24.0)).get();
                    FTK_CHECK(videoData.image);
                }
                catch (const std::exception& e)
                {
                    _error(e.what());
                }
            }

            // An explicitly requested audio codec that does not exist is an
            // error.
            {
                _print("_audio: bad codec error handling");
                const ftk::Path path(
                    ftk::fromFileSystem(_getTempDir() / "FFmpegAudioBadCodec.mov"));
                IOOptions options;
                options["FFmpeg/Codec"] = "mjpeg";
                options["FFmpeg/AudioCodec"] = "not_a_codec";
                IOInfo info;
                info.video.push_back(imageInfo);
                info.videoTime = OTIO_NS::TimeRange(
                    OTIO_NS::RationalTime(0.0, 24.0),
                    OTIO_NS::RationalTime(
                        static_cast<double>(frameCount), 24.0));
                info.audio = audioInfo;
                info.audioTime = OTIO_NS::TimeRange(
                    OTIO_NS::RationalTime(0.0, audioInfo.sampleRate),
                    OTIO_NS::RationalTime(
                        static_cast<double>(sampleCount),
                        audioInfo.sampleRate));
                bool caught = false;
                try
                {
                    writePlugin->write(path, info, options);
                }
                catch (const std::exception&)
                {
                    caught = true;
                }
                if (!caught)
                {
                    _fail("Bad codec: expected an exception");
                }
            }

            // A container with no audio support skips the audio with a
            // warning instead of failing; writeAudio() becomes a no-op and
            // the video is still written.
            try
            {
                _print("_audio: container without audio support");
                const ftk::Path path(
                    ftk::fromFileSystem(_getTempDir() / "FFmpegAudioSkip.mjpeg"));
                IOOptions options;
                options["FFmpeg/Codec"] = "mjpeg";
                writeMovie(path, options);

                auto videoRead = readPlugin->videoRead(path);
                if (videoRead->getInfo().get().video.empty())
                {
                    _fail("Skip audio: expected video");
                }
                auto audioRead = readPlugin->audioRead(path);
                if (audioRead->getInfo().get().audio.isValid())
                {
                    _fail("Skip audio: expected no audio");
                }

                // A readAudio() request on a file without an audio stream
                // must complete with empty data rather than hanging or
                // hitting undefined behavior in the sample rate math.
                auto audioFuture = audioRead->readAudio(
                    OTIO_NS::TimeRange(
                        OTIO_NS::RationalTime(0.0, 44100.0),
                        OTIO_NS::RationalTime(44100.0, 44100.0)));
                if (audioFuture.wait_for(std::chrono::seconds(30)) !=
                    std::future_status::ready)
                {
                    _fail("Skip audio: readAudio() timed out");
                }
                else
                {
                    const auto audioData = audioFuture.get();
                    if (audioData.audio && audioData.audio->isValid())
                    {
                        _fail("Skip audio: expected empty audio data");
                    }
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }
        }

        void FFmpegTest::_audioMerge()
        {
            // A file that carries each audio channel as its own mono stream
            // reads as one track with a channel per stream, and as its
            // first stream alone when merging is off. The writer makes one
            // stream, so the fixture is written with the library itself:
            // two streams of PCM, each holding a constant that names it.
            auto readSystem = _context->getSystem<ReadSystem>();
            auto readPlugin = readSystem->getPlugin<ffmpeg::ReadPlugin>();
            const ftk::Path path(
                ftk::fromFileSystem(_getTempDir() / "FFmpegAudioMerge.mov"));
            const int sampleRate = 48000;
            const int sampleCount = sampleRate;
            const int16_t values[2] = { 1000, -2000 };
            {
                AVFormatContext* avFormatContext = nullptr;
                int r = avformat_alloc_output_context2(
                    &avFormatContext, nullptr, nullptr, path.get().c_str());
                FTK_CHECK(r >= 0 && avFormatContext);
                if (r < 0 || !avFormatContext)
                {
                    return;
                }
                for (int s = 0; s < 2; ++s)
                {
                    AVStream* avStream = avformat_new_stream(avFormatContext, nullptr);
                    avStream->codecpar->codec_type = AVMEDIA_TYPE_AUDIO;
                    avStream->codecpar->codec_id = AV_CODEC_ID_PCM_S16LE;
                    avStream->codecpar->format = AV_SAMPLE_FMT_S16;
                    avStream->codecpar->sample_rate = sampleRate;
                    av_channel_layout_default(&avStream->codecpar->ch_layout, 1);
                    avStream->time_base = AVRational({ 1, sampleRate });
                }
                r = avio_open(&avFormatContext->pb, path.get().c_str(), AVIO_FLAG_WRITE);
                FTK_CHECK(r >= 0);
                r = avformat_write_header(avFormatContext, nullptr);
                FTK_CHECK(r >= 0);
                AVPacket* avPacket = av_packet_alloc();
                const int packetSampleCount = 1024;
                for (int offset = 0; offset < sampleCount; offset += packetSampleCount)
                {
                    const int count = std::min(packetSampleCount, sampleCount - offset);
                    for (int s = 0; s < 2; ++s)
                    {
                        av_new_packet(avPacket, count * sizeof(int16_t));
                        int16_t* data = reinterpret_cast<int16_t*>(avPacket->data);
                        std::fill(data, data + count, values[s]);
                        avPacket->stream_index = s;
                        const AVRational tb = avFormatContext->streams[s]->time_base;
                        avPacket->pts = av_rescale_q(offset, AVRational({ 1, sampleRate }), tb);
                        avPacket->dts = avPacket->pts;
                        avPacket->duration = av_rescale_q(count, AVRational({ 1, sampleRate }), tb);
                        r = av_interleaved_write_frame(avFormatContext, avPacket);
                        FTK_CHECK(r >= 0);
                    }
                }
                av_packet_free(&avPacket);
                av_write_trailer(avFormatContext);
                avio_closep(&avFormatContext->pb);
                avformat_free_context(avFormatContext);
            }

            const auto readSamples = [&](
                const std::shared_ptr<IAudioRead>& read,
                const IOInfo& info,
                size_t count) -> std::vector<int16_t>
            {
                std::vector<int16_t> out;
                const auto data = read->readAudio(
                    OTIO_NS::TimeRange(
                        info.audioTime->start_time(),
                        OTIO_NS::RationalTime(static_cast<double>(count), sampleRate))).get();
                if (data.audio && data.audio->getType() == AudioType::S16)
                {
                    const int16_t* p = reinterpret_cast<const int16_t*>(data.audio->getData());
                    out.assign(p, p + data.audio->getSampleCount() * data.audio->getChannelCount());
                }
                return out;
            };
            const size_t count = 4800;

            // Merged: two channels, the constants interleaved.
            {
                auto read = readPlugin->audioRead(path);
                const IOInfo info = read->getInfo().get();
                FTK_CHECK(info.audio.channelCount == 2);
                FTK_CHECK(info.audio.type == AudioType::S16);
                FTK_CHECK(info.audioTime.has_value());
                if (info.audioTime.has_value() && 2 == info.audio.channelCount)
                {
                    const auto samples = readSamples(read, info, count);
                    FTK_CHECK(samples.size() == count * 2);
                    size_t mismatches = 0;
                    for (size_t i = 0; i + 1 < samples.size(); i += 2)
                    {
                        if (samples[i] != values[0] || samples[i + 1] != values[1])
                        {
                            ++mismatches;
                        }
                    }
                    FTK_CHECK(0 == mismatches);
                }
            }

            // Not merged: the first stream, mono.
            {
                IOOptions options;
                options["FFmpeg/AudioMerge"] = "0";
                auto read = readPlugin->audioRead(path, {}, options);
                const IOInfo info = read->getInfo().get();
                FTK_CHECK(info.audio.channelCount == 1);
                if (info.audioTime.has_value() && 1 == info.audio.channelCount)
                {
                    const auto samples = readSamples(read, info, count);
                    FTK_CHECK(samples.size() == count);
                    FTK_CHECK(std::all_of(
                        samples.begin(),
                        samples.end(),
                        [&](int16_t v) { return v == values[0]; }));
                }
            }

            // The command line merges the same way, through ffmpeg's
            // amerge filter.
            if (!ffmpeg_cmd::getVersion(IOOptions(), nullptr).empty())
            {
                IOOptions options;
                options["FFmpeg/CommandLine"] = "Always";
                auto read = readPlugin->audioRead(path, {}, options);
                FTK_CHECK(std::dynamic_pointer_cast<ffmpeg_cmd::AudioRead>(read));
                const IOInfo info = read->getInfo().get();
                FTK_CHECK(info.audio.channelCount == 2);
                if (info.audioTime.has_value() && 2 == info.audio.channelCount)
                {
                    const auto samples = readSamples(read, info, count);
                    FTK_CHECK(samples.size() == count * 2);
                    size_t mismatches = 0;
                    for (size_t i = 0; i + 1 < samples.size(); i += 2)
                    {
                        if (samples[i] != values[0] || samples[i + 1] != values[1])
                        {
                            ++mismatches;
                        }
                    }
                    FTK_CHECK(0 == mismatches);
                }
            }
            else
            {
                _print("Skipped: no FFmpeg command line for the merge");
            }
        }

        void FFmpegTest::_split()
        {
            // The video and audio readers have to work on their own, each
            // reporting only its own half of the information: merging the two
            // is the caller's job. A silent movie is the case worth checking
            // -- its audio reader has no stream to serve, and a request must
            // still come back.
            auto readSystem = _context->getSystem<ReadSystem>();
            auto readPlugin = readSystem->getPlugin<ffmpeg::ReadPlugin>();
            auto writeSystem = _context->getSystem<WriteSystem>();
            auto writePlugin = writeSystem->getPlugin<ffmpeg::WritePlugin>();

            const AudioInfo audioInfo(2, AudioType::S16, 44100);
            const size_t sampleCount = 44100;
            const size_t frameCount = 24;
            const auto imageInfo = writePlugin->getInfo(
                ftk::ImageInfo(ftk::Size2I(80, 60), ftk::ImageType::RGB_U8));
            auto image = ftk::Image::create(imageInfo);
            image->zero();
            const OTIO_NS::TimeRange videoTime(
                OTIO_NS::RationalTime(0.0, 24.0),
                OTIO_NS::RationalTime(static_cast<double>(frameCount), 24.0));
            const OTIO_NS::TimeRange audioTime(
                OTIO_NS::RationalTime(0.0, audioInfo.sampleRate),
                OTIO_NS::RationalTime(
                    static_cast<double>(sampleCount), audioInfo.sampleRate));
            IOOptions options;
            options["FFmpeg/Codec"] = "mjpeg";

            try
            {
                _print("_split: video and audio");
                const ftk::Path path(
                    ftk::fromFileSystem(_getTempDir() / "FFmpegSplit.mov"));
                {
                    IOInfo info;
                    info.video.push_back(imageInfo);
                    info.videoTime = videoTime;
                    info.audio = audioInfo;
                    info.audioTime = audioTime;
                    IOOptions writeOptions = options;
                    writeOptions["FFmpeg/AudioCodec"] = "pcm_s16le";
                    auto write = writePlugin->write(path, info, writeOptions);
                    for (size_t i = 0; i < frameCount; ++i)
                    {
                        write->writeVideo(
                            OTIO_NS::RationalTime(
                                static_cast<double>(i), 24.0),
                            image);
                    }
                    write->writeAudio(
                        audioTime,
                        makeSine(audioInfo, sampleCount, 0));
                    write->finish();
                }

                auto videoRead = readPlugin->videoRead(path, options);
                FTK_CHECK(videoRead);
                const auto videoInfo = videoRead->getInfo().get();
                if (videoInfo.video.empty() || videoInfo.audio.isValid())
                {
                    _fail("Split: unexpected video reader info");
                }
                const auto videoData = videoRead->readVideo(
                    videoInfo.videoTime->start_time()).get();
                if (!videoData.image)
                {
                    _fail("Split: expected video data");
                }

                auto audioRead = readPlugin->audioRead(path, options);
                FTK_CHECK(audioRead);
                const auto audioReadInfo = audioRead->getInfo().get();
                if (!audioReadInfo.audio.isValid() ||
                    !audioReadInfo.video.empty())
                {
                    _fail("Split: unexpected audio reader info");
                }
                const auto audioData = audioRead->readAudio(
                    OTIO_NS::TimeRange(
                        audioReadInfo.audioTime->start_time(),
                        OTIO_NS::RationalTime(
                            1000.0, audioInfo.sampleRate))).get();
                if (!audioData.audio ||
                    audioData.audio->getSampleCount() != 1000)
                {
                    _fail("Split: expected audio data");
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }

            try
            {
                _print("_split: silent movie");
                const ftk::Path path(
                    ftk::fromFileSystem(_getTempDir() / "FFmpegSplitSilent.mov"));
                write(
                    writePlugin,
                    image,
                    path,
                    imageInfo,
                    ftk::ImageTags(),
                    videoTime.duration(),
                    options);

                auto audioRead = readPlugin->audioRead(path, options);
                FTK_CHECK(audioRead);
                const auto info = audioRead->getInfo().get();
                if (info.audio.isValid())
                {
                    _fail("Split: expected no audio");
                }
                auto future = audioRead->readAudio(audioTime);
                if (future.wait_for(std::chrono::seconds(30)) !=
                    std::future_status::ready)
                {
                    _fail("Split: readAudio() timed out");
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }
        }
    }
}
