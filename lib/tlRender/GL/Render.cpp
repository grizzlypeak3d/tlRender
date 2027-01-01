// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/GL/RenderPrivate.h>

#include <tlRender/Timeline/ColorShaders.h>

#include <ftk/GL/Init.h>
#include <ftk/GL/GL.h>
#include <ftk/GL/Util.h>
#include <ftk/Core/Format.h>
#include <ftk/Core/LogSystem.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <list>
#include <mutex>

#define _USE_MATH_DEFINES
#include <math.h>

namespace tl
{
    namespace gl
    {
#if defined(TLRENDER_OCIO)
        OCIOTexture::OCIOTexture(
            unsigned id,
            std::string name,
            std::string sampler,
            unsigned type) :
            id(id),
            name(name),
            sampler(sampler),
            type(type)
        {}

        OCIOStage::~OCIOStage()
        {
            for (size_t i = 0; i < textures.size(); ++i)
            {
                glDeleteTextures(1, &textures[i].id);
            }
        }

        namespace
        {
            void setTextureParameters(GLenum textureType, OCIO::Interpolation interpolation)
            {
                if (OCIO::INTERP_NEAREST == interpolation)
                {
                    glTexParameteri(textureType, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
                    glTexParameteri(textureType, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
                }
                else
                {
                    glTexParameteri(textureType, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
                    glTexParameteri(textureType, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
                }

                glTexParameteri(textureType, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
                glTexParameteri(textureType, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
                glTexParameteri(textureType, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
            }

            // OCIO emits the dialect asked of it. ES 3.0 filters 32 bit
            // float textures only with an extension, and half float in
            // core; a LUT interpolates fine at half.
            OCIO::GpuLanguage getGpuLanguage()
            {
                return ftk::gl::isGLES() ?
                    OCIO::GPU_LANGUAGE_GLSL_ES_3_0 :
                    OCIO::GPU_LANGUAGE_GLSL_4_0;
            }

            GLint getLutInternalFormatRGB()
            {
                return ftk::gl::isGLES() ? GL_RGB16F : GL_RGB32F;
            }

            GLint getLutInternalFormatR()
            {
                return ftk::gl::isGLES() ? GL_R16F : GL_R32F;
            }

            // Compile a processor for the GPU: the shader function under
            // the given names, and the textures it samples. Returns false,
            // with no textures made, when there are more than the most
            // given.
            bool ocioStageInit(
                OCIOStage& stage,
                const char* functionName,
                const char* resourcePrefix,
                size_t texturesMax = std::numeric_limits<size_t>::max())
            {
                stage.gpuProcessor = stage.processor->getDefaultGPUProcessor();
                if (!stage.gpuProcessor)
                {
                    throw std::runtime_error("Cannot get OCIO GPU processor");
                }
                stage.shaderDesc = OCIO::GpuShaderDesc::CreateShaderDesc();
                if (!stage.shaderDesc)
                {
                    throw std::runtime_error("Cannot create OCIO shader description");
                }
                stage.shaderDesc->setLanguage(getGpuLanguage());
                stage.shaderDesc->setFunctionName(functionName);
                stage.shaderDesc->setResourcePrefix(resourcePrefix);
                stage.gpuProcessor->extractGpuShaderInfo(stage.shaderDesc);
                if (static_cast<size_t>(stage.shaderDesc->getNum3DTextures()) +
                    stage.shaderDesc->getNumTextures() > texturesMax)
                {
                    return false;
                }

                // Create 3D textures.
                glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
                if (!ftk::gl::isGLES())
                {
                    // ES has no byte swapping; the data is native order.
                    glPixelStorei(GL_UNPACK_SWAP_BYTES, 0);
                }
                const unsigned num3DTextures = stage.shaderDesc->getNum3DTextures();
                unsigned currentTexture = 0;
                for (unsigned i = 0; i < num3DTextures; ++i, ++currentTexture)
                {
                    const char* textureName = nullptr;
                    const char* samplerName = nullptr;
                    unsigned edgelen = 0;
                    OCIO::Interpolation interpolation = OCIO::INTERP_LINEAR;
                    stage.shaderDesc->get3DTexture(i, textureName, samplerName, edgelen, interpolation);
                    if (!textureName ||
                        !*textureName ||
                        !samplerName ||
                        !*samplerName ||
                        0 == edgelen)
                    {
                        throw std::runtime_error("The OCIO texture data is corrupted");
                    }

                    const float* values = nullptr;
                    stage.shaderDesc->get3DTextureValues(i, values);
                    if (!values)
                    {
                        throw std::runtime_error("The OCIO texture values are missing");
                    }

                    unsigned textureId = 0;
                    glGenTextures(1, &textureId);
                    glBindTexture(GL_TEXTURE_3D, textureId);
                    setTextureParameters(GL_TEXTURE_3D, interpolation);
                    glTexImage3D(GL_TEXTURE_3D, 0, getLutInternalFormatRGB(), edgelen, edgelen, edgelen, 0, GL_RGB, GL_FLOAT, values);
                    stage.textures.push_back(OCIOTexture(textureId, textureName, samplerName, GL_TEXTURE_3D));
                }

                // Create 1D textures.
                const unsigned numTextures = stage.shaderDesc->getNumTextures();
                for (unsigned i = 0; i < numTextures; ++i, ++currentTexture)
                {
                    const char* textureName = nullptr;
                    const char* samplerName = nullptr;
                    unsigned width = 0;
                    unsigned height = 0;
                    OCIO::GpuShaderDesc::TextureType channel = OCIO::GpuShaderDesc::TEXTURE_RGB_CHANNEL;
                    OCIO::GpuShaderCreator::TextureDimensions dimensions = OCIO::GpuShaderDesc::TEXTURE_1D;
                    OCIO::Interpolation interpolation = OCIO::INTERP_LINEAR;
                    stage.shaderDesc->getTexture(
                        i,
                        textureName,
                        samplerName,
                        width,
                        height,
                        channel,
                        dimensions,
                        interpolation);
                    if (!textureName ||
                        !*textureName ||
                        !samplerName ||
                        !*samplerName ||
                        width == 0)
                    {
                        throw std::runtime_error("The OCIO texture data is corrupted");
                    }

                    const float* values = nullptr;
                    stage.shaderDesc->getTextureValues(i, values);
                    if (!values)
                    {
                        throw std::runtime_error("The OCIO texture values are missing");
                    }

                    unsigned textureId = 0;
                    GLint internalformat = getLutInternalFormatRGB();
                    GLenum format = GL_RGB;
                    if (OCIO::GpuShaderCreator::TEXTURE_RED_CHANNEL == channel)
                    {
                        internalformat = getLutInternalFormatR();
                        format = GL_RED;
                    }
                    glGenTextures(1, &textureId);
                    switch (dimensions)
                    {
                    case OCIO::GpuShaderDesc::TEXTURE_1D:
                        if (ftk::gl::isGLES())
                        {
                            // ES has no 1D textures; the ES shader samples a
                            // height of one.
                            glBindTexture(GL_TEXTURE_2D, textureId);
                            setTextureParameters(GL_TEXTURE_2D, interpolation);
                            glTexImage2D(GL_TEXTURE_2D, 0, internalformat, width, 1, 0, format, GL_FLOAT, values);
                        }
                        else
                        {
                            glBindTexture(GL_TEXTURE_1D, textureId);
                            setTextureParameters(GL_TEXTURE_1D, interpolation);
                            glTexImage1D(GL_TEXTURE_1D, 0, internalformat, width, 0, format, GL_FLOAT, values);
                        }
                        break;
                    case OCIO::GpuShaderDesc::TEXTURE_2D:
                        glBindTexture(GL_TEXTURE_2D, textureId);
                        setTextureParameters(GL_TEXTURE_2D, interpolation);
                        glTexImage2D(GL_TEXTURE_2D, 0, internalformat, width, height, 0, format, GL_FLOAT, values);
                        break;
                    }
                    stage.textures.push_back(OCIOTexture(
                        textureId,
                        textureName,
                        samplerName,
                        (ftk::gl::isGLES() || height > 1) ? GL_TEXTURE_2D : GL_TEXTURE_1D));
                }
                return true;
            }

            // Build the display's stage from the configuration's processors.
            void ocioDataInit(OCIOData& data, const OCIOOptions& options)
            {
                // The processors are the same whatever draws with them; see
                // getOCIOProcessors(). What is made of them here is a
                // shader function and its textures.
                const OCIOProcessors processors = getOCIOProcessors(options);
                data.config = processors.config;
                data.transform = processors.transform;
                data.lvp = processors.lvp;
                data.sceneLinear = processors.sceneLinear;
                data.display.processor = processors.display;
                ocioStageInit(data.display, "ocioFunc", "ocio");
            }
        }
#endif // TLRENDER_OCIO

        void Render::_init(
            const std::shared_ptr<ftk::LogSystem>& logSystem,
            const std::shared_ptr<ftk::FontSystem>& fontSystem)
        {
            IRender::_init(logSystem, fontSystem);
            FTK_P();
            p.baseRender = ftk::gl::Render::create(logSystem, fontSystem);
        }

        Render::Render() :
            _p(new Private)
        {}

        Render::~Render()
        {}

        std::shared_ptr<Render> Render::create(
            const std::shared_ptr<ftk::LogSystem>& logSystem,
            const std::shared_ptr<ftk::FontSystem>& fontSystem)
        {
            auto out = std::shared_ptr<Render>(new Render);
            out->_init(logSystem, fontSystem);
            return out;
        }

        void Render::begin(
            const ftk::Size2I& renderSize,
            const ftk::RenderOptions& renderOptions)
        {
            FTK_P();

            p.baseRender->begin(renderSize, renderOptions);

            if (!p.shaders["wipe"])
            {
                p.shaders["wipe"] = ftk::gl::Shader::create(
                    vertexSource(),
                    meshFragmentSource());
            }
            if (!p.shaders["overlay"])
            {
                p.shaders["overlay"] = ftk::gl::Shader::create(
                    vertexSource(),
                    textureFragmentSource());
            }
            if (!p.shaders["butterfly"])
            {
                p.shaders["butterfly"] = ftk::gl::Shader::create(
                    vertexSource(),
                    butterflyFragmentSource());
            }
            if (!p.shaders["difference"])
            {
                p.shaders["difference"] = ftk::gl::Shader::create(
                    vertexSource(),
                    differenceFragmentSource());
            }
            if (!p.shaders["dissolve"])
            {
                p.shaders["dissolve"] = ftk::gl::Shader::create(
                    vertexSource(),
                    dissolveFragmentSource());
            }
            if (!p.shaders["clippingWarning"])
            {
                p.shaders["clippingWarning"] = ftk::gl::Shader::create(
                    vertexSource(),
                    clippingWarningFragmentSource());
            }
            if (!p.shaders["displayP3"])
            {
                p.shaders["displayP3"] = ftk::gl::Shader::create(
                    vertexSource(),
                    displayP3FragmentSource());
            }
            _displayShader();

            p.vbos["wipe"] = ftk::gl::VBO::create(1 * 3, ftk::gl::VBOType::Pos2_F32);
            p.vaos["wipe"] = ftk::gl::VAO::create(p.vbos["wipe"]->getType(), p.vbos["wipe"]->getID());
            p.vbos["video"] = ftk::gl::VBO::create(2 * 3, ftk::gl::VBOType::Pos2_F32_UV_U16);
            p.vaos["video"] = ftk::gl::VAO::create(p.vbos["video"]->getType(), p.vbos["video"]->getID());

            setTransform(p.baseRender->getTransform());
        }

        void Render::end()
        {
            FTK_P();
            p.baseRender->end();
        }

        void Render::setOCIOOptions(const OCIOOptions& value)
        {
            FTK_P();
            if (value == p.ocioOptions)
                return;

            p.ocioOptions = value;

#if defined(TLRENDER_OCIO)
            p.ocioDataBound.reset();

            // Switch to this set of options rather than throwing away what
            // the last set built: the viewport and the timeline items pass
            // different options every frame, so the two alternate.
            for (const auto& key : p.ocio.setOptions(p.ocioOptions))
            {
                _ocioErase(key);
            }
            if (p.ocioOptions.enabled &&
                !p.ocioOptions.input.empty() &&
                !p.ocioOptions.display.empty() &&
                !p.ocioOptions.view.empty())
            {
                _ocioData(p.ocioOptions.input);
            }
#endif // TLRENDER_OCIO

            _displayShader();
        }

        void Render::setOCIOInputResolver(
            const std::function<std::string(
                const std::string& path,
                const ftk::ImageTags&)>& value)
        {
            FTK_P();
#if defined(TLRENDER_OCIO)
            p.ocio.setInputResolver(value);
#endif // TLRENDER_OCIO
        }

        void Render::setVideoCache(bool value)
        {
            _p->videoCache = value;
        }

        void Render::setVideoReuse(bool value)
        {
            _p->videoReuse = value;
        }

        void Render::clearTextureCache()
        {
            _p->baseRender->clearTextureCache();
        }

        void Render::setLUTOptions(const LUTOptions& value)
        {
            FTK_P();
            if (value == p.lutOptions)
                return;

            // The display's shader has the LUT only when it is after it:
            // before, the LUT is one of the layers' files.
            const bool display = isDisplayLUT(p.lutOptions) || isDisplayLUT(value);
            p.lutOptions = value;
            p.layerFiles = getLayerFiles(p.lutOptions, p.look);
            if (!display)
                return;

#if defined(TLRENDER_OCIO)
            if (!isDisplayLUT(p.lutOptions))
            {
                // Set aside rather than thrown away: see lutHeld.
                if (p.lut)
                {
                    p.lutHeld = std::move(p.lut);
                }
            }
            else if (p.lutHeld && p.lutOptions == p.lutBuiltOptions)
            {
                p.lut = std::move(p.lutHeld);
            }
            else
            {
                p.lut.reset();
                p.lutHeld.reset();
                p.lutBuiltOptions = p.lutOptions;

                // A LUT that cannot be read -- a file since moved, or one a
                // review names on another machine -- leaves the picture as it is
                // rather than taking it away: the error is logged and the display
                // draws without the LUT. The LUT is built apart and kept only
                // once it is whole, so a failure partway leaves nothing half
                // made behind.
                try
                {
                    auto lut = std::make_unique<OCIOStage>();
                    lut->processor = getOCIOLUTProcessor(p.lutOptions).processor;
                    ocioStageInit(*lut, "lutFunc", "lut");
                    p.lut = std::move(lut);
                }
                catch (const std::exception& e)
                {
                    if (auto logSystem = _logSystem.lock())
                    {
                        logSystem->print(
                            "tl::gl::Render",
                            ftk::Format("Cannot read the LUT \"{0}\": {1}").
                                arg(p.lutOptions.fileName).
                                arg(e.what()),
                            ftk::LogType::Error);
                    }
                }
                // The display shaders that have a LUT have another one.
                _displayShadersReset();
            }
#endif // TLRENDER_OCIO
            _displayShader();
        }

        void Render::setLook(const std::vector<LookItem>& value)
        {
            FTK_P();
            if (value == p.look)
                return;
            p.look = value;
            p.layerFiles = getLayerFiles(p.lutOptions, p.look);
        }

        ftk::Size2I Render::getRenderSize() const
        {
            return _p->baseRender->getRenderSize();
        }

        void Render::setRenderSize(const ftk::Size2I& value)
        {
            _p->baseRender->setRenderSize(value);
        }

        ftk::RenderOptions Render::getRenderOptions() const
        {
            return _p->baseRender->getRenderOptions();
        }

        ftk::Box2I Render::getViewport() const
        {
            return _p->baseRender->getViewport();
        }

        void Render::setViewport(const ftk::Box2I& value)
        {
            _p->baseRender->setViewport(value);
        }

        void Render::clearViewport(const ftk::Color4F& value)
        {
            _p->baseRender->clearViewport(value);
        }

        bool Render::getClipRectEnabled() const
        {
            return _p->baseRender->getClipRectEnabled();
        }

        void Render::setClipRectEnabled(bool value)
        {
            _p->baseRender->setClipRectEnabled(value);
        }

        ftk::Box2I Render::getClipRect() const
        {
            return _p->baseRender->getClipRect();
        }

        void Render::setClipRect(const ftk::Box2I& value)
        {
            _p->baseRender->setClipRect(value);
        }

        ftk::M44F Render::getTransform() const
        {
            return _p->baseRender->getTransform();
        }

        void Render::setTransform(const ftk::M44F& value)
        {
            FTK_P();
            p.baseRender->setTransform(value);
            for (auto i : p.shaders)
            {
                i.second->bind();
                i.second->setUniform("transform.mvp", value);
            }
        }
        
        ftk::RenderDiag Render::getDiag() const
        {
            return _p->baseRender->getDiag();
        }

        std::shared_ptr<ftk::gl::Shader> Render::_displayShader(
            const std::string& ocioInput)
        {
            FTK_P();
            std::string input;
#if defined(TLRENDER_OCIO)
            std::shared_ptr<OCIOData> ocioData;
            if (p.ocioOptions.enabled &&
                !p.ocioOptions.display.empty() &&
                !p.ocioOptions.view.empty())
            {
                // The item's own input color space when it has one, the
                // options' otherwise.
                input = !ocioInput.empty() ? ocioInput : p.ocioOptions.input;
                if (!input.empty())
                {
                    ocioData = _ocioData(input);
                }
            }
            p.ocioDataBound = ocioData;
#endif // TLRENDER_OCIO

#if defined(TLRENDER_OCIO)
            // The options are in the key as well as the input: the shader
            // carries the transform's source, so two sets of options make
            // two different shaders for the same input.
            // And whether there is a LUT after it: the shaders with it
            // and without it are both kept.
            const std::string key =
                "display:" + p.ocio.getKey() + '\n' + input + (p.lut ? "\nlut" : "");
#else // TLRENDER_OCIO
            const std::string key = "display:" + input;
#endif // TLRENDER_OCIO
            if (!p.shaders[key])
            {
                std::string ocioDef;
                std::string ocio;
                std::string lutDef;
                std::string lut;

#if defined(TLRENDER_OCIO)
                if (ocioData && ocioData->display.shaderDesc)
                {
                    ocioDef = ocioData->display.shaderDesc->getShaderText();
                    ocio = "outColor = ocioFunc(outColor);";
                }
                if (p.lut && p.lut->shaderDesc)
                {
                    lutDef = p.lut->shaderDesc->getShaderText();
                    lut = "outColor = lutFunc(outColor);";
                }
#endif // TLRENDER_OCIO
                const std::string source = displayFragmentSource(
                    ocioDef,
                    ocio,
                    lutDef,
                    lut);
                p.shaders[key] = ftk::gl::Shader::create(vertexSource(), source);
            }
            const auto shader = p.shaders[key];
            shader->bind();
            shader->setUniform("transform.mvp", getTransform());
#if defined(TLRENDER_OCIO)
            size_t texturesOffset = 1;
            if (ocioData)
            {
                for (size_t i = 0; i < ocioData->display.textures.size(); ++i)
                {
                    shader->setUniform(
                        ocioData->display.textures[i].sampler,
                        static_cast<int>(texturesOffset + i));
                }
                texturesOffset += ocioData->display.textures.size();
            }
            if (p.lut)
            {
                for (size_t i = 0; i < p.lut->textures.size(); ++i)
                {
                    shader->setUniform(
                        p.lut->textures[i].sampler,
                        static_cast<int>(texturesOffset + i));
                }
                texturesOffset += p.lut->textures.size();
            }
#endif // TLRENDER_OCIO
            return shader;
        }

#if defined(TLRENDER_OCIO)
        std::shared_ptr<OCIOData> Render::_ocioData(const std::string& input)
        {
            return _p->ocio.get(
                input,
                [](OCIOData& data, const OCIOOptions& options)
                {
                    ocioDataInit(data, options);
                },
                [this](const std::string& what)
                {
                    _ocioError(what);
                });
        }
#endif // TLRENDER_OCIO

#if defined(TLRENDER_OCIO)
        std::shared_ptr<OCIOStage> Render::_layerStage(const std::string& input)
        {
            FTK_P();
            const std::string key =
                p.ocio.getKey() + '\n' +
                input + '\n' +
                getLayerFilesKey(p.layerFiles);
            for (auto i = p.layers.begin(); i != p.layers.end(); ++i)
            {
                if (i->first == key)
                {
                    p.layers.splice(p.layers.begin(), p.layers, i);
                    return p.layers.front().second;
                }
            }

            std::shared_ptr<OCIOStage> stage;
            try
            {
                OCIOOptions options = p.ocioOptions;
                options.input = input;
                std::vector<LookItem> files = p.layerFiles;
                std::function<void(const std::string&)> error = [this](const std::string& what)
                {
                    _layerError(what);
                };
                GLint units = 16;
                glGetIntegerv(GL_MAX_TEXTURE_IMAGE_UNITS, &units);
                const size_t texturesMax = std::max(units, 2) - 1;
                while (const auto processor = getOCIOLayerProcessor(options, files, error))
                {
                    stage = std::make_shared<OCIOStage>();
                    stage->processor = processor;
                    if (ocioStageInit(*stage, "layerFunc", "layer", texturesMax) || files.empty())
                    {
                        break;
                    }
                    // One texture or more for each LUT, beside the picture's.
                    stage.reset();
                    _layerError(ftk::Format("No textures left for \"{0}\"").
                        arg(files.back().fileName));
                    files.pop_back();
                    error = nullptr;
                }
            }
            catch (const std::exception& e)
            {
                stage.reset();
                _ocioError(e.what());
            }
            p.layers.push_front(std::make_pair(key, stage));

            while (p.layers.size() > layerProcessorsMax)
            {
                const auto last = p.layers.back().second;
                p.layers.pop_back();
                if (last &&
                    !last->shaderName.empty() &&
                    std::none_of(
                        p.layers.begin(),
                        p.layers.end(),
                        [&last](const auto& value)
                        {
                            return value.second && value.second->shaderName == last->shaderName;
                        }))
                {
                    p.shaders.erase(last->shaderName);
                }
            }
            return stage;
        }
#endif // TLRENDER_OCIO

        std::shared_ptr<ftk::gl::Shader> Render::_layerShader(
            const std::string& input,
            int negative,
            const LayerNormalize& normalize)
        {
            FTK_P();
            std::string name = "layer:";
#if defined(TLRENDER_OCIO)
            p.layerBound = _layerStage(input);
            if (p.layerBound)
            {
                if (p.layerBound->shaderName.empty())
                {
                    p.layerBound->shaderName = name + p.layerBound->shaderDesc->getShaderText();
                }
                name = p.layerBound->shaderName;
            }
#endif // TLRENDER_OCIO
            auto& out = p.shaders[name];
            if (!out)
            {
                std::string layerDef;
                std::string layer;
#if defined(TLRENDER_OCIO)
                if (p.layerBound)
                {
                    layerDef = p.layerBound->shaderDesc->getShaderText();
                    layer = "outColor = layerFunc(outColor);";
                }
#endif // TLRENDER_OCIO
                out = ftk::gl::Shader::create(
                    vertexSource(),
                    layerFragmentSource(layerDef, layer));
            }
            out->bind();
            out->setUniform("textureSampler", 0);
            out->setUniform("negative", negative);
            out->setUniform("normalize", normalize.mode);
            out->setUniform("normalizeLow", normalize.low);
            out->setUniform("normalizeScale", normalize.scale);
#if defined(TLRENDER_OCIO)
            if (p.layerBound)
            {
                for (size_t i = 0; i < p.layerBound->textures.size(); ++i)
                {
                    out->setUniform(
                        p.layerBound->textures[i].sampler,
                        static_cast<int>(1 + i));
                }
            }
#endif // TLRENDER_OCIO
            return out;
        }

#if defined(TLRENDER_OCIO)
        void Render::_layerError(const std::string& what)
        {
            if (auto logSystem = _logSystem.lock())
            {
                logSystem->print("tl::gl::Render", what, ftk::LogType::Error);
            }
        }

        void Render::_ocioError(const std::string& what)
        {
            // Once for each set of options and input, since a failure is
            // remembered and not tried again.
            if (auto logSystem = _logSystem.lock())
            {
                logSystem->print(
                    "tl::gl::Render",
                    ftk::Format("Cannot use the OCIO configuration: {0}").arg(what),
                    ftk::LogType::Error);
            }
        }

        void Render::_ocioErase(const std::string& ocioKey)
        {
            FTK_P();
            // The display shaders compiled for one set of options, which the
            // cache has let go of. They are keyed by the options followed by
            // the input color space.
            const std::string begin = "display:" + ocioKey + '\n';
            auto i = p.shaders.lower_bound(begin);
            while (i != p.shaders.end() &&
                0 == i->first.compare(0, begin.size(), begin))
            {
                i = p.shaders.erase(i);
            }
        }
#endif // TLRENDER_OCIO

        void Render::_displayShadersReset()
        {
            FTK_P();
            // The display shaders are keyed by the input color space; drop
            // them all.
            auto i = p.shaders.begin();
            while (i != p.shaders.end())
            {
                if (0 == i->first.compare(0, 8, "display:"))
                {
                    i = p.shaders.erase(i);
                }
                else
                {
                    ++i;
                }
            }
        }

        std::shared_ptr<ftk::IRender> RenderFactory::createRender(
            const std::shared_ptr<ftk::LogSystem>& logSystem,
            const std::shared_ptr<ftk::FontSystem>& fontSystem)
        {
            return Render::create(logSystem, fontSystem);
        }
    }
}
