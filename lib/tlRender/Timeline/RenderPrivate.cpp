// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/Timeline/RenderPrivate.h>

#include <ftk/Core/Format.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <list>
#include <mutex>
#include <stdexcept>

#if defined(TLRENDER_OCIO)
namespace OCIO = OCIO_NAMESPACE;
#endif // TLRENDER_OCIO

namespace tl
{
    ftk::Box2I xform(const ftk::Box2I& box, const ftk::M44F& vm)
    {
        ftk::Box2I out;
        const ftk::V3F v0 = vm * ftk::V3F(box.min.x, box.min.y, 0.F);
        const ftk::V3F v1 = vm * ftk::V3F(box.max.x + 1, box.max.y + 1, 0.F);
        out.min.x = std::round(v0.x);
        out.min.y = std::round(v0.y);
        out.max.x = std::round(v1.x - 1);
        out.max.y = std::round(v1.y - 1);
        return out;
    }

    ftk::Box2F xformEdges(const ftk::Box2I& box, const ftk::M44F& vm)
    {
        const ftk::V3F v0 = vm * ftk::V3F(box.min.x, box.min.y, 0.F);
        const ftk::V3F v1 = vm * ftk::V3F(box.max.x + 1, box.max.y + 1, 0.F);
        return ftk::Box2F(ftk::V2F(v0.x, v0.y), ftk::V2F(v1.x, v1.y));
    }

    std::vector<LookItem> getLayerFiles(
        const LUTOptions& lut,
        const std::vector<LookItem>& look)
    {
        std::vector<LookItem> out;
        if (LUTOrder::PreConfig == lut.order)
        {
            LookItem item;
            item.enabled = lut.enabled;
            item.fileName = lut.fileName;
            item.direction = lut.direction;
            out.push_back(item);
        }
        out.insert(out.end(), look.begin(), look.end());
        out.erase(
            std::remove_if(
                out.begin(),
                out.end(),
                [](const LookItem& value)
                {
                    return !value.enabled || value.fileName.empty();
                }),
            out.end());
        return out;
    }

    bool isDisplayLUT(const LUTOptions& value)
    {
        return
            value.enabled &&
            !value.fileName.empty() &&
            LUTOrder::PostConfig == value.order;
    }

#if defined(TLRENDER_OCIO)
    namespace
    {
        // What a configuration that has been read is remembered by.
        struct OCIOConfigKey
        {
            OCIOConfig  kind = OCIOConfig::BuiltIn;
            std::string fileName;
            uintmax_t   size = 0;
            int64_t     time = 0;

            bool operator == (const OCIOConfigKey&) const = default;
        };
    }

    OCIO::ConstConfigRcPtr getOCIOConfig(const OCIOOptions& options)
    {
        OCIOConfigKey key;
        key.kind = options.config;
        switch (options.config)
        {
        case OCIOConfig::EnvVar:
            if (const char* env = std::getenv("OCIO"))
            {
                key.fileName = env;
            }
            break;
        case OCIOConfig::File:
            key.fileName = options.fileName;
            break;
        default: break;
        }
        if (!key.fileName.empty())
        {
            std::error_code ec;
            const std::filesystem::path path(key.fileName);
            const auto size = std::filesystem::file_size(path, ec);
            if (!ec)
            {
                key.size = size;
            }
            const auto time = std::filesystem::last_write_time(path, ec);
            if (!ec)
            {
                key.time = time.time_since_epoch().count();
            }
        }

        // Most recently used first, and bounded: what is in play is
        // the configuration the viewport draws through and whatever
        // the timeline items use.
        static std::mutex mutex;
        static std::list<
            std::pair<OCIOConfigKey, OCIO::ConstConfigRcPtr> > cache;
        std::unique_lock<std::mutex> lock(mutex);
        for (auto i = cache.begin(); i != cache.end(); ++i)
        {
            if (i->first == key)
            {
                cache.splice(cache.begin(), cache, i);
                return cache.front().second;
            }
        }

        OCIO::ConstConfigRcPtr out;
        switch (options.config)
        {
        case OCIOConfig::BuiltIn:
            out = OCIO::Config::CreateFromFile(getBuiltInOCIOConfig().c_str());
            break;
        case OCIOConfig::EnvVar:
            if (hasOCIOEnvVar())
            {
                out = OCIO::Config::CreateFromEnv();
            }
            break;
        case OCIOConfig::File:
            if (!options.fileName.empty())
            {
                out = OCIO::Config::CreateFromFile(options.fileName.c_str());
            }
            break;
        default: break;
        }
        if (out)
        {
            cache.push_front(std::make_pair(key, out));
            while (cache.size() > 4)
            {
                cache.pop_back();
            }
        }
        return out;
    }

    std::string getOCIOOptionsKey(const OCIOOptions& options)
    {
        return
            std::string(options.enabled ? "1" : "0") + '\n' +
            std::to_string(static_cast<int>(options.config)) + '\n' +
            options.fileName + '\n' +
            options.input + '\n' +
            options.display + '\n' +
            options.view + '\n' +
            options.look;
    }

    bool isOCIOActive(const OCIOOptions& options)
    {
        return
            options.enabled &&
            !options.input.empty() &&
            !options.display.empty() &&
            !options.view.empty();
    }

