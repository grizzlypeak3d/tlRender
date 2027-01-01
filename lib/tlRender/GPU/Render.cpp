// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/GPU/RenderPrivate.h>

#include <ftk/Core/Format.h>
#include <ftk/Core/LogSystem.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <limits>
#include <mutex>
#include <sstream>
#include <stdexcept>

namespace tl
{
    namespace gpu
    {
#if defined(TLRENDER_OCIO)
        OCIOStage::~OCIOStage()
        {
            if (device)
            {
                for (const auto& i : textures)
                {
                    SDL_ReleaseGPUTexture(device, i.texture);
                    SDL_ReleaseGPUSampler(device, i.sampler);
                }
            }
        }

        namespace
        {
            SDL_GPUSampler* createSampler(SDL_GPUDevice* device, OCIO::Interpolation interpolation)
            {
                SDL_GPUSamplerCreateInfo info = {};
                const SDL_GPUFilter filter = OCIO::INTERP_NEAREST == interpolation ?
                    SDL_GPU_FILTER_NEAREST :
                    SDL_GPU_FILTER_LINEAR;
                info.min_filter = filter;
                info.mag_filter = filter;
                info.address_mode_u = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
                info.address_mode_v = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
                info.address_mode_w = SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
                return SDL_CreateGPUSampler(device, &info);
            }

            // A texture of floats, sent in a command buffer of its own as
            // it is made, which is when the color options change and not
            // with every frame.
            // There are no three channel textures, so the RGB tables are
            // given a fourth channel.
            //
            // A table is read between its entries, which a device that
            // does not filter thirty-two bit floats cannot do with them:
            // it is kept as half floats there, which every device filters.
            SDL_GPUTexture* createTexture(
                SDL_GPUDevice* device,
                SDL_GPUTextureType type,
                uint32_t w,
                uint32_t h,
                uint32_t d,
                const float* values,
                bool rgb,
                bool floatFilter)
            {
                SDL_GPUTextureCreateInfo info = {};
                info.type = type;
                if (floatFilter)
                {
                    info.format = rgb ?
                        SDL_GPU_TEXTUREFORMAT_R32G32B32A32_FLOAT :
                        SDL_GPU_TEXTUREFORMAT_R32_FLOAT;
                }
                else
                {
                    info.format = rgb ?
                        SDL_GPU_TEXTUREFORMAT_R16G16B16A16_FLOAT :
                        SDL_GPU_TEXTUREFORMAT_R16_FLOAT;
                }
                info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
                info.width = w;
                info.height = h;
                info.layer_count_or_depth = d;
                info.num_levels = 1;
                SDL_GPUTexture* out = SDL_CreateGPUTexture(device, &info);
                if (!out)
                {
                    throw std::runtime_error(ftk::Format("Cannot create a texture: {0}").arg(SDL_GetError()));
                }
                const size_t count = static_cast<size_t>(w) * h * d;
                const size_t channels = rgb ? 4 : 1;
                const size_t byteCount =
                    count * channels * (floatFilter ? sizeof(float) : sizeof(uint16_t));
                SDL_GPUTransferBufferCreateInfo transferInfo = {};
                transferInfo.usage = SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD;
                transferInfo.size = static_cast<Uint32>(byteCount);
                SDL_GPUTransferBuffer* transfer = SDL_CreateGPUTransferBuffer(device, &transferInfo);
                void* data = transfer ? SDL_MapGPUTransferBuffer(device, transfer, false) : nullptr;
                if (!data)
                {
                    const std::string error = SDL_GetError();
                    if (transfer)
                    {
                        SDL_ReleaseGPUTransferBuffer(device, transfer);
                    }
                    SDL_ReleaseGPUTexture(device, out);
                    throw std::runtime_error(ftk::Format("Cannot create a transfer buffer: {0}").arg(error));
                }
                if (floatFilter)
                {
                    float* p = static_cast<float*>(data);
                    if (rgb)
                    {
                        for (size_t i = 0; i < count; ++i)
                        {
                            p[i * 4 + 0] = values[i * 3 + 0];
                            p[i * 4 + 1] = values[i * 3 + 1];
                            p[i * 4 + 2] = values[i * 3 + 2];
                            p[i * 4 + 3] = 1.F;
                        }
                    }
                    else
                    {
                        std::memcpy(p, values, byteCount);
                    }
                }
                else
                {
                    uint16_t* p = static_cast<uint16_t*>(data);
                    if (rgb)
                    {
                        for (size_t i = 0; i < count; ++i)
                        {
                            ftk::gpu::floatToHalf(values + i * 3, p + i * 4, 3);
                            // One, as a half float.
                            p[i * 4 + 3] = 0x3C00;
                        }
                    }
                    else
                    {
                        ftk::gpu::floatToHalf(values, p, count);
                    }
                }
                SDL_UnmapGPUTransferBuffer(device, transfer);
                SDL_GPUCommandBuffer* cmd = SDL_AcquireGPUCommandBuffer(device);
                SDL_GPUCopyPass* pass = SDL_BeginGPUCopyPass(cmd);
                SDL_GPUTextureTransferInfo source = {};
                source.transfer_buffer = transfer;
                SDL_GPUTextureRegion region = {};
                region.texture = out;
                region.w = w;
                region.h = h;
                region.d = d;
                SDL_UploadToGPUTexture(pass, &source, &region, false);
                SDL_EndGPUCopyPass(pass);
                SDL_SubmitGPUCommandBuffer(cmd);
                SDL_ReleaseGPUTransferBuffer(device, transfer);
                return out;
            }

