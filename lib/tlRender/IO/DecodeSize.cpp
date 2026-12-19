// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/IO/DecodeSize.h>

#include <ftk/Core/Error.h>
#include <ftk/Core/String.h>

#include <half.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <sstream>
#include <type_traits>
#include <vector>

namespace tl
{
    FTK_ENUM_IMPL(
        DecodeSize,
        "Full",
        "Half",
        "Quarter",
        "Eighth");

    int getDivisor(DecodeSize value)
    {
        int out = 1;
        switch (value)
        {
        case DecodeSize::Half: out = 2; break;
        case DecodeSize::Quarter: out = 4; break;
        case DecodeSize::Eighth: out = 8; break;
        default: break;
        }
        return out;
    }

    ftk::Size2I getDecodedSize(const ftk::Size2I& size, int divisor)
    {
        const int d = std::max(divisor, 1);
        return ftk::Size2I((size.w + d - 1) / d, (size.h + d - 1) / d);
    }

    IOOptions getOptions(DecodeSize value)
    {
        IOOptions out;
        std::stringstream ss;
        ss << value;
        out["DecodeSize"] = ss.str();
        return out;
    }

    std::optional<DecodeSize> getDecodeSize(const IOOptions& options)
    {
        std::optional<DecodeSize> out;
        const auto i = options.find("DecodeSize");
        if (i != options.end())
        {
            DecodeSize value = DecodeSize::Full;
            if (from_string(i->second, value))
            {
                out = value;
            }
        }
        return out;
    }

    namespace
    {
        //! The average of a block's sum: whole numbers to the nearest, the
        //! others as they come.
        template<typename T, typename Sum>
        inline T average(Sum sum, int count)
        {
            if constexpr (std::is_integral_v<Sum>)
            {
                return static_cast<T>((sum + static_cast<Sum>(count / 2)) / static_cast<Sum>(count));
            }
            else
            {
                return static_cast<T>(sum / static_cast<Sum>(count));
            }
        }

        //! A row of whole two by two blocks, the number of channels known
        //! to the compiler: the case that matters, a picture at half its
        //! size, in loops it can make wide.
        template<typename T, typename Sum, int C>
        inline void reduceRow2(const T* r0, const T* r1, T* out, int count)
        {
            for (int i = 0; i < count; ++i)
            {
                for (int c = 0; c < C; ++c)
                {
                    const Sum sum =
                        static_cast<Sum>(r0[(2 * i) * C + c]) +
                        static_cast<Sum>(r0[(2 * i + 1) * C + c]) +
                        static_cast<Sum>(r1[(2 * i) * C + c]) +
                        static_cast<Sum>(r1[(2 * i + 1) * C + c]);
                    if constexpr (std::is_integral_v<Sum>)
                    {
                        out[i * C + c] = static_cast<T>((sum + 2) >> 2);
                    }
                    else
                    {
                        out[i * C + c] = static_cast<T>(sum * static_cast<Sum>(.25));
                    }
                }
            }
        }

        //! A row added into the sums of its whole blocks, any size of
        //! block, the number of channels known to the compiler.
        template<typename T, typename Sum, int C>
        inline void sumRow(const T* row, Sum* sums, int count, int d)
        {
            for (int i = 0; i < count; ++i)
            {
                for (int x = 0; x < d; ++x)
                {
                    for (int c = 0; c < C; ++c)
                    {
                        sums[i * C + c] += static_cast<Sum>(row[(i * d + x) * C + c]);
                    }
                }
            }
        }

