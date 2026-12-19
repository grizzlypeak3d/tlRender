// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/TimelineTest/DecodeSizeTest.h>

#include <tlRender/Timeline/CompareOptions.h>
#include <tlRender/Timeline/Timeline.h>

#include <tlRender/IO/DecodeSize.h>
#include <tlRender/IO/PNG.h>
#include <tlRender/IO/System.h>

#include <ftk/Core/Assert.h>
#include <ftk/Core/Context.h>
#include <ftk/Core/Format.h>
#include <ftk/Core/Path.h>

#include <half.h>

#include <cstring>

namespace tl
{
    namespace timeline_tests
    {
        DecodeSizeTest::DecodeSizeTest(const std::shared_ptr<ftk::Context>& context) :
            ITest(context, "timeline_tests::DecodeSizeTest")
        {}

        std::shared_ptr<DecodeSizeTest> DecodeSizeTest::create(const std::shared_ptr<ftk::Context>& context)
        {
            return std::shared_ptr<DecodeSizeTest>(new DecodeSizeTest(context));
        }

        void DecodeSizeTest::run()
        {
            _options();
            _reduce();
            _apply();
            _timeline();
        }

        void DecodeSizeTest::_options()
        {
            FTK_TEST_ENUM(DecodeSize);
            FTK_CHECK(1 == getDivisor(DecodeSize::Full));
            FTK_CHECK(2 == getDivisor(DecodeSize::Half));
            FTK_CHECK(4 == getDivisor(DecodeSize::Quarter));
            FTK_CHECK(8 == getDivisor(DecodeSize::Eighth));

            // Rounded up: a picture is never reduced to nothing.
            FTK_CHECK(ftk::Size2I(2048, 1080) == getDecodedSize(ftk::Size2I(4096, 2160), 2));
            FTK_CHECK(ftk::Size2I(9, 5) == getDecodedSize(ftk::Size2I(17, 9), 2));
            FTK_CHECK(ftk::Size2I(1, 1) == getDecodedSize(ftk::Size2I(3, 1), 8));
            FTK_CHECK(ftk::Size2I(17, 9) == getDecodedSize(ftk::Size2I(17, 9), 1));

            // Options that do not say leave it to the reader.
            FTK_CHECK(!getDecodeSize(IOOptions()).has_value());
            for (const auto value : getDecodeSizeEnums())
            {
                const IOOptions options = getOptions(value);
                FTK_CHECK(1 == options.size());
                FTK_CHECK(getDecodeSize(options).has_value());
                FTK_CHECK(value == getDecodeSize(options).value());
            }
            IOOptions bad;
            bad["DecodeSize"] = "Sixteenth";
            FTK_CHECK(!getDecodeSize(bad).has_value());
        }