            // The constant arrays of floats declared in GLSL, and where
            // each declaration is: "const float name[N] = float[N](...);".
            struct ArrayDecl
            {
                OCIOArray array;
                size_t begin = 0;
                size_t end = 0;
            };
            std::vector<ArrayDecl> getConstArrays(const std::string& text)
            {
                std::vector<ArrayDecl> out;
                const std::string keyword = "const float ";
                size_t pos = 0;
                while ((pos = text.find(keyword, pos)) != std::string::npos)
                {
                    size_t i = pos + keyword.size();
                    while (i < text.size() && ' ' == text[i])
                    {
                        ++i;
                    }
                    const size_t nameBegin = i;
                    while (i < text.size() && (std::isalnum(static_cast<unsigned char>(text[i])) || '_' == text[i]))
                    {
                        ++i;
                    }
                    const size_t nameEnd = i;
                    while (i < text.size() && ' ' == text[i])
                    {
                        ++i;
                    }
                    if (nameEnd == nameBegin || i >= text.size() || text[i] != '[')
                    {
                        // A constant that is not an array.
                        pos = i;
                        continue;
                    }
                    const size_t countEnd = text.find(']', i);
                    const size_t open = std::string::npos == countEnd ? countEnd : text.find('(', countEnd);
                    const size_t close = std::string::npos == open ? open : text.find(");", open);
                    if (std::string::npos == close)
                    {
                        break;
                    }
                    ArrayDecl decl;
                    decl.array.name = text.substr(nameBegin, nameEnd - nameBegin);
                    decl.begin = pos;
                    decl.end = close + 2;
                    const size_t count = static_cast<size_t>(
                        std::strtoul(text.c_str() + i + 1, nullptr, 10));
                    const char* s = text.c_str() + open + 1;
                    const char* const sEnd = text.c_str() + close;
                    while (s < sEnd)
                    {
                        char* next = nullptr;
                        const float value = std::strtof(s, &next);
                        if (next == s)
                        {
                            break;
                        }
                        decl.array.values.push_back(value);
                        s = next;
                        while (s < sEnd && (',' == *s || ' ' == *s || '\n' == *s))
                        {
                            ++s;
                        }
                    }
                    // One that is not read as it was written is left where
                    // it is: the shader is then as OpenColorIO wrote it,
                    // which draws, where a table read wrong would not.
                    if (count > 0 && decl.array.values.size() == count)
                    {
                        out.push_back(decl);
                    }
                    pos = decl.end;
                }
                return out;
            }

            // The name of the sampler an array is read through.
            std::string getArraySamplerName(const std::string& name)
            {
                return name + "_table";
            }