    OCIOProcessors getOCIOProcessors(const OCIOOptions& options)
    {
        OCIOProcessors out;
        out.config = getOCIOConfig(options);
        if (!out.config)
        {
            throw std::runtime_error("Cannot get OCIO configuration");
        }

        std::string displaySrc = options.input;
        if (out.config->hasRole(OCIO::ROLE_SCENE_LINEAR))
        {
            // The layers' part, asked for so that an input that is not in
            // the configuration is found out here.
            if (!out.config->getProcessor(
                options.input.c_str(),
                OCIO::ROLE_SCENE_LINEAR))
            {
                throw std::runtime_error("Cannot get OCIO processor");
            }
            out.sceneLinear = true;
            displaySrc = OCIO::ROLE_SCENE_LINEAR;
        }

        out.transform = OCIO::DisplayViewTransform::Create();
        if (!out.transform)
        {
            throw std::runtime_error("Cannot create OCIO transform");
        }
        out.transform->setSrc(displaySrc.c_str());
        out.transform->setDisplay(options.display.c_str());
        out.transform->setView(options.view.c_str());

        out.lvp = OCIO::LegacyViewingPipeline::Create();
        if (!out.lvp)
        {
            throw std::runtime_error("Cannot create OCIO viewing pipeline");
        }
        out.lvp->setDisplayViewTransform(out.transform);
        out.lvp->setLooksOverrideEnabled(true);
        out.lvp->setLooksOverride(options.look.c_str());

        out.display = out.lvp->getProcessor(
            out.config,
            out.config->getCurrentContext());
        if (!out.display)
        {
            throw std::runtime_error("Cannot get OCIO processor");
        }
        return out;
    }

    namespace
    {
        OCIO::FileTransformRcPtr getFileTransform(
            const std::string& fileName,
            LUTDirection direction)
        {
            auto out = OCIO::FileTransform::Create();
            if (!out)
            {
                throw std::runtime_error("Cannot create OCIO transform");
            }
            out->setSrc(fileName.c_str());
            out->setDirection(
                LUTDirection::Inverse == direction ?
                    OCIO::TRANSFORM_DIR_INVERSE :
                    OCIO::TRANSFORM_DIR_FORWARD);
            // Tetrahedral for a three dimensional LUT. The default is the
            // GPU's own filtering, which keeps eight bits of the weights:
            // through a few LUTs, and a log curve after them, nearly a
            // hundredth off what the CPU makes of the same files.
            out->setInterpolation(OCIO::INTERP_BEST);
            return out;
        }
    }

    OCIO::ConstProcessorRcPtr getOCIOLayerProcessor(
        const OCIOOptions& options,
        const std::vector<LookItem>& files,
        const std::function<void(const std::string&)>& error)
    {
        const bool active = isOCIOActive(options);
        OCIO::ConstConfigRcPtr config = active ?
            getOCIOConfig(options) :
            OCIO::Config::CreateRaw();
        if (!config)
        {
            throw std::runtime_error("Cannot get OCIO configuration");
        }

        auto group = OCIO::GroupTransform::Create();
        std::string current = options.input;
        const auto convert = [&](const std::string& value)
        {
            if (active && value != current)
            {
                auto transform = OCIO::ColorSpaceTransform::Create();
                transform->setSrc(current.c_str());
                transform->setDst(value.c_str());
                group->appendTransform(transform);
                current = value;
            }
        };
        for (const auto& file : files)
        {
            const auto transform = getFileTransform(file.fileName, file.direction);
            try
            {
                if (active &&
                    !file.colorSpace.empty() &&
                    !config->getColorSpace(file.colorSpace.c_str()))
                {
                    throw std::runtime_error(
                        ftk::Format("The configuration has no color space \"{0}\"").
                        arg(file.colorSpace));
                }
                config->getProcessor(transform);
            }
            catch (const std::exception& e)
            {
                if (error)
                {
                    error(ftk::Format("Cannot use \"{0}\": {1}").
                        arg(file.fileName).
                        arg(e.what()));
                }
                continue;
            }
            convert(!file.colorSpace.empty() ? file.colorSpace : options.input);
            group->appendTransform(transform);
        }
        convert(
            active && config->hasRole(OCIO::ROLE_SCENE_LINEAR) ?
                std::string(OCIO::ROLE_SCENE_LINEAR) :
                options.input);

        OCIO::ConstProcessorRcPtr out;
        if (group->getNumTransforms() > 0)
        {
            out = config->getProcessor(group);
            if (!out)
            {
                throw std::runtime_error("Cannot get OCIO processor");
            }
        }
        return out;
    }

    std::string getLayerFilesKey(const std::vector<LookItem>& value)
    {
        std::string out;
        for (const auto& item : value)
        {
            out +=
                item.fileName + '\n' +
                std::to_string(static_cast<int>(item.direction)) + '\n' +
                item.colorSpace + '\n';
        }
        return out;
    }

    OCIOLUTProcessor getOCIOLUTProcessor(const LUTOptions& options)
    {
        OCIOLUTProcessor out;
        out.config = OCIO::Config::CreateRaw();
        if (!out.config)
        {
            throw std::runtime_error("Cannot create OCIO configuration");
        }
        out.transform = getFileTransform(options.fileName, options.direction);
        out.transform->validate();
        out.processor = out.config->getProcessor(out.transform);
        if (!out.processor)
        {
            throw std::runtime_error("Cannot get OCIO processor");
        }
        return out;
    }

    std::string getFirstLayerInput(
        const std::vector<std::pair<std::string, std::string> >& value)
    {
        for (const auto& i : value)
        {
            if (!i.first.empty())
            {
                return i.first;
            }
            if (!i.second.empty())
            {
                return i.second;
            }
        }
        return std::string();
    }
#endif // TLRENDER_OCIO
}
