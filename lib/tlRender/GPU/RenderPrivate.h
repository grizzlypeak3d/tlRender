// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/GPU/Render.h>

#include <tlRender/Timeline/RenderPrivate.h>

#include <tlRender/Core/ImageRange.h>

#include <ftk/GPU/OffscreenBuffer.h>
#include <ftk/GPU/System.h>
#include <ftk/GPU/Texture.h>

#if defined(TLRENDER_OCIO)
#include <OpenColorIO/OpenColorIO.h>
#endif // TLRENDER_OCIO

#include <SDL3/SDL.h>

#include <list>
#include <map>

#if defined(TLRENDER_OCIO)
namespace OCIO = OCIO_NAMESPACE;
#endif // TLRENDER_OCIO

namespace tl
{
    namespace gpu
    {
        //! \name Shaders
        //! In Metal Shading Language and in GLSL for Vulkan; see
        //! ftk::gpu::ShaderSource.
        ///@{

        //! What a color management stage adds to a shader, in each
        //! language. OpenColorIO writes Metal a function that takes its
        //! textures and samplers as arguments, so the entry point is given
        //! them to pass on; the GLSL it writes declares them itself.
        struct ShaderStage
        {
            std::string mslDef;
            std::string mslArgs;
            std::string mslCall;
            std::string glslDef;
            std::string glslCall;
            //! The stage's textures, in the order of the slots they go in
            //! for the language the device takes.
            std::vector<ftk::gpu::TextureBinding> textures;
        };

        ftk::gpu::ShaderSource textureFragmentSource();
        ftk::gpu::ShaderSource displayFragmentSource(
            const ShaderStage& ocio,
            const ShaderStage& lut);
        ftk::gpu::ShaderSource layerFragmentSource(const ShaderStage&);
        ftk::gpu::ShaderSource dissolveFragmentSource();
        ftk::gpu::ShaderSource clippingWarningFragmentSource();
        ftk::gpu::ShaderSource butterflyFragmentSource();
        ftk::gpu::ShaderSource differenceFragmentSource();
        ftk::gpu::ShaderSource hdrFragmentSource();

        ///@}

        //! \name Uniforms
        //! Laid out as the shaders declare them.
        ///@{

        struct ColorUniforms
        {
            float color[4] = { 1.F, 1.F, 1.F, 1.F };
        };

        struct LayerUniforms
        {
            //! See tl::getLayerNegative().
            int32_t negative = 0;
            //! See tl::getLayerNormalize().
            int32_t normalize = 0;
            int32_t pad[2] = { 0, 0 };
            float normalizeLow[4] = { 0.F, 0.F, 0.F, 0.F };
            float normalizeScale[4] = { 1.F, 1.F, 1.F, 1.F };
        };

        struct DisplayUniforms
        {
            float colorMatrix[16];
            float colorAdd[4] = { 0.F, 0.F, 0.F, 0.F };
            float magnifyAxes[2] = { 0.F, 0.F };
            float sourceSize[2] = { 1.F, 1.F };
            int32_t channels = 0;
            int32_t mirrorX = 0;
            int32_t mirrorY = 0;
            int32_t colorEnabled = 0;
            int32_t levelsEnabled = 0;
            int32_t exposureEnabled = 0;
            float exposure = 1.F;
            float softClip = 0.F;
            float levelsInLow = 0.F;
            float levelsInHigh = 1.F;
            float levelsGamma = 1.F;
            float levelsOutLow = 0.F;
            float levelsOutHigh = 1.F;
            int32_t displayP3 = 0;
            float pad[2] = { 0.F, 0.F };
        };

        struct DissolveUniforms
        {
            float dissolve = 0.F;
            float pad[3] = { 0.F, 0.F, 0.F };
        };

        struct ClippingWarningUniforms
        {
            int32_t mode = 0;
            float low = 0.F;
            float high = 1.F;
            float pad = 0.F;
        };

        struct HDRUniforms
        {
            float color[4] = { 1.F, 1.F, 1.F, 1.F };
            int32_t eotf = 0;
            float whiteNits = 203.F;
            int32_t displayP3 = 0;
            float pad[1] = { 0.F };
        };

        struct DifferenceUniforms
        {
            float gain = 1.F;
            float pad[3] = { 0.F, 0.F, 0.F };
        };