            // GLSL with its constant arrays of floats taken out: each is
            // declared as a sampler, at bindings counted from one given,
            // and read from it by index.
            std::string replaceConstArrays(const std::string& text, size_t binding)
            {
                std::string out = text;
                // From the last, so that the places of the ones before it
                // are still where they were found.
                const auto decls = getConstArrays(out);
                for (size_t k = decls.size(); k > 0; --k)
                {
                    const ArrayDecl& decl = decls[k - 1];
                    out.replace(
                        decl.begin,
                        decl.end - decl.begin,
                        ftk::Format("layout(set = 2, binding = {0}) uniform sampler2D {1};").
                            arg(binding + k - 1).
                            arg(getArraySamplerName(decl.array.name)).str());
                }
                for (const auto& decl : decls)
                {
                    const std::string& name = decl.array.name;
                    size_t pos = 0;
                    while ((pos = out.find(name, pos)) != std::string::npos)
                    {
                        const bool word =
                            0 == pos ||
                            !(std::isalnum(static_cast<unsigned char>(out[pos - 1])) || '_' == out[pos - 1]);
                        size_t i = pos + name.size();
                        while (i < out.size() && ' ' == out[i])
                        {
                            ++i;
                        }
                        if (!word || i >= out.size() || out[i] != '[')
                        {
                            // Part of another name, the sampler's among
                            // them.
                            pos += name.size();
                            continue;
                        }
                        // To the bracket that closes this one.
                        size_t j = i + 1;
                        int depth = 1;
                        while (j < out.size() && depth > 0)
                        {
                            if ('[' == out[j])
                            {
                                ++depth;
                            }
                            else if (']' == out[j])
                            {
                                --depth;
                            }
                            ++j;
                        }
                        if (depth != 0)
                        {
                            break;
                        }
                        const std::string index = out.substr(i + 1, j - i - 2);
                        const std::string read =
                            "texelFetch(" + getArraySamplerName(name) + ", ivec2(" + index + ", 0), 0).r";
                        out.replace(pos, j - pos, read);
                        pos += read.size();
                    }
                }
                return out;
            }

            // Compile a processor for the GPU: the shader function under
            // the given names, and the textures it samples. The device is
            // the stage's. Returns false, with no textures made, when there
            // are more than the most given.
            bool ocioStageInit(
                OCIOStage& stage,
                const char* functionName,
                const char* resourcePrefix,
                size_t texturesMax = std::numeric_limits<size_t>::max())
            {
                stage.functionName = functionName;
                stage.resourcePrefix = resourcePrefix;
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
                // The textures are the same whichever language the shader
                // is written in; the text is asked for again, in the
                // language wanted, when a shader is built with it.
                stage.shaderDesc->setLanguage(OCIO::GPU_LANGUAGE_GLSL_VK_4_6);
                stage.shaderDesc->setFunctionName(functionName);
                stage.shaderDesc->setResourcePrefix(resourcePrefix);
                // There are no one dimensional textures: a table is a
                // texture one texel high.
                stage.shaderDesc->setAllowTexture1D(false);
                stage.gpuProcessor->extractGpuShaderInfo(stage.shaderDesc);

                // The constant arrays in the GLSL; see OCIOStage::arrays.
                // Textures are made of them where the device takes GLSL,
                // after the stage's others: of thirty-two bit floats, which
                // every device has, read by index and so not filtered.
                for (const auto& decl : getConstArrays(stage.shaderDesc->getShaderText()))
                {
                    stage.arrays.push_back(decl.array);
                }
                const bool arrayTextures =
                    !(SDL_GetGPUShaderFormats(stage.device) & SDL_GPU_SHADERFORMAT_MSL);
                if (static_cast<size_t>(stage.shaderDesc->getNum3DTextures()) +
                    stage.shaderDesc->getNumTextures() +
                    (arrayTextures ? stage.arrays.size() : 0) > texturesMax)
                {
                    return false;
                }

                const unsigned num3DTextures = stage.shaderDesc->getNum3DTextures();
                for (unsigned i = 0; i < num3DTextures; ++i)
                {
                    const char* textureName = nullptr;
                    const char* samplerName = nullptr;
                    unsigned edgelen = 0;
                    OCIO::Interpolation interpolation = OCIO::INTERP_LINEAR;
                    stage.shaderDesc->get3DTexture(i, textureName, samplerName, edgelen, interpolation);
                    const float* values = nullptr;
                    stage.shaderDesc->get3DTextureValues(i, values);
                    if (!textureName || !*textureName || !samplerName || !*samplerName || 0 == edgelen || !values)
                    {
                        throw std::runtime_error("The OCIO texture data is corrupted");
                    }
                    OCIOTexture texture;
                    texture.name = textureName;
                    texture.samplerName = samplerName;
                    texture.texture = createTexture(
                        stage.device,
                        SDL_GPU_TEXTURETYPE_3D,
                        edgelen,
                        edgelen,
                        edgelen,
                        values,
                        true,
                        stage.floatFilter);
                    texture.sampler = createSampler(stage.device, interpolation);
                    stage.textures.push_back(texture);
                }

                const unsigned numTextures = stage.shaderDesc->getNumTextures();
                for (unsigned i = 0; i < numTextures; ++i)
                {
                    const char* textureName = nullptr;
                    const char* samplerName = nullptr;
                    unsigned width = 0;
                    unsigned height = 0;
                    OCIO::GpuShaderDesc::TextureType channel = OCIO::GpuShaderDesc::TEXTURE_RGB_CHANNEL;
                    OCIO::GpuShaderDesc::TextureDimensions dimensions = OCIO::GpuShaderDesc::TEXTURE_2D;
                    OCIO::Interpolation interpolation = OCIO::INTERP_LINEAR;
                    stage.shaderDesc->getTexture(
                        i, textureName, samplerName, width, height, channel, dimensions, interpolation);
                    const float* values = nullptr;
                    stage.shaderDesc->getTextureValues(i, values);
                    if (!textureName || !*textureName || !samplerName || !*samplerName || 0 == width || !values)
                    {
                        throw std::runtime_error("The OCIO texture data is corrupted");
                    }
                    OCIOTexture texture;
                    texture.name = textureName;
                    texture.samplerName = samplerName;
                    texture.texture = createTexture(
                        stage.device,
                        SDL_GPU_TEXTURETYPE_2D,
                        width,
                        std::max(height, 1U),
                        1,
                        values,
                        OCIO::GpuShaderDesc::TEXTURE_RGB_CHANNEL == channel,
                        stage.floatFilter);
                    texture.sampler = createSampler(stage.device, interpolation);
                    stage.textures.push_back(texture);
                }

                if (arrayTextures)
                {
                    for (const auto& array : stage.arrays)
                    {
                        OCIOTexture texture;
                        texture.name = array.name;
                        texture.samplerName = getArraySamplerName(array.name);
                        texture.array = true;
                        texture.texture = createTexture(
                            stage.device,
                            SDL_GPU_TEXTURETYPE_2D,
                            static_cast<uint32_t>(array.values.size()),
                            1,
                            1,
                            array.values.data(),
                            false,
                            true);
                        texture.sampler = createSampler(stage.device, OCIO::INTERP_NEAREST);
                        stage.textures.push_back(texture);
                    }
                }
                return true;
            }

