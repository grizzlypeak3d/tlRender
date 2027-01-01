// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/Core/ImageRange.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <future>
#include <limits>
#include <vector>

namespace tl
{
    namespace
    {
        const size_t cacheMax = 16;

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

        // The color samples of rows of interleaved pixels: colors of each
        // pixel's channels are color, and the rest alpha.
        template<typename T, typename U, typename F>
        Limits<U> rows(
            const uint8_t* data,
            size_t stride,
            int w,
            int row0,
            int row1,
            int channels,
            int colors,
            F sample)
        {
            Limits<U> out;
            for (int y = row0; y < row1; ++y)
            {
                const T* p = reinterpret_cast<const T*>(data + y * stride);
                for (int x = 0; x < w; ++x, p += channels)
                {
                    for (int c = 0; c < colors; ++c)
                    {
                        U value = U();
                        if (sample(p[c], value))
                        {
                            out.min = std::min(out.min, value);
                            out.max = std::max(out.max, value);
                            out.any = true;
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
        Limits<U> image(
            const uint8_t* data,
            size_t stride,
            int w,
            int h,
            int channels,
            int colors,
            F sample)
        {
            const size_t samples = static_cast<size_t>(w) * h * colors;
            const int threads = samples >= 4 * 1024 * 1024 ?
                std::min(4, h) :
                1;
            if (threads <= 1)
            {
                return rows<T, U, F>(data, stride, w, 0, h, channels, colors, sample);
            }
            std::vector<std::future<Limits<U> > > futures;
            for (int i = 0; i < threads; ++i)
            {
                const int row0 = h * i / threads;
                const int row1 = h * (i + 1) / threads;
                futures.push_back(std::async(
                    std::launch::async,
                    [=]
                    {
                        return rows<T, U, F>(data, stride, w, row0, row1, channels, colors, sample);
                    }));
            }
            Limits<U> out;
            for (auto& i : futures)
            {
                out.add(i.get());
            }
            return out;
        }
    }

    std::optional<ImageRange> getImageRange(const std::shared_ptr<ftk::Image>& value)
    {
        std::optional<ImageRange> out;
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
        // One and three channels are all color; the last of two and of
        // four is the alpha.
        const int colors = (2 == channels || 4 == channels) ? channels - 1 : channels;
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
        switch (info.type)
        {
        case ftk::ImageType::L_U8:
        case ftk::ImageType::LA_U8:
        case ftk::ImageType::RGB_U8:
        case ftk::ImageType::RGBA_U8:
        {
            const auto l = image<uint8_t, uint8_t>(data, stride, w, h, channels, colors, u8);
            if (l.any)
            {
                out = ImageRange{ l.min / 255.F, l.max / 255.F };
            }
            break;
        }
        case ftk::ImageType::L_U16:
        case ftk::ImageType::LA_U16:
        case ftk::ImageType::RGB_U16:
        case ftk::ImageType::RGBA_U16:
        {
            const auto l = image<uint16_t, uint16_t>(data, stride, w, h, channels, colors, u16);
            if (l.any)
            {
                out = ImageRange{ l.min / 65535.F, l.max / 65535.F };
            }
            break;
        }
        case ftk::ImageType::L_U32:
        case ftk::ImageType::LA_U32:
        case ftk::ImageType::RGB_U32:
        case ftk::ImageType::RGBA_U32:
        {
            const auto l = image<uint32_t, uint32_t>(data, stride, w, h, channels, colors, u32);
            if (l.any)
            {
                out = ImageRange{
                    static_cast<float>(l.min / 4294967295.0),
                    static_cast<float>(l.max / 4294967295.0) };
            }
            break;
        }
        case ftk::ImageType::L_F16:
        case ftk::ImageType::LA_F16:
        case ftk::ImageType::RGB_F16:
        case ftk::ImageType::RGBA_F16:
        {
            const auto l = image<uint16_t, int32_t>(data, stride, w, h, channels, colors, f16);
            if (l.any)
            {
                out = ImageRange{
                    fromHalf(fromHalfKey(l.min)),
                    fromHalf(fromHalfKey(l.max)) };
            }
            break;
        }
        case ftk::ImageType::RGB_F16_P:
        {
            // Three planes, one after another: so many rows of one
            // channel.
            const auto l = image<uint16_t, int32_t>(
                data, static_cast<size_t>(w) * 2, w, h * 3, 1, 1, f16);
            if (l.any)
            {
                out = ImageRange{
                    fromHalf(fromHalfKey(l.min)),
                    fromHalf(fromHalfKey(l.max)) };
            }
            break;
        }
        case ftk::ImageType::L_F32:
        case ftk::ImageType::LA_F32:
        case ftk::ImageType::RGB_F32:
        case ftk::ImageType::RGBA_F32:
        {
            const auto l = image<uint32_t, int32_t>(data, stride, w, h, channels, colors, f32);
            if (l.any)
            {
                out = ImageRange{ fromFloatKey(l.min), fromFloatKey(l.max) };
            }
            break;
        }
        default: break;
        }
        return out;
    }

    std::optional<ImageRange> ImageRangeCache::get(const std::shared_ptr<ftk::Image>& value)
    {
        if (!value)
        {
            return std::nullopt;
        }
        // An image that has gone may have another at its address.
        for (auto i = _items.begin(); i != _items.end(); ++i)
        {
            if (i->key == value.get() && i->image.lock() == value)
            {
                _items.splice(_items.begin(), _items, i);
                return _items.front().range;
            }
        }
        Item item;
        item.image = value;
        item.key = value.get();
        item.range = getImageRange(value);
        _items.push_front(item);
        while (_items.size() > cacheMax)
        {
            _items.pop_back();
        }
        return _items.front().range;
    }
}
