// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/Timeline/Scope.h>

#include <tlRender/Core/HDR.h>

#include <ftk/Core/Error.h>
#include <ftk/Core/String.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>

namespace tl
{
    FTK_ENUM_IMPL(
        Scope,
        "Waveform",
        "RGB Waveform",
        "RGB Parade",
        "Vectorscope",
        "Histogram");

    FTK_ENUM_IMPL(
        ScopeScale,
        "Percent",
        "Nits",
        "8-bit",
        "10-bit",
        "12-bit");

    float getScopeScaleMax(ScopeScale value)
    {
        float out = 100.F;
        switch (value)
        {
        case ScopeScale::Nits: out = 10000.F; break;
        case ScopeScale::Code8: out = 255.F; break;
        case ScopeScale::Code10: out = 1023.F; break;
        case ScopeScale::Code12: out = 4095.F; break;
        default: break;
        }
        return out;
    }

    namespace
    {
        // Rec. 2020, for the luminance of a PQ picture.
        const float luma2020R = .2627F;
        const float luma2020G = .6780F;
        const float luma2020B = .0593F;

        // The weights the chroma is taken with: Rec. 709's, or for a PQ
        // picture Rec. 2020's, on the values as they are encoded.
        struct Chroma
        {
            float r = 0.F;
            float g = 0.F;
            float b = 0.F;
            float cbScale = 1.F;
            float crScale = 1.F;
        };

        Chroma getChroma(ScopeScale scale)
        {
            return ScopeScale::Nits == scale ?
                Chroma({ luma2020R, luma2020G, luma2020B, 1.8814F, 1.4746F }) :
                Chroma({ .2126F, .7152F, .0722F, 1.8556F, 1.5748F });
        }

        // A PQ picture's luminance as a PQ value, by tables: the curve is
        // two powers each way, which for every channel of every pixel is
        // most of a frame's time. The values are taken to light through
        // a table as fine as 12-bit video, and the luminance back to a row
        // by looking up which row's share of the light it falls in.
        class PQLuminance
        {
        public:
            explicit PQLuminance(int rows)
            {
                _toNits.resize(4096);
                for (size_t i = 0; i < _toNits.size(); ++i)
                {
                    _toNits[i] = fromPQ(i / static_cast<float>(_toNits.size() - 1));
                }
                // Row i holds the values that round to it: from the
                // value half a row below it.
                _rowNits.resize(std::max(0, rows - 1));
                for (size_t i = 0; i < _rowNits.size(); ++i)
                {
                    _rowNits[i] = fromPQ((i + .5F) / static_cast<float>(rows - 1));
                }
            }

            //! The row, counted from zero at no light, of a pixel.
            inline int getBin(const float rgba[4]) const
            {
                const float nits =
                    luma2020R * _nits(rgba[0]) +
                    luma2020G * _nits(rgba[1]) +
                    luma2020B * _nits(rgba[2]);
                return static_cast<int>(
                    std::upper_bound(_rowNits.begin(), _rowNits.end(), nits) -
                    _rowNits.begin());
            }

        private:
            inline float _nits(float value) const
            {
                const float v = value > 0.F ? (value < 1.F ? value : 1.F) : 0.F;
                return _toNits[static_cast<size_t>(v * (_toNits.size() - 1) + .5F)];
            }

