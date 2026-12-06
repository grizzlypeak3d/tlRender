// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/TimelineTest/ScopeTest.h>

#include <tlRender/Timeline/Scope.h>

#include <tlRender/Core/HDR.h>

#include <ftk/Core/Assert.h>
#include <ftk/Core/Format.h>

#include <cmath>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <vector>

namespace tl
{
    namespace timeline_tests
    {
        ScopeTest::ScopeTest(const std::shared_ptr<ftk::Context>& context) :
            ITest(context, "timeline_tests::ScopeTest")
        {}

        std::shared_ptr<ScopeTest> ScopeTest::create(const std::shared_ptr<ftk::Context>& context)
        {
            return std::shared_ptr<ScopeTest>(new ScopeTest(context));
        }

        void ScopeTest::run()
        {
            _enums();
            _waveform();
            _vectorscope();
            _histogram();
            _graticule();
            _nits();
        }

        void ScopeTest::_enums()
        {
            FTK_TEST_ENUM(Scope);
            FTK_TEST_ENUM(ScopeScale);
        }

        namespace
        {
            // A picture whose left half is one color and right half
            // another, as floats or as bytes.
            std::shared_ptr<ftk::Image> halves(
                const ftk::Size2I& size,
                ftk::ImageType type,
                const float left[4],
                const float right[4])
            {
                auto out = ftk::Image::create(size, type);
                uint8_t* p = out->getData();
                for (int y = 0; y < size.h; ++y)
                {
                    for (int x = 0; x < size.w; ++x)
                    {
                        const float* c = x < size.w / 2 ? left : right;
                        if (ftk::ImageType::RGBA_F32 == type)
                        {
                            std::memcpy(p, c, 16);
                            p += 16;
                        }
                        else
                        {
                            for (int i = 0; i < 4; ++i)
                            {
                                p[i] = static_cast<uint8_t>(c[i] * 255.F + .5F);
                            }
                            p += 4;
                        }
                    }
                }
                return out;
            }

            // The rows of a column that are lit in a channel.
            std::vector<int> lit(
                const std::shared_ptr<ftk::Image>& image,
                int x,
                int channel)
            {
                std::vector<int> out;
                const ftk::Size2I& size = image->getSize();
                for (int y = 0; y < size.h; ++y)
                {
                    if (image->getData()[(static_cast<size_t>(y) * size.w + x) * 4 + channel])
                    {
                        out.push_back(y);
                    }
                }
                return out;
            }
        }

