// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/Core/HDR.h>
#include <tlRender/UI/Export.h>
#include <tlRender/Timeline/BackgroundOptions.h>
#include <tlRender/Timeline/ColorOptions.h>
#include <tlRender/Timeline/DisplayOptions.h>
#include <tlRender/Timeline/ForegroundOptions.h>
#include <tlRender/Timeline/Player.h>

#include <ftk/UI/IWidget.h>
#include <ftk/Core/Image.h>

#include <vector>

namespace tl
{
    namespace ui
    {
        //! The types of buffer a viewport can draw into: what the
        //! "Color buffer" choice offers. Eight bit, and the float types
        //! where the renderer has them.
        TL_UI_API std::vector<ftk::ImageType> getViewportColorBuffers();

        //! The type a viewport draws into unless told otherwise.
        TL_UI_API ftk::ImageType getViewportColorBufferDefault();

        //! Timeline viewport.
        class TL_UI_API_TYPE Viewport : public ftk::IWidget
        {
            FTK_NON_COPYABLE(Viewport);

        protected:
            TL_UI_API void _init(
                const std::shared_ptr<ftk::Context>&,
                const std::shared_ptr<IWidget>& parent);

            TL_UI_API Viewport();

        public:
            TL_UI_API virtual ~Viewport();

            //! Create a new widget.
            TL_UI_API static std::shared_ptr<Viewport> create(
                const std::shared_ptr<ftk::Context>&,
                const std::shared_ptr<IWidget>& parent = nullptr);

            //! \name Comparison Options
            ///@{

            //! Get the comparison options.
            TL_UI_API const CompareOptions& getCompareOptions() const;
            //! Observe the comparison options.
            TL_UI_API std::shared_ptr<ftk::IObservable<CompareOptions> > observeCompareOptions() const;
            //! Set the comparison options.
            TL_UI_API void setCompareOptions(const CompareOptions&);

            ///@}

            //! \name OpenColorIO Options
            ///@{

            //! Get the OpenColorIO options.
            TL_UI_API const OCIOOptions& getOCIOOptions() const;
            //! Observe the OpenColorIO options.
            TL_UI_API std::shared_ptr<ftk::IObservable<OCIOOptions> > observeOCIOOptions() const;
            //! Set the OpenColorIO options.
            TL_UI_API void setOCIOOptions(const OCIOOptions&);

            //! Set a resolver for per layer OCIO input color spaces; see
            //! IRender::setOCIOInputResolver().
            TL_UI_API void setOCIOInputResolver(
                const std::function<std::string(
                    const std::string& path,
                    const ftk::ImageTags&)>&);

            ///@}

            //! \name LUT Options
            ///@{

            //! Get the LUT options.
            TL_UI_API const LUTOptions& getLUTOptions() const;
            //! Observe the LUT options.
            TL_UI_API std::shared_ptr<ftk::IObservable<LUTOptions> > observeLUTOptions() const;
            //! Set the LUT options.
            TL_UI_API void setLUTOptions(const LUTOptions&);

            ///@}

            //! \name Look
            //! Files applied in order to the picture as it comes in; see
            //! IRender::setLook().
            ///@{

            //! Get the look.
            TL_UI_API const std::vector<LookItem>& getLook() const;
            //! Observe the look.
            TL_UI_API std::shared_ptr<ftk::IObservableList<LookItem> > observeLook() const;
            //! Set the look.
            TL_UI_API void setLook(const std::vector<LookItem>&);

            ///@}

            //! \name Image Options
            ///@{

            //! Get the image options, one for each of the player's current
            //! video frames: the first for the player's own timeline, the rest
            //! for the timelines compared with it. A frame without one is drawn
            //! with its layers' own options.
            TL_UI_API const std::vector<ftk::ImageOptions>& getImageOptions() const;
            //! Observe the image options.
            TL_UI_API std::shared_ptr<ftk::IObservableList<ftk::ImageOptions> > observeImageOptions() const;
            //! Set the image options. The first one's alpha blend, unless it is
            //! None, is also how the picture is blended into the window.
            TL_UI_API void setImageOptions(const std::vector<ftk::ImageOptions>&);

            ///@}

            //! \name Display Options
            ///@{

