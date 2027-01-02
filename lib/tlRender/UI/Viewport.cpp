// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/UI/Viewport.h>

#include <tlRender/IO/IO.h>
#include <tlRender/Timeline/IRender.h>
#include <tlRender/GL/Render.h>

#include <tlRender/Core/Gamut.h>

#include <ftk/UI/DrawUtil.h>
#include <ftk/UI/IWindow.h>
#include <ftk/UI/Window.h>
#include <ftk/GL/Init.h>
#include <ftk/GL/GL.h>
#include <ftk/GL/OffscreenBuffer.h>
#if defined(TLRENDER_GPU)
#include <tlRender/GPU/Render.h>

#include <ftk/GPU/OffscreenBuffer.h>
#include <ftk/GPU/Render.h>
#include <ftk/GPU/System.h>
#endif // TLRENDER_GPU
#include <ftk/GL/Util.h>
#include <ftk/Core/Context.h>
#include <ftk/Core/LogSystem.h>
#include <ftk/Core/RenderUtil.h>

#include <algorithm>
#include <cmath>

namespace tl
{
    namespace ui
    {
        namespace
        {
            // The luminance the window's white stands for: what the window
            // says where the system says, and the setting where it does not.
            float getWhiteNits(const std::shared_ptr<ftk::IWindow>& window, float hdrWhite)
            {
                float out = hdrWhite;
                if (window)
                {
                    const ftk::WindowHDR hdr = window->getHDR();
                    if (hdr.whiteNits > 0.F)
                    {
                        out = hdr.whiteNits;
                    }
                }
                return out;
            }

            // The display options without what changes the color, for the
            // sample of the scene. What places the picture stays, so that
            // the pixels are the same ones.
            std::vector<DisplayOptions> getSceneDisplayOptions(
                const std::vector<DisplayOptions>& value)
            {
                std::vector<DisplayOptions> out = value;
                for (auto& i : out)
                {
                    const DisplayOptions defaults;
                    i.channels = defaults.channels;
                    i.negative = defaults.negative;
                    i.color = defaults.color;
                    i.levels = defaults.levels;
                    i.exposure = defaults.exposure;
                    i.softClip = defaults.softClip;
                    i.ocioInput = defaults.ocioInput;
                }
                return out;
            }

            // The display options for the picture the levels are set by:
            // taken only as far as them.
            std::vector<DisplayOptions> getLevelsDisplayOptions(
                const std::vector<DisplayOptions>& value)
            {
                std::vector<DisplayOptions> out = value;
                if (out.empty())
                {
                    out.push_back(DisplayOptions());
                }
                for (auto& i : out)
                {
                    i.levelsInput = true;
                }
                return out;
            }

            // The image options for the same: each pixel of the small
            // picture is one of the large one's, not a mix of several,
            // so a value that stands apart from the rest still does.
            std::vector<ftk::ImageOptions> getLevelsImageOptions(
                const std::vector<ftk::ImageOptions>& value)
            {
                std::vector<ftk::ImageOptions> out = value;
                if (out.empty())
                {
                    out.push_back(ftk::ImageOptions());
                }
                for (auto& i : out)
                {
                    i.imageFilters.minify = ftk::ImageFilter::Nearest;
                    i.imageFilters.magnify = ftk::ImageFilter::Nearest;
                }
                return out;
            }

            // The sRGB curve, carried on past one and mirrored below zero,
            // as the shaders have it.
            float toLinear(float value)
            {
                const float a = std::fabs(value);
                const float out = a <= .04045F ? a / 12.92F : std::pow((a + .055F) / 1.055F, 2.4F);
                return value < 0.F ? -out : out;
            }

            float fromLinear(float value)
            {
                const float a = std::fabs(value);
                const float out = a <= .0031308F ? a * 12.92F : 1.055F * std::pow(a, 1.F / 2.4F) - .055F;
                return value < 0.F ? -out : out;
            }

            // A position inside a box, in the coordinates of what the box
            // holds. Clamped because a box and its contents are different
            // sizes whenever the image is scaled, and the far edge rounds up
            // to a pixel past the last one.
            ftk::V2I mapInto(
                const ftk::V2I& pos,
                const ftk::Box2I& box,
                const ftk::Size2I& size)
            {
                return ftk::V2I(
                    std::clamp<int>(
                        std::lround(
                            (pos.x - box.min.x) / static_cast<double>(box.w()) * size.w),
                        0,
                        size.w - 1),
                    std::clamp<int>(
                        std::lround(
                            (pos.y - box.min.y) / static_cast<double>(box.h()) * size.h),
                        0,
                        size.h - 1));
            }
        }

        namespace
        {
            //! The most pixels of the picture, across and down, that a
            //! color sample is the average of.
            const int sampleSizeMax = 99;

        }

        struct Viewport::Private
        {
            std::shared_ptr<ftk::Observable<CompareOptions> > compareOptions;
            std::shared_ptr<ftk::Observable<OCIOOptions> > ocioOptions;
            std::function<std::string(
                const std::string&,
                const ftk::ImageTags&)> ocioInputResolver;
            std::shared_ptr<ftk::Observable<LUTOptions> > lutOptions;
            std::shared_ptr<ftk::ObservableList<LookItem> > look;
            std::shared_ptr<ftk::ObservableList<ftk::ImageOptions> > imageOptions;
            std::shared_ptr<ftk::ObservableList<DisplayOptions> > displayOptions;
            std::shared_ptr<ftk::Observable<BackgroundOptions> > bgOptions;
            std::shared_ptr<ftk::Observable<ForegroundOptions> > fgOptions;
            std::shared_ptr<ftk::Observable<ftk::ImageType> > colorBuffer;
            std::shared_ptr<Player> player;
            std::vector<VideoFrame> videoFrame;
            //! The player's frames, before a held frame takes B's place.
            std::vector<VideoFrame> playerVideoFrame;
            //! Whether they are the window's own; see _isOwnFrame().
            bool ownFrame = false;
            //! See Player::getTimeAt().
            double ownFrameBias = 0.0;
            std::optional<VideoFrame> heldFrame;
            // The size of the image last shown, for keeping the next one
            // where it was.
            ftk::Size2I renderSize;
            std::shared_ptr<ftk::Observable<ftk::V2I> > viewPos;
            std::shared_ptr<ftk::Observable<double> > zoom;
            ftk::RangeD zoomRange = ftk::RangeD(0.01, 512.0);
            ftk::V2F gestureRemainder;
            ftk::V2I gestureViewPos;
            std::shared_ptr<ftk::Observable<std::pair<ftk::V2I, double> > > viewPosZoom;
            std::shared_ptr<ftk::Observable<bool> > frameView;
            std::shared_ptr<ftk::Observable<bool> > framed;
            std::shared_ptr<ftk::Observable<double> > fps;
            struct FpsData
            {
                std::chrono::steady_clock::time_point timer;
                size_t frameCount = 0;
            };
            std::optional<FpsData> fpsData;
            std::shared_ptr<ftk::Observable<size_t> > droppedFrames;
            bool inputEnabled = true;
            std::pair<ftk::MouseButton, ftk::KeyModifier> panBinding =
                std::make_pair(ftk::MouseButton::Middle, ftk::KeyModifier::None);
            std::pair<ftk::MouseButton, ftk::KeyModifier> wipeBinding =
                std::make_pair(ftk::MouseButton::Left, ftk::KeyModifier::Alt);
            std::pair<ftk::MouseButton, ftk::KeyModifier> pickBinding =
                std::make_pair(ftk::MouseButton::None, ftk::KeyModifier::None);
            ftk::KeyModifier wheelZoomBinding = ftk::KeyModifier::None;
            ftk::KeyModifier wheelScrubBinding = ftk::KeyModifier::Control;
            float mouseWheelScale = 1.1F;

            bool picked = false;
            //! The pixel that was picked, in render space, which the view
            //! does not change: the sample stays on it when the view moves.
            std::optional<ftk::V2I> sampleRenderPos;
            enum class Resample { None, Wait, Read };
            Resample resample = Resample::None;
            bool resampleOnFrames = false;
            std::shared_ptr<ftk::Observable<ftk::V2I> > samplePos;
            std::shared_ptr<ftk::Observable<int> > sampleSize;
            std::shared_ptr<ftk::Observable<std::optional<ftk::V2I> > > pick;
            std::shared_ptr<ftk::Observable<std::optional<ftk::Color4F> > > colorSample;
            std::shared_ptr<ftk::Observable<std::optional<ftk::Color4F> > > colorSampleScene;

            ftk::Size2I scopeSize;
            bool scopeRead = false;
            std::shared_ptr<ftk::Observable<std::shared_ptr<ftk::Image> > > scopePicture;

            ftk::Size2I levelsSize;
            bool levelsRead = false;
            std::shared_ptr<ftk::Observable<std::shared_ptr<ftk::Image> > > levelsPicture;

            bool doRender = false;
            std::shared_ptr<ftk::gl::OffscreenBuffer> scopeBuffer;
            std::shared_ptr<ftk::gl::OffscreenBuffer> levelsBuffer;
            //! The pixels the color sample is of, drawn one to one into a
            //! buffer of their own, and which pixels of the picture they
            //! are: what is read does not depend on the view or on how it
            //! is filtered. The block a drawing was last asked for is kept
            //! so that it is asked for once.
            std::shared_ptr<ftk::gl::OffscreenBuffer> sampleBuffer;
            std::optional<ftk::Box2I> sampleBlock;
            std::optional<ftk::Box2I> sampleBlockAsked;
            //! The same pixels without the color management, drawn only
            //! when a sample is waited for: turning a LUT off and on again
            //! has the display's shaders made again.
            std::shared_ptr<ftk::gl::OffscreenBuffer> sceneBuffer;
            std::optional<ftk::Box2I> sceneBlock;
            std::shared_ptr<ftk::gl::OffscreenBuffer> buffer;
            std::shared_ptr<ftk::gl::OffscreenBuffer> bgBuffer;
            std::shared_ptr<ftk::gl::OffscreenBuffer> fgBuffer;
#if defined(TLRENDER_GPU)
            // What the buffers above are when the window is drawn with the
            // GPU renderer.
            std::shared_ptr<ftk::gpu::OffscreenBuffer> gpuBuffer;
            std::shared_ptr<ftk::gpu::OffscreenBuffer> gpuBgBuffer;
            std::shared_ptr<ftk::gpu::OffscreenBuffer> gpuFgBuffer;
            std::shared_ptr<ftk::gpu::OffscreenBuffer> gpuScopeBuffer;
            std::shared_ptr<ftk::gpu::OffscreenBuffer> gpuLevelsBuffer;
            std::shared_ptr<ftk::gpu::OffscreenBuffer> gpuSampleBuffer;
            std::shared_ptr<ftk::gpu::OffscreenBuffer> gpuSceneBuffer;
#endif // TLRENDER_GPU
            HDR_EOTF hdrTransfer = HDR_EOTF::SDR;
            float hdrWhite = 203.F;

            struct SizeData
            {
                float displayScale = 1.F;
                int sizeHint = 0;
            };
            SizeData size;

            enum class MouseMode
            {
                None,
                View,
                Wipe,
                Picker
            };
            struct MouseData
            {
                bool inside = false;
                ftk::V2I pos;
                ftk::V2I press;
                MouseMode mode = MouseMode::None;
                ftk::V2I viewPos;
            };
            MouseData mouse;

            std::shared_ptr<ftk::Observer<Playback> > playbackObserver;
            std::shared_ptr<ftk::ListObserver<VideoFrame> > videoFrameObserver;
            std::shared_ptr<ftk::Observer<size_t> > droppedFramesObserver;
        };

        void Viewport::_init(
            const std::shared_ptr<ftk::Context>& context,
            const std::shared_ptr<IWidget>& parent)
        {
            IWidget::_init(context, "tl::ui::Viewport", parent);
            FTK_P();

            setHStretch(ftk::Stretch::Expanding);
            setVStretch(ftk::Stretch::Expanding);

            p.compareOptions = ftk::Observable<CompareOptions>::create();
            p.ocioOptions = ftk::Observable<OCIOOptions>::create();
            p.lutOptions = ftk::Observable<LUTOptions>::create();
            p.look = ftk::ObservableList<LookItem>::create();
            p.imageOptions = ftk::ObservableList<ftk::ImageOptions>::create();
            p.displayOptions = ftk::ObservableList<DisplayOptions>::create();
            p.bgOptions = ftk::Observable<BackgroundOptions>::create();
            p.fgOptions = ftk::Observable<ForegroundOptions>::create();
            p.compareOptions = ftk::Observable<CompareOptions>::create();
            p.colorBuffer = ftk::Observable<ftk::ImageType>::create(
                getViewportColorBufferDefault());
            p.viewPos = ftk::Observable<ftk::V2I>::create();
            p.zoom = ftk::Observable<double>::create(1.0);
            p.viewPosZoom = ftk::Observable<std::pair<ftk::V2I, double> >::create(
                std::make_pair(ftk::V2I(), 1.0));
            p.frameView = ftk::Observable<bool>::create(true);
            p.framed = ftk::Observable<bool>::create(false);
            p.fps = ftk::Observable<double>::create(0.0);
            p.droppedFrames = ftk::Observable<size_t>::create(0);
            p.samplePos = ftk::Observable<ftk::V2I>::create();
            p.sampleSize = ftk::Observable<int>::create(1);
            p.pick = ftk::Observable<std::optional<ftk::V2I> >::create();
            p.colorSample = ftk::Observable<std::optional<ftk::Color4F> >::create();
            p.colorSampleScene = ftk::Observable<std::optional<ftk::Color4F> >::create();
            p.scopePicture = ftk::Observable<std::shared_ptr<ftk::Image> >::create();
            p.levelsPicture = ftk::Observable<std::shared_ptr<ftk::Image> >::create();
        }

