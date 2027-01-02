// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/CoreTest/ImageRangeTest.h>

#include <tlRender/Core/ImageRange.h>

#include <ftk/Core/Assert.h>
#include <ftk/Core/Format.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

namespace tl
{
    namespace core_tests
    {
        ImageRangeTest::ImageRangeTest(const std::shared_ptr<ftk::Context>& context) :
            ITest(context, "core_tests::ImageRangeTest")
        {}

        std::shared_ptr<ImageRangeTest> ImageRangeTest::create(const std::shared_ptr<ftk::Context>& context)
        {
            return std::shared_ptr<ImageRangeTest>(new ImageRangeTest(context));
        }

        void ImageRangeTest::run()
        {
            _types();
            _notFinite();
            _cache();
            _histogram();
            _large();
        }

        namespace
        {
            // A half float from a float that a half holds exactly.
            uint16_t toHalf(float value)
            {
                uint32_t bits = 0;
                std::memcpy(&bits, &value, 4);
                const uint16_t sign = static_cast<uint16_t>((bits >> 16) & 0x8000);
                const int exponent = static_cast<int>((bits >> 23) & 0xFF) - 127 + 15;
                const uint32_t mantissa = bits & 0x7FFFFF;
                if (0.F == value)
                {
                    return sign;
                }
                return sign | static_cast<uint16_t>(exponent << 10) | static_cast<uint16_t>(mantissa >> 13);
            }

            bool close(float a, float b)
            {
                return std::fabs(a - b) < .0001F;
            }
        }

        void ImageRangeTest::_types()
        {
            // The least and the greatest of each channel, in each type and
            // channel count, with a row alignment that pads the rows. Each
            // channel has a range of its own: channel c runs from a
            // quarter, less a little for each channel before it, to three
            // quarters.
            const float high = .75F;
            const auto low = [](int c) { return .25F - c * .05F; };
            for (const auto type :
                {
                    ftk::ImageType::L_U8, ftk::ImageType::LA_U8,
                    ftk::ImageType::RGB_U8, ftk::ImageType::RGBA_U8,
                    ftk::ImageType::L_U16, ftk::ImageType::LA_U16,
                    ftk::ImageType::RGB_U16, ftk::ImageType::RGBA_U16,
                    ftk::ImageType::L_U32, ftk::ImageType::LA_U32,
                    ftk::ImageType::RGB_U32, ftk::ImageType::RGBA_U32,
                    ftk::ImageType::L_F16, ftk::ImageType::LA_F16,
                    ftk::ImageType::RGB_F16, ftk::ImageType::RGBA_F16,
                    ftk::ImageType::L_F32, ftk::ImageType::LA_F32,
                    ftk::ImageType::RGB_F32, ftk::ImageType::RGBA_F32
                })
            {
                ftk::ImageInfo info(5, 3, type);
                info.layout.alignment = 4;
                auto image = ftk::Image::create(info);
                image->zero();
                const int channels = ftk::getChannelCount(type);
                const int depth = ftk::getBitDepth(type);
                const bool isFloat =
                    ftk::ImageType::L_F16 == type || ftk::ImageType::LA_F16 == type ||
                    ftk::ImageType::RGB_F16 == type || ftk::ImageType::RGBA_F16 == type ||
                    ftk::ImageType::L_F32 == type || ftk::ImageType::LA_F32 == type ||
                    ftk::ImageType::RGB_F32 == type || ftk::ImageType::RGBA_F32 == type;
                const size_t stride = info.getByteCount() / info.size.h;
                const auto set = [&](int x, int y, int c, float value)
                {
                    uint8_t* p = image->getData() + y * stride + (x * channels + c) * (depth / 8);
                    if (isFloat && 16 == depth)
                    {
                        const uint16_t v = toHalf(value);
                        std::memcpy(p, &v, 2);
                    }
                    else if (isFloat)
                    {
                        std::memcpy(p, &value, 4);
                    }
                    else if (8 == depth)
                    {
                        *p = static_cast<uint8_t>(std::lround(value * 255.F));
                    }
                    else if (16 == depth)
                    {
                        const uint16_t v = static_cast<uint16_t>(std::lround(value * 65535.F));
                        std::memcpy(p, &v, 2);
                    }
                    else
                    {
                        const uint32_t v = static_cast<uint32_t>(value * 4294967295.0);
                        std::memcpy(p, &v, 4);
                    }
                };
                for (int y = 0; y < info.size.h; ++y)
                {
                    for (int x = 0; x < info.size.w; ++x)
                    {
                        for (int c = 0; c < channels; ++c)
                        {
                            set(x, y, c, .5F);
                        }
                    }
                }
                // In the last row and the last pixel, which a row or a
                // channel miscounted would miss.
                for (int c = 0; c < channels; ++c)
                {
                    set(4, 2, c, low(c));
                    set(c % 5, 2 - c % 3, c, high);
                }
                const auto ranges = getImageRanges(image);
                // As they are drawn: one channel is gray, and the last of
                // two and of four is the alpha.
                const bool alpha = 2 == channels || 4 == channels;
                const int colors = alpha ? channels - 1 : channels;
                const float tolerance = 8 == depth ? .003F : .0001F;
                for (int c = 0; c < 3; ++c)
                {
                    const int source = 1 == colors ? 0 : c;
                    const auto& range = ranges.channels[c];
                    FTK_CHECK(range.has_value());
                    if (range.has_value())
                    {
                        FTK_CHECK(std::fabs(range->min - low(source)) < tolerance);
                        FTK_CHECK(std::fabs(range->max - high) < tolerance);
                    }
                }
                FTK_CHECK(alpha == ranges.channels[3].has_value());
                if (alpha && ranges.channels[3].has_value())
                {
                    FTK_CHECK(std::fabs(ranges.channels[3]->min - low(channels - 1)) < tolerance);
                    FTK_CHECK(std::fabs(ranges.channels[3]->max - high) < tolerance);
                }
                if (ranges.channels[0].has_value())
                {
                    _print(ftk::Format("{0}: {1} - {2}").
                        arg(type).
                        arg(ranges.channels[0]->min).
                        arg(ranges.channels[0]->max));
                }
            }

            // Planes of half floats, and values below zero and above one.
            {
                auto image = ftk::Image::create(4, 2, ftk::ImageType::RGB_F16_P);
                uint16_t* p = reinterpret_cast<uint16_t*>(image->getData());
                for (size_t i = 0; i < 4 * 2 * 3; ++i)
                {
                    p[i] = toHalf(1.F);
                }
                p[3] = toHalf(-2.5F);
                p[4 * 2 * 2 + 7] = toHalf(16.F);
                const auto ranges = getImageRanges(image);
                const auto& red = ranges.channels[0];
                const auto& green = ranges.channels[1];
                const auto& blue = ranges.channels[2];
                FTK_CHECK(red.has_value() && green.has_value() && blue.has_value());
                FTK_CHECK(!ranges.channels[3].has_value());
                if (red.has_value() && green.has_value() && blue.has_value())
                {
                    FTK_CHECK(close(red->min, -2.5F) && close(red->max, 1.F));
                    FTK_CHECK(close(green->min, 1.F) && close(green->max, 1.F));
                    FTK_CHECK(close(blue->min, 1.F) && close(blue->max, 16.F));
                }
            }

            // No ranges for the types they are not found for, or no image.
            FTK_CHECK(ImageRanges() == getImageRanges(nullptr));
            FTK_CHECK(ImageRanges() == getImageRanges(ftk::Image::create(4, 4, ftk::ImageType::YUV_420P_U8)));
        }

