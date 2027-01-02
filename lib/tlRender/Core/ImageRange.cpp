// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/Core/ImageRange.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <functional>
#include <future>
#include <limits>
#include <vector>

namespace tl
{
    namespace
    {
        // A half float as a float.
        float fromHalf(uint16_t value)
        {
            const uint32_t sign = static_cast<uint32_t>(value & 0x8000) << 16;
            const uint32_t exponent = (value >> 10) & 0x1F;
            const uint32_t mantissa = value & 0x3FF;
            uint32_t bits = 0;
            if (0 == exponent)
            {
                if (0 == mantissa)
                {
                    bits = sign;
                }
                else
                {
                    // Too small to be normal in a half, and normal in a
                    // float.
                    int e = -1;
                    uint32_t m = mantissa;
                    do
                    {
                        ++e;
                        m <<= 1;
                    }
                    while (0 == (m & 0x400));
                    bits = sign |
                        (static_cast<uint32_t>(127 - 15 - e) << 23) |
                        ((m & 0x3FF) << 13);
                }
            }
            else if (31 == exponent)
            {
                bits = sign | 0x7F800000 | (mantissa << 13);
            }
            else
            {
                bits = sign | ((exponent + 127 - 15) << 23) | (mantissa << 13);
            }
            float out = 0.F;
            std::memcpy(&out, &bits, 4);
            return out;
        }

        // The least and the greatest of the samples of one kind, as the
        // samples are kept: the range is of those, and made floats once.
        template<typename T>
        struct Limits
        {
            T min = std::numeric_limits<T>::max();
            T max = std::numeric_limits<T>::lowest();
            bool any = false;

            void add(const Limits<T>& other)
            {
                if (other.any)
                {
                    min = std::min(min, other.min);
                    max = std::max(max, other.max);
                    any = true;
                }
            }
        };

        // Half floats are compared as integers that order as they do: the
        // bits as they are for what is not negative, and their negative
        // for what is.
        int32_t halfKey(uint16_t value)
        {
            return (value & 0x8000) ?
                -static_cast<int32_t>(value & 0x7FFF) :
                static_cast<int32_t>(value);
        }

        uint16_t fromHalfKey(int32_t value)
        {
            return value < 0 ?
                static_cast<uint16_t>(0x8000 | static_cast<uint16_t>(-value)) :
                static_cast<uint16_t>(value);
        }

        // Floats the same way, which is several times as fast as
        // comparing them as floats: the compiler compares integers many
        // at a time.
        int32_t floatKey(uint32_t bits)
        {
            return (bits & 0x80000000) ?
                -static_cast<int32_t>(bits & 0x7FFFFFFF) :
                static_cast<int32_t>(bits);
        }

        float fromFloatKey(int32_t value)
        {
            const uint32_t bits = value < 0 ?
                (0x80000000 | static_cast<uint32_t>(-value)) :
                static_cast<uint32_t>(value);
            float out = 0.F;
            std::memcpy(&out, &bits, 4);
            return out;
        }

        // The limits of each channel.
        template<typename T>
        using Channels = std::array<Limits<T>, 4>;

        // The samples of rows of interleaved pixels, channel by channel.
        template<typename T, typename U, typename F>
        Channels<U> rows(
            const uint8_t* data,
            size_t stride,
            int w,
            int row0,
            int row1,
            int channels,
            F sample)
        {
            Channels<U> out;
            for (int y = row0; y < row1; ++y)
            {
                const T* p = reinterpret_cast<const T*>(data + y * stride);
                for (int x = 0; x < w; ++x, p += channels)
                {
                    for (int c = 0; c < channels; ++c)
                    {
                        U value = U();
                        if (sample(p[c], value))
                        {
                            out[c].min = std::min(out[c].min, value);
                            out[c].max = std::max(out[c].max, value);
                            out[c].any = true;
                        }
                    }
                }
            }
            return out;
        }

        // The rows of an image, on as many threads as it is worth: a 4K
        // picture is tens of millions of samples, and is read as it is
        // first drawn.
        template<typename T, typename U, typename F>
        Channels<U> image(
            const uint8_t* data,
            size_t stride,
            int w,
            int h,
            int channels,
            F sample)
        {
            const size_t samples = static_cast<size_t>(w) * h * channels;
            const int threads = samples >= 4 * 1024 * 1024 ?
                std::min(4, h) :
                1;
            if (threads <= 1)
            {
                return rows<T, U, F>(data, stride, w, 0, h, channels, sample);
            }
            std::vector<std::future<Channels<U> > > futures;
            for (int i = 0; i < threads; ++i)
            {
                const int row0 = h * i / threads;
                const int row1 = h * (i + 1) / threads;
                futures.push_back(std::async(
                    std::launch::async,
                    [=]
                    {
                        return rows<T, U, F>(data, stride, w, row0, row1, channels, sample);
                    }));
            }
            Channels<U> out;
            for (auto& i : futures)
            {
                const Channels<U> part = i.get();
                for (size_t c = 0; c < out.size(); ++c)
                {
                    out[c].add(part[c]);
                }
            }
            return out;
        }