        Viewport::Viewport() :
            _p(new Private)
        {}

        Viewport::~Viewport()
        {}

        std::shared_ptr<Viewport> Viewport::create(
            const std::shared_ptr<ftk::Context>& context,
            const std::shared_ptr<IWidget>& parent)
        {
            auto out = std::shared_ptr<Viewport>(new Viewport);
            out->_init(context, parent);
            return out;
        }

        const CompareOptions& Viewport::getCompareOptions() const
        {
            return _p->compareOptions->get();
        }

        std::shared_ptr<ftk::IObservable<CompareOptions> > Viewport::observeCompareOptions() const
        {
            return _p->compareOptions;
        }

        void Viewport::setHeldFrame(const std::optional<VideoFrame>& value)
        {
            FTK_P();
            if (value == p.heldFrame)
                return;
            p.heldFrame = value;
            p.videoFrame = withHeldFrame(p.playerVideoFrame, p.heldFrame);
            if (p.picked)
            {
                p.resample = Private::Resample::Wait;
            }
            p.doRender = true;
            setDrawUpdate();
        }

        void Viewport::setCompareOptions(const CompareOptions& value)
        {
            FTK_P();
            // A comparison change can bring a different image under the
            // sample position, or none at all, so the sample is retaken
            // once the comparison's frames have arrived and been drawn.
            if (value.compare != p.compareOptions->get().compare && p.picked)
            {
                p.resample = Private::Resample::Wait;
                p.resampleOnFrames = true;
            }
            if (p.compareOptions->setIfChanged(value))
            {
                p.doRender = true;
                setDrawUpdate();
            }
        }

        const OCIOOptions& Viewport::getOCIOOptions() const
        {
            return _p->ocioOptions->get();
        }

        std::shared_ptr<ftk::IObservable<OCIOOptions> > Viewport::observeOCIOOptions() const
        {
            return _p->ocioOptions;
        }

        void Viewport::setOCIOOptions(const OCIOOptions& value)
        {
            FTK_P();
            if (p.ocioOptions->setIfChanged(value))
            {
                p.doRender = true;
                setDrawUpdate();
            }
        }

        void Viewport::setOCIOInputResolver(
            const std::function<std::string(
                const std::string& path,
                const ftk::ImageTags&)>& value)
        {
            FTK_P();
            p.ocioInputResolver = value;
            setDrawUpdate();
        }

        const LUTOptions& Viewport::getLUTOptions() const
        {
            return _p->lutOptions->get();
        }

        std::shared_ptr<ftk::IObservable<LUTOptions> > Viewport::observeLUTOptions() const
        {
            return _p->lutOptions;
        }

        void Viewport::setLUTOptions(const LUTOptions& value)
        {
            FTK_P();
            if (p.lutOptions->setIfChanged(value))
            {
                p.doRender = true;
                setDrawUpdate();
            }
        }

        const std::vector<LookItem>& Viewport::getLook() const
        {
            return _p->look->get();
        }

        std::shared_ptr<ftk::IObservableList<LookItem> > Viewport::observeLook() const
        {
            return _p->look;
        }

        void Viewport::setLook(const std::vector<LookItem>& value)
        {
            FTK_P();
            if (p.look->setIfChanged(value))
            {
                p.doRender = true;
                setDrawUpdate();
            }
        }

        const std::vector<ftk::ImageOptions>& Viewport::getImageOptions() const
        {
            return _p->imageOptions->get();
        }

        std::shared_ptr<ftk::IObservableList<ftk::ImageOptions> > Viewport::observeImageOptions() const
        {
            return _p->imageOptions;
        }

        void Viewport::setImageOptions(const std::vector<ftk::ImageOptions>& value)
        {
            FTK_P();
            if (p.imageOptions->setIfChanged(value))
            {
                p.doRender = true;
                setDrawUpdate();
            }
        }

        const std::vector<DisplayOptions>& Viewport::getDisplayOptions() const
        {
            return _p->displayOptions->get();
        }

        std::shared_ptr<ftk::IObservableList<DisplayOptions> > Viewport::observeDisplayOptions() const
        {
            return _p->displayOptions;
        }

        void Viewport::setDisplayOptions(const std::vector<DisplayOptions>& value)
        {
            FTK_P();
            if (p.displayOptions->setIfChanged(value))
            {
                p.doRender = true;
                setDrawUpdate();
            }
        }

        const BackgroundOptions& Viewport::getBackgroundOptions() const
        {
            return _p->bgOptions->get();
        }

        std::shared_ptr<ftk::IObservable<BackgroundOptions> > Viewport::observeBackgroundOptions() const
        {
            return _p->bgOptions;
        }

        void Viewport::setBackgroundOptions(const BackgroundOptions& value)
        {
            FTK_P();
            if (p.bgOptions->setIfChanged(value))
            {
                p.doRender = true;
                setDrawUpdate();
            }
        }

        const ForegroundOptions& Viewport::getForegroundOptions() const
        {
            return _p->fgOptions->get();
        }

        std::shared_ptr<ftk::IObservable<ForegroundOptions> > Viewport::observeForegroundOptions() const
        {
            return _p->fgOptions;
        }

        void Viewport::setForegroundOptions(const ForegroundOptions& value)
        {
            FTK_P();
            if (p.fgOptions->setIfChanged(value))
            {
                p.doRender = true;
                setDrawUpdate();
            }
        }

        std::vector<ftk::ImageType> getViewportColorBuffers()
        {
            std::vector<ftk::ImageType> out = { ftk::ImageType::RGBA_U8 };
            if (!ftk::gl::isGLES())
            {
                out.push_back(ftk::ImageType::RGBA_F16);
                out.push_back(ftk::ImageType::RGBA_F32);
            }
            return out;
        }

        ftk::ImageType getViewportColorBufferDefault()
        {
            return ftk::gl::isGLES() ? ftk::ImageType::RGBA_U8 : ftk::ImageType::RGBA_F16;
        }

        ftk::ImageType Viewport::getColorBuffer() const
        {
            return _p->colorBuffer->get();
        }

        std::shared_ptr<ftk::IObservable<ftk::ImageType> > Viewport::observeColorBuffer() const
        {
            return _p->colorBuffer;
        }

        HDR_EOTF Viewport::getHDRTransfer() const
        {
            return _p->hdrTransfer;
        }

        void Viewport::setHDRTransfer(HDR_EOTF value)
        {
            FTK_P();
            if (value == p.hdrTransfer)
                return;
            p.hdrTransfer = value;
            setDrawUpdate();
        }

        float Viewport::getHDRWhite() const
        {
            return _p->hdrWhite;
        }

        void Viewport::setHDRWhite(float value)
        {
            FTK_P();
            if (value == p.hdrWhite)
                return;
            p.hdrWhite = value;
            setDrawUpdate();
        }

        void Viewport::setColorBuffer(ftk::ImageType value)
        {
            FTK_P();
            if (p.colorBuffer->setIfChanged(value))
            {
                p.doRender = true;
                setDrawUpdate();
            }
        }

        const std::shared_ptr<Player>& Viewport::getPlayer() const
        {
            return _p->player;
        }

        void Viewport::setPlayer(const std::shared_ptr<Player>& value)
        {
            FTK_P();

            p.fps->setIfChanged(0.0);
            p.fpsData.reset();
            p.droppedFrames->setIfChanged(0);
            // With nothing to show there is no sample: left as it was, the
            // color and the pixel are reported with no file open (DJV
            // #900). Another player keeps what was picked, as another
            // frame does, until the next pick.
            if (!value)
            {
                p.picked = false;
                p.pick->setIfChanged(std::nullopt);
                p.colorSample->setIfChanged(std::nullopt);
                p.colorSampleScene->setIfChanged(std::nullopt);
                p.levelsPicture->setIfChanged(nullptr);
                p.sampleRenderPos.reset();
                p.sampleBlock.reset();
                p.sampleBlockAsked.reset();
                p.sceneBlock.reset();
            }
            p.playbackObserver.reset();
            p.videoFrameObserver.reset();
            p.droppedFramesObserver.reset();

            p.player = value;

            if (p.player)
            {
                p.playbackObserver = ftk::Observer<Playback>::create(
                    p.player->observePlayback(),
                    [this](Playback value)
                    {
                        FTK_P();
                        switch (value)
                        {
                        case Playback::Forward:
                        case Playback::Reverse:
                            p.fpsData = Private::FpsData();
                            p.fpsData->timer = std::chrono::steady_clock::now();
                            p.fpsData->frameCount = 0;
                            break;
                        default:
                            p.fps->setIfChanged(0.0);
                            p.fpsData.reset();
                            break;
                        }
                    });

                p.videoFrameObserver = ftk::ListObserver<VideoFrame>::create(
                    p.player->observeCurrentVideo(),
                    [this](const std::vector<VideoFrame>& value)
                    {
                        // A window choosing its own frame takes it in
                        // tickEvent(), for its own display's refresh.
                        if (_isOwnFrame())
                        {
                            return;
                        }
                        _videoFrameUpdate(value);
                    });

                p.droppedFramesObserver = ftk::Observer<size_t>::create(
                    p.player->observeDroppedFrames(),
                    [this](size_t value)
                    {
                        _p->droppedFrames->setIfChanged(value);
                    });
            }
            else
            {
                // The position and zoom say where an image sat in the view,
                // so with the media gone they describe nothing, and a large
                // zoom left behind makes the next file opened look broken.
                // Set the observables rather than calling
                // setViewPosAndZoom(), which would take frame view off as a
                // side effect of closing a file and leave the next one
                // unframed.
                bool changed = false;
                const std::pair<ftk::V2I, double> reset(ftk::V2I(), 1.0);
                if (p.viewPosZoom->setIfChanged(reset))
                {
                    p.viewPos->setIfChanged(reset.first);
                    p.zoom->setIfChanged(reset.second);
                    changed = true;
                }
                p.playerVideoFrame.clear();
                if (!p.videoFrame.empty())
                {
                    p.videoFrame.clear();
                    changed = true;
                }
                p.renderSize = ftk::Size2I();
                if (changed)
                {
                    p.doRender = true;
                    setDrawUpdate();
                }
            }
        }

        ftk::V2I Viewport::toViewportPos(const ftk::V2I& windowPos) const
        {
            return windowPos - getGeometry().min;
        }

        ftk::V2I Viewport::toRenderPos(const ftk::V2I& viewportPos) const
        {
            FTK_P();
            const ftk::V2I& viewPos = p.viewPos->get();
            const double zoom = p.zoom->get();
            return ftk::V2I(
                static_cast<int>(std::floor((viewportPos.x - viewPos.x) / zoom)),
                static_cast<int>(std::floor((viewportPos.y - viewPos.y) / zoom)));
        }

        ftk::V2I Viewport::fromRenderPos(const ftk::V2I& renderPos) const
        {
            FTK_P();
            const ftk::V2I& viewPos = p.viewPos->get();
            const double zoom = p.zoom->get();
            return ftk::V2I(
                static_cast<int>(std::floor(viewPos.x + renderPos.x * zoom)),
                static_cast<int>(std::floor(viewPos.y + renderPos.y * zoom)));
        }

        const ftk::V2I& Viewport::getViewPos() const
        {
            return _p->viewPos->get();
        }

        std::shared_ptr<ftk::IObservable<ftk::V2I> > Viewport::observeViewPos() const
        {
            return _p->viewPos;
        }

        double Viewport::getZoom() const
        {
            return _p->zoom->get();
        }

        std::shared_ptr<ftk::IObservable<double> > Viewport::observeZoom() const
        {
            return _p->zoom;
        }

        std::pair<ftk::V2I, double> Viewport::getViewPosAndZoom() const
        {
            return _p->viewPosZoom->get();
        }

        std::shared_ptr<ftk::IObservable<std::pair<ftk::V2I, double> > > Viewport::observeViewPosAndZoom() const
        {
            return _p->viewPosZoom;
        }

        void Viewport::setViewPosAndZoom(const ftk::V2I& pos, double zoom)
        {
            FTK_P();
            const double zoomClamped = ftk::clamp(zoom, p.zoomRange.min(), p.zoomRange.max());
            const std::pair<ftk::V2I, double> pair(pos, zoomClamped);
            if (pair != p.viewPosZoom->get())
            {
                setFrameView(false);
            }
            if (p.viewPosZoom->setIfChanged(pair))
            {
                p.viewPos->setIfChanged(pos);
                p.zoom->setIfChanged(zoomClamped);
                p.doRender = true;
                setDrawUpdate();
                _sampleFollowView();
            }
        }

        void Viewport::setZoom(double zoom, const ftk::V2I& focus)
        {
            FTK_P();
            ftk::V2I pos;
            const ftk::V2I& viewPos = p.viewPos->get();
            const double zoomPrev = p.zoom->get();
            const double zoomClamped = ftk::clamp(zoom, p.zoomRange.min(), p.zoomRange.max());
            pos.x = focus.x + (viewPos.x - focus.x) * (zoomClamped / zoomPrev);
            pos.y = focus.y + (viewPos.y - focus.y) * (zoomClamped / zoomPrev);
            setViewPosAndZoom(pos, zoomClamped);
        }

