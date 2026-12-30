// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/Timeline/ColorOptions.h>
#include <tlRender/Timeline/Export.h>
#include <tlRender/Timeline/Video.h>

#include <ftk/Core/Box.h>
#include <ftk/Core/Image.h>
#include <ftk/Core/Matrix.h>

#if defined(TLRENDER_OCIO)
#include <OpenColorIO/OpenColorIO.h>
#include <OpenColorIO/OpenColorTransforms.h>
#endif // TLRENDER_OCIO

#include <algorithm>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace tl
{
    //! \name Renderers
    //! What a timeline renderer does that is the same whatever it draws
    //! with: tl::gl::Render and tl::gpu::Render both use these. The drawing
    //! they share is in IRender.
    ///@{

    //! Get a box transformed by a matrix, to whole pixels.
    TL_TIMELINE_API ftk::Box2I xform(const ftk::Box2I&, const ftk::M44F&);

    //! Get the edges of a box transformed by a matrix, where the matrix
    //! puts them: the far edges are the far sides of the last pixels, and
    //! none is rounded to a pixel.
    TL_TIMELINE_API ftk::Box2F xformEdges(const ftk::Box2I&, const ftk::M44F&);

    // The color a picture is shown through, in the order it is applied, by
    // every renderer and the thumbnails:
    //
    // - To each layer as it comes in, ahead of putting the layers
    //   together: the negative, the LUT when its order is
    //   LUTOrder::PreConfig, the look, and the input color space to scene
    //   linear, which is the first half of the OCIO transform when the
    //   configuration names that role. The files and the conversion are one
    //   processor, from getOCIOLayerProcessor().
    // - The color corrections: the color matrix, levels, exposure and soft
    //   clip, which are not OCIO's and operate on linear values (#328).
    // - The display transform: the second half of the OCIO transform, or
    //   all of it.
    // - The LUT, when its order is LUTOrder::PostConfig.

    //! Get the files applied to a layer as it comes in, those that are on:
    //! the LUT when its order is LUTOrder::PreConfig, and the look.
    TL_TIMELINE_API std::vector<LookItem> getLayerFiles(
        const LUTOptions&,
        const std::vector<LookItem>& look);

    //! Get whether the LUT is applied after the display transform.
    TL_TIMELINE_API bool isDisplayLUT(const LUTOptions&);

#if defined(TLRENDER_OCIO)
    //! Get the configuration the options name, read once. Reading one
    //! parses a whole YAML document -- the built in configuration included
    //! -- and OCIO keeps its processor cache on the object, so building a
    //! second one throws that away as well.
    //!
    //! A configuration that comes from a file is remembered with that
    //! file's size and write time, so editing it is still picked up.
    TL_TIMELINE_API OCIO_NAMESPACE::ConstConfigRcPtr getOCIOConfig(const OCIOOptions&);

    //! Get what the data and shaders built from a set of options are keyed
    //! by, so that two sets can be held at once.
    TL_TIMELINE_API std::string getOCIOOptionsKey(const OCIOOptions&);

    //! Get whether the options come to color management, given an input
    //! color space.
    TL_TIMELINE_API bool isOCIOActive(const OCIOOptions&);

    //! The display's part of a set of options, before it is a shader.
    //!
    //! The transform is split around the color corrections when the
    //! configuration names a scene linear role, so they operate on linear
    //! values (#328): the display starts from that role, and a layer gets
    //! there through getOCIOLayerProcessor(). Without the role the display
    //! carries the whole transform from the input, with the corrections
    //! ahead of it.
    struct TL_TIMELINE_API_TYPE OCIOProcessors
    {
        OCIO_NAMESPACE::ConstConfigRcPtr config;
        OCIO_NAMESPACE::DisplayViewTransformRcPtr transform;
        OCIO_NAMESPACE::LegacyViewingPipelineRcPtr lvp;
        bool sceneLinear = false;
        OCIO_NAMESPACE::ConstProcessorRcPtr display;
    };

    //! Get the processors for a set of options. Throws when the
    //! configuration, the input's conversion, or the display cannot be had.
    TL_TIMELINE_API OCIOProcessors getOCIOProcessors(const OCIOOptions&);

    //! Get the processor a layer goes through as it comes in, as one group:
    //! the files in order, each in its color space, and the input's
    //! conversion to scene linear where the configuration has the role.
    //! Null when there is nothing to do. With no input there is no color
    //! management, only the files.
    //!
    //! A file that cannot be read, or whose color space is not in the
    //! configuration, is left out, and error is told why. Throws when the
    //! configuration or the input's conversion cannot be had.
    TL_TIMELINE_API OCIO_NAMESPACE::ConstProcessorRcPtr getOCIOLayerProcessor(
        const OCIOOptions&,
        const std::vector<LookItem>& files,
        const std::function<void(const std::string&)>& error = nullptr);

    //! How many of what is built from the layers' processors a renderer
    //! keeps: the files gone back and forth between, for each input color
    //! space on screen.
    const size_t layerProcessorsMax = 16;

    //! Get what the data built from a layer's files is keyed by.
    TL_TIMELINE_API std::string getLayerFilesKey(const std::vector<LookItem>&);

    //! The processor a LUT file comes to.
    struct TL_TIMELINE_API_TYPE OCIOLUTProcessor
    {
        OCIO_NAMESPACE::ConstConfigRcPtr config;
        OCIO_NAMESPACE::FileTransformRcPtr transform;
        OCIO_NAMESPACE::ConstProcessorRcPtr processor;
    };

    //! Get the processor for a LUT file. Throws when the file cannot be
    //! read as one.
    TL_TIMELINE_API OCIOLUTProcessor getOCIOLUTProcessor(const LUTOptions&);

    //! What a renderer builds from the OCIO options -- its processors as
    //! shaders and textures, which T holds -- kept by the options they were
    //! built for and then by the input color space, so that layers with
    //! different inputs each draw through their own transform, and so that
    //! more than one set of options is held at once. The viewport and the
    //! timeline items draw through the same renderer with different
    //! options, so the two sets alternate within every frame: keeping only
    //! the current one meant reading the configuration and recompiling the
    //! shaders twice a frame. The last few sets are kept.
    //!
    //! Also the layers' input color spaces, found from where each came
    //! from by a resolver and kept by the options and the path.
    template<typename T>
    class OCIOCache
    {
    public:
        OCIOCache();

        //! Get the current options, and their key.
        const OCIOOptions& getOptions() const;
        const std::string& getKey() const;

        //! Switch to a set of options, keeping what was built for the last
        //! few. Returns the keys of the sets let go of, for what the
        //! renderer built from them, its shaders, to go as well.
        std::vector<std::string> setOptions(const OCIOOptions&);

        //! Get what is built for an input color space under the current
        //! options: built by init the first time. One that cannot be built
        //! -- init throws -- is remembered as null, so the picture draws
        //! without color management rather than not at all, and is not
        //! tried again every frame; error is told why, once.
        std::shared_ptr<T> get(
            const std::string& input,
            const std::function<void(T&, const OCIOOptions&)>& init,
            const std::function<void(const std::string&)>& error);

        //! Set what finds a layer's input color space from where it came
        //! from. What it found before is forgotten.
        void setInputResolver(
            const std::function<std::string(
                const std::string& path,
                const ftk::ImageTags&)>&);

        //! Get a layer's input color space: its own when it has one, or
        //! what the resolver makes of its path and its image's tags.
        std::string getLayerInput(
            const std::string& layerInput,
            const std::string& path,
            const std::shared_ptr<ftk::Image>&);

        //! Get the input color spaces of a frame's layers, of the A image
        //! and the B image of each, the item's where a layer has none.
        //! Empty when there is no color management to draw through.
        std::vector<std::pair<std::string, std::string> > getLayerInputs(
            const VideoFrame&,
            const std::string& itemInput);

    private:
        static const size_t _keysMax = 4;

        OCIOOptions _options;
        std::string _key;
        std::list<std::string> _keys;
        std::map<std::string, std::shared_ptr<T> > _data;
        std::function<std::string(const std::string&, const ftk::ImageTags&)> _resolver;
        std::map<std::string, std::string> _inputs;
    };

    //! Get the first input color space of a frame's layers, for what
    //! applies to them all: whether the configuration splits the transform
    //! at scene linear.
    TL_TIMELINE_API std::string getFirstLayerInput(
        const std::vector<std::pair<std::string, std::string> >&);
#endif // TLRENDER_OCIO

    ///@}
}

#include <tlRender/Timeline/RenderPrivateInline.h>