            // The stage's shader text in a language, with its textures
            // numbered from a slot.
            OCIO::GpuShaderDescRcPtr shaderDesc(
                const OCIOStage& stage,
                OCIO::GpuLanguage language,
                size_t slot)
            {
                auto out = OCIO::GpuShaderDesc::CreateShaderDesc();
                out->setLanguage(language);
                out->setFunctionName(stage.functionName.c_str());
                out->setResourcePrefix(stage.resourcePrefix.c_str());
                out->setAllowTexture1D(false);
                if (OCIO::GPU_LANGUAGE_GLSL_VK_4_6 == language)
                {
                    // The set a fragment stage's samplers are in, and the
                    // first of this stage's bindings.
                    out->setDescriptorSetIndex(2, static_cast<unsigned>(slot));
                }
                stage.gpuProcessor->extractGpuShaderInfo(out);
                return out;
            }

            // What a stage adds to a shader, with its textures starting at
            // a slot. Both languages are written where the GLSL is wanted
            // or is being checked; the textures are put in the order of
            // the language the device takes.
            ShaderStage shaderStage(const OCIOStage& stage, size_t slot)
            {
                ShaderStage out;
                if (!stage.shaderDesc)
                {
                    return out;
                }
                const bool msl = SDL_GetGPUShaderFormats(stage.device) & SDL_GPU_SHADERFORMAT_MSL;
                const auto find = [&stage](const std::string& name, bool sampler)
                {
                    size_t index = stage.textures.size();
                    for (size_t k = 0; k < stage.textures.size(); ++k)
                    {
                        if ((sampler ? stage.textures[k].samplerName : stage.textures[k].name) == name)
                        {
                            index = k;
                            break;
                        }
                    }
                    if (index >= stage.textures.size())
                    {
                        throw std::runtime_error(
                            ftk::Format("The OCIO shader wants \"{0}\", which is not a texture").
                            arg(name));
                    }
                    return index;
                };

                if (msl)
                {
                    // The function OCIO writes takes its textures and
                    // samplers as arguments, so the entry point is given
                    // them, each at the slot its texture is bound to, and
                    // passes them on.
                    const auto desc = shaderDesc(stage, OCIO::GPU_LANGUAGE_MSL_2_0, slot);
                    out.mslDef = desc->getShaderText();
                    const std::string begin = "float4 " + stage.functionName + "(";
                    const size_t i = out.mslDef.rfind(begin);
                    const size_t j = std::string::npos == i ? i : out.mslDef.find(')', i);
                    if (std::string::npos == i || std::string::npos == j)
                    {
                        throw std::runtime_error("Cannot find the OCIO shader function");
                    }
                    std::string params = out.mslDef.substr(i + begin.size(), j - (i + begin.size()));
                    std::replace(params.begin(), params.end(), ',', ' ');
                    std::stringstream ss(params);
                    std::string type;
                    std::string name;
                    std::string call;
                    while (ss >> type >> name)
                    {
                        if ("inPixel" == name)
                        {
                            continue;
                        }
                        const bool sampler = "sampler" == type;
                        out.mslArgs += ftk::Format(",\n    {0} {1} [[{2}({3})]]").
                            arg(type).
                            arg(name).
                            arg(sampler ? "sampler" : "texture").
                            arg(slot + find(name, sampler));
                        call += name + ", ";
                    }
                    out.mslCall = "outColor = " + stage.functionName + "(" + call + "outColor);";
                    for (const auto& i : stage.textures)
                    {
                        out.textures.push_back({ i.texture, i.sampler });
                    }
                }
                if (!msl || (ftk::gpu::validateGLSL() && ftk::gpu::hasGLSLCompiler()))
                {
                    // The GLSL declares its samplers itself, at the
                    // bindings the description says it gave them.
                    const auto desc = shaderDesc(stage, OCIO::GPU_LANGUAGE_GLSL_VK_4_6, slot);
                    // The constant arrays are read from textures, bound
                    // after the ones OCIO binds itself.
                    size_t ocioTextures = 0;
                    for (const auto& i : stage.textures)
                    {
                        ocioTextures += i.array ? 0 : 1;
                    }
                    out.glslDef = replaceConstArrays(desc->getShaderText(), slot + ocioTextures);
                    out.glslCall = "outColor = " + stage.functionName + "(outColor);";
                    if (!msl)
                    {
                        out.textures.resize(stage.textures.size());
                        for (size_t k = 0, array = 0; k < stage.textures.size(); ++k)
                        {
                            if (stage.textures[k].array)
                            {
                                out.textures[ocioTextures + array] =
                                    { stage.textures[k].texture, stage.textures[k].sampler };
                                ++array;
                            }
                        }
                        const auto place = [&](const char* samplerName, unsigned binding)
                        {
                            const size_t index = find(samplerName, true);
                            if (binding < slot || binding - slot >= out.textures.size())
                            {
                                throw std::runtime_error("The OCIO shader binds a texture out of range");
                            }
                            out.textures[binding - slot] =
                                { stage.textures[index].texture, stage.textures[index].sampler };
                        };
                        for (unsigned i = 0; i < desc->getNum3DTextures(); ++i)
                        {
                            const char* textureName = nullptr;
                            const char* samplerName = nullptr;
                            unsigned edgelen = 0;
                            OCIO::Interpolation interpolation = OCIO::INTERP_LINEAR;
                            desc->get3DTexture(i, textureName, samplerName, edgelen, interpolation);
                            place(samplerName, desc->get3DTextureShaderBindingIndex(i));
                        }
                        for (unsigned i = 0; i < desc->getNumTextures(); ++i)
                        {
                            const char* textureName = nullptr;
                            const char* samplerName = nullptr;
                            unsigned width = 0;
                            unsigned height = 0;
                            OCIO::GpuShaderDesc::TextureType channel = OCIO::GpuShaderDesc::TEXTURE_RGB_CHANNEL;
                            OCIO::GpuShaderDesc::TextureDimensions dimensions = OCIO::GpuShaderDesc::TEXTURE_2D;
                            OCIO::Interpolation interpolation = OCIO::INTERP_LINEAR;
                            desc->getTexture(
                                i, textureName, samplerName, width, height, channel, dimensions, interpolation);
                            place(samplerName, desc->getTextureShaderBindingIndex(i));
                        }
                    }
                }
                return out;
            }