            //! Get the display options, one for each of the player's current
            //! video frames as for the image options. A frame without one is
            //! drawn with the defaults. The first one's aspect ratio lays out
            //! the comparison.
            TL_UI_API const std::vector<tl::DisplayOptions>& getDisplayOptions() const;
            //! Observe the display options.
            TL_UI_API std::shared_ptr<ftk::IObservableList<tl::DisplayOptions> > observeDisplayOptions() const;
            //! Set the display options.
            TL_UI_API void setDisplayOptions(const std::vector<tl::DisplayOptions>&);

            ///@}

            //! \name Background Options
            ///@{

            //! Get the background options.
            TL_UI_API const BackgroundOptions& getBackgroundOptions() const;
            //! Observe the background options.
            TL_UI_API std::shared_ptr<ftk::IObservable<BackgroundOptions> > observeBackgroundOptions() const;
            //! Set the background options.
            TL_UI_API void setBackgroundOptions(const BackgroundOptions&);

            //! \name Foreground Options
            ///@{

            //! Get the foreground options.
            TL_UI_API const ForegroundOptions& getForegroundOptions() const;
            //! Observe the foreground options.
            TL_UI_API std::shared_ptr<ftk::IObservable<ForegroundOptions> > observeForegroundOptions() const;
            //! Set the foreground options.
            TL_UI_API void setForegroundOptions(const ForegroundOptions&);

            ///@}

            //! \name Color Buffer Type
            ///@{

            //! Get the type of the buffer the viewport draws into, one of
            //! getViewportColorBuffers(). The default is
            //! getViewportColorBufferDefault().
            TL_UI_API ftk::ImageType getColorBuffer() const;
            //! Observe the type of the buffer the viewport draws into.
            TL_UI_API std::shared_ptr<ftk::IObservable<ftk::ImageType> > observeColorBuffer() const;
            //! Set the type of the buffer the viewport draws into.
            TL_UI_API void setColorBuffer(ftk::ImageType);

            //! Get what the picture is display encoded for.
            TL_UI_API HDR_EOTF getHDRTransfer() const;

            //! Set what the picture is display encoded for: SDR, or PQ
            //! with Rec. 2020 primaries, which is what an OpenColorIO
            //! display for HDR gives. Nothing says so but the person who
            //! chose the display, so it is said here. It is drawn as HDR
            //! where the window is HDR, which only the GPU renderer's are.
            TL_UI_API void setHDRTransfer(HDR_EOTF);

            //! Get the luminance that white in the window stands for.
            TL_UI_API float getHDRWhite() const;

            //! Set the luminance, in nits, that white in the window stands
            //! for when an HDR picture is drawn into it, where the window
            //! does not say: a picture's 203 nits, the reference white for
            //! HDR, is then as bright as the user interface's white.
            TL_UI_API void setHDRWhite(float);

            ///@}

            //! \name Timeline Player
            ///@{

            //! Get the player whose frames are drawn, if any.
            TL_UI_API const std::shared_ptr<Player>& getPlayer() const;
            //! Set the player whose frames are drawn, or none. The frames per
            //! second and dropped frames go back to zero, and the pick and color
            //! sample are unset.
            TL_UI_API virtual void setPlayer(const std::shared_ptr<Player>&);

            //! Show a held frame in place of the comparison's other sources
            //! (withHeldFrame()), or none.
            TL_UI_API void setHeldFrame(const std::optional<VideoFrame>&);

            ///@}

            //! \name Coordinates
            ///@{
            //!
            //! Three spaces meet at the viewport, and mixing them up is the
            //! usual way a pixel readout goes wrong:
            //!
            //! - the window's, which is what an event carries;
            //! - the viewport's own, which is the window's less the position
            //!   the viewport was laid out at;
            //! - the render's, which is what the images are laid out in and
            //!   what a comparison arranges -- the view position and zoom are
            //!   the difference between it and the viewport's.
            //!
            //! Going to a coarser space rounds down rather than towards zero,
            //! so that a position just outside the image stays outside it
            //! rather than landing on the first row or column.

            //! Convert a window position to the viewport's own coordinates.
            TL_UI_API ftk::V2I toViewportPos(const ftk::V2I& windowPos) const;

            //! Convert a position in the viewport's own coordinates to the
            //! render coordinates the images are laid out in.
            TL_UI_API ftk::V2I toRenderPos(const ftk::V2I& viewportPos) const;