        ftk::Size2I Viewport::getRenderSize() const
        {
            return _getRenderSize();
        }

        bool Viewport::hasFrameView() const
        {
            return _p->frameView->get();
        }

        std::shared_ptr<ftk::IObservable<bool> > Viewport::observeFrameView() const
        {
            return _p->frameView;
        }

        std::shared_ptr<ftk::IObservable<bool> > Viewport::observeFramed() const
        {
            return _p->framed;
        }

        void Viewport::setFrameView(bool value)
        {
            FTK_P();
            if (p.frameView->setIfChanged(value))
            {
                if (value)
                {
                    p.framed->setAlways(true);
                }
                p.doRender = true;
                setDrawUpdate();
            }
        }

        void Viewport::center()
        {
            FTK_P();
            _updateFrameView();
            const ftk::Size2I renderSize = _getRenderSize();
            if (renderSize.isValid())
            {
                const ftk::Box2I& g = getGeometry();
                const ftk::Size2I viewportSize = g.size();
                const float zoom = p.zoom->get();
                const ftk::V2I pos = ftk::V2I(
                    viewportSize.w / 2.F - renderSize.w / 2 * zoom,
                    viewportSize.h / 2.F - renderSize.h / 2 * zoom);
                setViewPosAndZoom(pos, p.zoom->get());
            }
        }

        void Viewport::resetZoom()
        {
            FTK_P();
            _updateFrameView();
            // Take frame view off even when the framed zoom is already 1:1,
            // where setting the zoom would change nothing. Not without an
            // image, or the next file opened would not be framed.
            if (_getRenderSize().isValid())
            {
                setFrameView(false);
            }
            setZoom(1.F, _getViewportCenter());
        }

        void Viewport::zoomIn()
        {
            FTK_P();
            _updateFrameView();
            setZoom(
                p.zoom->get() * 2.0,
                p.mouse.inside ? p.mouse.pos : _getViewportCenter());
        }

        void Viewport::zoomOut()
        {
            FTK_P();
            _updateFrameView();
            setZoom(
                p.zoom->get() / 2.0,
                p.mouse.inside ? p.mouse.pos : _getViewportCenter());
        }

        const ftk::RangeD& Viewport::getZoomRange() const
        {
            return _p->zoomRange;
        }

        void Viewport::setZoomRange(const ftk::RangeD& value)
        {
            FTK_P();
            p.zoomRange = value;
            setZoom(p.zoom->get());
        }

        double Viewport::getFPS() const
        {
            return _p->fps->get();
        }

        std::shared_ptr<ftk::IObservable<double> > Viewport::observeFPS() const
        {
            return _p->fps;
        }

        size_t Viewport::getDroppedFrames() const
        {
            return _p->droppedFrames->get();
        }

        std::shared_ptr<ftk::IObservable<size_t> > Viewport::observeDroppedFrames() const
        {
            return _p->droppedFrames;
        }

        ftk::Color4F Viewport::getColorSample(const ftk::V2I& value)
        {
            FTK_P();
            ftk::Color4F out;
#if defined(TLRENDER_GPU)
            if (p.gpuBuffer)
            {
                const auto clean = [](float value)
                {
                    return std::isnan(value) || std::isinf(value) ? 0.F : value;
                };
                const ftk::Color4F sample = p.gpuBuffer->getPixel(value);
                return ftk::Color4F(
                    clean(sample.r),
                    clean(sample.g),
                    clean(sample.b),
                    clean(sample.a));
            }
#endif // TLRENDER_GPU
            if (p.buffer)
            {
                out = p.buffer->getPixel(value);
            }
            return out;
        }

        std::shared_ptr<ftk::IObservable<ftk::V2I> > Viewport::observeSamplePos() const
        {
            return _p->samplePos;
        }

        int Viewport::getSampleSize() const
        {
            return _p->sampleSize->get();
        }

        std::shared_ptr<ftk::IObservable<int> > Viewport::observeSampleSize() const
        {
            return _p->sampleSize;
        }

        void Viewport::setSampleSize(int value)
        {
            FTK_P();
            if (p.sampleSize->setIfChanged(std::clamp(value, 1, sampleSizeMax)))
            {
                if (p.picked)
                {
                    _sampleUpdate();
                }
                setDrawUpdate();
            }
        }

        std::optional<ftk::Box2I> Viewport::getSampleBox() const
        {
            FTK_P();
            std::optional<ftk::Box2I> out;
            const ftk::V2I& pos = p.samplePos->get();
            const ftk::V2I renderPos = p.sampleRenderPos.has_value() ?
                *p.sampleRenderPos :
                toRenderPos(pos);
            if (_toSourcePixel(renderPos).has_value())
            {
                // The pixels around the one under the position, kept to
                // the picture, and where they are drawn. Zoomed out they
                // can be drawn in less than a pixel, which is still one to
                // read.
                const int size = p.sampleSize->get();
                const int half = (size - 1) / 2;
                const ftk::Size2I renderSize = _getRenderSize();
                const ftk::V2I min(
                    std::max(0, renderPos.x - half),
                    std::max(0, renderPos.y - half));
                const ftk::V2I max(
                    std::min(renderSize.w, renderPos.x - half + size),
                    std::min(renderSize.h, renderPos.y - half + size));
                const ftk::V2I a = fromRenderPos(min);
                const ftk::V2I b = fromRenderPos(max);
                out = ftk::Box2I(
                    a,
                    ftk::V2I(std::max(a.x, b.x - 1), std::max(a.y, b.y - 1)));
            }
            return out;
        }

        std::shared_ptr<ftk::IObservable<std::optional<ftk::V2I> > > Viewport::observePick() const
        {
            return _p->pick;
        }

        std::shared_ptr<ftk::IObservable<std::optional<ftk::Color4F> > > Viewport::observeColorSample() const
        {
            return _p->colorSample;
        }

        std::shared_ptr<ftk::IObservable<std::optional<ftk::Color4F> > > Viewport::observeColorSampleScene() const
        {
            return _p->colorSampleScene;
        }

        void Viewport::pick(const ftk::V2I& imagePos)
        {
            FTK_P();
            // The incoming position is a source pixel, so it goes through
            // the canvas first.
            pickRender(_fromSourcePixel(imagePos));
            // The pixel asked for rather than the one that comes back from
            // converting it to a position and then converting it again,
            // which is a pixel out at some zooms.
            p.pick->setIfChanged(imagePos);
        }

        void Viewport::pickRender(const ftk::V2I& renderPos)
        {
            FTK_P();
            // Render position -> widget-local position, inverting the pick
            // math used by the mouse handlers (render = (widget - viewPos)
            // / zoom), then sampled exactly as a pick mouse action would.
            // The middle of where the pixel is drawn rather than its
            // corner: zoomed in with a filter the corner is part way to the
            // pixels beside it, and the corner of one pixel can come back
            // as the pixel before it.
            const ftk::V2I a = fromRenderPos(renderPos);
            const ftk::V2I b = fromRenderPos(ftk::V2I(renderPos.x + 1, renderPos.y + 1));
            const ftk::V2I pos(a.x + (b.x - a.x) / 2, a.y + (b.y - a.y) / 2);
            p.samplePos->setIfChanged(pos);
            p.picked = true;
            p.sampleRenderPos = renderPos;
            _sampleUpdate();
        }

        bool Viewport::_getSourceBox(ftk::Box2I& box, ftk::Size2I& size) const
        {
            FTK_P();
            // With OTIO spatial coordinates the render space is the timeline
            // canvas rather than the media, so the box the image is drawn
            // into is needed to relate the two. Returns false without
            // spatial coordinates, where render space is already the image.
            if (!p.videoFrame.empty() && p.videoFrame.front().canvasSize.isValid())
            {
                const auto& displayOptions = p.displayOptions->get();
                const AspectRatioOptions aspectRatio =
                    !displayOptions.empty() ?
                    displayOptions.front().aspectRatio :
                    AspectRatioOptions();
                for (const auto& layer : p.videoFrame.front().layers)
                {
                    const auto& image = layer.image ? layer.image : layer.imageB;
                    const auto& bounds = layer.image ? layer.bounds : layer.boundsB;
                    if (image && bounds.has_value())
                    {
                        // The image is fitted into its canvas box, so use
                        // the same box the renderer draws into.
                        box = getBox(
                            ftk::Box2I(
                                ftk::V2I(
                                    std::lround(bounds.value().min.x),
                                    std::lround(bounds.value().min.y)),
                                ftk::V2I(
                                    std::lround(bounds.value().max.x),
                                    std::lround(bounds.value().max.y))),
                            layer.image ? getLayoutInfo(layer) : getLayoutInfoB(layer),
                            aspectRatio);
                        size = (layer.image ? getLayoutInfo(layer) : getLayoutInfoB(layer)).size;
                        return box.w() > 0 && box.h() > 0 && size.isValid();
                    }
                }
            }
            return false;
        }

        std::optional<ftk::V2I> Viewport::_toSourcePixel(const ftk::V2I& renderPos) const
        {
            FTK_P();
            // Which image the position is over, and where in it. Side by
            // side comparisons give every image its own box, so a position
            // has to be measured against the one it is over rather than
            // against the first -- otherwise the second image reports where
            // it sits in the first's coordinates, which is a pixel the file
            // does not have. Over no image there is no pixel to name, so
            // nothing is returned rather than a position carried on past
            // the edge.
            const auto& displayOptions = p.displayOptions->get();
            const AspectRatioOptions aspectRatio =
                !displayOptions.empty() ?
                displayOptions.front().aspectRatio :
                AspectRatioOptions();
            const auto boxes = getBoxes(
                p.compareOptions->get(), aspectRatio, p.videoFrame);
            for (size_t i = 0; i < boxes.size() && i < p.videoFrame.size(); ++i)
            {
                if (!ftk::contains(boxes[i], renderPos))
                    continue;
                if (p.videoFrame[i].canvasSize.isValid())
                {
                    // With OTIO spatial coordinates the box holds the
                    // timeline canvas rather than the media, so the position
                    // crosses into the canvas before it can find an image.
                    const ftk::V2I canvasPos = mapInto(
                        renderPos, boxes[i], p.videoFrame[i].canvasSize);
                    for (const auto& layer : p.videoFrame[i].layers)
                    {
                        const auto& image = layer.image ? layer.image : layer.imageB;
                        const auto& bounds = layer.image ? layer.bounds : layer.boundsB;
                        if (image && bounds.has_value())
                        {
                            const ftk::Box2I box = getBox(
                                ftk::Box2I(
                                    ftk::V2I(
                                        std::lround(bounds.value().min.x),
                                        std::lround(bounds.value().min.y)),
                                    ftk::V2I(
                                        std::lround(bounds.value().max.x),
                                        std::lround(bounds.value().max.y))),
                                layer.image ? getLayoutInfo(layer) : getLayoutInfoB(layer),
                                aspectRatio);
                            if (ftk::contains(box, canvasPos))
                            {
                                return mapInto(
                                    canvasPos,
                                    box,
                                    (layer.image ? getLayoutInfo(layer) : getLayoutInfoB(layer)).size);
                            }
                        }
                    }
                    return std::nullopt;
                }
                for (const auto& layer : p.videoFrame[i].layers)
                {
                    const auto& image = layer.image ? layer.image : layer.imageB;
                    if (image)
                    {
                        return mapInto(
                            renderPos,
                            boxes[i],
                            (layer.image ? getLayoutInfo(layer) : getLayoutInfoB(layer)).size);
                    }
                }
            }
            return std::nullopt;
        }

        ftk::V2I Viewport::_fromSourcePixel(const ftk::V2I& sourcePos) const
        {
            ftk::Box2I box;
            ftk::Size2I size;
            ftk::V2I out = sourcePos;
            if (_getSourceBox(box, size))
            {
                out = ftk::V2I(
                    std::lround(
                        box.min.x + sourcePos.x /
                        static_cast<double>(size.w) * box.w()),
                    std::lround(
                        box.min.y + sourcePos.y /
                        static_cast<double>(size.h) * box.h()));
            }
            return out;
        }

        ftk::Color4F Viewport::getColorSampleDisplay(const ftk::Color4F& value)
        {
            FTK_P();
            ftk::Color4F out = value;
#if defined(TLRENDER_GPU)
            if (p.gpuBuffer && HDR_EOTF::ST2084 == p.hdrTransfer)
            {
                // What the "tl:hdr" shader does; see
                // tl::gpu::Render::drawTextureHDR().
                const float whiteNits = getWhiteNits(getWindow(), p.hdrWhite);
                const float r = fromPQ(value.r) / whiteNits;
                const float g = fromPQ(value.g) / whiteNits;
                const float b = fromPQ(value.b) / whiteNits;
                // Rec. 2020 primaries to Rec. 709, by row.
                out.r = fromLinear(1.660491F * r - .587641F * g - .072850F * b);
                out.g = fromLinear(-.124550F * r + 1.132900F * g - .008349F * b);
                out.b = fromLinear(-.018151F * r - .100579F * g + 1.118730F * b);
            }
#endif // TLRENDER_GPU
            return out;
        }