        void ImageRangeTest::_notFinite()
        {
            // What is not a finite number is left out, and an image of
            // nothing else has no range.
            const float inf = std::numeric_limits<float>::infinity();
            const float nan = std::numeric_limits<float>::quiet_NaN();
            {
                auto image = ftk::Image::create(2, 2, ftk::ImageType::L_F32);
                float* p = reinterpret_cast<float*>(image->getData());
                p[0] = inf;
                p[1] = -inf;
                p[2] = nan;
                p[3] = 3.F;
                const auto range = getImageRanges(image).channels[0];
                FTK_CHECK(range.has_value());
                if (range.has_value())
                {
                    FTK_CHECK(3.F == range->min);
                    FTK_CHECK(3.F == range->max);
                }
                p[3] = nan;
                FTK_CHECK(ImageRanges() == getImageRanges(image));
            }
            {
                auto image = ftk::Image::create(2, 2, ftk::ImageType::L_F16);
                uint16_t* p = reinterpret_cast<uint16_t*>(image->getData());
                p[0] = 0x7C00;
                p[1] = 0xFC00;
                p[2] = 0x7E00;
                p[3] = toHalf(-.5F);
                const auto range = getImageRanges(image).channels[0];
                FTK_CHECK(range.has_value());
                if (range.has_value())
                {
                    FTK_CHECK(close(range->min, -.5F));
                    FTK_CHECK(close(range->max, -.5F));
                }
            }
        }

