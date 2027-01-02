// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/Timeline/CPUColor.h>

#include <ftk/Core/FileIO.h>
#include <ftk/Core/OS.h>
#include <ftk/Core/Path.h>

#include <OpenColorIO/OpenColorIO.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace tl
{
    namespace timeline_tests
    {
        //! The color every renderer is drawn through and compared with
        //! CPUColor: by tl::gl_test::RenderTest for OpenGL, and by
        //! tl-gpu-color-test for Metal and Vulkan.
        struct ColorCase
        {
            std::string name;
            OCIOOptions ocio;
            LUTOptions lut;
            std::vector<LookItem> look;
            DisplayOptions display;
            //! The difference allowed, before the part that grows with the
            //! value.
            float tolerance = .002F;
        };

        //! The cases, and the LUT and CDL files they use, which are removed
        //! with it.
        class ColorCases
        {
        public:
            explicit ColorCases(const std::string& sampleData) :
                _dir(ftk::createTmpDir())
            {
                // Curves and crosstalk, so that a LUT is not its own inverse
                // and two of them do not commute.
                const std::string a = _cube("a.cube", .8F, 1.2F, .1F);
                const std::string b = _cube("b.cube", 1.3F, .9F, .2F);
                const std::string cdl = _write(
                    "shot.cc",
                    "<ColorCorrection id=\"shot\"><SOPNode>"
                    "<Slope>1.1 1.0 0.9</Slope>"
                    "<Offset>0.02 0.0 -0.01</Offset>"
                    "<Power>1.05 1.0 0.95</Power>"
                    "</SOPNode><SatNode><Saturation>0.8</Saturation></SatNode>"
                    "</ColorCorrection>\n");

                LUTOptions lut;
                lut.enabled = true;
                lut.fileName = sampleData + "/LUT_SRGB_256.lut";
                lut.order = LUTOrder::PostConfig;
                LUTOptions pre = lut;
                pre.order = LUTOrder::PreConfig;
                DisplayOptions corrections;
                corrections.color.enabled = true;
                corrections.color.add = ftk::V3F(.02F, 0.F, -.01F);
                corrections.color.contrast = ftk::V3F(1.2F, 1.2F, 1.2F);
                corrections.color.saturation = ftk::V3F(1.3F, 1.3F, 1.3F);
                corrections.color.hue = 10.F;
                corrections.levels.enabled = true;
                corrections.levels.inLow = .05F;
                corrections.levels.inHigh = .9F;
                corrections.levels.gamma = 1.3F;
                corrections.exposure.enabled = true;
                corrections.exposure.exposure = .5F;
                corrections.softClip.enabled = true;
                corrections.softClip.value = .2F;
                // Taken only as far as the levels: they, and what is
                // after them, are left out.
                DisplayOptions levelsInput = corrections;
                levelsInput.channels = ftk::ChannelDisplay::Red;
                levelsInput.levelsInput = true;
                DisplayOptions negative;
                negative.negative = true;
                DisplayOptions channels = negative;
                channels.channels = ftk::ChannelDisplay::Red;

                const auto item = [](const std::string& fileName)
                {
                    LookItem out;
                    out.fileName = fileName;
                    return out;
                };
                const std::vector<LookItem> look = { item(cdl), item(a), item(b) };
                std::vector<LookItem> reversed = look;
                std::reverse(reversed.begin(), reversed.end());
                std::vector<LookItem> off = look;
                off[1].enabled = false;
                std::vector<LookItem> inverse = { item(cdl), item(a) };
                inverse[0].direction = LUTDirection::Inverse;
                // One that cannot be read is left out, by both.
                std::vector<LookItem> missing = look;
                missing.insert(
                    missing.begin() + 1,
                    item(ftk::fromFileSystem(_dir / "missing.cube")));

                cases.push_back({ "nothing", {}, {}, {}, {} });
                cases.push_back({ "corrections", {}, {}, {}, corrections });
                cases.push_back({ "corrections, as far as the levels", {}, {}, {}, levelsInput });
                cases.push_back({ "LUT, look, as far as the levels", {}, lut, look, levelsInput });
                cases.push_back({ "negative and channels", {}, {}, {}, channels });
                cases.push_back({ "LUT", {}, lut, {}, {} });
                cases.push_back({ "LUT before", {}, pre, {}, {} });
                cases.push_back({ "look", {}, {}, look, {} });
                cases.push_back({ "look, reversed", {}, {}, reversed, {} });
                cases.push_back({ "look, one off", {}, {}, off, {} });
                cases.push_back({ "look, inverse", {}, {}, inverse, {} });
                cases.push_back({ "look, one missing", {}, {}, missing, {} });
                cases.push_back({ "look, negative", {}, {}, look, negative });
                cases.push_back({ "look, LUT before", {}, pre, look, {} });
                cases.push_back({ "look, LUT after, corrections", {}, lut, look, corrections });

                // A linear input, which the conversion to scene linear does
                // nothing to, and a log one, which shows what is on the
                // wrong side of it.
                auto config = OCIO_NAMESPACE::Config::CreateFromFile("ocio://default");
                for (const std::string input : { "ACEScg", "ACEScct" })
                {
                    OCIOOptions ocio;
                    ocio.enabled = true;
                    ocio.config = OCIOConfig::BuiltIn;
                    ocio.input = input;
                    ocio.display = config->getDefaultDisplay();
                    ocio.view = config->getDefaultView(ocio.display.c_str());
                    std::vector<LookItem> spaces = look;
                    spaces[0].colorSpace = "ACEScct";
                    spaces[2].colorSpace = "ACEScg";

                    std::vector<LookItem> noSpace = look;
                    noSpace[1].colorSpace = "Not a color space";

                    cases.push_back({ input, ocio, {}, {}, {} });
                    cases.push_back({ input + ", LUT before", ocio, pre, {}, {} });
                    cases.push_back({ input + ", LUT before, corrections", ocio, pre, {}, corrections });
                    cases.push_back({ input + ", LUT before, as far as the levels", ocio, pre, {}, levelsInput });
                    // A LUT after the configuration magnifies what OCIO's
                    // shaders differ by: this sRGB curve is about 13 times
                    // as steep near black, where the corrections leave some
                    // of the ramp, and OCIO's own difference there, about
                    // .0003, comes out near .004 (.0031 on Intel's GPUs).
                    cases.push_back({ input + ", LUT after, corrections", ocio, lut, {}, corrections, .005F });
                    cases.push_back({ input + ", negative", ocio, {}, {}, negative });
                    cases.push_back({ input + ", look", ocio, {}, look, {} });
                    cases.push_back({ input + ", look, reversed", ocio, {}, reversed, {} });
                    cases.push_back({ input + ", look, color spaces", ocio, {}, spaces, {} });
                    cases.push_back({ input + ", look, no such color space", ocio, {}, noSpace, {} });
                    cases.push_back({ input + ", look, negative, corrections", ocio, {}, look, [&]
                        {
                            DisplayOptions out = corrections;
                            out.negative = true;
                            return out;
                        }() });
                }

                for (int i = 0; i < 40; ++i)
                {
                    tooMany.push_back(item(0 == i % 2 ? a : b));
                }
            }

            ~ColorCases()
            {
                std::error_code ec;
                std::filesystem::remove_all(_dir, ec);
            }

            std::vector<ColorCase> cases;

            //! A look with more LUTs than a GPU has textures for.
            std::vector<LookItem> tooMany;

        private:
            std::string _write(const std::string& name, const std::string& text)
            {
                const std::filesystem::path path = _dir / name;
                std::ofstream(path) << text;
                return ftk::fromFileSystem(path);
            }

            std::string _cube(const std::string& name, float r, float b, float mix)
            {
                const int size = 17;
                std::string text = "LUT_3D_SIZE " + std::to_string(size) + "\n";
                for (int k = 0; k < size; ++k)
                {
                    for (int j = 0; j < size; ++j)
                    {
                        for (int i = 0; i < size; ++i)
                        {
                            const float v[] =
                            {
                                std::pow(i / (size - 1.F), r),
                                j / (size - 1.F),
                                std::pow(k / (size - 1.F), b)
                            };
                            for (int c = 0; c < 3; ++c)
                            {
                                text += std::to_string(v[c] * (1.F - mix) + v[(c + 1) % 3] * mix);
                                text += c < 2 ? ' ' : '\n';
                            }
                        }
                    }
                }
                return _write(name, text);
            }

            std::filesystem::path _dir;
        };
    }
}
