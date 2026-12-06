// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/Timeline/Scope.h>

#include <ftk/Core/Error.h>
#include <ftk/Core/String.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <sstream>

namespace tl
{
    FTK_ENUM_IMPL(
        Scope,
        "Waveform",
        "RGB Waveform",
        "RGB Parade",
        "Vectorscope",
        "Histogram");

    namespace
    {
        // How bright a bin is for its count: this many times what an even
        // spread of the picture over the scope would give it is most of
        // the way to white (1 - 1/e).
        const float gain = 4.F;

        // How bright the histogram's bars are: less than white, so that
        // where the three channels overlap is not the brightest thing on
        // the screen.
        const uint8_t histogramLevel = 176;

        // Rec. 709.
        const float lumaR = .2126F;
        const float lumaG = .7152F;
        const float lumaB = .0722F;
        const float cbScale = 1.8556F;
        const float crScale = 1.5748F;

        inline float clamp01(float value)
        {
            // NaN compares false both ways and comes out zero.
            return value > 0.F ? (value < 1.F ? value : 1.F) : 0.F;
        }

        inline int getBin(float value, int count)
        {
            return static_cast<int>(clamp01(value) * (count - 1) + .5F);
        }

        // The picture's pixels, as floats, whichever way it is stored.
        class Pixels
        {
        public:
            Pixels(const std::shared_ptr<ftk::Image>& picture)
            {
                if (picture)
                {
                    const ftk::ImageInfo& info = picture->getInfo();
                    _u8 = ftk::ImageType::RGBA_U8 == info.type;
                    if (_u8 || ftk::ImageType::RGBA_F32 == info.type)
                    {
                        _w = info.size.w;
                        _h = info.size.h;
                        _mirrorX = info.layout.mirror.x;
                        const size_t align = std::max(1, info.layout.alignment);
                        _rowBytes = (_w * (_u8 ? 4 : 16) + align - 1) / align * align;
                        _data = picture->getData();
                    }
                }
            }

            bool isValid() const { return _data && _w > 0 && _h > 0; }
            int w() const { return _w; }
            int h() const { return _h; }

            // A pixel, x counted from the picture's left. Which row is
            // first makes no difference to a scope.
            inline void get(int x, int y, float out[4]) const
            {
                const int sx = _mirrorX ? (_w - 1 - x) : x;
                const uint8_t* p = _data + y * _rowBytes;
                if (_u8)
                {
                    p += sx * 4;
                    out[0] = p[0] / 255.F;
                    out[1] = p[1] / 255.F;
                    out[2] = p[2] / 255.F;
                    out[3] = p[3] / 255.F;
                }
                else
                {
                    std::memcpy(out, p + sx * 16, 16);
                }
            }

        private:
            const uint8_t* _data = nullptr;
            int _w = 0;
            int _h = 0;
            bool _u8 = false;
            bool _mirrorX = false;
            size_t _rowBytes = 0;
        };

        // Counts as brightness, for one to three channels of counts.
        std::shared_ptr<ftk::Image> toImage(
            const std::vector<uint32_t>& counts,
            const ftk::Size2I& size,
            int channels,
            float even)
        {
            ftk::ImageInfo info(size, ftk::ImageType::RGBA_U8);
            info.layout.mirror.y = true;
            auto out = ftk::Image::create(info);
            const float scale = -1.F / (std::max(1.F, even) * gain);
            // The brightness for the counts that come up most, worked out
            // once.
            std::array<uint8_t, 256> table;
            for (size_t i = 0; i < table.size(); ++i)
            {
                table[i] = static_cast<uint8_t>((1.F - std::exp(i * scale)) * 255.F + .5F);
            }
            const auto brightness = [&table, scale](uint32_t count) -> uint8_t
            {
                return count < table.size() ?
                    table[count] :
                    static_cast<uint8_t>((1.F - std::exp(count * scale)) * 255.F + .5F);
            };
            uint8_t* p = out->getData();
            const uint32_t* c = counts.data();
            const size_t pixels = static_cast<size_t>(size.w) * size.h;
            for (size_t i = 0; i < pixels; ++i, p += 4)
            {
                if (1 == channels)
                {
                    p[0] = p[1] = p[2] = brightness(c[i]);
                }
                else
                {
                    p[0] = brightness(c[i * 3]);
                    p[1] = brightness(c[i * 3 + 1]);
                    p[2] = brightness(c[i * 3 + 2]);
                }
                p[3] = 255;
            }
            return out;
        }