        std::optional<float> Viewport::getColorSampleNits(const ftk::Color4F& value)
        {
            FTK_P();
            std::optional<float> out;
            if (HDR_EOTF::ST2084 == p.hdrTransfer)
            {
                // Rec. 2020's luminance.
                out =
                    .2627F * fromPQ(value.r) +
                    .6780F * fromPQ(value.g) +
                    .0593F * fromPQ(value.b);
            }
            else if (auto window = getWindow())
            {
                if (window->getHDR().enabled)
                {
                    // Rec. 709's luminance, where one is the window's white.
                    out = getWhiteNits(window, p.hdrWhite) * (
                        .2126F * toLinear(value.r) +
                        .7152F * toLinear(value.g) +
                        .0722F * toLinear(value.b));
                }
            }
            return out;
        }

        void Viewport::_sampleUpdate(bool drawn_)
        {
            FTK_P();
            const ftk::V2I& pos = p.samplePos->get();
            // The pixel that was picked, where there is one, rather than
            // the one its position comes back as, which zoomed out can be
            // the pixel beside it.
            const auto pixel = _toSourcePixel(p.sampleRenderPos.has_value() ?
                *p.sampleRenderPos :
                toRenderPos(pos));
            p.pick->setIfChanged(pixel);
            // The color is read back from what was rendered, so away from
            // the media it is the background rather than a value from
            // anything being reviewed.
            std::optional<ftk::Color4F> color;
            std::optional<ftk::Color4F> scene = p.colorSampleScene->get();
            if (!pixel.has_value())
            {
                scene.reset();
            }
            else
            {
                const auto block = getSampleBlock();
                bool drawn = false;
                if (block.has_value() && p.sampleBlock == block)
                {
                    // The pixels themselves, drawn one to one.
                    const ftk::Box2I all(0, 0, block->w(), block->h());
#if defined(TLRENDER_GPU)
                    if (p.gpuSampleBuffer)
                    {
                        color = p.gpuSampleBuffer->getPixelAverage(all);
                        drawn = true;
                        if (p.gpuSceneBuffer && p.sceneBlock == block)
                        {
                            scene = p.gpuSceneBuffer->getPixelAverage(all);
                        }
                    }
#endif // TLRENDER_GPU
                    if (!drawn && p.sampleBuffer)
                    {
                        color = p.sampleBuffer->getPixelAverage(all);
                        drawn = true;
                        if (p.sceneBuffer && p.sceneBlock == block)
                        {
                            scene = p.sceneBuffer->getPixelAverage(all);
                        }
                    }
                    // The scene's pixels are drawn only when a sample is
                    // waited for, so these are asked for again: they may be
                    // of an earlier frame, or not drawn yet.
                    if (drawn && !drawn_ && Private::Resample::None == p.resample)
                    {
                        p.resample = Private::Resample::Wait;
                        p.doRender = true;
                        setDrawUpdate();
                    }
                }
                if (!drawn)
                {
                    // Not drawn yet, as after a pick of other pixels: the
                    // color under the position in the view for now, which
                    // is near it, and the pixels themselves once they have
                    // been drawn.
                    color = getColorSample(pos);
                    if (block.has_value() && p.sampleBlockAsked != block)
                    {
                        p.sampleBlockAsked = block;
                        p.resample = Private::Resample::Wait;
                        p.doRender = true;
                        setDrawUpdate();
                    }
                }
            }
            p.colorSample->setIfChanged(color);
            p.colorSampleScene->setIfChanged(scene);
        }

        void Viewport::_sampleFollowView()
        {
            FTK_P();
            // The sample is of a pixel of the picture, so when the view
            // moves its position is the middle of where that pixel is now
            // drawn. The color does not change with the view: it is read
            // from the pixels themselves.
            if (p.picked && p.sampleRenderPos.has_value())
            {
                const ftk::V2I& r = *p.sampleRenderPos;
                const ftk::V2I a = fromRenderPos(r);
                const ftk::V2I b = fromRenderPos(ftk::V2I(r.x + 1, r.y + 1));
                // No drawing is asked for here: what moves the view asks
                // for its own, and the view is also framed while it is
                // being drawn, where a drawing cannot be asked for.
                p.samplePos->setIfChanged(
                    ftk::V2I(a.x + (b.x - a.x) / 2, a.y + (b.y - a.y) / 2));
            }
        }

        std::optional<ftk::Box2I> Viewport::getSampleBlock() const
        {
            FTK_P();
            std::optional<ftk::Box2I> out;
            const ftk::Size2I renderSize = _getRenderSize();
            if (p.picked && p.sampleRenderPos.has_value() && renderSize.isValid())
            {
                // The pixels around the one that was picked, kept to the
                // picture.
                const int size = p.sampleSize->get();
                const int half = (size - 1) / 2;
                const ftk::V2I& r = *p.sampleRenderPos;
                const ftk::V2I min(
                    std::max(0, r.x - half),
                    std::max(0, r.y - half));
                const ftk::V2I max(
                    std::min(renderSize.w, r.x - half + size) - 1,
                    std::min(renderSize.h, r.y - half + size) - 1);
                if (max.x >= min.x && max.y >= min.y)
                {
                    out = ftk::Box2I(min, max);
                }
            }
            return out;
        }

        bool Viewport::isInputEnabled() const
        {
            return _p->inputEnabled;
        }

        void Viewport::setInputEnabled(bool value)
        {
            _p->inputEnabled = value;
        }

        void Viewport::setPanBinding(ftk::MouseButton button, ftk::KeyModifier modifier)
        {
            _p->panBinding = std::make_pair(button, modifier);
        }

        void Viewport::setWipeBinding(ftk::MouseButton button, ftk::KeyModifier modifier)
        {
            _p->wipeBinding = std::make_pair(button, modifier);
        }

        void Viewport::setPickBinding(ftk::MouseButton button, ftk::KeyModifier modifier)
        {
            _p->pickBinding = std::make_pair(button, modifier);
        }

        std::pair<ftk::MouseButton, ftk::KeyModifier> Viewport::getPickBinding() const
        {
            return _p->pickBinding;
        }

        void Viewport::setWheelZoomBinding(ftk::KeyModifier value)
        {
            _p->wheelZoomBinding = value;
        }

        void Viewport::setWheelScrubBinding(ftk::KeyModifier value)
        {
            _p->wheelScrubBinding = value;
        }

        void Viewport::setMouseWheelScale(float value)
        {
            _p->mouseWheelScale = value;
        }
        
        ftk::Size2I Viewport::getSizeHint() const
        {
            FTK_P();
            return ftk::Size2I(p.size.sizeHint, p.size.sizeHint);
        }

        void Viewport::setGeometry(const ftk::Box2I& value)
        {
            const bool changed = value != getGeometry();
            IWidget::setGeometry(value);
            FTK_P();
            if (changed)
            {
                p.doRender = true;
            }
        }

        void Viewport::tickEvent(
            bool parentsVisible,
            bool parentsEnabled,
            const ftk::TickEvent& event)
        {
            IWidget::tickEvent(parentsVisible, parentsEnabled, event);
            FTK_P();
            // Each window choosing its own frame: one on another display
            // than the playback clock's shows the frame for its own
            // display's next refresh (ftk::Window::getFrameTime()), from
            // the frames the player keeps near the current time; one it
            // does not have leaves the last on screen. When that ends, a
            // stop, the picture goes back to the player's current frame,
            // which can be the one beside it.
            bool ownFrame = false;
            if (p.player)
            {
                if (auto window = std::dynamic_pointer_cast<ftk::Window>(getWindow()))
                {
                    if (const auto& frameTime = window->getFrameTime())
                    {
                        if (const auto time = p.player->getTimeAt(
                            *frameTime,
                            p.ownFrameBias))
                        {
                            ownFrame = true;
                            const auto video = p.player->getVideoAt(*time);
                            if (!video.empty() && video != p.playerVideoFrame)
                            {
                                _videoFrameUpdate(video);
                                _ownFrameEvent(video, true);
                            }
                        }
                    }
                }
                if (!ownFrame && p.ownFrame)
                {
                    const auto& video = p.player->getCurrentVideo();
                    if (video != p.playerVideoFrame)
                    {
                        _videoFrameUpdate(video);
                    }
                    _ownFrameEvent(video, false);
                }
            }
            p.ownFrame = ownFrame;
            if (!ownFrame)
            {
                p.ownFrameBias = 0.0;
            }
            // Here as well as when a frame arrives: while playback is stalled
            // none do, and the rate would stay at the last one measured.
            _fpsUpdate();
            if (Private::Resample::Read == p.resample)
            {
                p.resample = Private::Resample::None;
                // Through the same path as a pick: a comparison can bring a
                // different image under the position, or none at all.
                _sampleUpdate(true);
            }
            if (p.scopeRead)
            {
                p.scopeRead = false;
                _scopeRead();
            }
            if (p.levelsRead)
            {
                p.levelsRead = false;
                _levelsRead();
            }
        }

        bool Viewport::_isOwnFrame() const
        {
            return _p->ownFrame;
        }

        void Viewport::_ownFrameEvent(const std::vector<VideoFrame>&, bool)
        {}

        void Viewport::_videoFrameUpdate(const std::vector<VideoFrame>& value)
        {
            FTK_P();
            p.playerVideoFrame = value;
            p.videoFrame = withHeldFrame(value, p.heldFrame);

            // An image of another size keeps its center where
            // the last one's was, when the view is not framed.
            // Switching between files of different sizes at 1:1
            // otherwise leaves the image off center (DJV #931).
            const ftk::Size2I renderSize = _getRenderSize();
            if (renderSize.isValid())
            {
                if (!p.frameView->get() &&
                    p.renderSize.isValid() &&
                    renderSize != p.renderSize)
                {
                    const double zoom = p.zoom->get();
                    const ftk::V2I& pos = p.viewPos->get();
                    setViewPosAndZoom(
                        ftk::V2I(
                            pos.x - std::round((renderSize.w - p.renderSize.w) * zoom / 2.0),
                            pos.y - std::round((renderSize.h - p.renderSize.h) * zoom / 2.0)),
                        zoom);
                }
                p.renderSize = renderSize;
            }

            if (p.resampleOnFrames)
            {
                // The frames a comparison had to read to be
                // shown, which arrive after the comparison
                // itself changed.
                p.resampleOnFrames = false;
                p.resample = Private::Resample::Wait;
            }

            if (p.fpsData.has_value())
            {
                p.fpsData->frameCount = p.fpsData->frameCount + 1;
                _fpsUpdate();
            }

            p.doRender = true;
            setDrawUpdate();
        }

        void Viewport::_fpsUpdate()
        {
            FTK_P();
            if (p.fpsData.has_value())
            {
                const auto now = std::chrono::steady_clock::now();
                const std::chrono::duration<double> diff = now - p.fpsData->timer;
                if (diff.count() > 1.0)
                {
                    p.fps->setIfChanged(p.fpsData->frameCount / diff.count());
                    p.fpsData->timer = now;
                    p.fpsData->frameCount = 0;
                }
            }
        }

        void Viewport::sizeHintEvent(const ftk::SizeHintEvent& event)
        {
            FTK_P();
            p.size.displayScale = event.displayScale;
            p.size.sizeHint = event.style->getSizeRole(ftk::SizeRole::ScrollArea, event.displayScale);
        }

        bool Viewport::_isDisplayP3() const
        {
            FTK_P();
            const OCIOOptions& ocio = p.ocioOptions->get();
            if (ocio.enabled && !ocio.display.empty() && !ocio.view.empty())
            {
                return "smpte432" == getDisplayColorTags(ocio, false)["Color Primaries"];
            }
            return
                !p.videoFrame.empty() &&
                !p.videoFrame.front().layers.empty() &&
                p.videoFrame.front().layers.front().image &&
                isDisplayP3(p.videoFrame.front().layers.front().image->getTags());
        }