            // Build the display's stage from the configuration's processors.
            void ocioDataInit(
                OCIOData& data,
                const OCIOOptions& options,
                SDL_GPUDevice* device,
                bool floatFilter)
            {
                data.display.device = device;
                data.display.floatFilter = floatFilter;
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
            const std::shared_ptr<ftk::gpu::System>& system,
            const std::shared_ptr<ftk::LogSystem>& logSystem,
            const std::shared_ptr<ftk::FontSystem>& fontSystem)
        {
            IRender::_init(logSystem, fontSystem);
            FTK_P();
            p.system = system;
            p.baseRender = ftk::gpu::Render::create(system, logSystem, fontSystem);
            p.baseRender->setShader("tl:overlay", textureFragmentSource(), 1);
            p.baseRender->setShader("tl:dissolve", dissolveFragmentSource(), 2);
            p.baseRender->setShader("tl:clippingWarning", clippingWarningFragmentSource(), 1);
            p.baseRender->setShader("tl:butterfly", butterflyFragmentSource(), 2);
            p.baseRender->setShader("tl:difference", differenceFragmentSource(), 2);
            p.baseRender->setShader("tl:hdr", hdrFragmentSource(), 1);
        }

        Render::Render() :
            _p(new Private)
        {}

        Render::~Render()
        {}