            //! Convert a render position back to the viewport's own
            //! coordinates.
            TL_UI_API ftk::V2I fromRenderPos(const ftk::V2I& renderPos) const;

            ///@}

            //! \name View
            ///@{

            //! Get the view position.
            TL_UI_API const ftk::V2I& getViewPos() const;

            //! Observe the view position.
            TL_UI_API std::shared_ptr<ftk::IObservable<ftk::V2I> > observeViewPos() const;

            //! Get the view zoom.
            TL_UI_API double getZoom() const;

            //! Observe the view zoom.
            TL_UI_API std::shared_ptr<ftk::IObservable<double> > observeZoom() const;

            //! Get the view position and zoom.
            TL_UI_API std::pair<ftk::V2I, double> getViewPosAndZoom() const;

            //! Observe the view position and zoom.
            TL_UI_API std::shared_ptr<ftk::IObservable<std::pair<ftk::V2I, double> > > observeViewPosAndZoom() const;

            //! Set the view position and zoom.
            TL_UI_API void setViewPosAndZoom(const ftk::V2I&, double);

            //! Set the view zoom.
            TL_UI_API void setZoom(double, const ftk::V2I& focus = ftk::V2I());

            //! Get the view zoom range.
            TL_UI_API const ftk::RangeD& getZoomRange() const;

            //! Set the view zoom range.
            TL_UI_API void setZoomRange(const ftk::RangeD&);

            //! Get the size of what the view shows at a zoom of one: the
            //! picture, or the pictures of a comparison as they are
            //! arranged.
            TL_UI_API ftk::Size2I getRenderSize() const;

            //! Get whether the view is framed automatically.
            TL_UI_API bool hasFrameView() const;

            //! Observe whether the view is framed automatically.
            TL_UI_API std::shared_ptr<ftk::IObservable<bool> > observeFrameView() const;

            //! Observe when the view is framed.
            TL_UI_API std::shared_ptr<ftk::IObservable<bool> > observeFramed() const;

            //! Set whether the view is framed automatically.
            TL_UI_API void setFrameView(bool);

            //! Center the view.
            TL_UI_API void center();

            //! Reset the view zoom to 1:1.
            TL_UI_API void resetZoom();

            //! Zoom the view in.
            TL_UI_API void zoomIn();

            //! Zoom the view out.
            TL_UI_API void zoomOut();

            ///@}

            //! \name Frames
            ///@{

            //! Get the frames per second.
            TL_UI_API double getFPS() const;

            //! Observe the frames per second.
            TL_UI_API std::shared_ptr<ftk::IObservable<double> > observeFPS() const;

            //! Get the number of dropped frames during playback.
            TL_UI_API size_t getDroppedFrames() const;

            //! Observe the number of dropped frames during playback.
            TL_UI_API std::shared_ptr<ftk::IObservable<size_t> > observeDroppedFrames() const;
            
            ///@}

            //! \name Color Sample
            ///@{

            //! Sample a color from the viewport, at a position in the
            //! viewport's own coordinates.
            //!
            //! Two things about where the color comes from, both of which
            //! have been mistaken for bugs:
            //!
            //! - It is read back from the buffer the viewport drew into, so
            //!   it is the frame *before* the one being drawn. Sampling from
            //!   drawEvent() returns the picture that is being replaced;
            //!   something that changes the image has to be given a drawing
            //!   before the sample means anything.
            //! - The read is synchronous, and waits for the GPU. Sampling
            //!   every frame stalls the playback being sampled.
            TL_UI_API ftk::Color4F getColorSample(const ftk::V2I&);

            //! Observe the sample position, in the viewport's own
            //! coordinates.
            TL_UI_API std::shared_ptr<ftk::IObservable<ftk::V2I> > observeSamplePos() const;

            //! Get the sample size: how many pixels of the picture across
            //! and down the color sample is the average of. One is the
            //! pixel under the sample position alone.
            TL_UI_API int getSampleSize() const;

            //! Observe the sample size.
            TL_UI_API std::shared_ptr<ftk::IObservable<int> > observeSampleSize() const;

            //! Set the sample size.
            TL_UI_API void setSampleSize(int);