        void Viewport::drawEvent(const ftk::Box2I& drawRect, const ftk::DrawEvent& event)
        {
            IWidget::drawEvent(drawRect, event);
            FTK_P();

            if (p.frameView->get())
            {
                _frameView();
            }

#if defined(TLRENDER_GPU)
            if (ftk::gpu::getRender(event.render))
            {
                _drawGPU(event);
                return;
            }
#endif // TLRENDER_GPU

            auto render = std::dynamic_pointer_cast<IRender>(event.render);
            const ftk::Box2I& g = getGeometry();
            render->drawRect(g, ftk::Color4F(0.F, 0.F, 0.F));

            const auto& bgOptions = p.bgOptions->get();
            if (p.doRender)
            {
                p.doRender = false;
                // The player's frames are not changed in place, so one
                // drawn twice here, for the screen and for a scope, is
                // copied to its texture once. Only for these drawings:
                // the renderer is the window's.
                auto videoRender = std::dynamic_pointer_cast<gl::Render>(event.render);
                if (videoRender)
                {
                    videoRender->setVideoReuse(true);
                }
                try
                {
                    // Create the background and foreground buffers.
                    const ftk::Size2I size = g.size();
                    const auto& fgOptions = p.fgOptions->get();
                    ftk::gl::OffscreenBufferOptions offscreenBufferOptions;
                    offscreenBufferOptions.colorFilters.minify = ftk::ImageFilter::Nearest;
                    offscreenBufferOptions.colorFilters.magnify = ftk::ImageFilter::Nearest;
                    if (bgOptions.type != tl::Background::Solid ||
                        bgOptions.outline.enabled)
                    {
                        if (ftk::gl::doCreate(
                            p.bgBuffer,
                            size,
                            ftk::gl::TextureType::RGBA_U8,
                            offscreenBufferOptions))
                        {
                            p.bgBuffer = ftk::gl::OffscreenBuffer::create(
                                size,
                                ftk::gl::TextureType::RGBA_U8,
                                offscreenBufferOptions);
                        }
                    }
                    else
                    {
                        p.bgBuffer.reset();
                    }
                    if (fgOptions.grid.enabled ||
                        fgOptions.centerMarker.enabled ||
                        fgOptions.frameGuide.enabled ||
                        fgOptions.safeAreas.enabled)
                    {
                        if (ftk::gl::doCreate(
                            p.fgBuffer,
                            size,
                            ftk::gl::TextureType::RGBA_U8,
                            offscreenBufferOptions))
                        {
                            p.fgBuffer = ftk::gl::OffscreenBuffer::create(
                                size,
                                ftk::gl::TextureType::RGBA_U8,
                                offscreenBufferOptions);
                        }
                    }
                    else
                    {
                        p.fgBuffer.reset();
                    }

                    // Create the main buffer.
                    offscreenBufferOptions.colorFilters.minify = ftk::ImageFilter::Linear;
                    offscreenBufferOptions.colorFilters.magnify = ftk::ImageFilter::Linear;
                    if (!p.imageOptions->isEmpty())
                    {
                        offscreenBufferOptions.colorFilters = p.imageOptions->getItem(0).imageFilters;
                    }
                    offscreenBufferOptions.depth = ftk::gl::OffscreenDepth::_24;
                    offscreenBufferOptions.stencil = ftk::gl::OffscreenStencil::_8;
                    const ftk::gl::TextureType bufferType = ftk::gl::getRenderableType(
                        ftk::gl::getTextureType(p.colorBuffer->get()));
                    if (ftk::gl::doCreate(
                        p.buffer,
                        size,
                        bufferType,
                        offscreenBufferOptions))
                    {
                        p.buffer = ftk::gl::OffscreenBuffer::create(
                            size,
                            bufferType,
                            offscreenBufferOptions);
                    }

                    // Setup the transforms.
                    const auto pm = ftk::ortho(
                        0.F,
                        static_cast<float>(g.w()),
                        static_cast<float>(g.h()),
                        0.F,
                        -1.F,
                        1.F);
                    const auto& compareOptions = p.compareOptions->get();
                    const auto& displayOptions = p.displayOptions->get();
                    const auto boxes = getBoxes(
                        compareOptions,
                        !displayOptions.empty() ? displayOptions.front().aspectRatio : AspectRatioOptions(),
                        p.videoFrame);
                    const ftk::V2I& viewPos = p.viewPos->get();
                    const double zoom = p.zoom->get();
                    const ftk::M44F vm =
                        ftk::translate(ftk::V3F(viewPos.x, viewPos.y, 0.F)) *
                        ftk::scale(ftk::V3F(zoom, zoom, 1.F));

                    // Setup the state.
                    const ftk::ViewportState viewportState(render);
                    const ftk::ClipRectEnabledState clipRectEnabledState(render);
                    const ftk::ClipRectState clipRectState(render);
                    const ftk::TransformState transformState(render);
                    const ftk::RenderSizeState renderSizeState(render);
                    render->setRenderSize(size);
                    render->setViewport(ftk::Box2I(0, 0, g.w(), g.h()));
                    render->setClipRectEnabled(false);

                    // Draw the main buffer.
                    if (p.buffer)
                    {
                        ftk::gl::OffscreenBufferBinding binding(p.buffer);
                        render->clearViewport(ftk::Color4F(0.F, 0.F, 0.F, 0.F));
                        render->setOCIOOptions(p.ocioOptions->get());
                        render->setOCIOInputResolver(p.ocioInputResolver);
                        render->setLUTOptions(p.lutOptions->get());
                        render->setLook(p.look->get());
                        render->setTransform(pm * vm);
                        render->drawVideo(
                            p.videoFrame,
                            boxes,
                            p.imageOptions->get(),
                            p.displayOptions->get(),
                            compareOptions,
                            p.colorBuffer->get());
                    }

                    // Draw the background buffer.
                    if (p.bgBuffer)
                    {
                        ftk::gl::OffscreenBufferBinding binding(p.bgBuffer);
                        render->clearViewport(ftk::Color4F(0.F, 0.F, 0.F, 0.F));
                        render->setTransform(pm);
                        render->drawBackground(boxes, vm, bgOptions, compareOptions);
                    }

                    // Draw the foreground buffer.
                    if (p.fgBuffer)
                    {
                        ftk::gl::OffscreenBufferBinding binding(p.fgBuffer);
                        render->clearViewport(ftk::Color4F(0.F, 0.F, 0.F, 0.F));
                        render->setTransform(pm);
                        ForegroundOptions fgOptionsTmp = fgOptions;
                        fgOptionsTmp.grid.fontInfo.size *= p.size.displayScale;
                        fgOptionsTmp.grid.textMargin *= p.size.displayScale;
                        render->drawForeground(boxes, vm, fgOptionsTmp, compareOptions);
                    }

                    // Draw the picture for scopes: all of it, whatever
                    // the view, at the size asked for.
                    const ftk::Size2I renderSize = _getRenderSize();
                    if (p.scopeSize.isValid() && renderSize.isValid())
                    {
                        if (ftk::gl::doCreate(
                            p.scopeBuffer,
                            p.scopeSize,
                            bufferType,
                            offscreenBufferOptions))
                        {
                            p.scopeBuffer = ftk::gl::OffscreenBuffer::create(
                                p.scopeSize,
                                bufferType,
                                offscreenBufferOptions);
                        }
                        ftk::gl::OffscreenBufferBinding binding(p.scopeBuffer);
                        render->setRenderSize(p.scopeSize);
                        render->setViewport(ftk::Box2I(0, 0, p.scopeSize.w, p.scopeSize.h));
                        render->clearViewport(ftk::Color4F(0.F, 0.F, 0.F, 0.F));
                        // The whole picture is wanted. While all of it is
                        // in view, and at least half the size asked for
                        // there, it is already drawn: the main buffer is
                        // scaled, which costs next to nothing. Zoomed in
                        // past the viewport's edges, or far out, it is
                        // drawn again, which composes the frame at its own
                        // size a second time.
                        const float x0 = static_cast<float>(viewPos.x);
                        const float y0 = static_cast<float>(viewPos.y);
                        const float x1 = static_cast<float>(viewPos.x + renderSize.w * zoom);
                        const float y1 = static_cast<float>(viewPos.y + renderSize.h * zoom);
                        if (x0 >= 0.F && y0 >= 0.F &&
                            x1 <= g.w() && y1 <= g.h() &&
                            (x1 - x0) >= p.scopeSize.w / 2 &&
                            (y1 - y0) >= p.scopeSize.h / 2)
                        {
                            render->setTransform(
                                ftk::ortho(
                                    0.F,
                                    static_cast<float>(p.scopeSize.w),
                                    static_cast<float>(p.scopeSize.h),
                                    0.F,
                                    -1.F,
                                    1.F) *
                                ftk::scale(ftk::V3F(
                                    p.scopeSize.w / (x1 - x0),
                                    p.scopeSize.h / (y1 - y0),
                                    1.F)) *
                                ftk::translate(ftk::V3F(-x0, -y0, 0.F)));
                            render->drawTexture(
                                p.buffer->getColorID(),
                                ftk::Box2I(0, 0, g.w(), g.h()),
                                true,
                                ftk::Color4F(1.F, 1.F, 1.F),
                                ftk::AlphaBlend::None);
                        }
                        else
                        {
                            render->setTransform(
                                ftk::ortho(
                                    0.F,
                                    static_cast<float>(p.scopeSize.w),
                                    static_cast<float>(p.scopeSize.h),
                                    0.F,
                                    -1.F,
                                    1.F) *
                                ftk::scale(ftk::V3F(
                                    p.scopeSize.w / static_cast<float>(renderSize.w),
                                    p.scopeSize.h / static_cast<float>(renderSize.h),
                                    1.F)));
                            render->drawVideo(
                                p.videoFrame,
                                boxes,
                                p.imageOptions->get(),
                                p.displayOptions->get(),
                                compareOptions,
                                p.colorBuffer->get());
                        }
                        p.scopeRead = true;
                    }
                    else
                    {
                        p.scopeBuffer.reset();
                    }

                    // Draw the picture the levels are set by: all of it,
                    // as far as the levels, in floating point so that it
                    // is not clamped.
                    if (p.levelsSize.isValid() && renderSize.isValid())
                    {
                        const ftk::gl::TextureType levelsType = ftk::gl::getRenderableType(
                            ftk::gl::getTextureType(ftk::ImageType::RGBA_F32));
                        if (ftk::gl::doCreate(
                            p.levelsBuffer,
                            p.levelsSize,
                            levelsType,
                            offscreenBufferOptions))
                        {
                            p.levelsBuffer = ftk::gl::OffscreenBuffer::create(
                                p.levelsSize,
                                levelsType,
                                offscreenBufferOptions);
                        }
                        ftk::gl::OffscreenBufferBinding binding(p.levelsBuffer);
                        render->setRenderSize(p.levelsSize);
                        render->setViewport(ftk::Box2I(0, 0, p.levelsSize.w, p.levelsSize.h));
                        render->clearViewport(ftk::Color4F(0.F, 0.F, 0.F, 0.F));
                        render->setTransform(
                            ftk::ortho(
                                0.F,
                                static_cast<float>(p.levelsSize.w),
                                static_cast<float>(p.levelsSize.h),
                                0.F,
                                -1.F,
                                1.F) *
                            ftk::scale(ftk::V3F(
                                p.levelsSize.w / static_cast<float>(renderSize.w),
                                p.levelsSize.h / static_cast<float>(renderSize.h),
                                1.F)));
                        render->drawVideo(
                            p.videoFrame,
                            boxes,
                            getLevelsImageOptions(p.imageOptions->get()),
                            getLevelsDisplayOptions(p.displayOptions->get()),
                            compareOptions,
                            ftk::ImageType::RGBA_F32);
                        p.levelsRead = true;
                    }
                    else
                    {
                        p.levelsBuffer.reset();
                    }

                    // Draw the pixels the color sample is of, one to one,
                    // with everything the picture is drawn with: what the
                    // view shows of them depends on its zoom and filters,
                    // and below one to one it does not show them all.
                    if (const auto block = getSampleBlock())
                    {
                        const ftk::Size2I sampleSize = block->size();
                        if (ftk::gl::doCreate(
                            p.sampleBuffer,
                            sampleSize,
                            bufferType,
                            offscreenBufferOptions))
                        {
                            p.sampleBuffer = ftk::gl::OffscreenBuffer::create(
                                sampleSize,
                                bufferType,
                                offscreenBufferOptions);
                        }
                        render->setRenderSize(sampleSize);
                        render->setViewport(ftk::Box2I(0, 0, sampleSize.w, sampleSize.h));
                        render->setTransform(
                            ftk::ortho(
                                0.F,
                                static_cast<float>(sampleSize.w),
                                static_cast<float>(sampleSize.h),
                                0.F,
                                -1.F,
                                1.F) *
                            ftk::translate(ftk::V3F(
                                static_cast<float>(-block->min.x),
                                static_cast<float>(-block->min.y),
                                0.F)));
                        {
                            ftk::gl::OffscreenBufferBinding binding(p.sampleBuffer);
                            render->clearViewport(ftk::Color4F(0.F, 0.F, 0.F, 0.F));
                            render->drawVideo(
                                p.videoFrame,
                                boxes,
                                p.imageOptions->get(),
                                p.displayOptions->get(),
                                compareOptions,
                                p.colorBuffer->get());
                        }
                        p.sampleBlock = block;

                        // The same pixels as the scene has them, without
                        // the color management and the display
                        // adjustments, and in floating point so that they
                        // are not clamped. Only when a sample is waited
                        // for: see Private::sceneBuffer.
                        if (Private::Resample::Wait == p.resample)
                        {
                            const ftk::gl::TextureType sceneType = ftk::gl::getRenderableType(
                                ftk::gl::getTextureType(ftk::ImageType::RGBA_F32));
                            if (ftk::gl::doCreate(
                                p.sceneBuffer,
                                sampleSize,
                                sceneType,
                                offscreenBufferOptions))
                            {
                                p.sceneBuffer = ftk::gl::OffscreenBuffer::create(
                                    sampleSize,
                                    sceneType,
                                    offscreenBufferOptions);
                            }
                            render->setOCIOOptions(OCIOOptions());
                            render->setLUTOptions(LUTOptions());
                            render->setLook({});
                            {
                                ftk::gl::OffscreenBufferBinding binding(p.sceneBuffer);
                                render->clearViewport(ftk::Color4F(0.F, 0.F, 0.F, 0.F));
                                render->drawVideo(
                                    p.videoFrame,
                                    boxes,
                                    p.imageOptions->get(),
                                    getSceneDisplayOptions(p.displayOptions->get()),
                                    compareOptions,
                                    ftk::ImageType::RGBA_F32);
                            }
                            render->setOCIOOptions(p.ocioOptions->get());
                            render->setLUTOptions(p.lutOptions->get());
                            render->setLook(p.look->get());
                            p.sceneBlock = block;
                        }
                    }
                    else
                    {
                        p.sampleBuffer.reset();
                        p.sampleBlock.reset();
                        p.sampleBlockAsked.reset();
                        p.sceneBuffer.reset();
                        p.sceneBlock.reset();
                    }
                }
                catch (const std::exception& e)
                {
                    if (auto context = getContext())
                    {
                        context->log("tl::ui::Viewport", e.what(), ftk::LogType::Error);
                    }
                }
                if (videoRender)
                {
                    videoRender->setVideoReuse(false);
                }
            }

            if (p.bgBuffer)
            {
                render->drawTexture(p.bgBuffer->getColorID(), g, true);
            }
            else if (tl::Background::Solid == bgOptions.type)
            {
                // Optimize drawing solid backgrounds.
                render->drawRect(g, bgOptions.solidColor);
            }
            if (p.buffer)
            {
                ftk::AlphaBlend alphaBlend = ftk::AlphaBlend::Straight;
                if (!p.imageOptions->isEmpty() &&
                    p.imageOptions->getItem(0).alphaBlend != ftk::AlphaBlend::None)
                {
                    alphaBlend = p.imageOptions->getItem(0).alphaBlend;
                }
                // A Display P3 picture taken to the window's sRGB as it is
                // drawn there, so the buffer keeps the display's values for
                // the color sample.
                auto glRender = std::dynamic_pointer_cast<gl::Render>(event.render);
                if (glRender && _isDisplayP3())
                {
                    glRender->drawTextureDisplayP3(
                        p.buffer->getColorID(),
                        g,
                        true,
                        alphaBlend);
                }
                else
                {
                    render->drawTexture(
                        p.buffer->getColorID(),
                        g,
                        true,
                        ftk::Color4F(1.F, 1.F, 1.F),
                        alphaBlend);
                }
                // Drawn over the buffer rather than into it, so the buffer
                // keeps the true values for the color sample.
                const auto& clippingWarning = p.fgOptions->get().clippingWarning;
                if (clippingWarning.enabled)
                {
                    const auto& compareOptions = p.compareOptions->get();
                    const auto& displayOptions = p.displayOptions->get();
                    const ftk::V2I& viewPos = p.viewPos->get();
                    const double zoom = p.zoom->get();
                    render->drawClippingWarning(
                        p.buffer->getColorID(),
                        g,
                        true,
                        getBoxes(
                            compareOptions,
                            !displayOptions.empty() ? displayOptions.front().aspectRatio : AspectRatioOptions(),
                            p.videoFrame),
                        ftk::translate(ftk::V3F(viewPos.x, viewPos.y, 0.F)) *
                        ftk::scale(ftk::V3F(zoom, zoom, 1.F)),
                        clippingWarning);
                }
            }
            if (p.fgBuffer)
            {
                render->drawTexture(p.fgBuffer->getColorID(), g, true);
            }

            _drawDataWindows(event);
            _drawMissingIndicators(event);

            if (Private::Resample::Wait == p.resample)
            {
                // This drawing carries the new picture; the next tick
                // reads it.
                p.resample = Private::Resample::Read;
            }
        }

#if defined(TLRENDER_GPU)
        namespace
        {
            class TargetScope
            {
            public:
                TargetScope(
                    const std::shared_ptr<ftk::gpu::Render>& render,
                    const std::shared_ptr<ftk::gpu::OffscreenBuffer>& buffer) :
                    _render(render)
                {
                    _render->pushTarget(buffer);
                }