        //! One plane reduced: rows of pixels of a number of channels, each
        //! output pixel the average of a block of the input's. The blocks
        //! at the right and the bottom are of what pixels there are.
        template<typename T, typename Sum>
        void reducePlane(
            const uint8_t* in,
            size_t inStride,
            int inW,
            int inH,
            uint8_t* out,
            size_t outStride,
            int outW,
            int outH,
            int channels,
            int d)
        {
            // The columns whose blocks are whole; the one after them, if
            // there is one, is of the columns left over.
            const int fullW = inW / d;
            std::vector<Sum> sums(static_cast<size_t>(outW) * channels);
            for (int oy = 0; oy < outH; ++oy)
            {
                const int y0 = oy * d;
                const int y1 = std::min(y0 + d, inH);
                const int rows = y1 - y0;
                T* outRow = reinterpret_cast<T*>(out + outStride * oy);
                int done = 0;
                if (2 == d && 2 == rows && channels >= 1 && channels <= 4)
                {
                    const T* r0 = reinterpret_cast<const T*>(in + inStride * y0);
                    const T* r1 = reinterpret_cast<const T*>(in + inStride * (y0 + 1));
                    switch (channels)
                    {
                    case 1: reduceRow2<T, Sum, 1>(r0, r1, outRow, fullW); break;
                    case 2: reduceRow2<T, Sum, 2>(r0, r1, outRow, fullW); break;
                    case 3: reduceRow2<T, Sum, 3>(r0, r1, outRow, fullW); break;
                    default: reduceRow2<T, Sum, 4>(r0, r1, outRow, fullW); break;
                    }
                    done = fullW;
                }
                else if (fullW > 0 && channels >= 1 && channels <= 4)
                {
                    // The other sizes: the whole blocks summed a row at a
                    // time, then divided.
                    std::fill(sums.begin(), sums.begin() + static_cast<size_t>(fullW) * channels, Sum(0));
                    for (int y = y0; y < y1; ++y)
                    {
                        const T* row = reinterpret_cast<const T*>(in + inStride * y);
                        switch (channels)
                        {
                        case 1: sumRow<T, Sum, 1>(row, sums.data(), fullW, d); break;
                        case 2: sumRow<T, Sum, 2>(row, sums.data(), fullW, d); break;
                        case 3: sumRow<T, Sum, 3>(row, sums.data(), fullW, d); break;
                        default: sumRow<T, Sum, 4>(row, sums.data(), fullW, d); break;
                        }
                    }
                    const int count = d * rows;
                    const size_t n = static_cast<size_t>(fullW) * channels;
                    for (size_t i = 0; i < n; ++i)
                    {
                        outRow[i] = average<T, Sum>(sums[i], count);
                    }
                    done = fullW;
                }
                if (done < outW)
                {
                    // The columns left over, and any other number of
                    // channels: summed down the block's rows, then divided.
                    std::fill(sums.begin(), sums.end(), Sum(0));
                    for (int y = y0; y < y1; ++y)
                    {
                        const T* row = reinterpret_cast<const T*>(in + inStride * y);
                        for (int ox = done; ox < outW; ++ox)
                        {
                            const int x1 = std::min(ox * d + d, inW);
                            Sum* sum = sums.data() + static_cast<size_t>(ox) * channels;
                            for (int x = ox * d; x < x1; ++x)
                            {
                                const T* p = row + static_cast<size_t>(x) * channels;
                                for (int c = 0; c < channels; ++c)
                                {
                                    sum[c] += static_cast<Sum>(p[c]);
                                }
                            }
                        }
                    }
                    for (int ox = done; ox < outW; ++ox)
                    {
                        const int count = (std::min(ox * d + d, inW) - ox * d) * rows;
                        const Sum* sum = sums.data() + static_cast<size_t>(ox) * channels;
                        T* p = outRow + static_cast<size_t>(ox) * channels;
                        for (int c = 0; c < channels; ++c)
                        {
                            p[c] = average<T, Sum>(sum[c], count);
                        }
                    }
                }
            }
        }

        //! Ten bits each of red, green and blue in a word, the red in the
        //! high bits.
        void reducePlaneU10(
            const uint8_t* in,
            size_t inStride,
            int inW,
            int inH,
            uint8_t* out,
            size_t outStride,
            int outW,
            int outH,
            int d)
        {
            std::vector<uint32_t> sums(static_cast<size_t>(outW) * 3);
            for (int oy = 0; oy < outH; ++oy)
            {
                std::fill(sums.begin(), sums.end(), 0U);
                const int y0 = oy * d;
                const int y1 = std::min(y0 + d, inH);
                for (int y = y0; y < y1; ++y)
                {
                    const uint32_t* row = reinterpret_cast<const uint32_t*>(in + inStride * y);
                    for (int ox = 0; ox < outW; ++ox)
                    {
                        const int x1 = std::min(ox * d + d, inW);
                        uint32_t* sum = sums.data() + static_cast<size_t>(ox) * 3;
                        for (int x = ox * d; x < x1; ++x)
                        {
                            const uint32_t v = row[x];
                            sum[0] += (v >> 22) & 0x3FF;
                            sum[1] += (v >> 12) & 0x3FF;
                            sum[2] += (v >> 2) & 0x3FF;
                        }
                    }
                }
                uint32_t* outRow = reinterpret_cast<uint32_t*>(out + outStride * oy);
                const int rows = y1 - y0;
                for (int ox = 0; ox < outW; ++ox)
                {
                    const uint32_t count = static_cast<uint32_t>(
                        (std::min(ox * d + d, inW) - ox * d) * rows);
                    const uint32_t* sum = sums.data() + static_cast<size_t>(ox) * 3;
                    outRow[ox] =
                        (((sum[0] + count / 2) / count) << 22) |
                        (((sum[1] + count / 2) / count) << 12) |
                        (((sum[2] + count / 2) / count) << 2);
                }
            }
        }