        std::shared_ptr<ftk::Image> drawWaveform(
            const Pixels& pixels,
            const ftk::Size2I& size,
            Scope scope)
        {
            const int w = pixels.w();
            const int h = pixels.h();
            const bool parade = Scope::RGBParade == scope;
            const int channels = Scope::Waveform == scope ? 1 : 3;
            // Where each column of the picture goes: across the scope, or
            // across a third of it for each channel.
            const int span = parade ? std::max(1, size.w / 3) : size.w;
            std::vector<int> columns(w);
            for (int x = 0; x < w; ++x)
            {
                columns[x] = std::min(
                    static_cast<int>(x * static_cast<int64_t>(span) / w),
                    span - 1);
            }
            std::vector<uint32_t> counts(static_cast<size_t>(size.w) * size.h * channels, 0);
            float rgba[4];
            for (int y = 0; y < h; ++y)
            {
                for (int x = 0; x < w; ++x)
                {
                    pixels.get(x, y, rgba);
                    if (!(rgba[3] > 0.F))
                    {
                        continue;
                    }
                    if (1 == channels)
                    {
                        const float luma = lumaR * rgba[0] + lumaG * rgba[1] + lumaB * rgba[2];
                        const int row = size.h - 1 - getBin(luma, size.h);
                        ++counts[static_cast<size_t>(row) * size.w + columns[x]];
                    }
                    else
                    {
                        for (int c = 0; c < 3; ++c)
                        {
                            const int row = size.h - 1 - getBin(rgba[c], size.h);
                            const int column = columns[x] + (parade ? c * span : 0);
                            ++counts[(static_cast<size_t>(row) * size.w + column) * 3 + c];
                        }
                    }
                }
            }
            return toImage(
                counts,
                size,
                channels,
                static_cast<float>(w) * h / (static_cast<float>(span) * size.h));
        }

        // The square in the middle of a size.
        void getSquare(const ftk::Size2I& size, int& x, int& y, int& s)
        {
            s = std::min(size.w, size.h);
            x = (size.w - s) / 2;
            y = (size.h - s) / 2;
        }

        std::shared_ptr<ftk::Image> drawVectorscope(
            const Pixels& pixels,
            const ftk::Size2I& size)
        {
            int ox = 0;
            int oy = 0;
            int s = 0;
            getSquare(size, ox, oy, s);
            std::vector<uint32_t> counts(static_cast<size_t>(size.w) * size.h, 0);
            float rgba[4];
            for (int y = 0; y < pixels.h(); ++y)
            {
                for (int x = 0; x < pixels.w(); ++x)
                {
                    pixels.get(x, y, rgba);
                    if (!(rgba[3] > 0.F))
                    {
                        continue;
                    }
                    const float luma = lumaR * rgba[0] + lumaG * rgba[1] + lumaB * rgba[2];
                    const float cb = (rgba[2] - luma) / cbScale;
                    const float cr = (rgba[0] - luma) / crScale;
                    const int column = ox + getBin(.5F + cb, s);
                    const int row = oy + (s - 1 - getBin(.5F + cr, s));
                    ++counts[static_cast<size_t>(row) * size.w + column];
                }
            }
            // Chroma keeps to a small part of the square, so the spread it
            // is compared with is over a sixteenth of it.
            return toImage(
                counts,
                size,
                1,
                static_cast<float>(pixels.w()) * pixels.h() / (static_cast<float>(s) * s / 16.F));
        }

        std::shared_ptr<ftk::Image> drawHistogram(
            const Pixels& pixels,
            const ftk::Size2I& size)
        {
            std::vector<uint32_t> bins(static_cast<size_t>(size.w) * 3, 0);
            float rgba[4];
            for (int y = 0; y < pixels.h(); ++y)
            {
                for (int x = 0; x < pixels.w(); ++x)
                {
                    pixels.get(x, y, rgba);
                    if (!(rgba[3] > 0.F))
                    {
                        continue;
                    }
                    for (int c = 0; c < 3; ++c)
                    {
                        ++bins[static_cast<size_t>(getBin(rgba[c], size.w)) * 3 + c];
                    }
                }
            }
            // The tallest bar inside the ends fills the height: black and
            // clipped white pile up at the ends and would flatten the rest.
            uint32_t tallest = 0;
            for (int x = 1; x < size.w - 1; ++x)
            {
                for (int c = 0; c < 3; ++c)
                {
                    tallest = std::max(tallest, bins[static_cast<size_t>(x) * 3 + c]);
                }
            }
            if (0 == tallest)
            {
                for (const uint32_t bin : bins)
                {
                    tallest = std::max(tallest, bin);
                }
            }
            ftk::ImageInfo info(size, ftk::ImageType::RGBA_U8);
            info.layout.mirror.y = true;
            auto out = ftk::Image::create(info);
            uint8_t* data = out->getData();
            for (int x = 0; x < size.w; ++x)
            {
                int heights[3] = { 0, 0, 0 };
                for (int c = 0; c < 3; ++c)
                {
                    const uint32_t bin = bins[static_cast<size_t>(x) * 3 + c];
                    if (bin > 0 && tallest > 0)
                    {
                        // Anything there at all shows as a row.
                        heights[c] = std::clamp(
                            static_cast<int>(std::ceil(
                                bin / static_cast<float>(tallest) * size.h)),
                            1,
                            size.h);
                    }
                }
                for (int y = 0; y < size.h; ++y)
                {
                    uint8_t* p = data + (static_cast<size_t>(y) * size.w + x) * 4;
                    const int fromBottom = size.h - y;
                    p[0] = fromBottom <= heights[0] ? histogramLevel : 0;
                    p[1] = fromBottom <= heights[1] ? histogramLevel : 0;
                    p[2] = fromBottom <= heights[2] ? histogramLevel : 0;
                    p[3] = 255;
                }
            }
            return out;
        }
    }