        void DecodeSizeTest::_reduce()
        {
            // Each pixel the average of its block, to the nearest: four
            // channels of eight bits, a row of padding, an odd width.
            {
                ftk::ImageInfo info(5, 4, ftk::ImageType::RGB_U8);
                info.layout.alignment = 4;
                info.layout.mirror.y = true;
                info.pixelAspectRatio = 2.F;
                auto image = ftk::Image::create(info);
                ftk::ImageTags tags;
                tags["Name"] = "value";
                image->setTags(tags);
                const size_t stride = 16;
                FTK_CHECK(stride * 4 == image->getByteCount());
                for (int y = 0; y < 4; ++y)
                {
                    for (int x = 0; x < 5; ++x)
                    {
                        uint8_t* p = image->getData() + y * stride + x * 3;
                        p[0] = static_cast<uint8_t>(x * 10 + y);
                        p[1] = static_cast<uint8_t>(100 + x);
                        p[2] = static_cast<uint8_t>(200 + y * 3);
                    }
                }
                const auto reduced = reduceImage(image, 2);
                FTK_CHECK(reduced);
                if (reduced)
                {
                    const ftk::ImageInfo& out = reduced->getInfo();
                    FTK_CHECK(ftk::Size2I(3, 2) == out.size);
                    FTK_CHECK(ftk::ImageType::RGB_U8 == out.type);
                    FTK_CHECK(4 == out.layout.alignment);
                    FTK_CHECK(out.layout.mirror.y);
                    FTK_CHECK(2.F == out.pixelAspectRatio);
                    FTK_CHECK("value" == reduced->getTags().at("Name"));
                    const size_t outStride = 12;
                    FTK_CHECK(outStride * 2 == reduced->getByteCount());
                    const uint8_t* p = reduced->getData();
                    // Red: (0 + 10 + 1 + 11) / 4 = 5.5, to 6.
                    FTK_CHECK(6 == p[0]);
                    // Green: (100 + 101) * 2 / 4 = 100.5, to 101.
                    FTK_CHECK(101 == p[1]);
                    // Blue: (200 + 203) * 2 / 4 = 201.5, to 202.
                    FTK_CHECK(202 == p[2]);
                    // The last column is of the one column there is.
                    const uint8_t* last = reduced->getData() + 2 * 3;
                    FTK_CHECK(41 == last[0]);
                    FTK_CHECK(104 == last[1]);
                    // The second row.
                    const uint8_t* second = reduced->getData() + outStride;
                    FTK_CHECK(8 == second[0]);
                    FTK_CHECK(208 == second[2]);
                }
            }

            // Every type it knows: a picture of one value stays that
            // value, at the size asked for.
            for (const auto type : {
                ftk::ImageType::L_U8, ftk::ImageType::L_U16, ftk::ImageType::L_U32,
                ftk::ImageType::LA_U8, ftk::ImageType::LA_U16, ftk::ImageType::LA_U32,
                ftk::ImageType::RGB_U8, ftk::ImageType::RGB_U16, ftk::ImageType::RGB_U32,
                ftk::ImageType::RGBA_U8, ftk::ImageType::RGBA_U16, ftk::ImageType::RGBA_U32,
                ftk::ImageType::YUV_420P_U8, ftk::ImageType::YUV_422P_U8, ftk::ImageType::YUV_444P_U8,
                ftk::ImageType::YUV_420P_U16, ftk::ImageType::YUV_422P_U16, ftk::ImageType::YUV_444P_U16,
                ftk::ImageType::YUV_420SP_U8, ftk::ImageType::YUV_420SP_U16 })
            {
                for (const int divisor : { 2, 4, 8 })
                {
                    for (const ftk::Size2I& size : { ftk::Size2I(32, 16), ftk::Size2I(19, 11) })
                    {
                        auto image = ftk::Image::create(ftk::ImageInfo(size, type));
                        std::memset(image->getData(), 0x5A, image->getByteCount());
                        const auto reduced = reduceImage(image, divisor);
                        FTK_CHECK(reduced);
                        if (reduced)
                        {
                            FTK_CHECK(getDecodedSize(size, divisor) == reduced->getSize());
                            FTK_CHECK(type == reduced->getType());
                            bool same = true;
                            for (size_t i = 0; i < reduced->getByteCount(); ++i)
                            {
                                same &= 0x5A == reduced->getData()[i];
                            }
                            FTK_CHECK(same);
                        }
                    }
                }
            }

            // The floating point types: the average as it comes.
            for (const auto type : {
                ftk::ImageType::L_F16, ftk::ImageType::LA_F16, ftk::ImageType::RGB_F16,
                ftk::ImageType::RGBA_F16, ftk::ImageType::RGB_F16_P,
                ftk::ImageType::L_F32, ftk::ImageType::LA_F32, ftk::ImageType::RGB_F32,
                ftk::ImageType::RGBA_F32 })
            {
                const bool wide = 32 == ftk::getBitDepth(type);
                auto image = ftk::Image::create(ftk::ImageInfo(6, 4, type));
                const size_t count = image->getByteCount() / (wide ? 4 : 2);
                for (size_t i = 0; i < count; ++i)
                {
                    // A half and three halves alternately across a row, in
                    // every channel and plane: their average is one. Six
                    // across keeps every row starting alike.
                    const size_t perPixel = ftk::ImageType::RGB_F16_P == type ? 1 : ftk::getChannelCount(type);
                    const float value = ((i / perPixel) % 2) ? 1.5F : .5F;
                    if (wide)
                    {
                        reinterpret_cast<float*>(image->getData())[i] = value;
                    }
                    else
                    {
                        reinterpret_cast<half*>(image->getData())[i] = value;
                    }
                }
                const auto reduced = reduceImage(image, 2);
                FTK_CHECK(reduced);
                if (reduced)
                {
                    FTK_CHECK(ftk::Size2I(3, 2) == reduced->getSize());
                    const size_t outCount = reduced->getByteCount() / (wide ? 4 : 2);
                    bool one = true;
                    for (size_t i = 0; i < outCount; ++i)
                    {
                        const float value = wide ?
                            reinterpret_cast<const float*>(reduced->getData())[i] :
                            static_cast<float>(reinterpret_cast<const half*>(reduced->getData())[i]);
                        one &= 1.F == value;
                    }
                    FTK_CHECK(one);
                }
            }

            // A quarter, by the sums of whole blocks and of what is left
            // over: sixteen bits, ten columns of values that count up.
            {
                auto image = ftk::Image::create(ftk::ImageInfo(10, 4, ftk::ImageType::L_U16));
                uint16_t* p = reinterpret_cast<uint16_t*>(image->getData());
                for (int y = 0; y < 4; ++y)
                {
                    for (int x = 0; x < 10; ++x)
                    {
                        p[y * 10 + x] = static_cast<uint16_t>(x * 100);
                    }
                }
                const auto reduced = reduceImage(image, 4);
                FTK_CHECK(reduced);
                if (reduced)
                {
                    FTK_CHECK(ftk::Size2I(3, 1) == reduced->getSize());
                    const uint16_t* q = reinterpret_cast<const uint16_t*>(reduced->getData());
                    FTK_CHECK(150 == q[0]);
                    FTK_CHECK(550 == q[1]);
                    FTK_CHECK(850 == q[2]);
                }
            }

            // Ten bits a channel in a word.
            {
                auto image = ftk::Image::create(ftk::ImageInfo(4, 2, ftk::ImageType::RGB_U10));
                uint32_t* p = reinterpret_cast<uint32_t*>(image->getData());
                for (int i = 0; i < 8; ++i)
                {
                    const uint32_t r = (i % 2) ? 1000 : 500;
                    p[i] = (r << 22) | (100U << 12) | (1023U << 2);
                }
                const auto reduced = reduceImage(image, 2);
                FTK_CHECK(reduced);
                if (reduced)
                {
                    FTK_CHECK(ftk::Size2I(2, 1) == reduced->getSize());
                    const uint32_t v = reinterpret_cast<const uint32_t*>(reduced->getData())[1];
                    FTK_CHECK(750 == ((v >> 22) & 0x3FF));
                    FTK_CHECK(100 == ((v >> 12) & 0x3FF));
                    FTK_CHECK(1023 == ((v >> 2) & 0x3FF));
                }
            }

            // What cannot be reduced says so, by giving nothing: nothing
            // to reduce, nothing to reduce by, a picture on the GPU, one
            // in the other byte order.
            {
                auto image = ftk::Image::create(ftk::ImageInfo(8, 8, ftk::ImageType::RGB_U16));
                FTK_CHECK(!reduceImage(nullptr, 2));
                FTK_CHECK(!reduceImage(image, 1));
                FTK_CHECK(!reduceImage(image, 0));
                ftk::ImageInfo swapped(8, 8, ftk::ImageType::RGB_U16);
                swapped.layout.endian = ftk::opposite(ftk::getEndian());
                FTK_CHECK(!reduceImage(ftk::Image::create(swapped), 2));
                bool released = false;
                {
                    auto texture = ftk::Image::create(
                        ftk::ImageInfo(8, 8, ftk::ImageType::YUV_420SP_U8),
                        static_cast<uintptr_t>(1),
                        [&released](uintptr_t) { released = true; });
                    FTK_CHECK(!reduceImage(texture, 2));
                }
                FTK_CHECK(released);
            }
        }