                ~TargetScope()
                {
                    _render->popTarget();
                }

            private:
                std::shared_ptr<ftk::gpu::Render> _render;
            };
        }

        // What drawEvent() does, with the GPU renderer. The buffers are
        // not bound, they are said: the renderer draws into one for as long
        // as a scope lasts. And their first row is the top one, so nothing
        // is turned over on the way to the window; the callers below still
        // say "mirror", which the renderer takes with OpenGL in mind.
        void Viewport::_drawGPU(const ftk::DrawEvent& event)
        {
            FTK_P();
            auto render = std::dynamic_pointer_cast<IRender>(event.render);
            auto gpuRender = ftk::gpu::getRender(event.render);
            const ftk::Box2I& g = getGeometry();
            render->drawRect(g, ftk::Color4F(0.F, 0.F, 0.F));

            const auto& bgOptions = p.bgOptions->get();
            const auto& compareOptions = p.compareOptions->get();
            const auto& displayOptions = p.displayOptions->get();
            const auto boxes = getBoxes(
                compareOptions,
                !displayOptions.empty() ? displayOptions.front().aspectRatio : AspectRatioOptions(),
                p.videoFrame);
            const ftk::V2I& viewPos = p.viewPos->get();
            const double zoom = p.zoom->get();
            const ftk::M44F vm =
                ftk::translate(ftk::V3F(viewPos.x, viewPos.y, 0.F)) *
                ftk::scale(ftk::V3F(zoom, zoom, 1.F));

            if (p.doRender)
            {
                p.doRender = false;
                try
                {
                    const ftk::Size2I size = g.size();
                    const auto system = gpuRender->getSystem();
                    const auto& fgOptions = p.fgOptions->get();
                    const auto update = [&system, &size](
                        std::shared_ptr<ftk::gpu::OffscreenBuffer>& buffer,
                        ftk::gpu::BufferType type,
                        bool wanted)
                    {
                        if (!wanted || !size.isValid())
                        {
                            buffer.reset();
                        }
                        else if (!buffer || buffer->getSize() != size || buffer->getType() != type)
                        {
                            buffer = ftk::gpu::OffscreenBuffer::create(system, size, type);
                        }
                    };
                    update(
                        p.gpuBgBuffer,
                        ftk::gpu::BufferType::RGBA_U8,
                        bgOptions.type != tl::Background::Solid || bgOptions.outline.enabled);
                    update(
                        p.gpuFgBuffer,
                        ftk::gpu::BufferType::RGBA_U8,
                        fgOptions.grid.enabled ||
                        fgOptions.centerMarker.enabled ||
                        fgOptions.frameGuide.enabled ||
                        fgOptions.safeAreas.enabled);
                    ftk::gpu::BufferType bufferType = ftk::gpu::BufferType::RGBA_F16;
                    switch (p.colorBuffer->get())
                    {
                    case ftk::ImageType::RGBA_U8: bufferType = ftk::gpu::BufferType::RGBA_U8; break;
                    case ftk::ImageType::RGBA_F32: bufferType = ftk::gpu::BufferType::RGBA_F32; break;
                    default: break;
                    }
                    update(p.gpuBuffer, bufferType, true);

                    const auto pm = ftk::ortho(
                        0.F,
                        static_cast<float>(g.w()),
                        static_cast<float>(g.h()),
                        0.F,
                        -1.F,
                        1.F);

                    const ftk::TransformState transformState(render);
                    const ftk::RenderSizeState renderSizeState(render);
                    render->setRenderSize(size);

                    if (p.gpuBuffer)
                    {
                        TargetScope scope(gpuRender, p.gpuBuffer);
                        render->setOCIOOptions(p.ocioOptions->get());
                        render->setOCIOInputResolver(p.ocioInputResolver);
                        render->setLUTOptions(p.lutOptions->get());
                        render->setLook(p.look->get());
                        render->setTransform(pm * vm);
                        render->drawVideo(
                            p.videoFrame,
                            boxes,
                            p.imageOptions->get(),
                            p.displayOptions->get(),
                            compareOptions,
                            p.colorBuffer->get());
                    }
                    if (p.gpuBgBuffer)
                    {
                        TargetScope scope(gpuRender, p.gpuBgBuffer);
                        render->setTransform(pm);
                        render->drawBackground(boxes, vm, bgOptions, compareOptions);
                    }
                    if (p.gpuFgBuffer)
                    {
                        TargetScope scope(gpuRender, p.gpuFgBuffer);
                        render->setTransform(pm);
                        ForegroundOptions fgOptionsTmp = fgOptions;
                        fgOptionsTmp.grid.fontInfo.size *= p.size.displayScale;
                        fgOptionsTmp.grid.textMargin *= p.size.displayScale;
                        render->drawForeground(boxes, vm, fgOptionsTmp, compareOptions);
                    }

                    // The picture for scopes, as with OpenGL.
                    const ftk::Size2I renderSize = _getRenderSize();
                    if (p.scopeSize.isValid() && renderSize.isValid())
                    {
                        if (!p.gpuScopeBuffer ||
                            p.gpuScopeBuffer->getSize() != p.scopeSize ||
                            p.gpuScopeBuffer->getType() != bufferType)
                        {
                            p.gpuScopeBuffer = ftk::gpu::OffscreenBuffer::create(
                                system,
                                p.scopeSize,
                                bufferType);
                        }
                        TargetScope scope(gpuRender, p.gpuScopeBuffer);
                        render->setRenderSize(p.scopeSize);
                        // The whole picture is wanted. While all of it is
                        // in view, and at least half the size asked for
                        // there, it is already drawn: the main buffer is
                        // scaled, which costs next to nothing. Zoomed in
                        // past the viewport's edges, or far out, it is
                        // drawn again, which composes the frame at its own
                        // size a second time.
                        const float x0 = static_cast<float>(viewPos.x);
                        const float y0 = static_cast<float>(viewPos.y);
                        const float x1 = static_cast<float>(viewPos.x + renderSize.w * zoom);
                        const float y1 = static_cast<float>(viewPos.y + renderSize.h * zoom);
                        if (x0 >= 0.F && y0 >= 0.F &&
                            x1 <= g.w() && y1 <= g.h() &&
                            (x1 - x0) >= p.scopeSize.w / 2 &&
                            (y1 - y0) >= p.scopeSize.h / 2)
                        {
                            render->setTransform(
                                ftk::ortho(
                                    0.F,
                                    static_cast<float>(p.scopeSize.w),
                                    static_cast<float>(p.scopeSize.h),
                                    0.F,
                                    -1.F,
                                    1.F) *
                                ftk::scale(ftk::V3F(
                                    p.scopeSize.w / (x1 - x0),
                                    p.scopeSize.h / (y1 - y0),
                                    1.F)) *
                                ftk::translate(ftk::V3F(-x0, -y0, 0.F)));
                            render->drawTexture(
                                p.gpuBuffer->getID(),
                                ftk::Box2I(0, 0, g.w(), g.h()),
                                true,
                                ftk::Color4F(1.F, 1.F, 1.F),
                                ftk::AlphaBlend::None);
                        }
                        else
                        {
                            render->setTransform(
                                ftk::ortho(
                                    0.F,
                                    static_cast<float>(p.scopeSize.w),
                                    static_cast<float>(p.scopeSize.h),
                                    0.F,
                                    -1.F,
                                    1.F) *
                                ftk::scale(ftk::V3F(
                                    p.scopeSize.w / static_cast<float>(renderSize.w),
                                    p.scopeSize.h / static_cast<float>(renderSize.h),
                                    1.F)));
                            render->drawVideo(
                                p.videoFrame,
                                boxes,
                                p.imageOptions->get(),
                                p.displayOptions->get(),
                                compareOptions,
                                p.colorBuffer->get());
                        }
                        p.scopeRead = true;
                    }
                    else
                    {
                        p.gpuScopeBuffer.reset();
                    }

                    // The picture the levels are set by, as with OpenGL.
                    if (p.levelsSize.isValid() && renderSize.isValid())
                    {
                        const ftk::gpu::BufferType levelsType = ftk::gpu::BufferType::RGBA_F32;
                        if (!p.gpuLevelsBuffer ||
                            p.gpuLevelsBuffer->getSize() != p.levelsSize ||
                            p.gpuLevelsBuffer->getType() != levelsType)
                        {
                            p.gpuLevelsBuffer = ftk::gpu::OffscreenBuffer::create(
                                system,
                                p.levelsSize,
                                levelsType);
                        }
                        TargetScope scope(gpuRender, p.gpuLevelsBuffer);
                        render->setRenderSize(p.levelsSize);
                        render->setTransform(
                            ftk::ortho(
                                0.F,
                                static_cast<float>(p.levelsSize.w),
                                static_cast<float>(p.levelsSize.h),
                                0.F,
                                -1.F,
                                1.F) *
                            ftk::scale(ftk::V3F(
                                p.levelsSize.w / static_cast<float>(renderSize.w),
                                p.levelsSize.h / static_cast<float>(renderSize.h),
                                1.F)));
                        render->drawVideo(
                            p.videoFrame,
                            boxes,
                            getLevelsImageOptions(p.imageOptions->get()),
                            getLevelsDisplayOptions(p.displayOptions->get()),
                            compareOptions,
                            ftk::ImageType::RGBA_F32);
                        p.levelsRead = true;
                    }
                    else
                    {
                        p.gpuLevelsBuffer.reset();
                    }

                    // The pixels the color sample is of, as with OpenGL.
                    if (const auto block = getSampleBlock())
                    {
                        const ftk::Size2I sampleSize = block->size();
                        if (!p.gpuSampleBuffer ||
                            p.gpuSampleBuffer->getSize() != sampleSize ||
                            p.gpuSampleBuffer->getType() != bufferType)
                        {
                            p.gpuSampleBuffer = ftk::gpu::OffscreenBuffer::create(
                                system,
                                sampleSize,
                                bufferType);
                        }
                        const ftk::M44F sampleTransform =
                            ftk::ortho(
                                0.F,
                                static_cast<float>(sampleSize.w),
                                static_cast<float>(sampleSize.h),
                                0.F,
                                -1.F,
                                1.F) *
                            ftk::translate(ftk::V3F(
                                static_cast<float>(-block->min.x),
                                static_cast<float>(-block->min.y),
                                0.F));
                        {
                            TargetScope scope(gpuRender, p.gpuSampleBuffer);
                            render->setRenderSize(sampleSize);
                            render->setTransform(sampleTransform);
                            render->drawVideo(
                                p.videoFrame,
                                boxes,
                                p.imageOptions->get(),
                                p.displayOptions->get(),
                                compareOptions,
                                p.colorBuffer->get());
                        }
                        p.sampleBlock = block;

                        // The same pixels as the scene has them, as with
                        // OpenGL.
                        if (Private::Resample::Wait == p.resample)
                        {
                            const ftk::gpu::BufferType sceneType = ftk::gpu::BufferType::RGBA_F32;
                            if (!p.gpuSceneBuffer ||
                                p.gpuSceneBuffer->getSize() != sampleSize ||
                                p.gpuSceneBuffer->getType() != sceneType)
                            {
                                p.gpuSceneBuffer = ftk::gpu::OffscreenBuffer::create(
                                    system,
                                    sampleSize,
                                    sceneType);
                            }
                            render->setOCIOOptions(OCIOOptions());
                            render->setLUTOptions(LUTOptions());
                            render->setLook({});
                            {
                                TargetScope scope(gpuRender, p.gpuSceneBuffer);
                                render->setRenderSize(sampleSize);
                                render->setTransform(sampleTransform);
                                render->drawVideo(
                                    p.videoFrame,
                                    boxes,
                                    p.imageOptions->get(),
                                    getSceneDisplayOptions(p.displayOptions->get()),
                                    compareOptions,
                                    ftk::ImageType::RGBA_F32);
                            }
                            render->setOCIOOptions(p.ocioOptions->get());
                            render->setLUTOptions(p.lutOptions->get());
                            render->setLook(p.look->get());
                            p.sceneBlock = block;
                        }
                    }
                    else
                    {
                        p.gpuSampleBuffer.reset();
                        p.gpuSceneBuffer.reset();
                        p.sampleBlock.reset();
                        p.sampleBlockAsked.reset();
                        p.sceneBlock.reset();
                    }
                }
                catch (const std::exception& e)
                {
                    if (auto context = getContext())
                    {
                        context->log("tl::ui::Viewport", e.what(), ftk::LogType::Error);
                    }
                }
            }

            if (p.gpuBgBuffer)
            {
                render->drawTexture(p.gpuBgBuffer->getID(), g, true);
            }
            else if (tl::Background::Solid == bgOptions.type)
            {
                render->drawRect(g, bgOptions.solidColor);
            }
            if (p.gpuBuffer)
            {
                ftk::AlphaBlend alphaBlend = ftk::AlphaBlend::Straight;
                if (!p.imageOptions->isEmpty() &&
                    p.imageOptions->getItem(0).alphaBlend != ftk::AlphaBlend::None)
                {
                    alphaBlend = p.imageOptions->getItem(0).alphaBlend;
                }
                // A picture encoded for an HDR display is taken into what
                // the window holds as it is drawn there, so that the buffer
                // keeps the picture's own values for the color sample. The
                // window says what its white is where the system says.
                // A Display P3 picture is taken into the window's extended
                // sRGB the same way, its colors past sRGB's kept.
                auto gpuVideoRender = std::dynamic_pointer_cast<gpu::Render>(event.render);
                const bool displayP3 = _isDisplayP3();
                if (gpuVideoRender && (HDR_EOTF::SDR != p.hdrTransfer || displayP3))
                {
                    const float whiteNits = getWhiteNits(getWindow(), p.hdrWhite);
                    gpuVideoRender->drawTextureHDR(
                        p.gpuBuffer->getID(),
                        g,
                        true,
                        alphaBlend,
                        p.hdrTransfer,
                        whiteNits,
                        displayP3);
                }
                else
                {
                    render->drawTexture(
                        p.gpuBuffer->getID(),
                        g,
                        true,
                        ftk::Color4F(1.F, 1.F, 1.F),
                        alphaBlend);
                }
                const auto& clippingWarning = p.fgOptions->get().clippingWarning;
                if (clippingWarning.enabled)
                {
                    render->drawClippingWarning(
                        p.gpuBuffer->getID(),
                        g,
                        true,
                        boxes,
                        vm,
                        clippingWarning);
                }
            }
            if (p.gpuFgBuffer)
            {
                render->drawTexture(p.gpuFgBuffer->getID(), g, true);
            }

            _drawDataWindows(event);
            _drawMissingIndicators(event);

            if (Private::Resample::Wait == p.resample)
            {
                p.resample = Private::Resample::Read;
            }
        }
#else // TLRENDER_GPU
        void Viewport::_drawGPU(const ftk::DrawEvent&)
        {}
#endif // TLRENDER_GPU