        void ImageRangeTest::_cache()
        {
            // An image asked about again is not read again: its pixels
            // changed in place give the range it had.
            ImageRangeCache cache;
            auto image = ftk::Image::create(2, 1, ftk::ImageType::L_U8);
            image->getData()[0] = 0;
            image->getData()[1] = 255;
            const auto first = cache.get(image);
            image->getData()[1] = 51;
            const auto again = cache.get(image);
            FTK_CHECK(first.channels[0].has_value() && first == again);
            // Another image is read for itself.
            auto other = ftk::Image::create(2, 1, ftk::ImageType::L_U8);
            other->getData()[0] = 0;
            other->getData()[1] = 51;
            const auto range = cache.get(other).channels[0];
            FTK_CHECK(range.has_value() && close(range->max, .2F));
            FTK_CHECK(ImageRanges() == cache.get(nullptr));
        }

        void ImageRangeTest::_histogram()
        {
            // Each channel counted in the step its value is in, what is
            // outside the range at the ends, and what is not finite left
            // out. Four pixels: red is 0, 1, 2 and 3 across a range of 0
            // to 4 in four steps, one in each; green is below, inside,
            // above and not a number; blue is all in one.
            auto image = ftk::Image::create(4, 1, ftk::ImageType::RGBA_F32);
            float* p = reinterpret_cast<float*>(image->getData());
            const float green[4] = { -5.F, 1.5F, 100.F, std::numeric_limits<float>::quiet_NaN() };
            for (int i = 0; i < 4; ++i)
            {
                p[i * 4 + 0] = static_cast<float>(i);
                p[i * 4 + 1] = green[i];
                p[i * 4 + 2] = 2.5F;
                p[i * 4 + 3] = 1.F;
            }
            const ImageRange range{ 0.F, 4.F };
            const auto histogram = getImageHistogram(image, range, 4);
            FTK_CHECK(range == histogram.range);
            FTK_CHECK((std::vector<uint32_t>{ 1, 1, 1, 1 }) == histogram.channels[0]);
            FTK_CHECK((std::vector<uint32_t>{ 1, 1, 0, 1 }) == histogram.channels[1]);
            FTK_CHECK((std::vector<uint32_t>{ 0, 0, 4, 0 }) == histogram.channels[2]);

            // Nothing for a range with no width, no steps, or an image of
            // another type.
            FTK_CHECK(getImageHistogram(image, ImageRange{ 1.F, 1.F }, 4).channels[0].empty());
            FTK_CHECK(getImageHistogram(image, range, 0).channels[0].empty());
            FTK_CHECK(getImageHistogram(
                ftk::Image::create(4, 1, ftk::ImageType::RGBA_U8), range, 4).channels[0].empty());
            FTK_CHECK(getImageHistogram(nullptr, range, 4).channels[0].empty());
        }

        void ImageRangeTest::_large()
        {
            // A 4K picture, which is read on several threads: the time,
            // and that nothing is missed between them.
            for (const auto type :
                {
                    ftk::ImageType::RGBA_F16,
                    ftk::ImageType::RGB_F16_P,
                    ftk::ImageType::RGBA_F32,
                    ftk::ImageType::RGBA_U32
                })
            {
                auto image = ftk::Image::create(4096, 2160, type);
                image->zero();
                const size_t last = image->getByteCount() - (ftk::getBitDepth(type) / 8) * 2;
                const size_t middle = (image->getByteCount() / 16) * 8;
                if (ftk::ImageType::RGBA_F32 == type)
                {
                    const float a = 7.F;
                    const float b = -3.F;
                    std::memcpy(image->getData() + last, &a, 4);
                    std::memcpy(image->getData() + middle, &b, 4);
                }
                else if (ftk::ImageType::RGBA_U32 == type)
                {
                    const uint32_t a = 0x80000000;
                    std::memcpy(image->getData() + last, &a, 4);
                }
                else
                {
                    const uint16_t a = toHalf(7.F);
                    const uint16_t b = toHalf(-3.F);
                    std::memcpy(image->getData() + last, &a, 2);
                    std::memcpy(image->getData() + middle, &b, 2);
                }
                const auto t0 = std::chrono::steady_clock::now();
                const auto ranges = getImageRanges(image);
                const double ms = std::chrono::duration<double, std::milli>(
                    std::chrono::steady_clock::now() - t0).count();
                // The least and the greatest of any channel, whichever
                // the samples set above fell in.
                float min = std::numeric_limits<float>::max();
                float max = std::numeric_limits<float>::lowest();
                for (const auto& range : ranges.channels)
                {
                    if (range.has_value())
                    {
                        min = std::min(min, range->min);
                        max = std::max(max, range->max);
                    }
                }
                _print(ftk::Format("4096x2160 {0}: {1} - {2}, {3} ms").
                    arg(type).arg(min).arg(max).arg(ms));
                if (ftk::ImageType::RGBA_U32 == type)
                {
                    FTK_CHECK(0.F == min);
                    FTK_CHECK(close(max, .5F));
                }
                else
                {
                    FTK_CHECK(close(min, -3.F));
                    FTK_CHECK(close(max, 7.F));
                }
            }
        }
    }
}