            //! Get the box of the viewport, in its own coordinates, where
            //! the pixels the color sample is the average of are drawn, for
            //! marking them. Unset when the position is not over an image.
            TL_UI_API std::optional<ftk::Box2I> getSampleBox() const;

            //! Get the pixels the color sample is the average of, in the
            //! coordinates of the render, for marking them in another view
            //! of the same picture. Unset when nothing has been picked.
            TL_UI_API std::optional<ftk::Box2I> getSampleBlock() const;

            //! Observe picking. Unset when the position is not over an
            //! image, where there is no pixel to name.
            TL_UI_API std::shared_ptr<ftk::IObservable<std::optional<ftk::V2I> > > observePick() const;

            //! Observe the color sample. Unset when the position is not
            //! over an image.
            //!
            //! It is the average of the pixels of the picture around the
            //! one that was picked, as many as the sample size, drawn one
            //! to one with everything the picture is drawn with: the same
            //! at any zoom and with any filter, and while those pixels are
            //! out of the view. They are drawn after the pick, so the
            //! first value is the color under the position in the view,
            //! and theirs follows with the next drawing.
            TL_UI_API std::shared_ptr<ftk::IObservable<std::optional<ftk::Color4F> > > observeColorSample() const;

            //! Observe the color sample of the scene: the same pixels
            //! before the color management and the display adjustments,
            //! which is what the picture holds. OpenColorIO, the LUT, the
            //! look, and the display's channels, negative, color, levels,
            //! exposure and soft clip are left out; what reads the picture
            //! and what places it are not. It is not clamped to zero and
            //! one. It follows the color sample by one drawing, and is
            //! unset until then and away from an image.
            TL_UI_API std::shared_ptr<ftk::IObservable<std::optional<ftk::Color4F> > > observeColorSampleScene() const;

            //! Sample the image at the given image pixel, as the pick mouse
            //! action would.
            TL_UI_API void pick(const ftk::V2I& imagePos);

            //! Sample the image at the given position in the render, which
            //! toRenderPos() gives for a position in any view of the same
            //! picture, as the pick mouse action would.
            TL_UI_API void pickRender(const ftk::V2I& renderPos);

            //! Get the color a sample is shown as in the window. It is the
            //! sample itself but for a PQ picture drawn with the GPU
            //! renderer, which is taken into what the window holds as it is
            //! drawn there.
            TL_UI_API ftk::Color4F getColorSampleDisplay(const ftk::Color4F&);

            //! Get the luminance, in nits, that a sample stands for: what a
            //! PQ picture's code values say, or what an HDR window makes of
            //! an SDR picture. Unset where nothing says, which is an SDR
            //! picture in an SDR window.
            TL_UI_API std::optional<float> getColorSampleNits(const ftk::Color4F&);

            ///@}

            //! \name Scopes
            ///@{

            //! Get the size of the picture kept for scopes.
            TL_UI_API const ftk::Size2I& getScopeSize() const;

            //! Set the size of the picture kept for scopes, or a size that
            //! is not valid, the default, for none. It is the whole
            //! picture as the viewport draws it -- the comparison, the
            //! color, the display options -- whatever the view position
            //! and zoom, scaled to the size, drawn again and read back for
            //! each frame. So it costs a small drawing and a read for every
            //! frame, and nothing while there is none.
            TL_UI_API void setScopeSize(const ftk::Size2I&);

            //! Observe the picture kept for scopes: RGBA_U8 when that is
            //! the color buffer and RGBA_F32 otherwise. See drawWaveform().
            TL_UI_API std::shared_ptr<ftk::IObservable<std::shared_ptr<ftk::Image> > > observeScopePicture() const;

            //! Get the size of the picture kept for the levels.
            TL_UI_API const ftk::Size2I& getLevelsPictureSize() const;

            //! Set the size of the picture kept for the levels, or a size
            //! that is not valid, the default, for none. It is the whole
            //! picture as the levels are given it: through the comparison
            //! and the color that comes before them, and not through them
            //! or what follows (DisplayOptions::levelsInput). It is drawn
            //! and read back for each frame, as the picture for scopes is.
            TL_UI_API void setLevelsPictureSize(const ftk::Size2I&);