        ///@}

#if defined(TLRENDER_OCIO)
        struct OCIOTexture
        {
            SDL_GPUTexture* texture = nullptr;
            SDL_GPUSampler* sampler = nullptr;
            std::string name;
            std::string samplerName;
            //! A table the shader had as a constant array; see
            //! OCIOStage::arrays.
            bool array = false;
        };

        //! A constant array of floats in the GLSL OpenColorIO writes.
        struct OCIOArray
        {
            std::string name;
            std::vector<float> values;
        };

        //! One OCIO processor compiled for the GPU: the shader function
        //! and the textures it samples.
        struct OCIOStage
        {
            ~OCIOStage();

            SDL_GPUDevice* device = nullptr;
            //! Whether the device filters thirty-two bit float textures,
            //! which is what the tables are kept as where it does.
            bool floatFilter = true;
            std::string functionName;
            std::string resourcePrefix;
            OCIO::ConstProcessorRcPtr processor;
            OCIO::ConstGPUProcessorRcPtr gpuProcessor;
            OCIO::GpuShaderDescRcPtr shaderDesc;
            std::vector<OCIOTexture> textures;
            //! The constant arrays in the shader's GLSL, which are taken
            //! out of it: each is a texture read by index instead, the last
            //! of the stage's textures where the device takes GLSL. A
            //! shader that indexes a constant array is as OpenColorIO
            //! writes the ACES 2 transforms, with a table of 363 hues that
            //! is searched, and Vulkan on a Raspberry Pi took ten seconds
            //! to compile it and a second to draw with it, where OpenGL ES
            //! there, which keeps such an array as a uniform, took none.
            std::vector<OCIOArray> arrays;
            //! The name of a layer's shader, which is its source: LUTs of
            //! one size differ only in their textures, so that going from
            //! one to the next compiles nothing.
            std::string shaderName;
            //! The textures as a layer's shader is given them.
            std::vector<ftk::gpu::TextureBinding> bindings;
        };

        struct OCIOData
        {
            OCIO::ConstConfigRcPtr config;
            OCIO::DisplayViewTransformRcPtr transform;
            OCIO::LegacyViewingPipelineRcPtr lvp;
            //! Whether the layers are converted to scene linear, where the
            //! display starts from; see tl::OCIOProcessors.
            bool sceneLinear = false;
            OCIOStage display;
        };
#endif // TLRENDER_OCIO

        struct Render::Private
        {
            std::shared_ptr<ftk::gpu::System> system;
            std::shared_ptr<ftk::gpu::Render> baseRender;

            OCIOOptions ocioOptions;
            LUTOptions lutOptions;
            // The ranges of the images last drawn, for normalizing them.
            ImageRangeCache ranges;
            std::vector<LookItem> look;
            //! The files applied to a layer, from the two above.
            std::vector<LookItem> layerFiles;
            //! Drawing for a window, which holds extended sRGB; see
            //! Render::setWindow().
            bool window = false;
            //! Whether the OpenColorIO display is Display P3.
            bool displayP3 = false;

#if defined(TLRENDER_OCIO)
            // What the options are built into, for each input color space,
            // and the layers' input color spaces; see tl::OCIOCache.
            OCIOCache<OCIOData> ocio;
            // What _displayShader() most recently bound, for the textures.
            std::shared_ptr<OCIOData> ocioDataBound;
            // The LUT applied after the display transform.
            std::unique_ptr<OCIOStage> lut;
            // The same, set aside while the LUT is off, with the options it
            // was built from: a LUT that is turned off and on again, as
            // for a drawing without it, is not built again, and neither
            // are the display shaders that have it.
            std::unique_ptr<OCIOStage> lutHeld;
            LUTOptions lutBuiltOptions;
            // What is built for a layer as it comes in -- its files and
            // input conversion -- for the last few options, inputs and
            // files, the most recent first. One that cannot be built is
            // null, and is not tried again.
            std::list<std::pair<std::string, std::shared_ptr<OCIOStage> > > layers;
#endif // TLRENDER_OCIO

            // The display and layer shaders that have been given to the
            // base renderer, by name, each with the textures its color
            // management samples: what is bound after the picture.
            std::map<std::string, std::vector<ftk::gpu::TextureBinding> > displayShaders;
            std::map<std::string, std::shared_ptr<ftk::gpu::OffscreenBuffer> > buffers;
        };
    }
}