        void Viewport::_drawDataWindows(const ftk::DrawEvent& event)
        {
            FTK_P();
            const auto& options = p.fgOptions->get().dataWindow;
            if (!options.enabled || p.videoFrame.empty())
            {
                return;
            }

            // Drawn here, in the widget's own coordinates, rather than into
            // the foreground buffer: the data window can reach outside the
            // picture, and the outline is drawn where it reaches.
            const ftk::Box2I& g = getGeometry();
            const CompareOptions& compareOptions = p.compareOptions->get();
            const auto& displayOptions = p.displayOptions->get();
            const auto boxes = getBoxes(
                compareOptions,
                !displayOptions.empty() ?
                    displayOptions.front().aspectRatio :
                    AspectRatioOptions(),
                p.videoFrame);
            const ftk::V2I& viewPos = p.viewPos->get();
            const double zoom = p.zoom->get();

            // The pictures that are seen whole: A alone when B is drawn
            // over it or into it, as the foreground is.
            size_t start = 0;
            size_t end = std::min(boxes.size(), p.videoFrame.size());
            switch (compareOptions.compare)
            {
            case Compare::None:
            case Compare::Wipe:
            case Compare::Butterfly:
            case Compare::Overlay:
            case Compare::Difference:
                end = std::min(end, static_cast<size_t>(1));
                break;
            case Compare::B:
                start = 1;
                end = std::min(end, static_cast<size_t>(2));
                break;
            default: break;
            }

            std::vector<ftk::Box2F> rects;
            for (size_t i = start; i < end; ++i)
            {
                const auto& layers = p.videoFrame[i].layers;
                if (layers.empty() || !layers.front().image)
                {
                    continue;
                }
                ftk::Box2I dataWindow;
                ftk::Box2I displayWindow;
                if (!getDataWindow(
                    layers.front().image->getTags(),
                    dataWindow,
                    displayWindow) ||
                    !dataWindow.isValid() ||
                    displayWindow.w() <= 0 ||
                    displayWindow.h() <= 0)
                {
                    continue;
                }

                // The data window as fractions of the display window, which
                // is the picture: the box takes in the pixel aspect ratio.
                float x0 = (dataWindow.min.x - displayWindow.min.x) /
                    static_cast<float>(displayWindow.w());
                float x1 = (dataWindow.max.x + 1 - displayWindow.min.x) /
                    static_cast<float>(displayWindow.w());
                float y0 = (dataWindow.min.y - displayWindow.min.y) /
                    static_cast<float>(displayWindow.h());
                float y1 = (dataWindow.max.y + 1 - displayWindow.min.y) /
                    static_cast<float>(displayWindow.h());
                const DisplayOptions& display =
                    i < displayOptions.size() ? displayOptions[i] :
                    !displayOptions.empty() ? displayOptions.front() :
                    DisplayOptions();
                if (display.mirror.x)
                {
                    std::swap(x0, x1);
                    x0 = 1.F - x0;
                    x1 = 1.F - x1;
                }
                if (display.mirror.y)
                {
                    std::swap(y0, y1);
                    y0 = 1.F - y0;
                    y1 = 1.F - y1;
                }

                const ftk::Box2I& box = boxes[i];
                const float bx = g.min.x + viewPos.x + box.min.x * zoom;
                const float by = g.min.y + viewPos.y + box.min.y * zoom;
                const float bw = box.w() * zoom;
                const float bh = box.h() * zoom;
                const ftk::Box2F outline(
                    bx + x0 * bw,
                    by + y0 * bh,
                    (x1 - x0) * bw,
                    (y1 - y0) * bh);

                // Inside the edge, as the frame guide's is.
                const float w = std::min(
                    static_cast<float>(std::max(1, options.lineWidth)),
                    std::min(outline.w(), outline.h()) / 2.F);
                if (w <= 0.F)
                {
                    continue;
                }
                rects.push_back(ftk::Box2F(outline.x(), outline.y(), outline.w(), w));
                rects.push_back(ftk::Box2F(outline.x(), outline.y() + outline.h() - w, outline.w(), w));
                rects.push_back(ftk::Box2F(outline.x(), outline.y() + w, w, outline.h() - w * 2.F));
                rects.push_back(ftk::Box2F(outline.x() + outline.w() - w, outline.y() + w, w, outline.h() - w * 2.F));
            }
            if (!rects.empty())
            {
                // Clipped to the viewport: a data window can reach far
                // outside the picture, and a widget's own drawing is not
                // clipped, only its children's (IWidget::setClipChildren()).
                const bool clipRectEnabledPrev = event.render->getClipRectEnabled();
                const ftk::Box2I clipRectPrev = event.render->getClipRect();
                event.render->setClipRectEnabled(true);
                event.render->setClipRect(clipRectEnabledPrev ? ftk::intersect(g, clipRectPrev) : g);
                event.render->drawRects(rects, options.color);
                event.render->setClipRectEnabled(clipRectEnabledPrev);
                event.render->setClipRect(clipRectPrev);
            }
        }

        void Viewport::_drawMissingIndicators(const ftk::DrawEvent& event)
        {
            FTK_P();
            const auto& indicator = p.fgOptions->get().missingIndicator;
            if (!indicator.enabled || p.videoFrame.empty())
            {
                return;
            }

            // Drawn here rather than into the foreground buffer so that it is
            // in the widget's own coordinates: clamping to the part of the
            // image that is on screen is what keeps it visible when the view
            // is zoomed inside the picture.
            const ftk::Box2I& g = getGeometry();
            const auto boxes = getBoxes(
                p.compareOptions->get(),
                !p.displayOptions->get().empty() ?
                    p.displayOptions->get().front().aspectRatio :
                    AspectRatioOptions(),
                p.videoFrame);
            const ftk::V2I& viewPos = p.viewPos->get();
            const double zoom = p.zoom->get();

            const Compare compare = p.compareOptions->get().compare;
            for (size_t i = 0; i < boxes.size() && i < p.videoFrame.size(); ++i)
            {
                // Only over a picture that is shown: B's missing frame, with
                // A alone on screen, is not A's.
                if (!isShown(compare, i))
                {
                    continue;
                }

                // Any layer standing in makes the picture a stand-in: what is
                // on screen is not what was asked for either way.
                bool missing = false;
                for (const auto& layer : p.videoFrame[i].layers)
                {
                    missing |= layer.missing;
                }
                if (!missing)
                {
                    continue;
                }

                const ftk::Box2I& box = boxes[i];
                const ftk::Box2I image(
                    g.min.x + viewPos.x + static_cast<int>(box.min.x * zoom),
                    g.min.y + viewPos.y + static_cast<int>(box.min.y * zoom),
                    static_cast<int>(box.w() * zoom),
                    static_cast<int>(box.h() * zoom));
                const ftk::Box2I visible = ftk::intersect(image, g);
                if (!visible.isValid())
                {
                    continue;
                }

                // A cross over what can be seen of the picture. Drawn as
                // two quads rather than lines so the width is in pixels
                // whatever the shape of the box.
                const float w = std::max(1, indicator.width) / 2.F;
                const ftk::V2F corners[2][2] =
                {
                    {
                        ftk::V2F(visible.min.x, visible.min.y),
                        ftk::V2F(visible.max.x + 1, visible.max.y + 1)
                    },
                    {
                        ftk::V2F(visible.min.x, visible.max.y + 1),
                        ftk::V2F(visible.max.x + 1, visible.min.y)
                    }
                };
                ftk::TriMesh2F mesh;
                for (const auto& diagonal : corners)
                {
                    const ftk::V2F d(
                        diagonal[1].x - diagonal[0].x,
                        diagonal[1].y - diagonal[0].y);
                    const float length = std::sqrt(d.x * d.x + d.y * d.y);
                    if (length <= 0.F)
                    {
                        continue;
                    }
                    // Across the line, so the quad has the given thickness.
                    const ftk::V2F n(-d.y / length * w, d.x / length * w);
                    const size_t v = mesh.v.size();
                    mesh.v.push_back(ftk::V2F(
                        diagonal[0].x + n.x, diagonal[0].y + n.y));
                    mesh.v.push_back(ftk::V2F(
                        diagonal[1].x + n.x, diagonal[1].y + n.y));
                    mesh.v.push_back(ftk::V2F(
                        diagonal[1].x - n.x, diagonal[1].y - n.y));
                    mesh.v.push_back(ftk::V2F(
                        diagonal[0].x - n.x, diagonal[0].y - n.y));
                    // Vertex indices are one based.
                    mesh.triangles.push_back({
                        ftk::Vertex2(v + 1),
                        ftk::Vertex2(v + 2),
                        ftk::Vertex2(v + 3) });
                    mesh.triangles.push_back({
                        ftk::Vertex2(v + 1),
                        ftk::Vertex2(v + 3),
                        ftk::Vertex2(v + 4) });
                }
                if (!mesh.triangles.empty())
                {
                    event.render->drawMesh(mesh, indicator.color);
                }
            }
        }