        std::shared_ptr<Render> Render::create(
            const std::shared_ptr<ftk::gpu::System>& system,
            const std::shared_ptr<ftk::LogSystem>& logSystem,
            const std::shared_ptr<ftk::FontSystem>& fontSystem)
        {
            auto out = std::shared_ptr<Render>(new Render);
            out->_init(system, logSystem, fontSystem);
            return out;
        }

        const std::shared_ptr<ftk::gpu::Render>& Render::getBaseRender() const
        {
            return _p->baseRender;
        }

        std::shared_ptr<ftk::gpu::Render> Render::getGPURender()
        {
            return _p->baseRender;
        }

        void Render::begin(
            const ftk::Size2I& renderSize,
            const ftk::RenderOptions& renderOptions)
        {
            _p->baseRender->begin(renderSize, renderOptions);
        }

        void Render::end()
        {
            _p->baseRender->end();
        }

        void Render::setWindow(bool value)
        {
            _p->window = value;
        }

        void Render::setOCIOOptions(const OCIOOptions& value)
        {
            FTK_P();
            if (value == p.ocioOptions)
                return;

            p.ocioOptions = value;
            p.displayP3 = "smpte432" == getDisplayColorTags(value, false)["Color Primaries"];

#if defined(TLRENDER_OCIO)
            p.ocioDataBound.reset();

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
                    lut->device = p.system->getDevice();
                    lut->floatFilter = ftk::gpu::hasFloatFilter(p.system);
                    lut->processor = getOCIOLUTProcessor(p.lutOptions).processor;
                    ocioStageInit(*lut, "lutFunc", "lut");
                    p.lut = std::move(lut);
                }
                catch (const std::exception& e)
                {
                    if (auto logSystem = _logSystem.lock())
                    {
                        logSystem->print(
                            "tl::gpu::Render",
                            ftk::Format("Cannot use the LUT \"{0}\": {1}").
                                arg(p.lutOptions.fileName).
                                arg(e.what()),
                            ftk::LogType::Error);
                    }
                }
                // The display shaders that have a LUT have another one.
                _displayShadersReset();
            }
#endif // TLRENDER_OCIO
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
            _p->baseRender->setTransform(value);
        }

        ftk::RenderDiag Render::getDiag() const
        {
            return _p->baseRender->getDiag();
        }

        void Render::drawRect(const ftk::Box2F& rect, const ftk::Color4F& color)
        {
            _p->baseRender->drawRect(rect, color);
        }

        void Render::drawRects(const std::vector<ftk::Box2F>& rects, const ftk::Color4F& color)
        {
            _p->baseRender->drawRects(rects, color);
        }

        void Render::drawLine(
            const ftk::V2F& v0,
            const ftk::V2F& v1,
            const ftk::Color4F& color,
            const ftk::LineOptions& options)
        {
            _p->baseRender->drawLine(v0, v1, color, options);
        }