            //! Observe the picture kept for the levels, RGBA_F32, its
            //! values not clamped: a histogram of it is of what the levels
            //! act on.
            TL_UI_API std::shared_ptr<ftk::IObservable<std::shared_ptr<ftk::Image> > > observeLevelsPicture() const;

            ///@}

            //! \name Input
            ///@{

            //! Get whether input is enabled.
            TL_UI_API bool isInputEnabled() const;

            //! Set whether input is enabled.
            TL_UI_API void setInputEnabled(bool);

            //! Set the pan binding.
            TL_UI_API void setPanBinding(ftk::MouseButton, ftk::KeyModifier);

            //! Set the wipe binding.
            TL_UI_API void setWipeBinding(ftk::MouseButton, ftk::KeyModifier);

            //! Set the pick binding. Unbound by default.
            TL_UI_API void setPickBinding(ftk::MouseButton, ftk::KeyModifier);

            //! Get the pick binding.
            TL_UI_API std::pair<ftk::MouseButton, ftk::KeyModifier> getPickBinding() const;

            //! Set the modifier the mouse wheel zooms with.
            TL_UI_API void setWheelZoomBinding(ftk::KeyModifier);

            //! Set the modifier the mouse wheel scrubs frames with.
            TL_UI_API void setWheelScrubBinding(ftk::KeyModifier);

            //! Set the mouse wheel scale.
            TL_UI_API void setMouseWheelScale(float);

            ///@}

            TL_UI_API ftk::Size2I getSizeHint() const override;
            TL_UI_API void setGeometry(const ftk::Box2I&) override;
            TL_UI_API void tickEvent(bool, bool, const ftk::TickEvent&) override;
            TL_UI_API void sizeHintEvent(const ftk::SizeHintEvent&) override;
            TL_UI_API void drawEvent(const ftk::Box2I&, const ftk::DrawEvent&) override;
            TL_UI_API void mouseEnterEvent(ftk::MouseEnterEvent&) override;
            TL_UI_API void mouseLeaveEvent() override;
            TL_UI_API void mouseMoveEvent(ftk::MouseMoveEvent&) override;
            TL_UI_API void mousePressEvent(ftk::MouseClickEvent&) override;
            TL_UI_API void mouseReleaseEvent(ftk::MouseClickEvent&) override;
            TL_UI_API void scrollEvent(ftk::ScrollEvent&) override;
            TL_UI_API void gestureEvent(ftk::GestureEvent&) override;
            TL_UI_API void keyReleaseEvent(ftk::KeyEvent&) override;

        protected:
            TL_UI_API bool _isMouseInside() const;
            TL_UI_API const ftk::V2I& _getMousePressPos() const;

            //! Whether the viewport shows its window's own frame, the one
            //! for the next refresh of the window's display
            //! (ftk::Window::getFrameTime()), in place of the player's
            //! current one: while playing, in a window on another display
            //! than the one the playback clock follows.
            TL_UI_API bool _isOwnFrame() const;

            //! Called when the picture is changed to a frame of the
            //! window's own, and with false when it goes back to the
            //! player's current one. For what a subclass shows of the
            //! frame beside the picture: its time.
            TL_UI_API virtual void _ownFrameEvent(const std::vector<VideoFrame>&, bool own);

        private:
            ftk::Size2I _getRenderSize() const;
            ftk::V2I _getViewportCenter() const;
            void _frameView();
            void _updateFrameView();
            void _drawMissingIndicators(const ftk::DrawEvent&);
            void _drawDataWindows(const ftk::DrawEvent&);
            void _drawGPU(const ftk::DrawEvent&);
            //! Whether the picture drawn is Display P3: through an
            //! OpenColorIO Display P3 display, or without a display
            //! transform a picture whose tags say it is.
            bool _isDisplayP3() const;
            bool _getSourceBox(ftk::Box2I&, ftk::Size2I&) const;
            std::optional<ftk::V2I> _toSourcePixel(const ftk::V2I&) const;
            ftk::V2I _fromSourcePixel(const ftk::V2I&) const;
            void _fpsUpdate();
            void _videoFrameUpdate(const std::vector<VideoFrame>&);
            void _sampleUpdate(bool drawn = false);
            void _sampleFollowView();
            void _scopeRead();
            void _levelsRead();

            FTK_PRIVATE();
        };
    }
}