        void ScopeTest::_waveform()
        {
            const ftk::Size2I pictureSize(64, 36);
            const ftk::Size2I size(32, 101);
            const float black[4] = { 0.F, 0.F, 0.F, 1.F };
            const float white[4] = { 1.F, 1.F, 1.F, 1.F };
            const float over[4] = { 2.F, -1.F, .5F, 1.F };
            const float red[4] = { 1.F, 0.F, 0.F, 1.F };
            const float clear[4] = { 1.F, 1.F, 1.F, 0.F };

            // Nothing for nothing, or for what cannot be measured.
            FTK_CHECK(!drawScope(nullptr, size, Scope::Waveform));
            FTK_CHECK(!drawScope(
                halves(pictureSize, ftk::ImageType::RGBA_F32, black, white),
                ftk::Size2I(),
                Scope::Waveform));
            FTK_CHECK(!drawScope(
                ftk::Image::create(pictureSize, ftk::ImageType::RGB_U8),
                size,
                Scope::Waveform));

            for (const auto type : { ftk::ImageType::RGBA_F32, ftk::ImageType::RGBA_U8 })
            {
                // Black is the bottom row and white the top one, the top
                // row first, each a column's worth in one bin and so full
                // brightness.
                const auto picture = halves(pictureSize, type, black, white);
                auto waveform = drawScope(picture, size, Scope::Waveform);
                FTK_CHECK(waveform);
                FTK_CHECK(waveform->getSize() == size);
                FTK_CHECK(ftk::ImageType::RGBA_U8 == waveform->getType());
                FTK_CHECK(waveform->getInfo().layout.mirror.y);
                for (int c = 0; c < 3; ++c)
                {
                    FTK_CHECK(lit(waveform, 0, c) == std::vector<int>({ size.h - 1 }));
                    FTK_CHECK(lit(waveform, size.w / 2 - 1, c) == std::vector<int>({ size.h - 1 }));
                    FTK_CHECK(lit(waveform, size.w / 2, c) == std::vector<int>({ 0 }));
                    FTK_CHECK(lit(waveform, size.w - 1, c) == std::vector<int>({ 0 }));
                }
                FTK_CHECK(255 == waveform->getData()[(static_cast<size_t>(size.h - 1) * size.w) * 4]);
                FTK_CHECK(255 == waveform->getData()[3]);

                // Red: a luma of 0.2126, and in the channels one by one.
                const auto redPicture = halves(pictureSize, type, red, red);
                waveform = drawScope(redPicture, size, Scope::Waveform);
                FTK_CHECK(lit(waveform, 0, 0) == std::vector<int>({ size.h - 1 - 21 }));
                waveform = drawScope(redPicture, size, Scope::RGBWaveform);
                FTK_CHECK(lit(waveform, 0, 0) == std::vector<int>({ 0 }));
                FTK_CHECK(lit(waveform, 0, 1) == std::vector<int>({ size.h - 1 }));
                FTK_CHECK(lit(waveform, 0, 2) == std::vector<int>({ size.h - 1 }));

                // The parade: a third of the width for each channel, each
                // lit in its own channel only.
                const ftk::Size2I paradeSize(30, 101);
                waveform = drawScope(redPicture, paradeSize, Scope::RGBParade);
                FTK_CHECK(lit(waveform, 0, 0) == std::vector<int>({ 0 }));
                FTK_CHECK(lit(waveform, 9, 0) == std::vector<int>({ 0 }));
                FTK_CHECK(lit(waveform, 10, 0).empty());
                FTK_CHECK(lit(waveform, 10, 1) == std::vector<int>({ paradeSize.h - 1 }));
                FTK_CHECK(lit(waveform, 20, 1).empty());
                FTK_CHECK(lit(waveform, 20, 2) == std::vector<int>({ paradeSize.h - 1 }));
                FTK_CHECK(lit(waveform, 29, 2) == std::vector<int>({ paradeSize.h - 1 }));

                // Pixels with no alpha are not the picture.
                waveform = drawScope(
                    halves(pictureSize, type, clear, black),
                    size,
                    Scope::Waveform);
                FTK_CHECK(lit(waveform, 0, 0).empty());
                FTK_CHECK(lit(waveform, size.w - 1, 0) == std::vector<int>({ size.h - 1 }));
            }

            // Values past the ends are kept in the end rows.
            auto waveform = drawScope(
                halves(pictureSize, ftk::ImageType::RGBA_F32, over, over),
                size,
                Scope::RGBWaveform);
            FTK_CHECK(lit(waveform, 0, 0) == std::vector<int>({ 0 }));
            FTK_CHECK(lit(waveform, 0, 1) == std::vector<int>({ size.h - 1 }));
            FTK_CHECK(lit(waveform, 0, 2) == std::vector<int>({ size.h - 1 - 50 }));

            // A picture stored right to left is still read left to right.
            auto mirrored = halves(pictureSize, ftk::ImageType::RGBA_U8, black, white);
            ftk::ImageInfo info = mirrored->getInfo();
            info.layout.mirror.x = true;
            auto mirroredPicture = ftk::Image::create(info);
            std::memcpy(mirroredPicture->getData(), mirrored->getData(), mirrored->getByteCount());
            waveform = drawScope(mirroredPicture, size, Scope::Waveform);
            FTK_CHECK(lit(waveform, 0, 0) == std::vector<int>({ 0 }));
            FTK_CHECK(lit(waveform, size.w - 1, 0) == std::vector<int>({ size.h - 1 }));
        }

