// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/Timeline/Export.h>
#include <tlRender/Timeline/BackgroundOptions.h>
#include <tlRender/Timeline/ColorOptions.h>
#include <tlRender/Timeline/CompareOptions.h>
#include <tlRender/Timeline/DisplayOptions.h>
#include <tlRender/Timeline/ForegroundOptions.h>
#include <tlRender/Timeline/Video.h>

#include <ftk/Core/IRender.h>
#include <ftk/Core/Image.h>

#include <functional>

namespace tl
{
    //! Base class for renderers.
    class TL_TIMELINE_API_TYPE IRender : public ftk::IRender
    {
    public:
        TL_TIMELINE_API virtual ~IRender() = 0;

        //! Set the OpenColorIO options.
        TL_TIMELINE_API virtual void setOCIOOptions(const OCIOOptions&) = 0;

        //! Set a resolver for per layer OCIO input color spaces: given the
        //! path of the media a layer came from and the image's metadata
        //! tags, it names the input color space, or nothing. Layers whose
        //! own input is empty are resolved through it, so each clip of a
        //! timeline can be drawn through its own input. The results are
        //! cached per path until the options change.
        TL_TIMELINE_API virtual void setOCIOInputResolver(
            const std::function<std::string(
                const std::string& path,
                const ftk::ImageTags&)>&) = 0;

        //! Set the LUT options.
        TL_TIMELINE_API virtual void setLUTOptions(const LUTOptions&) = 0;

        //! Set the look: files applied in order to each layer as it comes
        //! in, after a LUT whose order is LUTOrder::PreConfig and before
        //! the layer's input conversion. A file that cannot be read, or whose
        //! color space is not in the configuration, is left out, and so are
        //! those past what the GPU has textures for.
        TL_TIMELINE_API virtual void setLook(const std::vector<LookItem>&) = 0;

        //! Draw the background.
        TL_TIMELINE_API virtual void drawBackground(
            const std::vector<ftk::Box2I>&,
            const ftk::M44F& vm,
            const BackgroundOptions&,
            const CompareOptions&) = 0;

        //! Draw timeline video data.
        TL_TIMELINE_API virtual void drawVideo(
            const std::vector<VideoFrame>&,
            const std::vector<ftk::Box2I>&,
            const std::vector<ftk::ImageOptions>& = {},
            const std::vector<DisplayOptions>& = {},
            const CompareOptions& = CompareOptions(),
            ftk::ImageType colorBuffer = ftk::ImageType::RGBA_F32) = 0;

        //! Draw the foreground.
        TL_TIMELINE_API virtual void drawForeground(
            const std::vector<ftk::Box2I>&,
            const ftk::M44F& vm,
            const ForegroundOptions&,
            const CompareOptions&) = 0;

        //! Draw the clipping warning over the rendered video, given as a
        //! texture drawn in the rectangle. Only the video boxes are
        //! covered; the empty part of the texture is not the video.
        TL_TIMELINE_API virtual void drawClippingWarning(
            unsigned int textureID,
            const ftk::Box2I& rect,
            bool flipV,
            const std::vector<ftk::Box2I>& boxes,
            const ftk::M44F& vm,
            const ClippingWarning&) = 0;

    protected:
        //! \name Shared drawing
        //! The background and the foreground are the same drawing whatever
        //! a renderer draws with, since they are drawn through ftk::IRender:
        //! a renderer's drawBackground() and drawForeground() are these.
        //! What is given as the blending is done before each part that is
        //! blended, which only OpenGL has anything to do about.
        ///@{

        TL_TIMELINE_API void _drawBackground(
            const std::vector<ftk::Box2I>&,
            const ftk::M44F& vm,
            const BackgroundOptions&,
            const CompareOptions&,
            const std::function<void()>& blend = nullptr);

        TL_TIMELINE_API void _drawForeground(
            const std::vector<ftk::Box2I>&,
            const ftk::M44F& vm,
            const ForegroundOptions&,
            const CompareOptions&,
            const std::function<void()>& blend = nullptr);

        ///@}
    };
}
