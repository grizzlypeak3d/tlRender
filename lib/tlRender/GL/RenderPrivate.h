// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/GL/Render.h>

#include <tlRender/Timeline/RenderPrivate.h>

#include <tlRender/Core/ImageRange.h>

#include <ftk/GL/Mesh.h>
#include <ftk/GL/OffscreenBuffer.h>
#include <ftk/GL/Render.h>
#include <ftk/GL/Shader.h>
#include <ftk/GL/TextureAtlas.h>

#if defined(TLRENDER_OCIO)
#include <OpenColorIO/OpenColorIO.h>
#endif // TLRENDER_OCIO

#include <list>

#if defined(TLRENDER_OCIO)
namespace OCIO = OCIO_NAMESPACE;
#endif // TLRENDER_OCIO

namespace tl
{
    namespace gl
    {
        std::string vertexSource();
        std::string meshFragmentSource();
        std::string textureFragmentSource();
        std::string layerFragmentSource(
            const std::string& layerDef,
            const std::string& layer);
        std::string displayFragmentSource(
            const std::string& ocioDef,
            const std::string& ocio,
            const std::string& lutDef,
            const std::string& lut);
        std::string dissolveFragmentSource();
        std::string clippingWarningFragmentSource();
        std::string displayP3FragmentSource();
        std::string butterflyFragmentSource();
        std::string differenceFragmentSource();

#if defined(TLRENDER_OCIO)
        struct OCIOTexture
        {
            OCIOTexture(
                unsigned    id,
                std::string name,
                std::string sampler,
                unsigned    type);

            unsigned    id = -1;
            std::string name;
            std::string sampler;
            unsigned    type = -1;
        };

        //! One OCIO processor compiled for the GPU: the shader function
        //! and the textures it samples.
        struct OCIOStage
        {
            ~OCIOStage();

            OCIO::ConstProcessorRcPtr processor;
            OCIO::ConstGPUProcessorRcPtr gpuProcessor;
            OCIO::GpuShaderDescRcPtr shaderDesc;
            std::vector<OCIOTexture> textures;
            //! The name of a layer's shader, which is its source: LUTs of
            //! one size differ only in their textures, so that going from
            //! one to the next compiles nothing.
            std::string shaderName;
        };

        struct OCIOData
        {
            OCIO::ConstConfigRcPtr config;
            OCIO::DisplayViewTransformRcPtr transform;
            OCIO::LegacyViewingPipelineRcPtr lvp;
            // Whether the layers are converted to scene linear, where the
            // display starts from; see tl::OCIOProcessors.
            bool sceneLinear = false;
            OCIOStage display;
        };
#endif // TLRENDER_OCIO

        struct Render::Private
        {
            std::shared_ptr<ftk::gl::Render> baseRender;

            OCIOOptions ocioOptions;
            LUTOptions lutOptions;
            // The ranges of the images last drawn, for normalizing them.
            ImageRangeCache ranges;
            std::vector<LookItem> look;
            // The files applied to a layer, from the two above.
            std::vector<LookItem> layerFiles;
            bool videoCache = false;
            bool videoReuse = false;

#if defined(TLRENDER_OCIO)
            // What the options are built into, for each input color space,
            // and the layers' input color spaces; see tl::OCIOCache.
            OCIOCache<OCIOData> ocio;
            // What _displayShader() most recently bound, for the textures.
            std::shared_ptr<OCIOData> ocioDataBound;
            // What _layerShader() most recently bound, for the textures.
            std::shared_ptr<OCIOStage> layerBound;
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

            std::map<std::string, std::shared_ptr<ftk::gl::Shader> > shaders;
            std::map<std::string, std::shared_ptr<ftk::gl::OffscreenBuffer> > buffers;
            std::map<std::string, std::shared_ptr<ftk::gl::VBO> > vbos;
            std::map<std::string, std::shared_ptr<ftk::gl::VAO> > vaos;
        };
    }
}