        namespace
        {
            // The brightest pixel of a scope.
            ftk::V2I brightest(const std::shared_ptr<ftk::Image>& image)
            {
                ftk::V2I out;
                int max = -1;
                const ftk::Size2I& size = image->getSize();
                for (int y = 0; y < size.h; ++y)
                {
                    for (int x = 0; x < size.w; ++x)
                    {
                        const int v = image->getData()[(static_cast<size_t>(y) * size.w + x) * 4];
                        if (v > max)
                        {
                            max = v;
                            out = ftk::V2I(x, y);
                        }
                    }
                }
                return out;
            }
        }

        void ScopeTest::_vectorscope()
        {
            const ftk::Size2I pictureSize(64, 36);
            const ftk::Size2I size(101, 101);
            const float gray[4] = { .5F, .5F, .5F, 1.F };
            const float red[4] = { 1.F, 0.F, 0.F, 1.F };
            const float blue[4] = { 0.F, 0.F, 1.F, 1.F };
            for (const auto type : { ftk::ImageType::RGBA_F32, ftk::ImageType::RGBA_U8 })
            {
                // Neutral is the middle, whatever its level.
                auto scope = drawScope(
                    halves(pictureSize, type, gray, gray),
                    size,
                    Scope::Vectorscope);
                FTK_CHECK(scope);
                FTK_CHECK(scope->getSize() == size);
                FTK_CHECK(brightest(scope) == ftk::V2I(50, 50));

                // Red is Cr at its most, the top, and left of the middle;
                // blue is Cb at its most, the right, and below it.
                scope = drawScope(
                    halves(pictureSize, type, red, red),
                    size,
                    Scope::Vectorscope);
                ftk::V2I pos = brightest(scope);
                FTK_CHECK(0 == pos.y);
                FTK_CHECK(pos.x < 50);
                scope = drawScope(
                    halves(pictureSize, type, blue, blue),
                    size,
                    Scope::Vectorscope);
                pos = brightest(scope);
                FTK_CHECK(100 == pos.x);
                FTK_CHECK(pos.y > 50);
            }

            // Drawn square, in the middle of a wider size.
            const auto scope = drawScope(
                halves(pictureSize, ftk::ImageType::RGBA_F32, gray, gray),
                ftk::Size2I(301, 101),
                Scope::Vectorscope);
            FTK_CHECK(brightest(scope) == ftk::V2I(150, 50));
        }

        void ScopeTest::_histogram()
        {
            const ftk::Size2I pictureSize(64, 36);
            const ftk::Size2I size(101, 40);
            const float dark[4] = { .25F, .25F, .25F, 1.F };
            const float light[4] = { .75F, .5F, .75F, 1.F };
            const float black[4] = { 0.F, 0.F, 0.F, 1.F };
            for (const auto type : { ftk::ImageType::RGBA_F32, ftk::ImageType::RGBA_U8 })
            {
                // Half the picture at a quarter, in every channel; the
                // other half at three quarters in red and blue and at a
                // half in green. Each bar is the full height, the top row
                // first.
                auto scope = drawScope(
                    halves(pictureSize, type, dark, light),
                    size,
                    Scope::Histogram);
                FTK_CHECK(scope);
                FTK_CHECK(scope->getSize() == size);
                for (int c = 0; c < 3; ++c)
                {
                    FTK_CHECK(lit(scope, 25, c).size() == static_cast<size_t>(size.h));
                    FTK_CHECK(lit(scope, 30, c).empty());
                }
                FTK_CHECK(lit(scope, 75, 0).size() == static_cast<size_t>(size.h));
                FTK_CHECK(lit(scope, 75, 1).empty());
                FTK_CHECK(lit(scope, 75, 2).size() == static_cast<size_t>(size.h));
                FTK_CHECK(lit(scope, 50, 0).empty());
                FTK_CHECK(lit(scope, 50, 1).size() == static_cast<size_t>(size.h));

                // What piles up at black does not flatten the rest: three
                // quarters of the picture black, and the quarter at a
                // quarter still fills the height.
                auto picture = halves(pictureSize, type, black, dark);
                const auto blackPicture = halves(pictureSize, type, black, black);
                std::memcpy(
                    picture->getData(),
                    blackPicture->getData(),
                    picture->getByteCount() / 2);
                scope = drawScope(picture, size, Scope::Histogram);
                FTK_CHECK(lit(scope, 25, 0).size() == static_cast<size_t>(size.h));
                FTK_CHECK(lit(scope, 0, 0).size() == static_cast<size_t>(size.h));

                // A picture of one value at an end still shows.
                scope = drawScope(blackPicture, size, Scope::Histogram);
                FTK_CHECK(lit(scope, 0, 0).size() == static_cast<size_t>(size.h));
                FTK_CHECK(lit(scope, 1, 0).empty());
            }
        }