        // A range from limits, each made a float.
        template<typename U, typename F>
        std::optional<ImageRange> toRange(const Limits<U>& limits, F toFloat)
        {
            std::optional<ImageRange> out;
            if (limits.any)
            {
                out = ImageRange{ toFloat(limits.min), toFloat(limits.max) };
            }
            return out;
        }

        // The ranges of the channels as they are drawn: one channel is
        // drawn as gray, and the last of two and of four is the alpha.
        template<typename U, typename F>
        ImageRanges toRanges(const Channels<U>& limits, int channels, F toFloat)
        {
            ImageRanges out;
            switch (channels)
            {
            case 1:
            case 2:
                out.channels[0] = toRange(limits[0], toFloat);
                out.channels[1] = out.channels[0];
                out.channels[2] = out.channels[0];
                if (2 == channels)
                {
                    out.channels[3] = toRange(limits[1], toFloat);
                }
                break;
            default:
                for (int c = 0; c < channels && c < 4; ++c)
                {
                    out.channels[c] = toRange(limits[c], toFloat);
                }
                break;
            }
            return out;
        }
    }

    ImageRanges getImageRanges(const std::shared_ptr<ftk::Image>& value)
    {
        ImageRanges out;
        if (!value || !value->isValid() || !value->getData())
        {
            return out;
        }
        const ftk::ImageInfo& info = value->getInfo();
        if (info.layout.endian != ftk::getEndian())
        {
            return out;
        }
        const int w = info.size.w;
        const int h = info.size.h;
        const uint8_t* data = value->getData();
        const size_t stride = info.getByteCount() / h;
        const int channels = ftk::getChannelCount(info.type);
        const auto u8 = [](uint8_t in, uint8_t& value) { value = in; return true; };
        const auto u16 = [](uint16_t in, uint16_t& value) { value = in; return true; };
        const auto u32 = [](uint32_t in, uint32_t& value) { value = in; return true; };
        const auto f16 = [](uint16_t in, int32_t& value)
        {
            value = halfKey(in);
            return (in & 0x7C00) != 0x7C00;
        };
        const auto f32 = [](uint32_t in, int32_t& value)
        {
            value = floatKey(in);
            return (in & 0x7F800000) != 0x7F800000;
        };
        const auto halfToFloat = [](int32_t value) { return fromHalf(fromHalfKey(value)); };
        switch (info.type)
        {
        case ftk::ImageType::L_U8:
        case ftk::ImageType::LA_U8:
        case ftk::ImageType::RGB_U8:
        case ftk::ImageType::RGBA_U8:
            out = toRanges(
                image<uint8_t, uint8_t>(data, stride, w, h, channels, u8),
                channels,
                [](uint8_t value) { return value / 255.F; });
            break;
        case ftk::ImageType::L_U16:
        case ftk::ImageType::LA_U16:
        case ftk::ImageType::RGB_U16:
        case ftk::ImageType::RGBA_U16:
            out = toRanges(
                image<uint16_t, uint16_t>(data, stride, w, h, channels, u16),
                channels,
                [](uint16_t value) { return value / 65535.F; });
            break;
        case ftk::ImageType::L_U32:
        case ftk::ImageType::LA_U32:
        case ftk::ImageType::RGB_U32:
        case ftk::ImageType::RGBA_U32:
            out = toRanges(
                image<uint32_t, uint32_t>(data, stride, w, h, channels, u32),
                channels,
                [](uint32_t value) { return static_cast<float>(value / 4294967295.0); });
            break;
        case ftk::ImageType::L_F16:
        case ftk::ImageType::LA_F16:
        case ftk::ImageType::RGB_F16:
        case ftk::ImageType::RGBA_F16:
            out = toRanges(
                image<uint16_t, int32_t>(data, stride, w, h, channels, f16),
                channels,
                halfToFloat);
            break;
        case ftk::ImageType::RGB_F16_P:
            // Three planes, one after another, each the rows of one
            // channel.
            for (int c = 0; c < 3; ++c)
            {
                const size_t plane = static_cast<size_t>(w) * h * 2;
                const auto limits = image<uint16_t, int32_t>(
                    data + c * plane, static_cast<size_t>(w) * 2, w, h, 1, f16);
                out.channels[c] = toRange(limits[0], halfToFloat);
            }
            break;
        case ftk::ImageType::L_F32:
        case ftk::ImageType::LA_F32:
        case ftk::ImageType::RGB_F32:
        case ftk::ImageType::RGBA_F32:
            out = toRanges(
                image<uint32_t, int32_t>(data, stride, w, h, channels, f32),
                channels,
                [](int32_t value) { return fromFloatKey(value); });
            break;
        default: break;
        }
        return out;
    }