        void Render::drawLines(
            const std::vector<std::pair<ftk::V2F, ftk::V2F> >& lines,
            const ftk::Color4F& color,
            const ftk::LineOptions& options)
        {
            _p->baseRender->drawLines(lines, color, options);
        }

        void Render::drawMesh(
            const ftk::TriMesh2F& mesh,
            const ftk::Color4F& color,
            const ftk::V2F& pos)
        {
            _p->baseRender->drawMesh(mesh, color, pos);
        }

        void Render::drawColorMesh(
            const ftk::TriMesh2F& mesh,
            const ftk::Color4F& color,
            const ftk::V2F& pos)
        {
            _p->baseRender->drawColorMesh(mesh, color, pos);
        }

        void Render::drawTexture(
            unsigned int id,
            const ftk::Box2I& rect,
            bool flipV,
            const ftk::Color4F& color,
            ftk::AlphaBlend alphaBlend)
        {
            _p->baseRender->drawTexture(id, rect, flipV, color, alphaBlend);
        }

        void Render::drawText(
            const std::vector<std::shared_ptr<ftk::Glyph> >& glyphs,
            const ftk::FontMetrics& fontMetrics,
            const ftk::V2F& position,
            const ftk::Color4F& color)
        {
            _p->baseRender->drawText(glyphs, fontMetrics, position, color);
        }

        void Render::drawImage(
            const std::shared_ptr<ftk::Image>& image,
            const ftk::TriMesh2F& mesh,
            const ftk::Color4F& color,
            const ftk::ImageOptions& imageOptions)
        {
            _p->baseRender->drawImage(image, mesh, color, imageOptions);
        }

        void Render::drawImage(
            const std::shared_ptr<ftk::Image>& image,
            const ftk::Box2F& box,
            const ftk::Color4F& color,
            const ftk::ImageOptions& imageOptions)
        {
            _p->baseRender->drawImage(image, box, color, imageOptions);
        }

        std::string Render::_displayShader(const std::string& ocioInput)
        {
            FTK_P();
            std::string input;
#if defined(TLRENDER_OCIO)
            std::shared_ptr<OCIOData> ocioData;
            if (p.ocioOptions.enabled &&
                !p.ocioOptions.display.empty() &&
                !p.ocioOptions.view.empty())
            {
                input = !ocioInput.empty() ? ocioInput : p.ocioOptions.input;
                if (!input.empty())
                {
                    ocioData = _ocioData(input);
                }
            }
            p.ocioDataBound = ocioData;
            // And whether there is a LUT after it: the shaders with it
            // and without it are both kept.
            const std::string name =
                "display:" + p.ocio.getKey() + '\n' + input + (p.lut ? "\nlut" : "");
#else // TLRENDER_OCIO
            const std::string name = "display:" + input;
#endif // TLRENDER_OCIO
            if (p.displayShaders.find(name) == p.displayShaders.end())
            {
                ShaderStage ocio;
                ShaderStage lut;
                size_t samplers = 1;
#if defined(TLRENDER_OCIO)
                if (ocioData)
                {
                    ocio = shaderStage(ocioData->display, samplers);
                    samplers += ocioData->display.textures.size();
                }
                if (p.lut)
                {
                    lut = shaderStage(*p.lut, samplers);
                    samplers += p.lut->textures.size();
                }
#endif // TLRENDER_OCIO
                p.baseRender->setShader(
                    name,
                    displayFragmentSource(ocio, lut),
                    samplers);
                std::vector<ftk::gpu::TextureBinding> textures = ocio.textures;
                textures.insert(textures.end(), lut.textures.begin(), lut.textures.end());
                p.displayShaders[name] = textures;
            }
            return name;
        }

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
                // SDL has sixteen to a stage, one of them the picture's.
                const size_t texturesMax = 15;
                while (const auto processor = getOCIOLayerProcessor(options, files, error))
                {
                    stage = std::make_shared<OCIOStage>();
                    stage->device = p.system->getDevice();
                    stage->floatFilter = ftk::gpu::hasFloatFilter(p.system);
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
                    p.baseRender->removeShader(last->shaderName);
                    p.displayShaders.erase(last->shaderName);
                }
            }
            return stage;
        }