        void DecodeSizeTest::_apply()
        {
            auto image = ftk::Image::create(ftk::ImageInfo(16, 8, ftk::ImageType::RGB_U8));
            image->zero();

            // Nothing asked: as it was.
            {
                VideoData data(OTIO_NS::RationalTime(0.0, 24.0), 0, image);
                applyDecodeSize(data, IOOptions());
                FTK_CHECK(image == data.image);
                FTK_CHECK(!data.size.isValid());
                applyDecodeSize(data, getOptions(DecodeSize::Full));
                FTK_CHECK(image == data.image);
                FTK_CHECK(!data.size.isValid());
            }
            // Asked: smaller, and saying what the picture's own size is.
            {
                VideoData data(OTIO_NS::RationalTime(0.0, 24.0), 0, image);
                applyDecodeSize(data, getOptions(DecodeSize::Quarter));
                FTK_CHECK(data.image && ftk::Size2I(4, 2) == data.image->getSize());
                FTK_CHECK(ftk::Size2I(16, 8) == data.size);
                // And not again: the reader's own reduction is left alone.
                const auto reduced = data.image;
                applyDecodeSize(data, getOptions(DecodeSize::Half));
                FTK_CHECK(reduced == data.image);
                FTK_CHECK(ftk::Size2I(16, 8) == data.size);
            }
            // No picture, nothing done.
            {
                VideoData data;
                applyDecodeSize(data, getOptions(DecodeSize::Half));
                FTK_CHECK(!data.image);
                FTK_CHECK(!data.size.isValid());
            }
        }