        void ScopeTest::_graticule()
        {
            for (const auto scope : getScopeEnums())
            {
                const ScopeGraticule graticule = getScopeGraticule(scope);
                FTK_CHECK(!graticule.lines.empty());
                FTK_CHECK(!graticule.labels.empty());
                FTK_CHECK((Scope::Vectorscope == scope) == graticule.square);
                for (const auto& line : graticule.lines)
                {
                    for (const auto& pos : { line.first, line.second })
                    {
                        FTK_CHECK(pos.x >= 0.F && pos.x <= 1.F);
                        FTK_CHECK(pos.y >= 0.F && pos.y <= 1.F);
                    }
                }
            }
            // The waveform's lines run from 100 at the top to 0 at the
            // bottom.
            const ScopeGraticule waveform = getScopeGraticule(Scope::Waveform);
            FTK_CHECK(5 == waveform.lines.size());
            FTK_CHECK("0" == waveform.labels.front().second);
            FTK_CHECK(1.F == waveform.labels.front().first.y);
            FTK_CHECK("100" == waveform.labels.back().second);
            FTK_CHECK(0.F == waveform.labels.back().first.y);
        }

        void ScopeTest::_nits()
        {
            const ftk::Size2I pictureSize(64, 36);
            const ftk::Size2I size(32, 1001);

            // A PQ picture's luma is its luminance: white at 100 nits is
            // the row of 100 nits' value, and so is a color whose
            // luminance, with Rec. 2020's weights on the light, is 100.
            const float v100 = toPQ(100.F);
            const float white[4] = { v100, v100, v100, 1.F };
            const float green[4] = { 0.F, toPQ(100.F / .6780F), 0.F, 1.F };
            auto scope = drawScope(
                halves(pictureSize, ftk::ImageType::RGBA_F32, white, green),
                size,
                Scope::Waveform,
                ScopeScale::Nits);
            const int row = size.h - 1 - static_cast<int>(v100 * (size.h - 1) + .5F);
            auto rows = lit(scope, 0, 0);
            FTK_CHECK(1 == rows.size() && std::abs(rows[0] - row) <= 1);
            rows = lit(scope, size.w - 1, 0);
            FTK_CHECK(1 == rows.size() && std::abs(rows[0] - row) <= 1);

            // In percent the same green is far from it: the weights are on
            // the values.
            scope = drawScope(
                halves(pictureSize, ftk::ImageType::RGBA_F32, white, green),
                size,
                Scope::Waveform);
            rows = lit(scope, size.w - 1, 0);
            FTK_CHECK(1 == rows.size() && std::abs(rows[0] - row) > 10);

            // The vectorscope's chroma is Rec. 2020's: red at Cr's most,
            // the top, and the mark for it at the same angle.
            const float red[4] = { 1.F, 0.F, 0.F, 1.F };
            scope = drawScope(
                halves(pictureSize, ftk::ImageType::RGBA_F32, red, red),
                ftk::Size2I(1001, 1001),
                Scope::Vectorscope,
                ScopeScale::Nits);
            const ftk::V2I pos2020 = brightest(scope);
            FTK_CHECK(0 == pos2020.y);
            const int x2020 = static_cast<int>((.5F - .2627F / 1.8814F) * 1000.F + .5F);
            FTK_CHECK(std::abs(pos2020.x - x2020) <= 1);
            scope = drawScope(
                halves(pictureSize, ftk::ImageType::RGBA_F32, red, red),
                ftk::Size2I(1001, 1001),
                Scope::Vectorscope);
            const int x709 = static_cast<int>((.5F - .2126F / 1.8556F) * 1000.F + .5F);
            FTK_CHECK(std::abs(brightest(scope).x - x709) <= 1);
            FTK_CHECK(x709 != x2020);
            FTK_CHECK(
                getScopeGraticule(Scope::Vectorscope, ScopeScale::Nits).labels !=
                getScopeGraticule(Scope::Vectorscope).labels);

            // The ends: no light and all of it.
            const float black[4] = { 0.F, 0.F, 0.F, 1.F };
            const float most[4] = { 1.F, 1.F, 1.F, 1.F };
            scope = drawScope(
                halves(pictureSize, ftk::ImageType::RGBA_U8, black, most),
                size,
                Scope::Waveform,
                ScopeScale::Nits);
            FTK_CHECK(lit(scope, 0, 0) == std::vector<int>({ size.h - 1 }));
            FTK_CHECK(lit(scope, size.w - 1, 0) == std::vector<int>({ 0 }));

            // The scale: a line at each power of ten, where its value is,
            // and the marks apart from them, those off the scale left out.
            const ScopeGraticule graticule = getScopeGraticule(
                Scope::Waveform,
                ScopeScale::Nits,
                { { 1000.F, "MaxCLL" }, { 400.F, "MaxFALL" }, { 20000.F, "Off" } });
            FTK_CHECK(6 == graticule.lines.size());
            FTK_CHECK("100" == graticule.labels[3].second);
            FTK_CHECK(std::fabs(graticule.labels[3].first.y - (1.F - v100)) < .0001F);
            FTK_CHECK(2 == graticule.markLines.size());
            FTK_CHECK(2 == graticule.markLabels.size());
            FTK_CHECK("MaxCLL" == graticule.markLabels[0].second);
            FTK_CHECK(std::fabs(graticule.markLines[0].first.y - (1.F - toPQ(1000.F))) < .0001F);
            FTK_CHECK(getScopeGraticule(Scope::Waveform).markLines.empty());

            // Marks in percent, and down the histogram.
            const ScopeGraticule histogram = getScopeGraticule(
                Scope::Histogram,
                ScopeScale::Percent,
                { { 50.F, "Half" } });
            FTK_CHECK(1 == histogram.markLines.size());
            FTK_CHECK(.5F == histogram.markLines[0].first.x);
            FTK_CHECK(getScopeGraticule(
                Scope::Vectorscope,
                ScopeScale::Percent,
                { { 50.F, "Half" } }).markLines.empty());

            // Code values: the quarters, and marks where their values are.
            FTK_CHECK(255.F == getScopeScaleMax(ScopeScale::Code8));
            FTK_CHECK(1023.F == getScopeScaleMax(ScopeScale::Code10));
            FTK_CHECK(4095.F == getScopeScaleMax(ScopeScale::Code12));
            const ScopeGraticule code = getScopeGraticule(
                Scope::Waveform,
                ScopeScale::Code10,
                { { 64.F, "Black" }, { 940.F, "White" }, { 1024.F, "Off" } });
            FTK_CHECK(5 == code.lines.size());
            FTK_CHECK("0" == code.labels[0].second);
            FTK_CHECK("512" == code.labels[2].second);
            FTK_CHECK("1023" == code.labels[4].second);
            FTK_CHECK(0.F == code.labels[4].first.y);
            FTK_CHECK(2 == code.markLines.size());
            FTK_CHECK(std::fabs(code.markLines[1].first.y - (1.F - 940.F / 1023.F)) < .0001F);
        }
    }
}