            std::vector<float> _toNits;
            std::vector<float> _rowNits;
        };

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
            Scope scope,
            ScopeScale scale)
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
            std::unique_ptr<PQLuminance> pq;
            if (1 == channels && ScopeScale::Nits == scale)
            {
                pq.reset(new PQLuminance(size.h));
            }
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
                    if (pq)
                    {
                        const int row = size.h - 1 - pq->getBin(rgba);
                        ++counts[static_cast<size_t>(row) * size.w + columns[x]];
                    }
                    else if (1 == channels)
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
            const ftk::Size2I& size,
            ScopeScale scale)
        {
            const Chroma chroma = getChroma(scale);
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
                    const float luma = chroma.r * rgba[0] + chroma.g * rgba[1] + chroma.b * rgba[2];
                    const float cb = (rgba[2] - luma) / chroma.cbScale;
                    const float cr = (rgba[0] - luma) / chroma.crScale;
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
        Scope scope,
        ScopeScale scale)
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
                out = drawWaveform(pixels, size, scope, scale);
                break;
            case Scope::Vectorscope:
                out = drawVectorscope(pixels, size, scale);
                break;
            case Scope::Histogram:
                out = drawHistogram(pixels, size);
                break;
            default: break;
            }
        }
        return out;
    }

    namespace
    {
        // The values a scale has lines at, with their labels, and where a
        // value is along the scale, from zero to one.
        std::vector<std::pair<float, std::string> > getScaleLines(ScopeScale scale)
        {
            std::vector<std::pair<float, std::string> > out;
            switch (scale)
            {
            case ScopeScale::Nits:
                out =
                {
                    { 0.F, "0" },
                    { 1.F, "1" },
                    { 10.F, "10" },
                    { 100.F, "100" },
                    { 1000.F, "1000" },
                    { 10000.F, "10000" }
                };
                break;
            case ScopeScale::Code8:
            case ScopeScale::Code10:
            case ScopeScale::Code12:
            {
                // The quarters as video counts them: 256, 512 and 768 of
                // 1023.
                const int max = static_cast<int>(getScopeScaleMax(scale));
                for (int i = 0; i <= 4; ++i)
                {
                    const int value = std::min((max + 1) / 4 * i, max);
                    out.push_back({ static_cast<float>(value), std::to_string(value) });
                }
                break;
            }
            default:
                out =
                {
                    { 0.F, "0" },
                    { 25.F, "25" },
                    { 50.F, "50" },
                    { 75.F, "75" },
                    { 100.F, "100" }
                };
                break;
            }
            return out;
        }

        float getScalePos(ScopeScale scale, float value)
        {
            return ScopeScale::Nits == scale ?
                toPQ(value) :
                value / getScopeScaleMax(scale);
        }

        bool isOnScale(ScopeScale scale, float value)
        {
            return value >= 0.F && value <= getScopeScaleMax(scale);
        }
    }

    ScopeGraticule getScopeGraticule(
        Scope scope,
        ScopeScale scale,
        const std::vector<ScopeMark>& marks)
    {
        ScopeGraticule out;
        switch (scope)
        {
        case Scope::Waveform:
        case Scope::RGBWaveform:
        case Scope::RGBParade:
            for (const auto& line : getScaleLines(scale))
            {
                const float y = 1.F - getScalePos(scale, line.first);
                out.lines.push_back({ ftk::V2F(0.F, y), ftk::V2F(1.F, y) });
                out.labels.push_back({ ftk::V2F(0.F, y), line.second });
            }
            if (Scope::RGBParade == scope)
            {
                out.lines.push_back({ ftk::V2F(1.F / 3.F, 0.F), ftk::V2F(1.F / 3.F, 1.F) });
                out.lines.push_back({ ftk::V2F(2.F / 3.F, 0.F), ftk::V2F(2.F / 3.F, 1.F) });
            }
            for (const auto& mark : marks)
            {
                if (isOnScale(scale, mark.value))
                {
                    const float y = 1.F - getScalePos(scale, mark.value);
                    out.markLines.push_back({ ftk::V2F(0.F, y), ftk::V2F(1.F, y) });
                    // At the right, clear of the scale's labels.
                    out.markLabels.push_back({ ftk::V2F(1.F, y), mark.label });
                }
            }
            break;
        case Scope::Histogram:
            for (const auto& line : getScaleLines(scale))
            {
                const float x = getScalePos(scale, line.first);
                out.lines.push_back({ ftk::V2F(x, 0.F), ftk::V2F(x, 1.F) });
                // Along the top, clear of the bars.
                out.labels.push_back({ ftk::V2F(x, 0.F), line.second });
            }
            for (const auto& mark : marks)
            {
                if (isOnScale(scale, mark.value))
                {
                    const float x = getScalePos(scale, mark.value);
                    out.markLines.push_back({ ftk::V2F(x, 0.F), ftk::V2F(x, 1.F) });
                    // Below the scale's labels.
                    out.markLabels.push_back({ ftk::V2F(x, .12F), mark.label });
                }
            }
            break;
        case Scope::Vectorscope:
        {
            out.square = true;
            const Chroma chroma = getChroma(scale);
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
                    chroma.r * bar.first[0] +
                    chroma.g * bar.first[1] +
                    chroma.b * bar.first[2];
                const float cb = (bar.first[2] - luma) / chroma.cbScale;
                const float cr = (bar.first[0] - luma) / chroma.crScale;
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
