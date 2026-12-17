// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

// The GPU renderer against the CPU: the same pixels drawn through the
// display shader on Metal or Vulkan and through tl::CPUColor, for the two to
// match, as tl::gl_test::RenderTest checks the OpenGL renderer. What keeps
// the renderers, and the thumbnails drawn on the CPU, from drifting apart.
//
// With no GPU device to draw with, the test is skipped: exit code 77.

#include <tlRender/GPU/Render.h>

#include <tlRender/Timeline/CPUColor.h>
#include <tlRender/TimelineTest/ColorCases.h>

#include <ftk/GPU/OffscreenBuffer.h>
#include <ftk/GPU/System.h>

#include <ftk/Core/Context.h>
#include <ftk/Core/FontSystem.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <string>
#include <vector>

using namespace tl;

int main(int, char**)
{
    int r = 1;
    try
    {
        auto context = ftk::Context::create();
        ftk::gpu::init(context);
        auto system = context->getSystem<ftk::gpu::System>();
        try
        {
            system->getDevice();
        }
        catch (const std::exception& e)
        {
            std::cout << "SKIPPED: no GPU device: " << e.what() << std::endl;
            return 77;
        }
        auto render = gpu::Render::create(
            system,
            context->getLogSystem(),
            context->getSystem<ftk::FontSystem>());

        // Ramps of every channel, a little past one at the end.
        const ftk::Size2I size(32, 16);
        auto image = ftk::Image::create(size, ftk::ImageType::RGBA_F32);
        float* pixels = reinterpret_cast<float*>(image->getData());
        for (int y = 0; y < size.h; ++y)
        {
            for (int x = 0; x < size.w; ++x)
            {
                float* p = pixels + (y * size.w + x) * 4;
                p[0] = x / static_cast<float>(size.w - 1) * 1.1F;
                p[1] = y / static_cast<float>(size.h - 1);
                p[2] = (x + y) / static_cast<float>(size.w + size.h - 2);
                p[3] = 1.F;
            }
        }
        VideoLayer layer;
        layer.image = image;
        VideoFrame frame;
        frame.size = size;
        frame.layers.push_back(layer);

        const timeline_tests::ColorCases colorCases(TLRENDER_SAMPLE_DATA);
        std::vector<timeline_tests::ColorCase> cases = colorCases.cases;
        // More LUTs than there are textures for, beside the picture's: the
        // first that fit are drawn through.
        const size_t lutsMax = 15;
        cases.push_back({ "look, too many", {}, {}, colorCases.tooMany, {} });

        bool ok = true;
        for (const auto& c : cases)
        {
            auto buffer = ftk::gpu::OffscreenBuffer::create(
                system, size, ftk::gpu::BufferType::RGBA_F32);
            render->getBaseRender()->setTarget(buffer);
            render->begin(size);
            render->setOCIOOptions(c.ocio);
            render->setLUTOptions(c.lut);
            render->setLook(c.look);
            render->drawVideo(
                { frame },
                { ftk::Box2I(0, 0, size.w, size.h) },
                { ftk::ImageOptions() },
                { c.display });
            render->end();
            const auto out = buffer->read();

            std::vector<float> expected(pixels, pixels + size.w * size.h * 4);
            std::vector<LookItem> look = c.look;
            look.resize(std::min(look.size(), lutsMax));
            CPUColor(c.ocio, c.lut, c.display, false, look).apply(expected.data(), size.w * size.h);

            // As the OpenGL test allows: OCIO's shaders are not its CPU
            // arithmetic to the last bit, so a little more is allowed as the
            // value grows; a stage left out or out of order is far past it.
            const ftk::ImageInfo& info = out->getInfo();
            const float* result = reinterpret_cast<const float*>(out->getData());
            float maxDiff = 0.F;
            bool caseOK = true;
            for (int y = 0; y < size.h; ++y)
            {
                const int row = info.layout.mirror.y ? size.h - 1 - y : y;
                for (int x = 0; x < size.w; ++x)
                {
                    for (int i = 0; i < 3; ++i)
                    {
                        const float a = result[(row * size.w + x) * 4 + i];
                        const float b = expected[(y * size.w + x) * 4 + i];
                        const float d = std::abs(a - b);
                        maxDiff = std::max(maxDiff, d);
                        if (!(d <= c.tolerance + .002F * std::abs(b)))
                        {
                            caseOK = false;
                        }
                    }
                }
            }
            std::cout << c.name << ": largest difference " << maxDiff <<
                (caseOK ? "" : " FAIL") << std::endl;
            ok &= caseOK;
        }
        std::cout << (ok ? "PASS" : "FAIL") << std::endl;
        r = ok ? 0 : 1;
    }
    catch (const std::exception& e)
    {
        std::cout << "ERROR: " << e.what() << std::endl;
    }
    return r;
}