        void Viewport::mouseEnterEvent(ftk::MouseEnterEvent& event)
        {
            FTK_P();
            if (p.inputEnabled)
            {
                event.accept = true;
                p.mouse.inside = true;
                p.mouse.pos = toViewportPos(event.pos);
            }
        }

        void Viewport::mouseLeaveEvent()
        {
            FTK_P();
            p.mouse.inside = false;
        }

        void Viewport::mouseMoveEvent(ftk::MouseMoveEvent& event)
        {
            FTK_P();
            if (p.inputEnabled)
            {
                event.accept = true;

                p.mouse.pos = toViewportPos(event.pos);

                switch (p.mouse.mode)
                {
                case Private::MouseMode::View:
                {
                    const ftk::V2I viewPos = p.mouse.viewPos + (p.mouse.pos - p.mouse.press);
                    const double zoom = p.zoom->get();
                    const std::pair<ftk::V2I, double> pair(viewPos, zoom);
                    if (pair != p.viewPosZoom->get())
                    {
                        setFrameView(false);
                    }
                    if (p.viewPosZoom->setIfChanged(std::make_pair(viewPos, zoom)))
                    {
                        p.viewPos->setIfChanged(viewPos);
                        p.zoom->setIfChanged(zoom);
                        p.doRender = true;
                        setDrawUpdate();
                        _sampleFollowView();
                    }
                    break;
                }
                case Private::MouseMode::Picker:
                    p.picked = true;
                    p.sampleRenderPos = toRenderPos(p.mouse.pos);
                    if (p.samplePos->setIfChanged(p.mouse.pos))
                    {
                        _sampleUpdate();
                    }
                    break;
                case Private::MouseMode::Wipe:
                {
                    // Across the first box, as the wipe is drawn.
                    const auto& displayOptions = p.displayOptions->get();
                    const AspectRatioOptions aspectRatio =
                        !displayOptions.empty() ?
                        displayOptions.front().aspectRatio :
                        AspectRatioOptions();
                    CompareOptions compareOptions = p.compareOptions->get();
                    const auto boxes = getBoxes(compareOptions, aspectRatio, p.videoFrame);
                    if (!boxes.empty())
                    {
                        const ftk::V2I& viewPos = p.viewPos->get();
                        const double zoom = p.zoom->get();
                        compareOptions.wipeCenter = getWipeCenter(
                            ftk::V2F(
                                (p.mouse.pos.x - viewPos.x) / zoom,
                                (p.mouse.pos.y - viewPos.y) / zoom),
                            boxes.front());
                        if (p.compareOptions->setIfChanged(compareOptions))
                        {
                            p.doRender = true;
                            setDrawUpdate();
                        }
                    }
                    break;
                }
                default: break;
                }
            }
        }

        void Viewport::mousePressEvent(ftk::MouseClickEvent& event)
        {
            FTK_P();
            if (p.inputEnabled)
            {
                p.mouse.pos = toViewportPos(event.pos);
                p.mouse.press = p.mouse.pos;

                if (p.panBinding.first == event.button &&
                    ftk::checkKeyModifier(p.panBinding.second, event.modifiers))
                {
                    p.mouse.mode = Private::MouseMode::View;
                    p.mouse.viewPos = p.viewPos->get();
                }
                else if (p.wipeBinding.first == event.button &&
                    ftk::checkKeyModifier(p.wipeBinding.second, event.modifiers))
                {
                    p.mouse.mode = Private::MouseMode::Wipe;
                }
                else if (p.pickBinding.first == event.button &&
                    ftk::checkKeyModifier(p.pickBinding.second, event.modifiers))
                {
                    p.mouse.mode = Private::MouseMode::Picker;
                    p.picked = true;
                    p.sampleRenderPos = toRenderPos(p.mouse.pos);
                    if (p.samplePos->setIfChanged(p.mouse.pos))
                    {
                        _sampleUpdate();
                    }
                }
                else
                {
                    p.mouse.mode = Private::MouseMode::None;
                }

                // Only claim the button when it is bound to something.
                // Accepting a button we do nothing with would deny it to
                // everything else, including a context menu. Derived
                // classes with their own bindings accept in addition.
                if (p.mouse.mode != Private::MouseMode::None)
                {
                    event.accept = true;
                    takeKeyFocus();
                }
            }
        }

        void Viewport::mouseReleaseEvent(ftk::MouseClickEvent& event)
        {
            FTK_P();
            event.accept = true;
            if (Private::MouseMode::View == p.mouse.mode && event.cancel)
            {
                // The first finger of a gesture was not panning.
                setViewPosAndZoom(p.mouse.viewPos, p.zoom->get());
            }
            p.mouse.mode = Private::MouseMode::None;
        }

        void Viewport::scrollEvent(ftk::ScrollEvent& event)
        {
            FTK_P();
            if (p.inputEnabled)
            {
                // macOS turns a Shift+wheel sideways itself, delivering the
                // delta on x with y zero -- so an action bound to Shift
                // takes that axis. Without Shift a sideways delta is a
                // tilt wheel, which is left alone: taken as the wheel it
                // zoomed the view.
                const bool shift = event.modifiers &
                    static_cast<int>(ftk::KeyModifier::Shift);
                const float delta =
                    event.value.y != 0.F ? event.value.y :
                    shift ? event.value.x : 0.F;

                // Zoom is checked first, so it wins when both actions are
                // bound to the same modifier.
                if (0.F == delta)
                {
                }
                else if (ftk::checkKeyModifier(p.wheelZoomBinding, event.modifiers))
                {
                    event.accept = true;

                    p.mouse.pos = toViewportPos(event.pos);

                    const double zoom = p.zoom->get();
                    const double newZoom =
                        delta > 0 ?
                        zoom * p.mouseWheelScale :
                        zoom / p.mouseWheelScale;
                    setZoom(newZoom, p.mouse.pos);
                }
                else if (ftk::checkKeyModifier(p.wheelScrubBinding, event.modifiers))
                {
                    event.accept = true;

                    if (p.player)
                    {
                        const OTIO_NS::RationalTime t = p.player->getCurrentTime();
                        p.player->seek(t + OTIO_NS::RationalTime(delta, t.rate()));
                    }
                }
            }
        }

        void Viewport::gestureEvent(ftk::GestureEvent& event)
        {
            FTK_P();
            if (p.inputEnabled)
            {
                event.accept = true;

                // Two fingers drag the view and pinch the zoom around the
                // point between them. Worked in fractions of a pixel, with
                // what is left over from rounding carried to the next event,
                // or fingers moving slowly would move nothing.
                const ftk::V2I& viewPos = p.viewPos->get();
                if (viewPos != p.gestureViewPos)
                {
                    // The view was moved some other way since: what was
                    // left over belongs to a position it is no longer at.
                    p.gestureRemainder = ftk::V2F();
                }
                const double zoom = p.zoom->get();
                const double zoomNew = ftk::clamp(
                    zoom * event.zoom,
                    p.zoomRange.min(),
                    p.zoomRange.max());
                const double s = zoomNew / zoom;
                const ftk::V2I focus = toViewportPos(event.pos);
                const ftk::V2F pos(
                    focus.x + (viewPos.x + p.gestureRemainder.x + event.pan.x - focus.x) * s,
                    focus.y + (viewPos.y + p.gestureRemainder.y + event.pan.y - focus.y) * s);
                const ftk::V2I posI(std::round(pos.x), std::round(pos.y));
                p.gestureRemainder = ftk::V2F(pos.x - posI.x, pos.y - posI.y);
                p.gestureViewPos = posI;
                setViewPosAndZoom(posI, zoomNew);
            }
        }

        void Viewport::keyReleaseEvent(ftk::KeyEvent& event)
        {
            event.accept = true;
        }

        bool Viewport::_isMouseInside() const
        {
            return _p->mouse.inside;
        }

        const ftk::V2I& Viewport::_getMousePressPos() const
        {
            return _p->mouse.press;
        }

        ftk::Size2I Viewport::_getRenderSize() const
        {
            FTK_P();
            const auto& displayOptions = p.displayOptions->get();
            return tl::getRenderSize(
                p.compareOptions->get(),
                !displayOptions.empty() ? displayOptions.front().aspectRatio : AspectRatioOptions(),
                p.videoFrame);
        }

        const ftk::Size2I& Viewport::getScopeSize() const
        {
            return _p->scopeSize;
        }

        void Viewport::setScopeSize(const ftk::Size2I& value)
        {
            FTK_P();
            if (value == p.scopeSize)
                return;
            p.scopeSize = value;
            if (!p.scopeSize.isValid())
            {
                p.scopeRead = false;
                p.scopePicture->setIfChanged(nullptr);
            }
            p.doRender = true;
            setDrawUpdate();
        }

        std::shared_ptr<ftk::IObservable<std::shared_ptr<ftk::Image> > > Viewport::observeScopePicture() const
        {
            return _p->scopePicture;
        }

        const ftk::Size2I& Viewport::getLevelsPictureSize() const
        {
            return _p->levelsSize;
        }

        void Viewport::setLevelsPictureSize(const ftk::Size2I& value)
        {
            FTK_P();
            if (value == p.levelsSize)
                return;
            p.levelsSize = value;
            if (!p.levelsSize.isValid())
            {
                p.levelsRead = false;
                p.levelsPicture->setIfChanged(nullptr);
            }
            p.doRender = true;
            setDrawUpdate();
        }

        std::shared_ptr<ftk::IObservable<std::shared_ptr<ftk::Image> > > Viewport::observeLevelsPicture() const
        {
            return _p->levelsPicture;
        }

        void Viewport::_levelsRead()
        {
            FTK_P();
            const ftk::ImageInfo info(p.levelsSize, ftk::ImageType::RGBA_F32);
            std::shared_ptr<ftk::Image> picture;
            try
            {
#if defined(TLRENDER_GPU)
                if (p.gpuLevelsBuffer)
                {
                    if (p.gpuLevelsBuffer->getSize() == info.size)
                    {
                        picture = p.gpuLevelsBuffer->read(info);
                    }
                }
                else
#endif // TLRENDER_GPU
                if (p.levelsBuffer && p.levelsBuffer->getSize() == info.size)
                {
                    picture = p.levelsBuffer->read(info);
                }
            }
            catch (const std::exception& e)
            {
                if (auto context = getContext())
                {
                    context->log("tl::ui::Viewport", e.what(), ftk::LogType::Error);
                }
            }
            p.levelsPicture->setAlways(picture);
        }

        void Viewport::_scopeRead()
        {
            FTK_P();
            const ftk::ImageInfo info(
                p.scopeSize,
                ftk::ImageType::RGBA_U8 == p.colorBuffer->get() ?
                    ftk::ImageType::RGBA_U8 :
                    ftk::ImageType::RGBA_F32);
            std::shared_ptr<ftk::Image> picture;
            try
            {
#if defined(TLRENDER_GPU)
                if (p.gpuScopeBuffer)
                {
                    if (p.gpuScopeBuffer->getSize() == info.size)
                    {
                        picture = p.gpuScopeBuffer->read(info);
                    }
                }
                else
#endif // TLRENDER_GPU
                if (p.scopeBuffer && p.scopeBuffer->getSize() == info.size)
                {
                    picture = p.scopeBuffer->read(info);
                }
            }
            catch (const std::exception& e)
            {
                if (auto context = getContext())
                {
                    context->log("tl::ui::Viewport", e.what(), ftk::LogType::Error);
                }
            }
            p.scopePicture->setAlways(picture);
        }

        ftk::V2I Viewport::_getViewportCenter() const
        {
            const ftk::Box2I& g = getGeometry();
            return ftk::V2I(g.w() / 2, g.h() / 2);
        }

        void Viewport::_frameView()
        {
            FTK_P();
            ftk::V2I viewPos;
            double zoom = 1.0;
            const ftk::Size2I renderSize = _getRenderSize();
            if (renderSize.isValid())
            {
                const ftk::Box2I& g = getGeometry();
                const ftk::Size2I viewportSize = g.size();
                zoom = viewportSize.w / static_cast<double>(renderSize.w);
                if (zoom * renderSize.h > viewportSize.h)
                {
                    zoom = viewportSize.h / static_cast<double>(renderSize.h);
                }
                viewPos = ftk::V2I(
                    viewportSize.w / 2.F - renderSize.w / 2 * zoom,
                    viewportSize.h / 2.F - renderSize.h / 2 * zoom);
            }
            if (p.viewPosZoom->setIfChanged(std::make_pair(viewPos, zoom)))
            {
                p.viewPos->setIfChanged(viewPos);
                p.zoom->setIfChanged(zoom);
                _sampleFollowView();
            }
        }

        void Viewport::_updateFrameView()
        {
            FTK_P();
            // The framed position and zoom are worked out when the viewport
            // draws, so before the first draw with an image (a command run
            // at startup, for example) they are still the defaults.
            if (p.frameView->get() &&
                _getRenderSize().isValid() &&
                getGeometry().isValid())
            {
                _frameView();
            }
        }

    }
}