    std::optional<ImageRange> getImageColorRange(
        const std::shared_ptr<ftk::Image>& value,
        float apart)
    {
        std::optional<ImageRange> out;
        if (!value ||
            !value->isValid() ||
            !value->getData() ||
            ftk::ImageType::RGBA_F32 != value->getType() ||
            value->getInfo().layout.endian != ftk::getEndian())
        {
            return out;
        }
        const ftk::ImageInfo& info = value->getInfo();
        const size_t stride = info.getByteCount() / info.size.h;
        const auto each = [&info, &value, stride](const std::function<void(float)>& f)
        {
            for (int y = 0; y < info.size.h; ++y)
            {
                const float* p = reinterpret_cast<const float*>(value->getData() + y * stride);
                for (int x = 0; x < info.size.w; ++x, p += 4)
                {
                    for (int c = 0; c < 3; ++c)
                    {
                        if (std::isfinite(p[c]))
                        {
                            f(p[c]);
                        }
                    }
                }
            }
        };
        bool any = false;
        float min = 0.F;
        float max = 0.F;
        each(
            [&any, &min, &max](float v)
            {
                min = any ? std::min(min, v) : v;
                max = any ? std::max(max, v) : v;
                any = true;
            });
        if (!any)
        {
            return out;
        }
        // The greatest of what is below the greatest, and the least of
        // what is above the least.
        std::optional<float> below;
        std::optional<float> above;
        each(
            [min, max, &below, &above](float v)
            {
                if (v < max && (!below.has_value() || v > *below))
                {
                    below = v;
                }
                if (v > min && (!above.has_value() || v < *above))
                {
                    above = v;
                }
            });
        float low = min;
        float high = max;
        if (below.has_value() && above.has_value())
        {
            // Both ends apart from what is between them, which neither
            // can be told to be from the whole extent: each is most of
            // it.
            const float inner = *below - *above;
            if (inner > 0.F &&
                (max - *below) > apart * inner &&
                (*above - min) > apart * inner)
            {
                low = *above;
                high = *below;
            }
            else
            {
                if (*below > low && (high - *below) > apart * (*below - low))
                {
                    high = *below;
                }
                if (*above < high && (*above - low) > apart * (high - *above))
                {
                    low = *above;
                }
            }
        }
        out = ImageRange{ low, high };
        return out;
    }

    ImageHistogram getImageHistogram(
        const std::shared_ptr<ftk::Image>& value,
        const ImageRange& range,
        size_t steps)
    {
        ImageHistogram out;
        out.range = range;
        const float width = range.max - range.min;
        if (!value ||
            !value->isValid() ||
            !value->getData() ||
            ftk::ImageType::RGBA_F32 != value->getType() ||
            value->getInfo().layout.endian != ftk::getEndian() ||
            0 == steps ||
            !(width > 0.F) ||
            !std::isfinite(width))
        {
            return out;
        }
        for (auto& channel : out.channels)
        {
            channel.assign(steps, 0);
        }
        const ftk::ImageInfo& info = value->getInfo();
        const size_t stride = info.getByteCount() / info.size.h;
        const float scale = static_cast<float>(steps) / width;
        const int last = static_cast<int>(steps) - 1;
        for (int y = 0; y < info.size.h; ++y)
        {
            const float* p = reinterpret_cast<const float*>(value->getData() + y * stride);
            for (int x = 0; x < info.size.w; ++x, p += 4)
            {
                for (int c = 0; c < 3; ++c)
                {
                    const float v = p[c];
                    if (std::isfinite(v))
                    {
                        const int step = std::clamp(
                            static_cast<int>(std::floor((v - range.min) * scale)),
                            0,
                            last);
                        ++out.channels[c][step];
                    }
                }
            }
        }
        return out;
    }
}
