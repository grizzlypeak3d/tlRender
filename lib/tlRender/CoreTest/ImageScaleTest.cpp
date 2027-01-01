// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/CoreTest/ImageScaleTest.h>

#include <tlRender/Core/ImageScale.h>

#include <ftk/Core/Assert.h>
#include <ftk/Core/Format.h>

#include <cstring>

namespace tl
{
    namespace core_tests
    {
        ImageScaleTest::ImageScaleTest(const std::shared_ptr<ftk::Context>& context) :
            ITest(context, "core_tests::ImageScaleTest")
        {}

        std::shared_ptr<ImageScaleTest> ImageScaleTest::create(const std::shared_ptr<ftk::Context>& context)
        {
            return std::shared_ptr<ImageScaleTest>(new ImageScaleTest(context));
        }

        void ImageScaleTest::run()
        {
            _types();
            _uint();
        }

        namespace
        {
            // Whether there is anything to scale with, which there is not
            // without FFmpeg.
            bool canScale()
            {
                const ftk::ImageInfo info(16, 16, ftk::ImageType::RGBA_U8);
                return ImageScale::create(info, info)->isValid();
            }
        }

        void ImageScaleTest::_types()
        {
            // Every type either scales or says that it does not: a type
            // the scaler has no format for used to end the program (DJV
            // #1016), which a thumbnail of such a file then did.
            const ftk::ImageInfo outputInfo(8, 8, ftk::ImageType::RGBA_U8);
            for (const auto type : ftk::getImageTypeEnums())
            {
                const ftk::ImageInfo inputInfo(16, 16, type);
                if (!inputInfo.isValid())
                    continue;
                const auto scale = ImageScale::create(inputInfo, outputInfo);
                _print(ftk::Format("{0}: {1}").
                    arg(type).
                    arg(scale->isValid() ? "scaled" : "not scaled"));
                if (scale->isValid())
                {
                    auto image = ftk::Image::create(inputInfo);
                    std::memset(image->getData(), 0, image->getByteCount());
                    const auto small = scale->process(image);
                    FTK_CHECK(small);
                    FTK_CHECK(small->getInfo() == outputInfo);
                }
            }
        }

        void ImageScaleTest::_uint()
        {
            // The 32-bit integer types are scaled, from the high half of
            // each sample.
            if (!canScale())
                return;
            const ftk::ImageInfo outputInfo(8, 8, ftk::ImageType::RGBA_U8);
            for (const auto type :
                {
                    ftk::ImageType::L_U32,
                    ftk::ImageType::RGB_U32,
                    ftk::ImageType::RGBA_U32
                })
            {
                const ftk::ImageInfo inputInfo(16, 16, type);
                const auto scale = ImageScale::create(inputInfo, outputInfo);
                FTK_CHECK(scale->isValid());
                auto image = ftk::Image::create(inputInfo);
                const size_t count = 16 * 16 * ftk::getChannelCount(type);
                uint32_t* p = reinterpret_cast<uint32_t*>(image->getData());
                for (size_t i = 0; i < count; ++i)
                {
                    p[i] = 0x80000000;
                }
                const auto small = scale->process(image);
                FTK_CHECK(small);
                if (small)
                {
                    const uint8_t* q = small->getData();
                    _print(ftk::Format("{0}: {1} {2} {3}").
                        arg(type).
                        arg(static_cast<int>(q[0])).
                        arg(static_cast<int>(q[1])).
                        arg(static_cast<int>(q[2])));
                    for (int c = 0; c < 3; ++c)
                    {
                        FTK_CHECK(q[c] >= 127 && q[c] <= 129);
                    }
                }
            }
        }
    }
}