        size_t alignedStride(size_t bytes, int alignment)
        {
            const size_t a = static_cast<size_t>(std::max(alignment, 1));
            return (bytes + a - 1) / a * a;
        }

        enum class Sample { U8, U16, U32, F16, F32 };

        void reduce(
            Sample sample,
            const uint8_t* in,
            size_t inStride,
            const ftk::Size2I& inSize,
            uint8_t* out,
            size_t outStride,
            const ftk::Size2I& outSize,
            int channels,
            int d)
        {
            switch (sample)
            {
            case Sample::U8:
                reducePlane<uint8_t, uint32_t>(
                    in, inStride, inSize.w, inSize.h, out, outStride, outSize.w, outSize.h, channels, d);
                break;
            case Sample::U16:
                reducePlane<uint16_t, uint32_t>(
                    in, inStride, inSize.w, inSize.h, out, outStride, outSize.w, outSize.h, channels, d);
                break;
            case Sample::U32:
                reducePlane<uint32_t, uint64_t>(
                    in, inStride, inSize.w, inSize.h, out, outStride, outSize.w, outSize.h, channels, d);
                break;
            case Sample::F16:
                reducePlane<half, float>(
                    in, inStride, inSize.w, inSize.h, out, outStride, outSize.w, outSize.h, channels, d);
                break;
            case Sample::F32:
                reducePlane<float, float>(
                    in, inStride, inSize.w, inSize.h, out, outStride, outSize.w, outSize.h, channels, d);
                break;
            }
        }
    }

