// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/GL/Export.h>
#include <tlRender/Timeline/IRender.h>

#include <ftk/GL/OffscreenBuffer.h>

#include <ftk/GL/Render.h>
#include <ftk/Core/LRUCache.h>

namespace tl
{
    struct LayerNormalize;

    //! Timeline OpenGL support
    namespace gl
    {
#if defined(TLRENDER_OCIO)
        struct OCIOData;
        struct OCIOStage;
#endif // TLRENDER_OCIO

        //! Timeline OpenGL renderer.
        class TL_GL_API_TYPE Render : public IRender
        {
            FTK_NON_COPYABLE(Render);

        protected:
            void _init(
                const std::shared_ptr<ftk::LogSystem>&,
                const std::shared_ptr<ftk::FontSystem>&);

            Render();

        public:
            TL_GL_API virtual ~Render();

            //! Create a new renderer.
            TL_GL_API static std::shared_ptr<Render> create(
                const std::shared_ptr<ftk::LogSystem>&,
                const std::shared_ptr<ftk::FontSystem>&);

            TL_GL_API void setOCIOOptions(const OCIOOptions&) override;
            void setOCIOInputResolver(
                const std::function<std::string(
                    const std::string& path,
                    const ftk::ImageTags&)>&) override;
            TL_GL_API void setLUTOptions(const LUTOptions&) override;
            TL_GL_API void setLook(const std::vector<LookItem>&) override;

            //! Set whether video frames are kept as textures, so that the
            //! same frames drawn again are not copied in again. Off by
            //! default: playback draws each frame once, and the textures
            //! of frames already shown would only fill the cache.
            TL_GL_API void setVideoCache(bool);

            //! Set whether a video frame drawn again, straight after it was
            //! drawn, is copied to its texture again. Off by default, it
            //! is: a frame whose pixels were changed in place is drawn as
            //! it is. On, it is not, for whatever draws a player's frames,
            //! which are not changed in place, more than once: a viewport
            //! that draws the frame for the screen and again for a scope.
            //! A 4K 16-bit frame is fifty megabytes to copy.
            TL_GL_API void setVideoReuse(bool);

            //! Clear the textures kept for images and video frames, so that
            //! those drawn again are copied in again: for images whose
            //! pixels have been changed in place.
            TL_GL_API void clearTextureCache();

            TL_GL_API void drawBackground(
                const std::vector<ftk::Box2I>&,
                const ftk::M44F& vm,
                const BackgroundOptions&,
                const CompareOptions&) override;
            TL_GL_API void drawVideo(
                const std::vector<VideoFrame>&,
                const std::vector<ftk::Box2I>&,
                const std::vector<ftk::ImageOptions>& = {},
                const std::vector<DisplayOptions>& = {},
                const CompareOptions& = CompareOptions(),
                ftk::ImageType colorBuffer = ftk::ImageType::RGBA_F32) override;
            TL_GL_API void drawForeground(
                const std::vector<ftk::Box2I>&,
                const ftk::M44F& vm,
                const ForegroundOptions&,
                const CompareOptions&) override;
            TL_GL_API void drawClippingWarning(
                unsigned int,
                const ftk::Box2I& rect,
                bool flipV,
                const std::vector<ftk::Box2I>& boxes,
                const ftk::M44F& vm,
                const ClippingWarning&) override;

            //! Draw a texture that holds Display P3, with the sRGB curve,
            //! into a window that holds sRGB, which OpenGL's are taken to:
            //! the colors as they are, those past sRGB's clipped, rather
            //! than P3's numbers shown as sRGB's.
            TL_GL_API void drawTextureDisplayP3(
                unsigned int,
                const ftk::Box2I& rect,
                bool flipV,
                ftk::AlphaBlend);

            TL_GL_API void begin(
                const ftk::Size2I&,
                const ftk::RenderOptions& = ftk::RenderOptions()) override;
            TL_GL_API void end() override;
            TL_GL_API ftk::Size2I getRenderSize() const override;
            TL_GL_API void setRenderSize(const ftk::Size2I&) override;
            TL_GL_API ftk::RenderOptions getRenderOptions() const override;
            TL_GL_API ftk::Box2I getViewport() const override;
            TL_GL_API void setViewport(const ftk::Box2I&) override;
            TL_GL_API void clearViewport(const ftk::Color4F&) override;
            TL_GL_API bool getClipRectEnabled() const override;
            TL_GL_API void setClipRectEnabled(bool) override;
            TL_GL_API ftk::Box2I getClipRect() const override;
            TL_GL_API void setClipRect(const ftk::Box2I&) override;
            TL_GL_API ftk::M44F getTransform() const override;
            TL_GL_API void setTransform(const ftk::M44F&) override;
            TL_GL_API void drawRect(
                const ftk::Box2F&,
                const ftk::Color4F&) override;
            TL_GL_API void drawRects(
                const std::vector<ftk::Box2F>&,
                const ftk::Color4F&) override;
            TL_GL_API void drawLine(
                const ftk::V2F&,
                const ftk::V2F&,
                const ftk::Color4F&,
                const ftk::LineOptions& = ftk::LineOptions()) override;
            TL_GL_API void drawLines(
                const std::vector<std::pair<ftk::V2F, ftk::V2F> >&,
                const ftk::Color4F&,
                const ftk::LineOptions& = ftk::LineOptions()) override;
            TL_GL_API void drawMesh(
                const ftk::TriMesh2F&,
                const ftk::Color4F& = ftk::Color4F(1.F, 1.F, 1.F, 1.F),
                const ftk::V2F& pos = ftk::V2F()) override;
            TL_GL_API void drawColorMesh(
                const ftk::TriMesh2F&,
                const ftk::Color4F& = ftk::Color4F(1.F, 1.F, 1.F, 1.F),
                const ftk::V2F& pos = ftk::V2F()) override;
            TL_GL_API void drawTexture(
                unsigned int,
                const ftk::Box2I&,
                bool flipV = false,
                const ftk::Color4F& = ftk::Color4F(1.F, 1.F, 1.F),
                ftk::AlphaBlend = ftk::AlphaBlend::Straight) override;
            TL_GL_API void drawText(
                const std::vector<std::shared_ptr<ftk::Glyph> >&,
                const ftk::FontMetrics&,
                const ftk::V2F& position,
                const ftk::Color4F& = ftk::Color4F(1.F, 1.F, 1.F, 1.F)) override;
            TL_GL_API void drawImage(
                const std::shared_ptr<ftk::Image>&,
                const ftk::TriMesh2F&,
                const ftk::Color4F& = ftk::Color4F(1.F, 1.F, 1.F, 1.F),
                const ftk::ImageOptions& = ftk::ImageOptions()) override;
            TL_GL_API void drawImage(
                const std::shared_ptr<ftk::Image>&,
                const ftk::Box2F&,
                const ftk::Color4F& = ftk::Color4F(1.F, 1.F, 1.F, 1.F),
                const ftk::ImageOptions& = ftk::ImageOptions()) override;
            TL_GL_API ftk::RenderDiag getDiag() const override;

