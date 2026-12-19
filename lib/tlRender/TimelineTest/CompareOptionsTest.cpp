// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/TimelineTest/CompareOptionsTest.h>

#include <tlRender/Timeline/CompareOptions.h>

#include <ftk/Core/Assert.h>
#include <ftk/Core/Format.h>
#include <ftk/Core/String.h>

#include <nlohmann/json.hpp>

namespace tl
{
    namespace timeline_tests
    {
        CompareOptionsTest::CompareOptionsTest(const std::shared_ptr<ftk::Context>& context) :
            ITest(context, "timeline_tests::CompareOptionsTest")
        {}

        std::shared_ptr<CompareOptionsTest> CompareOptionsTest::create(const std::shared_ptr<ftk::Context>& context)
        {
            return std::shared_ptr<CompareOptionsTest>(new CompareOptionsTest(context));
        }

        void CompareOptionsTest::run()
        {
            {
                FTK_TEST_ENUM(Compare);
                FTK_TEST_ENUM(CompareTime);
            }
            {
                // A held frame takes every source's place but the first.
                VideoFrame a;
                a.time = OTIO_NS::RationalTime(1.0, 24.0);
                VideoFrame b;
                b.time = OTIO_NS::RationalTime(2.0, 24.0);
                VideoFrame c;
                c.time = OTIO_NS::RationalTime(3.0, 24.0);
                VideoFrame held;
                held.time = OTIO_NS::RationalTime(9.0, 24.0);
                const std::vector<VideoFrame> frames = { a, b, c };
                FTK_CHECK(frames == withHeldFrame(frames, std::nullopt));
                const auto out = withHeldFrame(frames, held);
                FTK_CHECK(2 == out.size());
                FTK_CHECK(a == out[0]);
                FTK_CHECK(held == out[1]);
                FTK_CHECK(2 == withHeldFrame({ a }, held).size());
                FTK_CHECK(withHeldFrame({}, held).empty());
            }
            {
                // An image decoded smaller than its picture is laid out at
                // the picture's size: the box, the render size and where a
                // position falls are the media's, whatever was decoded.
                VideoFrame frame;
                VideoLayer layer;
                layer.image = ftk::Image::create(ftk::ImageInfo(2048, 1080, ftk::ImageType::RGB_U8));
                FTK_CHECK(ftk::Size2I(2048, 1080) == getLayoutInfo(layer).size);
                FTK_CHECK(!getLayoutInfoB(layer).size.isValid());
                frame.layers.push_back(layer);
                FTK_CHECK(ftk::Size2I(2048, 1080) == getRenderSize(CompareOptions(), AspectRatioOptions(), { frame }));
                frame.layers[0].size = ftk::Size2I(4096, 2160);
                FTK_CHECK(ftk::Size2I(4096, 2160) == getLayoutInfo(frame.layers[0]).size);
                FTK_CHECK(ftk::Size2I(4096, 2160) == getRenderSize(CompareOptions(), AspectRatioOptions(), { frame }));
                const auto boxes = getBoxes(CompareOptions(), AspectRatioOptions(), { frame });
                FTK_CHECK(1 == boxes.size());
                FTK_CHECK(ftk::Box2I(0, 0, 4096, 2160) == boxes[0]);
                VideoLayer layerB;
                layerB.imageB = layer.image;
                layerB.sizeB = ftk::Size2I(4096, 2160);
                FTK_CHECK(ftk::Size2I(4096, 2160) == getLayoutInfoB(layerB).size);
                FTK_CHECK(layerB != VideoLayer());
            }
            {
                CompareOptions options;
                options.compare = Compare::B;
                FTK_CHECK(options == options);
                FTK_CHECK(options != CompareOptions());
            }
            {
                // Every field survives being written and read back.
                CompareOptions options;
                options.compare = Compare::Difference;
                options.wipeCenter = ftk::V2F(.25F, .75F);
                options.wipeRotation = 90.F;
                options.overlay = .25F;
                options.differenceGain = 8.F;
                options.sameSize = false;
                nlohmann::json json;
                to_json(json, options);
                CompareOptions options2;
                from_json(json, options2);
                FTK_CHECK(options == options2);

                // A file written before a field existed keeps the default
                // for it rather than throwing and losing the rest.
                json.erase("DifferenceGain");
                CompareOptions options3;
                from_json(json, options3);
                FTK_CHECK(CompareOptions().differenceGain == options3.differenceGain);
                FTK_CHECK(options.overlay == options3.overlay);
            }
            {
                const std::vector<ftk::ImageInfo> infos =
                {
                    ftk::ImageInfo(1920, 1080, ftk::ImageType::RGBA_U8),
                    ftk::ImageInfo(1920 / 2, 1080 / 2, ftk::ImageType::RGBA_U8),
                    ftk::ImageInfo(1920 / 2, 1080 / 2, ftk::ImageType::RGBA_U8),
                    ftk::ImageInfo(1920 / 2, 1080 / 2, ftk::ImageType::RGBA_U8)
                };

                for (auto compare :
                    {
                        Compare::None,
                        Compare::B,
                        Compare::Wipe,
                        Compare::Overlay,
                        Compare::Difference
                    })
                {
                    auto boxes = getBoxes({ compare }, AspectRatioOptions(), infos);
                    FTK_CHECK(!boxes.empty());
                    FTK_CHECK(ftk::Box2I(0, 0, 1920, 1080) == boxes[0]);
                    FTK_CHECK(ftk::Box2I(0, 0, 1920, 1080) == boxes[1]);
                    auto renderSize = getRenderSize({ compare }, AspectRatioOptions(), infos);
                    FTK_CHECK(ftk::Size2I(1920, 1080) == renderSize);
                }

                // The boxes exist for every source; isShown() says which
                // of them the mode draws.
                FTK_CHECK(isShown(Compare::None, 0));
                FTK_CHECK(!isShown(Compare::None, 1));
                FTK_CHECK(!isShown(Compare::B, 0));
                FTK_CHECK(isShown(Compare::B, 1));
                FTK_CHECK(!isShown(Compare::B, 2));
                for (auto compare :
                    {
                        Compare::Wipe,
                        Compare::Overlay,
                        Compare::Difference,
                        Compare::Horizontal,
                        Compare::Vertical,
                        Compare::Tile
                    })
                {
                    FTK_CHECK(isShown(compare, 0));
                    FTK_CHECK(isShown(compare, 1));
                    FTK_CHECK(isShown(compare, 2));
                }

                // The wipe is a fraction of the first box, wherever the
                // point is.
                FTK_CHECK(ftk::V2F(.5F, .25F) ==
                    getWipeCenter(ftk::V2F(960.F, 270.F), ftk::Box2I(0, 0, 1920, 1080)));
                FTK_CHECK(ftk::V2F(-.5F, 1.5F) ==
                    getWipeCenter(ftk::V2F(-960.F, 1620.F), ftk::Box2I(0, 0, 1920, 1080)));

                auto boxes = getBoxes({ Compare::Horizontal }, AspectRatioOptions(), infos);
                FTK_CHECK(2 == boxes.size());
                FTK_CHECK(ftk::Box2I(0, 0, 1920, 1080) == boxes[0]);
                FTK_CHECK(ftk::Box2I(1920, 0, 1920, 1080) == boxes[1]);
                auto renderSize = getRenderSize({ Compare::Horizontal }, AspectRatioOptions(), infos);
                FTK_CHECK(ftk::Size2I(1920 * 2, 1080) == renderSize);

                boxes = getBoxes({ Compare::Vertical }, AspectRatioOptions(), infos);
                FTK_CHECK(2 == boxes.size());
                FTK_CHECK(ftk::Box2I(0, 0, 1920, 1080) == boxes[0]);
                FTK_CHECK(ftk::Box2I(0, 1080, 1920, 1080) == boxes[1]);
                renderSize = getRenderSize({ Compare::Vertical }, AspectRatioOptions(), infos);
                FTK_CHECK(ftk::Size2I(1920, 1080 * 2) == renderSize);

                boxes = getBoxes({ Compare::Tile }, AspectRatioOptions(), infos);
                FTK_CHECK(4 == boxes.size());
                FTK_CHECK(ftk::Box2I(0, 0, 1920, 1080) == boxes[0]);
                FTK_CHECK(ftk::Box2I(1920, 0, 1920, 1080) == boxes[1]);
                FTK_CHECK(ftk::Box2I(0, 1080, 1920, 1080) == boxes[2]);
                FTK_CHECK(ftk::Box2I(1920, 1080, 1920, 1080) == boxes[3]);
                renderSize = getRenderSize({ Compare::Tile }, AspectRatioOptions(), infos);
                FTK_CHECK(ftk::Size2I(1920 * 2, 1080 * 2) == renderSize);
            }
            {
                // Side by side, the second is as tall as the first, and one
                // above the other it is as wide, whichever of them is wider:
                // an anamorphic picture beside a spherical one, both ways
                // around, and with the pixels taken as square.
                ftk::ImageInfo anamorphic(64, 36, ftk::ImageType::RGBA_U8);
                anamorphic.pixelAspectRatio = 2.F;
                const ftk::ImageInfo spherical(1920, 1080, ftk::ImageType::RGBA_U8);

                auto boxes = getBoxes(
                    { Compare::Horizontal },
                    AspectRatioOptions(),
                    { anamorphic, spherical });
                FTK_CHECK(ftk::Box2I(0, 0, 128, 36) == boxes[0]);
                FTK_CHECK(ftk::Box2I(128, 0, 64, 36) == boxes[1]);

                boxes = getBoxes(
                    { Compare::Horizontal },
                    AspectRatioOptions(),
                    { spherical, anamorphic });
                FTK_CHECK(ftk::Box2I(0, 0, 1920, 1080) == boxes[0]);
                FTK_CHECK(ftk::Box2I(1920, 0, 3840, 1080) == boxes[1]);

                const AspectRatioOptions square(AspectRatio(1.F), AspectRatioType::Pixel);
                boxes = getBoxes(
                    { Compare::Horizontal },
                    square,
                    { anamorphic, spherical });
                FTK_CHECK(ftk::Box2I(0, 0, 64, 36) == boxes[0]);
                FTK_CHECK(ftk::Box2I(64, 0, 64, 36) == boxes[1]);

                boxes = getBoxes(
                    { Compare::Vertical },
                    AspectRatioOptions(),
                    { spherical, anamorphic });
                FTK_CHECK(ftk::Box2I(0, 0, 1920, 1080) == boxes[0]);
                FTK_CHECK(ftk::Box2I(0, 1080, 1920, 540) == boxes[1]);

                boxes = getBoxes(
                    { Compare::Vertical },
                    AspectRatioOptions(),
                    { anamorphic, spherical });
                FTK_CHECK(ftk::Box2I(0, 0, 128, 36) == boxes[0]);
                FTK_CHECK(ftk::Box2I(0, 36, 128, 72) == boxes[1]);
            }
            {
                const auto time = getCompareTime(
                    OTIO_NS::RationalTime(0.0, 24.0),
                    OTIO_NS::TimeRange(
                        OTIO_NS::RationalTime(0.0, 24.0),
                        OTIO_NS::RationalTime(24.0, 24.0)),
                    OTIO_NS::TimeRange(
                        OTIO_NS::RationalTime(0.0, 24.0),
                        OTIO_NS::RationalTime(24.0, 24.0)),
                    CompareTime::Absolute);
                FTK_CHECK(time == OTIO_NS::RationalTime(0.0, 24.0));
            }
            {
                const auto time = getCompareTime(
                    OTIO_NS::RationalTime(0.0, 24.0),
                    OTIO_NS::TimeRange(
                        OTIO_NS::RationalTime(0.0, 24.0),
                        OTIO_NS::RationalTime(24.0, 24.0)),
                    OTIO_NS::TimeRange(
                        OTIO_NS::RationalTime(24.0, 24.0),
                        OTIO_NS::RationalTime(24.0, 24.0)),
                    CompareTime::Relative);
                FTK_CHECK(time == OTIO_NS::RationalTime(24.0, 24.0));
            }
            {
                // A still is its one frame whatever the time, in either mode.
                const OTIO_NS::TimeRange movie(
                    OTIO_NS::RationalTime(0.0, 24.0),
                    OTIO_NS::RationalTime(240.0, 24.0));
                const OTIO_NS::TimeRange still(
                    OTIO_NS::RationalTime(0.0, 24.0),
                    OTIO_NS::RationalTime(1.0, 24.0));
                for (const auto mode : { CompareTime::Relative, CompareTime::Absolute })
                {
                    FTK_CHECK(still.start_time() == getCompareTime(
                        OTIO_NS::RationalTime(0.0, 24.0), movie, still, mode));
                    FTK_CHECK(still.start_time() == getCompareTime(
                        OTIO_NS::RationalTime(100.0, 24.0), movie, still, mode));
                }
            }
        }
    }
}