        void DecodeSizeTest::_timeline()
        {
            // Through a timeline: an image read at half its size is half
            // the pixels, and the picture is still laid out at its own.
            const ftk::Size2I size(16, 8);
            const ftk::ImageInfo imageInfo(size, ftk::ImageType::RGB_U8);
            auto image = ftk::Image::create(imageInfo);
            for (size_t i = 0; i < image->getByteCount(); ++i)
            {
                image->getData()[i] = static_cast<uint8_t>(i % 200);
            }
            const ftk::Path path(ftk::fromFileSystem(_getTempDir() / "DecodeSizeTest_a.png"));
            IOInfo info;
            info.video.push_back(imageInfo);
            auto writePlugin = _context->getSystem<WriteSystem>()->getPlugin<png::WritePlugin>();
            FTK_CHECK(writePlugin);
            writePlugin->write(path, info)->writeVideo(OTIO_NS::RationalTime(0.0, 24.0), image);

            auto timeline = Timeline::create(_context, path);
            const auto time = timeline->getTimeRange().start_time();
            FTK_CHECK(!timeline->getIOInfo().video.empty());
            FTK_CHECK(size == timeline->getIOInfo().video.front().size);

            const VideoFrame full = timeline->getVideo(time).future.get();
            FTK_CHECK(1 == full.layers.size());
            if (!full.layers.empty())
            {
                FTK_CHECK(full.layers[0].image && size == full.layers[0].image->getSize());
                FTK_CHECK(!full.layers[0].size.isValid());
            }

            for (const auto decodeSize : { DecodeSize::Half, DecodeSize::Quarter })
            {
                const VideoFrame frame = timeline->getVideo(time, getOptions(decodeSize)).future.get();
                FTK_CHECK(1 == frame.layers.size());
                if (!frame.layers.empty())
                {
                    const auto& layer = frame.layers[0];
                    FTK_CHECK(layer.image != nullptr);
                    if (layer.image)
                    {
                        FTK_CHECK(getDecodedSize(size, getDivisor(decodeSize)) == layer.image->getSize());
                    }
                    FTK_CHECK(size == layer.size);
                    FTK_CHECK(size == getLayoutInfo(layer).size);
                    FTK_CHECK(size == getRenderSize(CompareOptions(), AspectRatioOptions(), { frame }));
                }
            }

            // And at its own size again after: what was kept of the file is
            // kept by the options it was read with.
            const VideoFrame again = timeline->getVideo(time).future.get();
            if (!again.layers.empty())
            {
                FTK_CHECK(again.layers[0].image && size == again.layers[0].image->getSize());
                FTK_CHECK(!again.layers[0].size.isValid());
            }
        }
    }
}