    std::shared_ptr<ftk::Image> reduceImage(
        const std::shared_ptr<ftk::Image>& image,
        int d)
    {
        if (!image || d < 2 || 0 != image->getTextureHandle() || !image->getData())
            return nullptr;
        const ftk::ImageInfo& info = image->getInfo();
        if (!info.isValid() || info.layout.endian != ftk::getEndian())
            return nullptr;

        ftk::ImageInfo outInfo = info;
        outInfo.size = getDecodedSize(info.size, d);
        const ftk::Size2I& inSize = info.size;
        const ftk::Size2I& outSize = outInfo.size;
        const uint8_t* in = image->getData();

        // The interleaved types: their samples, and how many to a pixel.
        Sample sample = Sample::U8;
        int channels = 0;
        switch (info.type)
        {
        case ftk::ImageType::L_U8: channels = 1; sample = Sample::U8; break;
        case ftk::ImageType::L_U16: channels = 1; sample = Sample::U16; break;
        case ftk::ImageType::L_U32: channels = 1; sample = Sample::U32; break;
        case ftk::ImageType::L_F16: channels = 1; sample = Sample::F16; break;
        case ftk::ImageType::L_F32: channels = 1; sample = Sample::F32; break;
        case ftk::ImageType::LA_U8: channels = 2; sample = Sample::U8; break;
        case ftk::ImageType::LA_U16: channels = 2; sample = Sample::U16; break;
        case ftk::ImageType::LA_U32: channels = 2; sample = Sample::U32; break;
        case ftk::ImageType::LA_F16: channels = 2; sample = Sample::F16; break;
        case ftk::ImageType::LA_F32: channels = 2; sample = Sample::F32; break;
        case ftk::ImageType::RGB_U8: channels = 3; sample = Sample::U8; break;
        case ftk::ImageType::RGB_U16: channels = 3; sample = Sample::U16; break;
        case ftk::ImageType::RGB_U32: channels = 3; sample = Sample::U32; break;
        case ftk::ImageType::RGB_F16: channels = 3; sample = Sample::F16; break;
        case ftk::ImageType::RGB_F32: channels = 3; sample = Sample::F32; break;
        case ftk::ImageType::RGBA_U8: channels = 4; sample = Sample::U8; break;
        case ftk::ImageType::RGBA_U16: channels = 4; sample = Sample::U16; break;
        case ftk::ImageType::RGBA_U32: channels = 4; sample = Sample::U32; break;
        case ftk::ImageType::RGBA_F16: channels = 4; sample = Sample::F16; break;
        case ftk::ImageType::RGBA_F32: channels = 4; sample = Sample::F32; break;
        default: break;
        }

        std::shared_ptr<ftk::Image> out;
        if (channels > 0)
        {
            const size_t bytes =
                Sample::U8 == sample ? 1 :
                (Sample::U16 == sample || Sample::F16 == sample ? 2 : 4);
            out = ftk::Image::create(outInfo);
            reduce(
                sample,
                in,
                alignedStride(static_cast<size_t>(inSize.w) * channels * bytes, info.layout.alignment),
                inSize,
                out->getData(),
                alignedStride(static_cast<size_t>(outSize.w) * channels * bytes, info.layout.alignment),
                outSize,
                channels,
                d);
        }
        else if (ftk::ImageType::RGB_U10 == info.type)
        {
            out = ftk::Image::create(outInfo);
            reducePlaneU10(
                in,
                alignedStride(static_cast<size_t>(inSize.w) * 4, info.layout.alignment),
                inSize.w,
                inSize.h,
                out->getData(),
                alignedStride(static_cast<size_t>(outSize.w) * 4, info.layout.alignment),
                outSize.w,
                outSize.h,
                d);
        }
        else if (ftk::ImageType::RGB_F16_P == info.type)
        {
            // Three planes of half floats, each with rows aligned.
            out = ftk::Image::create(outInfo);
            const size_t inStride = alignedStride(static_cast<size_t>(inSize.w) * 2, info.layout.alignment);
            const size_t outStride = alignedStride(static_cast<size_t>(outSize.w) * 2, info.layout.alignment);
            for (int plane = 0; plane < 3; ++plane)
            {
                reduce(
                    Sample::F16,
                    in + inStride * inSize.h * plane,
                    inStride,
                    inSize,
                    out->getData() + outStride * outSize.h * plane,
                    outStride,
                    outSize,
                    1,
                    d);
            }
        }
        else
        {
            // The YUV types: the luma, then the chroma at its own size, in
            // two planes or in one with the two interleaved. No padding.
            bool yuv = true;
            bool wide = false;
            bool semiPlanar = false;
            int chromaX = 1;
            int chromaY = 1;
            switch (info.type)
            {
            case ftk::ImageType::YUV_420P_U8: chromaX = 2; chromaY = 2; break;
            case ftk::ImageType::YUV_422P_U8: chromaX = 2; break;
            case ftk::ImageType::YUV_444P_U8: break;
            case ftk::ImageType::YUV_420P_U16: chromaX = 2; chromaY = 2; wide = true; break;
            case ftk::ImageType::YUV_422P_U16: chromaX = 2; wide = true; break;
            case ftk::ImageType::YUV_444P_U16: wide = true; break;
            case ftk::ImageType::YUV_420SP_U8: chromaX = 2; chromaY = 2; semiPlanar = true; break;
            case ftk::ImageType::YUV_420SP_U16: chromaX = 2; chromaY = 2; semiPlanar = true; wide = true; break;
            default: yuv = false; break;
            }
            if (yuv)
            {
                out = ftk::Image::create(outInfo);
                const Sample s = wide ? Sample::U16 : Sample::U8;
                const size_t bytes = wide ? 2 : 1;
                const ftk::Size2I inChroma(
                    (inSize.w + chromaX - 1) / chromaX,
                    (inSize.h + chromaY - 1) / chromaY);
                const ftk::Size2I outChroma(
                    (outSize.w + chromaX - 1) / chromaX,
                    (outSize.h + chromaY - 1) / chromaY);
                const uint8_t* inPlane = in;
                uint8_t* outPlane = out->getData();
                reduce(
                    s, inPlane, inSize.w * bytes, inSize,
                    outPlane, outSize.w * bytes, outSize, 1, d);
                inPlane += static_cast<size_t>(inSize.w) * inSize.h * bytes;
                outPlane += static_cast<size_t>(outSize.w) * outSize.h * bytes;
                if (semiPlanar)
                {
                    reduce(
                        s, inPlane, inChroma.w * 2 * bytes, inChroma,
                        outPlane, outChroma.w * 2 * bytes, outChroma, 2, d);
                }
                else
                {
                    for (int plane = 0; plane < 2; ++plane)
                    {
                        reduce(
                            s, inPlane, inChroma.w * bytes, inChroma,
                            outPlane, outChroma.w * bytes, outChroma, 1, d);
                        inPlane += static_cast<size_t>(inChroma.w) * inChroma.h * bytes;
                        outPlane += static_cast<size_t>(outChroma.w) * outChroma.h * bytes;
                    }
                }
            }
        }
        if (out)
        {
            out->setTags(image->getTags());
        }
        return out;
    }

    void applyDecodeSize(VideoData& data, const IOOptions& options)
    {
        if (!data.image || data.size.isValid())
            return;
        const auto decodeSize = getDecodeSize(options);
        if (!decodeSize.has_value())
            return;
        const int divisor = getDivisor(decodeSize.value());
        if (divisor < 2)
            return;
        if (auto reduced = reduceImage(data.image, divisor))
        {
            data.size = data.image->getSize();
            data.image = reduced;
        }
    }
}