    std::shared_ptr<ftk::Image> drawScope(
        const std::shared_ptr<ftk::Image>& picture,
        const ftk::Size2I& size,
        Scope scope)
    {
        std::shared_ptr<ftk::Image> out;
        const Pixels pixels(picture);
        if (pixels.isValid() && size.isValid())
        {
            switch (scope)
            {
            case Scope::Waveform:
            case Scope::RGBWaveform:
            case Scope::RGBParade:
                out = drawWaveform(pixels, size, scope);
                break;
            case Scope::Vectorscope:
                out = drawVectorscope(pixels, size);
                break;
            case Scope::Histogram:
                out = drawHistogram(pixels, size);
                break;
            default: break;
            }
        }
        return out;
    }

    ScopeGraticule getScopeGraticule(Scope scope)
    {
        ScopeGraticule out;
        switch (scope)
        {
        case Scope::Waveform:
        case Scope::RGBWaveform:
        case Scope::RGBParade:
            for (int i = 0; i <= 4; ++i)
            {
                const float y = 1.F - i / 4.F;
                out.lines.push_back({ ftk::V2F(0.F, y), ftk::V2F(1.F, y) });
                std::stringstream ss;
                ss << i * 25;
                out.labels.push_back({ ftk::V2F(0.F, y), ss.str() });
            }
            if (Scope::RGBParade == scope)
            {
                out.lines.push_back({ ftk::V2F(1.F / 3.F, 0.F), ftk::V2F(1.F / 3.F, 1.F) });
                out.lines.push_back({ ftk::V2F(2.F / 3.F, 0.F), ftk::V2F(2.F / 3.F, 1.F) });
            }
            break;
        case Scope::Histogram:
            for (int i = 0; i <= 4; ++i)
            {
                const float x = i / 4.F;
                out.lines.push_back({ ftk::V2F(x, 0.F), ftk::V2F(x, 1.F) });
                std::stringstream ss;
                ss << i * 25;
                // Along the top, clear of the bars.
                out.labels.push_back({ ftk::V2F(x, 0.F), ss.str() });
            }
            break;
        case Scope::Vectorscope:
        {
            out.square = true;
            out.lines.push_back({ ftk::V2F(0.F, .5F), ftk::V2F(1.F, .5F) });
            out.lines.push_back({ ftk::V2F(.5F, 0.F), ftk::V2F(.5F, 1.F) });
            // The 75% color bars, and the circle through the furthest.
            const std::array<std::pair<std::array<float, 3>, std::string>, 6> bars =
            { {
                { { .75F, 0.F, 0.F }, "R" },
                { { .75F, 0.F, .75F }, "Mg" },
                { { 0.F, 0.F, .75F }, "B" },
                { { 0.F, .75F, .75F }, "Cy" },
                { { 0.F, .75F, 0.F }, "G" },
                { { .75F, .75F, 0.F }, "Yl" }
            } };
            float radius = 0.F;
            const float mark = .015F;
            for (const auto& bar : bars)
            {
                const float luma =
                    lumaR * bar.first[0] +
                    lumaG * bar.first[1] +
                    lumaB * bar.first[2];
                const float cb = (bar.first[2] - luma) / cbScale;
                const float cr = (bar.first[0] - luma) / crScale;
                radius = std::max(radius, std::sqrt(cb * cb + cr * cr));
                const ftk::V2F pos(.5F + cb, .5F - cr);
                out.lines.push_back({
                    ftk::V2F(pos.x - mark, pos.y - mark),
                    ftk::V2F(pos.x + mark, pos.y - mark) });
                out.lines.push_back({
                    ftk::V2F(pos.x + mark, pos.y - mark),
                    ftk::V2F(pos.x + mark, pos.y + mark) });
                out.lines.push_back({
                    ftk::V2F(pos.x + mark, pos.y + mark),
                    ftk::V2F(pos.x - mark, pos.y + mark) });
                out.lines.push_back({
                    ftk::V2F(pos.x - mark, pos.y + mark),
                    ftk::V2F(pos.x - mark, pos.y - mark) });
                out.labels.push_back({ ftk::V2F(pos.x + mark, pos.y - mark), bar.second });
            }
            const int segments = 72;
            const float pi2 = 6.28318530718F;
            for (int i = 0; i < segments; ++i)
            {
                const float a = i / static_cast<float>(segments) * pi2;
                const float b = (i + 1) / static_cast<float>(segments) * pi2;
                out.lines.push_back({
                    ftk::V2F(.5F + std::cos(a) * radius, .5F + std::sin(a) * radius),
                    ftk::V2F(.5F + std::cos(b) * radius, .5F + std::sin(b) * radius) });
            }
            break;
        }
        default: break;
        }
        return out;
    }
}