#endif // TLRENDER_OCIO

        std::string Render::_layerShader(const std::string& input)
        {
            FTK_P();
            std::string out = "layer:";
            ShaderStage layer;
            size_t samplers = 1;
#if defined(TLRENDER_OCIO)
            const auto stage = _layerStage(input);
            if (stage)
            {
                if (stage->shaderName.empty() || !p.baseRender->hasShader(stage->shaderName))
                {
                    layer = shaderStage(*stage, samplers);
                    stage->shaderName = out + layer.mslArgs + layer.mslDef + layer.glslDef;
                    stage->bindings = layer.textures;
                }
                out = stage->shaderName;
                samplers += stage->textures.size();
            }
#endif // TLRENDER_OCIO
            if (!p.baseRender->hasShader(out))
            {
                p.baseRender->setShader(out, layerFragmentSource(layer), samplers);
            }
#if defined(TLRENDER_OCIO)
            p.displayShaders[out] = stage ?
                stage->bindings :
                std::vector<ftk::gpu::TextureBinding>();
#endif // TLRENDER_OCIO
            return out;
        }

#if defined(TLRENDER_OCIO)
        std::shared_ptr<OCIOData> Render::_ocioData(const std::string& input)
        {
            FTK_P();
            return p.ocio.get(
                input,
                [&p](OCIOData& data, const OCIOOptions& options)
                {
                    ocioDataInit(
                        data,
                        options,
                        p.system->getDevice(),
                        ftk::gpu::hasFloatFilter(p.system));
                },
                [this](const std::string& what)
                {
                    _ocioError(what);
                });
        }

        void Render::_layerError(const std::string& what)
        {
            if (auto logSystem = _logSystem.lock())
            {
                logSystem->print("tl::gpu::Render", what, ftk::LogType::Error);
            }
        }

        void Render::_ocioError(const std::string& what)
        {
            if (auto logSystem = _logSystem.lock())
            {
                logSystem->print(
                    "tl::gpu::Render",
                    ftk::Format("Cannot use the OCIO configuration: {0}").arg(what),
                    ftk::LogType::Error);
            }
        }

        void Render::_ocioErase(const std::string& ocioKey)
        {
            FTK_P();
            // The display shaders built for one set of options, which the
            // cache has let go of.
            const std::string begin = "display:" + ocioKey + '\n';
            auto i = p.displayShaders.lower_bound(begin);
            while (i != p.displayShaders.end() &&
                0 == i->first.compare(0, begin.size(), begin))
            {
                p.baseRender->removeShader(i->first);
                i = p.displayShaders.erase(i);
            }
        }
#endif // TLRENDER_OCIO

        void Render::_displayShadersReset()
        {
            FTK_P();
            auto i = p.displayShaders.begin();
            while (i != p.displayShaders.end())
            {
                if (0 == i->first.compare(0, 8, "display:"))
                {
                    p.baseRender->removeShader(i->first);
                    i = p.displayShaders.erase(i);
                }
                else
                {
                    ++i;
                }
            }
        }

        std::shared_ptr<ftk::gpu::OffscreenBuffer> Render::_buffer(
            const std::string& name,
            const ftk::Size2I& size,
            ftk::ImageType type)
        {
            FTK_P();
            ftk::gpu::BufferType bufferType = ftk::gpu::BufferType::RGBA_F16;
            switch (type)
            {
            case ftk::ImageType::RGBA_U8: bufferType = ftk::gpu::BufferType::RGBA_U8; break;
            case ftk::ImageType::RGBA_F32: bufferType = ftk::gpu::BufferType::RGBA_F32; break;
            default: break;
            }
            auto& buffer = p.buffers[name];
            if (!_checkSize(size, ftk::gpu::getMaxTextureSize()))
            {
                buffer.reset();
                return nullptr;
            }
            if (size.isValid() &&
                (!buffer || buffer->getSize() != size || buffer->getType() != bufferType))
            {
                buffer = ftk::gpu::OffscreenBuffer::create(p.system, size, bufferType);
            }
            return buffer;
        }

        RenderFactory::RenderFactory(const std::shared_ptr<ftk::gpu::System>& system) :
            _system(system)
        {}

        std::shared_ptr<ftk::IRender> RenderFactory::createRender(
            const std::shared_ptr<ftk::LogSystem>& logSystem,
            const std::shared_ptr<ftk::FontSystem>& fontSystem)
        {
            return Render::create(_system.lock(), logSystem, fontSystem);
        }
    }
}