        private:
            std::shared_ptr<ftk::gl::Shader> _displayShader(
                const std::string& ocioInput = std::string());
            void _displayShadersReset();
#if defined(TLRENDER_OCIO)
            std::shared_ptr<OCIOData> _ocioData(const std::string& input);
            std::shared_ptr<OCIOStage> _layerStage(const std::string& input);
            void _ocioErase(const std::string& ocioKey);
            void _ocioError(const std::string&);
            void _layerError(const std::string&);
#endif // TLRENDER_OCIO
            std::shared_ptr<ftk::gl::Shader> _layerShader(
                const std::string& input,
                int negative,
                const LayerNormalize&);

            void _drawVideoA(
                const std::vector<VideoFrame>&,
                const std::vector<ftk::Box2I>&,
                const std::vector<ftk::ImageOptions>&,
                const std::vector<DisplayOptions>&,
                const CompareOptions&,
                ftk::gl::TextureType colorBuffer);
            void _drawVideoB(
                const std::vector<VideoFrame>&,
                const std::vector<ftk::Box2I>&,
                const std::vector<ftk::ImageOptions>&,
                const std::vector<DisplayOptions>&,
                const CompareOptions&,
                ftk::gl::TextureType colorBuffer);
            void _drawVideoWipe(
                const std::vector<VideoFrame>&,
                const std::vector<ftk::Box2I>&,
                const std::vector<ftk::ImageOptions>&,
                const std::vector<DisplayOptions>&,
                const CompareOptions&,
                ftk::gl::TextureType colorBuffer);
            void _drawVideoOverlay(
                const std::vector<VideoFrame>&,
                const std::vector<ftk::Box2I>&,
                const std::vector<ftk::ImageOptions>&,
                const std::vector<DisplayOptions>&,
                const CompareOptions&,
                ftk::gl::TextureType colorBuffer);
            void _drawVideoButterfly(
                const std::vector<VideoFrame>&,
                const std::vector<ftk::Box2I>&,
                const std::vector<ftk::ImageOptions>&,
                const std::vector<DisplayOptions>&,
                const CompareOptions&,
                ftk::gl::TextureType colorBuffer);
            void _drawVideoDifference(
                const std::vector<VideoFrame>&,
                const std::vector<ftk::Box2I>&,
                const std::vector<ftk::ImageOptions>&,
                const std::vector<DisplayOptions>&,
                const CompareOptions&,
                ftk::gl::TextureType colorBuffer);
            //! Draw both files into a pair of offscreen buffers, for the
            //! comparisons that combine them a pixel at a time. Answers
            //! whether there are two to combine.
            bool _drawVideoPair(
                const std::vector<VideoFrame>&,
                const std::vector<ftk::Box2I>&,
                const std::vector<ftk::ImageOptions>&,
                const std::vector<DisplayOptions>&,
                ftk::gl::TextureType colorBuffer);
            //! Draw the pair through a shader that samples both.
            void _drawVideoPairShader(
                const std::string& shader,
                const ftk::Box2I&);
            void _drawVideoTile(
                const std::vector<VideoFrame>&,
                const std::vector<ftk::Box2I>&,
                const std::vector<ftk::ImageOptions>&,
                const std::vector<DisplayOptions>&,
                const CompareOptions&,
                ftk::gl::TextureType colorBuffer);
            void _drawVideo(
                const VideoFrame&,
                const ftk::Box2I&,
                const std::shared_ptr<ftk::ImageOptions>&,
                const DisplayOptions&,
                ftk::gl::TextureType colorBuffer,
                const ftk::M44F& mvp);

            FTK_PRIVATE();
        };

        //! Timeline OpenGL render factory.
        class TL_GL_API_TYPE RenderFactory : public ftk::IRenderFactory
        {
        public:
            TL_GL_API std::shared_ptr<ftk::IRender> createRender(
                const std::shared_ptr<ftk::LogSystem>&,
                const std::shared_ptr<ftk::FontSystem>&) override;
        };
    }
}
