// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/UI/TimelineItemPrivate.h>

#include <tlRender/Timeline/IRender.h>
#include <tlRender/Timeline/OTIOVersion.h>
#include <tlRender/Timeline/Util.h>

#include <ftk/UI/DrawUtil.h>
#include <ftk/UI/ScreenshotTag.h>
#include <ftk/UI/ScrollArea.h>
#include <ftk/Core/Context.h>
#include <ftk/Core/Format.h>
#include <ftk/Core/RenderUtil.h>

#include <opentimelineio/clip.h>
#include <opentimelineio/gap.h>

#include <algorithm>
#include <chrono>
#include <cmath>

namespace tl
{
    namespace ui
    {
        namespace
        {
            //! Add a rectangle to a mesh, optionally with a color of its own.
            //! Batching the item rectangles this way turns a draw call per item
            //! into one draw call for the whole timeline.
            void addRect(
                ftk::TriMesh2F& mesh,
                const ftk::Box2I& box,
                const ftk::Color4F* color = nullptr)
            {
                const size_t v = mesh.v.size();
                mesh.v.emplace_back(ftk::V2F(box.min.x, box.min.y));
                mesh.v.emplace_back(ftk::V2F(box.max.x + 1, box.min.y));
                mesh.v.emplace_back(ftk::V2F(box.max.x + 1, box.max.y + 1));
                mesh.v.emplace_back(ftk::V2F(box.min.x, box.max.y + 1));
                size_t c = 0;
                if (color)
                {
                    mesh.c.emplace_back(color->r, color->g, color->b, color->a);
                    c = mesh.c.size();
                }
                mesh.triangles.push_back({
                    ftk::Vertex2(v + 1, 0, c),
                    ftk::Vertex2(v + 3, 0, c),
                    ftk::Vertex2(v + 2, 0, c) });
                mesh.triangles.push_back({
                    ftk::Vertex2(v + 3, 0, c),
                    ftk::Vertex2(v + 1, 0, c),
                    ftk::Vertex2(v + 4, 0, c) });
            }

            //! Append a mesh, moving it into place. Waveforms arrive as meshes
            //! in their own space; folding them into one mesh keeps a track of
            //! audio to a single draw call.
            void addMesh(
                ftk::TriMesh2F& mesh,
                const ftk::TriMesh2F& value,
                const ftk::V2F& pos,
                float scaleX = 1.F)
            {
                const size_t v = mesh.v.size();
                mesh.v.reserve(mesh.v.size() + value.v.size());
                for (const auto& i : value.v)
                {
                    mesh.v.emplace_back(i.x * scaleX + pos.x, i.y + pos.y);
                }
                mesh.triangles.reserve(mesh.triangles.size() + value.triangles.size());
                for (const auto& i : value.triangles)
                {
                    mesh.triangles.push_back({
                        ftk::Vertex2(i.v[0].v + v),
                        ftk::Vertex2(i.v[1].v + v),
                        ftk::Vertex2(i.v[2].v + v) });
                }
            }

            //! Add the outline of a rectangle to a mesh, in a color of its
            //! own. Folded into the mesh rather than drawn on its own so that
            //! any number of marked items is still one draw call.
            //!
            //! Square: the outline sits inside an item that is square, so a
            //! rounded one leaves a wedge of the item showing past the curve,
            //! which over a thumbnail reads as a stray mark.
            void addOutline(
                ftk::TriMesh2F& mesh,
                const ftk::Box2I& box,
                int width,
                const ftk::Color4F& color)
            {
                if (box.w() <= 0 || box.h() <= 0)
                    return;
                const int w = std::min(width, std::min(box.w(), box.h()));
                const ftk::TriMesh2F border = ftk::border(box, w, 0);

                const size_t v = mesh.v.size();
                mesh.c.emplace_back(color.r, color.g, color.b, color.a);
                const size_t c = mesh.c.size();
                mesh.v.insert(mesh.v.end(), border.v.begin(), border.v.end());
                mesh.triangles.reserve(
                    mesh.triangles.size() + border.triangles.size());
                for (const auto& t : border.triangles)
                {
                    mesh.triangles.push_back({
                        ftk::Vertex2(t.v[0].v + v, 0, c),
                        ftk::Vertex2(t.v[1].v + v, 0, c),
                        ftk::Vertex2(t.v[2].v + v, 0, c) });
                }
            }

            void clearMesh(ftk::TriMesh2F& mesh)
            {
                mesh.v.clear();
                mesh.c.clear();
                mesh.triangles.clear();
            }

            //! How far a thumbnail or a waveform has faded in, from when it
            //! came, easing out; one that has is forgotten.
            float getFade(
                std::map<OTIO_NS::RationalTime, std::chrono::steady_clock::time_point>& fades,
                const OTIO_NS::RationalTime& time,
                float seconds,
                const std::chrono::steady_clock::time_point& now,
                bool& fading)
            {
                const auto i = fades.find(time);
                if (i == fades.end())
                    return 1.F;
                const float v = seconds > 0.F ?
                    std::chrono::duration<float>(now - i->second).count() / seconds :
                    1.F;
                if (v >= 1.F)
                {
                    fades.erase(i);
                    return 1.F;
                }
                fading = true;
                return 1.F - (1.F - v) * (1.F - v);
            }
        }

        TimelineItem::Private::Range TimelineItem::Private::getRange(
            const std::vector<Item>& items,
            int x0,
            int x1)
        {
            Range out;
            const auto begin = std::lower_bound(
                items.begin(),
                items.end(),
                x0,
                [](const Item& item, int x) { return item.x + item.w < x; });
            const auto end = std::upper_bound(
                begin,
                items.end(),
                x1,
                [](int x, const Item& item) { return x < item.x; });
            out.begin = begin - items.begin();
            out.end = end - items.begin();
            return out;
        }

        ftk::Color4F TimelineItem::Private::getColor(
            const Item& item,
            const DisplayOptions& displayOptions,
            bool enabled)
        {
            ftk::Color4F out = item.defaultColor;
            if (displayOptions.clipColors && item.otioColor.has_value())
            {
                out = item.otioColor.value();
            }
            return enabled ? out : ftk::greyscale(out);
        }

        void TimelineItem::Private::itemColorsUpdate()
        {
            for (auto& track : tracks)
            {
                const auto trackColors = itemColors.find(track.index);
                for (auto& item : track.items)
                {
                    item.markerColor.reset();
                    if (trackColors != itemColors.end())
                    {
                        // Compared in seconds with a little room rather than
                        // looked up: one instant on a track of mixed rates is
                        // written differently depending on which clip's rate
                        // it was taken from -- 71.94 at 23.98 and 90 at 30 are
                        // both three seconds -- and at a rate that is not a
                        // whole number neither is exactly the other.
                        const double t =
                            item.timeRange.start_time().rescaled_to(1.0).value();
                        for (const auto& i : trackColors->second)
                        {
                            if (std::abs(
                                i.first.rescaled_to(1.0).value() - t) < 1e-6)
                            {
                                item.markerColor = i.second;
                                break;
                            }
                        }
                    }
                }
            }
        }

        ftk::Box2I TimelineItem::Private::getGeom(
            const Track& track,
            const Item& item,
            const ftk::V2I& origin)
        {
            return ftk::Box2I(
                origin.x + item.x,
                track.geom.min.y,
                item.w,
                track.clipHeight);
        }

        ftk::Box2I TimelineItem::Private::getInsideGeom(
            const ftk::Box2I& geom,
            int border)
        {
            ftk::Box2I out = ftk::margin(geom, -(border * 2));
            if (out.w() < 1)
            {
                // An item narrower than the border would draw nothing at all
                // and show the track behind it, which reads as a gap rather
                // than as a very short item. Keep a pixel of it.
                out.min.x = geom.min.x;
                out.max.x = geom.min.x;
            }
            return out;
        }

        ftk::Box2I TimelineItem::Private::getMediaGeom(
            const ftk::Box2I& insideGeom,
            const DisplayOptions& displayOptions,
            int height) const
        {
            return ftk::Box2I(
                insideGeom.min.x,
                insideGeom.min.y +
                (!displayOptions.minimize ?
                    (size.itemFontMetrics.lineHeight + size.margin * 2) :
                    0),
                insideGeom.w(),
                height);
        }

        int TimelineItem::Private::getThumbnailWidth(
            const Item& item,
            const DisplayOptions& displayOptions)
        {
            int out = 0;
            if (displayOptions.thumbnails &&
                item.ioInfo.has_value() &&
                !item.ioInfo->video.empty())
            {
                out = static_cast<int>(
                    displayOptions.thumbnailHeight *
                    ftk::aspectRatio(item.ioInfo->video[0].size));
            }
            return out;
        }

        void TimelineItem::Private::cancelRequests(Item& item)
        {
            std::vector<uint64_t> ids;
            takeRequests(item, ids);
            if (!ids.empty())
            {
                thumbnailSystem->cancelRequests(ids);
            }
        }

        void TimelineItem::Private::takeRequests(
            Item& item,
            std::vector<uint64_t>& ids)
        {
            if (item.infoRequest.future.valid())
            {
                ids.push_back(item.infoRequest.id);
                item.infoRequest = InfoRequest();
            }
            for (const auto& i : item.thumbnailRequests)
            {
                ids.push_back(i.second.id);
            }
            item.thumbnailRequests.clear();
            for (const auto& i : item.waveformRequests)
            {
                ids.push_back(i.second.id);
            }
            item.waveformRequests.clear();
        }

        void TimelineItem::_init(
            const std::shared_ptr<ftk::Context>& context,
            const std::shared_ptr<Timeline>& timeline,
            const std::shared_ptr<Player>& player,
            double scale,
            const ItemOptions& options,
            const DisplayOptions& displayOptions,
            const std::shared_ptr<ItemData>& itemData,
            const std::shared_ptr<IWidget>& parent)
        {
            const OTIO_NS::TimeRange timeRange = player ?
                player->getTimeRange() :
                timeline->getTimeRange();
            IMouseWidget::_init(context, "tl::ui::TimelineItem", parent);
            FTK_P();

            _timeRange = timeRange;
            _scale = scale;
            _options = options;
            _displayOptions = displayOptions;
            _data = itemData;
            p.colors.setOCIOOptions(displayOptions.ocio);
            p.colors.setLUTOptions(displayOptions.lut);
            p.colors.setLook(displayOptions.look);

            p.timeUnitsObserver = ftk::Observer<bool>::create(
                itemData->timeUnitsModel->observeTimeUnitsChanged(),
                [this](bool)
                {
                    _timeUnitsUpdate();
                });

            _setMouseHoverEnabled(true);
            _setMousePressEnabled(true, ftk::MouseButton::Left, 0);

            p.timeline = timeline;
            p.player = player;
            p.thumbnailSystem = context->getSystem<ThumbnailSystem>();

            p.scrub = ftk::Observable<bool>::create(false);
            p.timeScrub = ftk::Observable<std::optional<OTIO_NS::RationalTime> >::create();
            p.timeHover = ftk::Observable<std::optional<OTIO_NS::RationalTime> >::create();

            _itemsInit(context);
            _itemsScaleUpdate();
            _tracksUpdate();
            _textUpdate();

            if (p.player)
            {
                p.currentTimeObserver = ftk::Observer<OTIO_NS::RationalTime>::create(
                    p.player->observeCurrentTime(),
                    [this](const OTIO_NS::RationalTime& value)
                    {
                        _p->currentTime = value;
                        setDrawUpdate();
                    });

                p.inOutRangeObserver = ftk::Observer<OTIO_NS::TimeRange>::create(
                    p.player->observeInOutRange(),
                    [this](const OTIO_NS::TimeRange value)
                    {
                        _p->inOutRange = value;
                        setDrawUpdate();
                    });

                p.cacheInfoObserver = ftk::Observer<PlayerCacheInfo>::create(
                    p.player->observeCacheInfo(),
                    [this](const PlayerCacheInfo& value)
                    {
                        _p->cacheInfo = value;
                        setDrawUpdate();
                    });
            }
        }

        TimelineItem::TimelineItem() :
            _p(new Private)
        {}

        TimelineItem::~TimelineItem()
        {
            _cancelRequests();
        }

        std::shared_ptr<TimelineItem> TimelineItem::create(
            const std::shared_ptr<ftk::Context>& context,
            const std::shared_ptr<Player>& player,
            double scale,
            const ItemOptions& options,
            const DisplayOptions& displayOptions,
            const std::shared_ptr<ItemData>& itemData,
            const std::shared_ptr<IWidget>& parent)
        {
            auto out = std::shared_ptr<TimelineItem>(new TimelineItem);
            out->_init(
                context,
                player->getTimeline(),
                player,
                scale,
                options,
                displayOptions,
                itemData,
                parent);
            return out;
        }

        std::shared_ptr<TimelineItem> TimelineItem::create(
            const std::shared_ptr<ftk::Context>& context,
            const std::shared_ptr<Timeline>& timeline,
            double scale,
            const ItemOptions& options,
            const DisplayOptions& displayOptions,
            const std::shared_ptr<ItemData>& itemData,
            const std::shared_ptr<IWidget>& parent)
        {
            auto out = std::shared_ptr<TimelineItem>(new TimelineItem);
            out->_init(
                context,
                timeline,
                nullptr,
                scale,
                options,
                displayOptions,
                itemData,
                parent);
            return out;
        }

        void TimelineItem::setStopOnScrub(bool value)
        {
            _p->stopOnScrub = value;
        }

        std::shared_ptr<ftk::IObservable<bool> > TimelineItem::observeScrub() const
        {
            return _p->scrub;
        }

        std::shared_ptr<ftk::IObservable<std::optional<OTIO_NS::RationalTime> > > TimelineItem::observeTimeScrub() const
        {
            return _p->timeScrub;
        }

        std::shared_ptr<ftk::IObservable<std::optional<OTIO_NS::RationalTime> > > TimelineItem::observeTimeHover() const
        {
            return _p->timeHover;
        }

        void TimelineItem::setFrameMarkers(const std::vector<int>& value)
        {
            FTK_P();
            if (value == p.frameMarkers)
                return;
            p.frameMarkers = value;
            setDrawUpdate();
        }

        void TimelineItem::setItemColors(const ItemColors& value)
        {
            FTK_P();
            if (value == p.itemColors)
                return;
            p.itemColors = value;
            p.itemColorsUpdate();
            setDrawUpdate();
        }

        void TimelineItem::setLabel(const std::string& value)
        {
            FTK_P();
            if (value == p.label)
                return;
            const bool had = !p.label.empty();
            p.label = value;
            if (had != !p.label.empty())
            {
                // Gaining or losing the label changes how tall the item is.
                setSizeUpdate();
            }
            setDrawUpdate();
        }

        void TimelineItem::setScale(double value)
        {
            if (value == _scale)
                return;
            _scale = value;

            // The time under the pointer is no longer said, until the
            // pointer has moved: what shows it, a preview, is in the way of
            // what is being zoomed. By where the pointer is and not by the
            // time under it: the widget is told of the pointer again when
            // its place changes, as it does here, at a time that may be the
            // next frame's.
            FTK_P();
            if (p.timeHover->get().has_value())
            {
                p.hoverSuppressPos = _getMousePos();
                p.timeHover->setIfChanged(std::nullopt);
            }

            // The waveforms were made for the old item widths, so they are
            // asked for again, and stand in until the new ones come. The
            // thumbnails are kept: they are of frames, not of widths.
            _scaleRequests();
            _itemsScaleUpdate();

            setSizeUpdate();
            setDrawUpdate();
        }

        void TimelineItem::setOffset(const OTIO_NS::RationalTime& value)
        {
            if (compareExact(value, _offset))
                return;
            _offset = value;
            _itemsScaleUpdate();
            setSizeUpdate();
            setDrawUpdate();
        }

        void TimelineItem::setDisplayOptions(const DisplayOptions& value)
        {
            FTK_P();
            const bool changed = value != _displayOptions;
            const bool mediaChanged =
                value.thumbnails != _displayOptions.thumbnails ||
                value.thumbnailHeight != _displayOptions.thumbnailHeight ||
                value.waveforms != _displayOptions.waveforms ||
                value.waveformWidth != _displayOptions.waveformWidth ||
                value.waveformHeight != _displayOptions.waveformHeight ||
                value.waveformPrim != _displayOptions.waveformPrim;
            if (!changed)
                return;
            _displayOptions = value;
            p.colors.setOCIOOptions(value.ocio);
            p.colors.setLUTOptions(value.lut);
            p.colors.setLook(value.look);
            if (mediaChanged)
            {
                _cancelRequests();
            }
            p.size.init = true;
            _tracksUpdate();
            _textUpdate();
            setSizeUpdate();
            setDrawUpdate();
        }

        void TimelineItem::setOCIOInputResolver(
            const std::function<std::string(
                const std::string& path,
                const ftk::ImageTags&)>& value)
        {
            FTK_P();
            p.colors.setOCIOInputResolver(value);
            setDrawUpdate();
        }

        ftk::Size2I TimelineItem::getSizeHint() const
        {
            return _p->size.sizeHint;
        }

        void TimelineItem::setGeometry(const ftk::Box2I& value)
        {
            IMouseWidget::setGeometry(value);
            FTK_P();

            int y =
                p.size.labelHeight +
                value.min.y;
            for (auto& track : p.tracks)
            {
                const bool visible = track.visible;

                ftk::Size2I labelSizeHint;
                ftk::Size2I durationSizeHint;
                int trackInfoHeight = 0;
                if (visible && !_displayOptions.minimize)
                {
                    labelSizeHint = track.label->getSizeHint();
                    durationSizeHint = track.durationLabel->getSizeHint();
                    trackInfoHeight = std::max(
                        labelSizeHint.h,
                        durationSizeHint.h);
                }
                track.label->setGeometry(ftk::Box2I(
                    value.min.x,
                    y + trackInfoHeight / 2 - labelSizeHint.h / 2,
                    labelSizeHint.w,
                    labelSizeHint.h));
                track.durationLabel->setGeometry(ftk::Box2I(
                    value.min.x + track.size.w - durationSizeHint.w,
                    y + trackInfoHeight / 2 - durationSizeHint.h / 2,
                    durationSizeHint.w,
                    durationSizeHint.h));

                // The items are placed relative to the timeline origin when
                // the scale changes; only the track's vertical band and the
                // height of the track labels above it are needed here, so
                // scrolling does not touch the items at all.
                track.geom = ftk::Box2I(
                    value.min.x,
                    y + trackInfoHeight,
                    track.size.w,
                    visible ? track.clipHeight : 0);

                if (visible)
                {
                    y += track.size.h;
                }
            }

            // Put the screenshot tags over an example of each kind of item.
            const std::pair<ItemType, std::shared_ptr<ftk::Spacer> > tagProxies[] =
            {
                { ItemType::Video, p.tagProxies.videoClip },
                { ItemType::Audio, p.tagProxies.audioClip },
                { ItemType::Gap,   p.tagProxies.gap }
            };
            for (const auto& tagProxy : tagProxies)
            {
                ftk::Box2I geom;
                for (const auto& track : p.tracks)
                {
                    if (!track.visible)
                        continue;
                    const auto i = std::find_if(
                        track.items.begin(),
                        track.items.end(),
                        [&tagProxy](const Private::Item& item)
                        {
                            return item.type == tagProxy.first;
                        });
                    if (i != track.items.end())
                    {
                        geom = ftk::Box2I(
                            value.min.x + i->x,
                            track.geom.min.y,
                            i->w,
                            track.clipHeight);
                        break;
                    }
                }
                tagProxy.second->setVisible(geom.w() > 0 && geom.h() > 0);
                tagProxy.second->setGeometry(geom);
            }

            if (auto scrollArea = getParentT<ftk::ScrollArea>())
            {
                p.size.scrollArea = ftk::Box2I(
                    scrollArea->getScrollPos(),
                    scrollArea->getGeometry().size());
            }
        }

        void TimelineItem::styleEvent(const ftk::StyleEvent& event)
        {
            IMouseWidget::styleEvent(event);
            FTK_P();
            if (event.hasChanges())
            {
                p.size.init = true;
            }
        }

        void TimelineItem::sizeHintEvent(const ftk::SizeHintEvent& event)
        {
            IMouseWidget::sizeHintEvent(event);
            FTK_P();
            if (p.size.init)
            {
                p.size.init = false;
                p.size.margin = event.style->getSizeRole(ftk::SizeRole::MarginInside, event.displayScale);
                p.size.spacing = event.style->getSizeRole(ftk::SizeRole::SpacingSmall, event.displayScale);
                p.size.border = event.style->getSizeRole(ftk::SizeRole::Border, event.displayScale);
                p.size.handle = event.style->getSizeRole(ftk::SizeRole::Handle, event.displayScale);
                p.size.fontInfo = event.style->getFont(ftk::FontType::Mono, event.displayScale);
                p.size.fontMetrics = event.fontSystem->getMetrics(p.size.fontInfo);
                p.size.labelFontInfo = event.style->getFont(ftk::FontType::Bold, event.displayScale);
                p.size.labelFontMetrics = event.fontSystem->getMetrics(p.size.labelFontInfo);
                p.size.labelMargin = event.style->getSizeRole(
                    ftk::SizeRole::MarginSmall, event.displayScale);
                p.size.itemFontInfo = event.style->getFont(ftk::FontType::Regular, event.displayScale);
                p.size.itemFontMetrics = event.fontSystem->getMetrics(p.size.itemFontInfo);
                _itemsTextUpdate(event);
            }

            p.size.labelHeight = p.label.empty() ?
                0 :
                (p.size.labelMargin * 2 + p.size.labelFontMetrics.lineHeight);

            // An item is as tall as its labels, its media, and its border. A
            // track is as tall as its tallest item, so a track of gaps is no
            // taller than the gaps need.
            int itemHeight = p.size.border * 4;
            if (!_displayOptions.minimize)
            {
                itemHeight +=
                    p.size.itemFontMetrics.lineHeight +
                    p.size.margin * 2;
            }
            int tracksHeight = 0;
            for (auto& track : p.tracks)
            {
                track.visible = _isTrackVisible(track.index);

                track.size.w =
                    (track.timeRange.duration().rescaled_to(1.0).value() +
                        _offset.rescaled_to(1.0).value()) * _scale;
                track.size.h = 0;
                track.clipHeight = 0;
                if (track.visible)
                {
                    for (const auto& item : track.items)
                    {
                        int h = itemHeight;
                        switch (item.type)
                        {
                        case ItemType::Video:
                            if (_displayOptions.thumbnails)
                            {
                                h += _displayOptions.thumbnailHeight;
                            }
                            break;
                        case ItemType::Audio:
                            if (_displayOptions.waveforms)
                            {
                                h += _displayOptions.waveformHeight;
                            }
                            break;
                        default: break;
                        }
                        track.clipHeight = std::max(track.clipHeight, h);
                    }
                    track.size.h = track.clipHeight;
                    if (!_displayOptions.minimize)
                    {
                        track.size.h += std::max(
                            track.label->getSizeHint().h,
                            track.durationLabel->getSizeHint().h);
                    }
                    tracksHeight += track.size.h;
                }
            }
            if (_displayOptions.minimize)
            {
                // The minimized timeline shows the first video track and
                // the first audio track as strips. A strip's worth of room
                // is kept for the one a timeline does not have, so the
                // height does not change between files with and without
                // audio: the controls below would move by a few pixels on
                // every switch. Only the strip, not the media it would show,
                // which is already a choice that changes the height.
                if (-1 == p.firstVideoTrack)
                {
                    tracksHeight += itemHeight;
                }
                if (-1 == p.firstAudioTrack)
                {
                    tracksHeight += itemHeight;
                }
            }
            p.size.sizeHint = ftk::Size2I(
                (_timeRange.duration().rescaled_to(1.0).value() +
                    _offset.rescaled_to(1.0).value()) * _scale,
                p.size.labelHeight +
                tracksHeight);
        }

        void TimelineItem::clipEvent(const ftk::Box2I& clipRect, bool clipped)
        {
            IMouseWidget::clipEvent(clipRect, clipped);
            if (clipped)
            {
                _cancelRequests();
            }
        }

        void TimelineItem::tickEvent(
            bool parentsVisible,
            bool parentsEnabled,
            const ftk::TickEvent& event)
        {
            IMouseWidget::tickEvent(parentsVisible, parentsEnabled, event);
            FTK_P();

            // A drag that got ahead of the reader: the frame it was
            // waiting on is here, so where it has got to is asked for.
            if (p.scrubPending.has_value() && _scrubCaughtUp())
            {
                _scrubSeek(p.scrubPending.value());
            }

            // Collect whatever the thumbnail system has finished. Only the
            // items in view have requests outstanding, so this does not walk
            // every item in the timeline on every tick.
            bool sizeUpdate = false;
            bool drawUpdate = false;
            for (size_t i = 0; i < p.tracks.size() && i < p.active.size(); ++i)
            {
                auto& track = p.tracks[i];
                for (size_t j = p.active[i].begin; j < p.active[i].end; ++j)
                {
                    auto& item = track.items[j];

                    if (item.infoRequest.future.valid() &&
                        item.infoRequest.future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                    {
                        item.ioInfo = item.infoRequest.future.get();
                        item.infoRequest = InfoRequest();
                        sizeUpdate = true;
                        drawUpdate = true;
                    }

                    auto k = item.thumbnailRequests.begin();
                    while (k != item.thumbnailRequests.end())
                    {
                        if (k->second.future.valid() &&
                            k->second.future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                        {
                            auto image = k->second.future.get();
#if defined(__EMSCRIPTEN__)
                            // On the web an empty answer is a timed out
                            // wait, not an answer; dropped, the tile is
                            // asked for again on the next draw.
                            if (image)
#endif // __EMSCRIPTEN__
                            {
                                item.thumbnails[*k->second.time] = image;
                                if (image)
                                {
                                    item.thumbnailFades[*k->second.time] =
                                        std::chrono::steady_clock::now();
                                }
                            }
                            k = item.thumbnailRequests.erase(k);
                            drawUpdate = true;
                        }
                        else
                        {
                            ++k;
                        }
                    }

                    auto l = item.waveformRequests.begin();
                    while (l != item.waveformRequests.end())
                    {
                        if (l->second.future.valid() &&
                            l->second.future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                        {
                            auto mesh = l->second.future.get();
#if defined(__EMSCRIPTEN__)
                            // See the thumbnails above.
                            if (mesh)
#endif // __EMSCRIPTEN__
                            {
                                const OTIO_NS::RationalTime& time =
                                    l->second.timeRange->start_time();
                                Private::Item::Waveform waveform;
                                waveform.mesh = mesh;
                                waveform.width = l->second.size.w;
                                waveform.duration =
                                    l->second.timeRange->duration().rescaled_to(
                                        item.timeRange.start_time().rate()).value();
                                item.waveforms[time] = waveform;
                                // Over one from before the scale changed it
                                // is the same sound again, and is put there
                                // at once; into nothing, it fades in.
                                if (mesh && item.waveformsStale.empty())
                                {
                                    item.waveformFades[time] =
                                        std::chrono::steady_clock::now();
                                }
                            }
                            l = item.waveformRequests.erase(l);
                            drawUpdate = true;
                        }
                        else
                        {
                            ++l;
                        }
                    }
                }
            }
            // Drawn again while anything is fading in.
            if (p.fading)
            {
                p.fading = false;
                drawUpdate = true;
            }
            if (sizeUpdate)
            {
                setSizeUpdate();
            }
            if (drawUpdate)
            {
                setDrawUpdate();
            }
        }

        void TimelineItem::drawEvent(
            const ftk::Box2I& drawRect,
            const ftk::DrawEvent& event)
        {
            IMouseWidget::drawEvent(drawRect, event);
            _visibleUpdate(drawRect);
            _requestsUpdate();
            _drawItems(drawRect, event);
        }

        void TimelineItem::drawOverlayEvent(
            const ftk::Box2I& drawRect,
            const ftk::DrawEvent& event)
        {
            IMouseWidget::drawOverlayEvent(drawRect, event);
            FTK_P();

            const ftk::Box2I& g = getGeometry();

            // Stays with its own timeline rather than being pinned to the top
            // of the view. Several timelines pinning their labels to the same
            // place would draw them over each other.
            if (p.size.labelHeight > 0)
            {
                const ftk::Box2I box(
                    g.min.x,
                    g.min.y,
                    g.w(),
                    p.size.labelHeight);
                event.render->drawRect(
                    box, event.style->getColorRole(ftk::ColorRole::Header));
                event.render->drawText(
                    event.fontSystem->getGlyphs(p.label, p.size.labelFontInfo),
                    p.size.labelFontMetrics,
                    ftk::V2I(
                        box.min.x + p.size.labelMargin,
                        box.min.y + p.size.labelMargin),
                    event.style->getColorRole(ftk::ColorRole::Text));
            }

        }

        void TimelineItem::mouseMoveEvent(ftk::MouseMoveEvent& event)
        {
            IMouseWidget::mouseMoveEvent(event);
            FTK_P();
            switch (p.mouseMode)
            {
            case Private::MouseMode::CurrentTime:
            {
                // The scrub time follows the pointer; the seek waits until
                // the frame the last one asked for is on the screen. Seeking
                // on every move, each one threw away the frame being read
                // for the one before, and a movie whose seek is a walk from
                // the keyframe showed nothing at all while the finger moved.
                // Held this way, the picture keeps up as fast as the reader
                // can, and lands on the last position when the drag ends.
                const OTIO_NS::RationalTime time = posToTime(event.pos.x);
                p.timeScrub->setIfChanged(time);
                if (!_scrubCaughtUp())
                {
                    p.scrubPending = time;
                }
                else
                {
                    _scrubSeek(time);
                }
                break;
            }
            // Scrubbing is only entered with a player, so there is none to
            // check for here.
            default:
                if (p.player && _options.inputEnabled)
                {
                    const OTIO_NS::RationalTime time = posToTime(event.pos.x);
                    if (p.hoverSuppressPos.has_value() &&
                        std::abs(event.pos.x - p.hoverSuppressPos->x) <= p.size.handle &&
                        std::abs(event.pos.y - p.hoverSuppressPos->y) <= p.size.handle)
                    {
                        p.timeHover->setIfChanged(std::nullopt);
                    }
                    else if (p.hoverSuppress.has_value() &&
                        time.round() == p.hoverSuppress->round())
                    {
                        p.hoverSuppressPos.reset();
                        p.timeHover->setIfChanged(std::nullopt);
                    }
                    else
                    {
                        p.hoverSuppressPos.reset();
                        p.hoverSuppress.reset();
                        p.timeHover->setIfChanged(time);
                    }
                }
                break;
            }
        }

        void TimelineItem::mousePressEvent(ftk::MouseClickEvent& event)
        {
            IMouseWidget::mousePressEvent(event);
            FTK_P();
            takeKeyFocus();
            if (p.player &&
                _options.inputEnabled &&
                ftk::MouseButton::Left == event.button &&
                0 == event.modifiers)
            {
                p.mouseMode = Private::MouseMode::CurrentTime;
                p.timeHover->setIfChanged(std::nullopt);
                p.pressTime = p.player->getCurrentTime();
                p.pressPlayback = p.player->getPlayback();
                // Stopped while the button is held, whatever the setting:
                // playing on under the pointer, the picture ran ahead of
                // it whenever the drag paused, and jumped back at the next
                // move. With stop on scrub it stays stopped; without, it
                // plays on from where the drag ends.
                p.player->stop();
                const OTIO_NS::RationalTime time = posToTime(event.pos.x);
                p.scrub->setIfChanged(true);
                p.timeScrub->setIfChanged(time);
                _scrubSeek(time);
            }
        }

        void TimelineItem::mouseReleaseEvent(ftk::MouseClickEvent& event)
        {
            IMouseWidget::mouseReleaseEvent(event);
            FTK_P();
            if (Private::MouseMode::CurrentTime == p.mouseMode)
            {
                if (event.cancel && !event.longPress && p.player)
                {
                    // Back to the frame, and playing if it was. (A long
                    // press keeps the frame it went to, for the menu.)
                    if (p.pressTime.has_value())
                    {
                        p.player->seek(p.pressTime.value());
                    }
                    p.player->setPlayback(p.pressPlayback);
                }
                else
                {
                    p.hoverSuppress = p.timeScrub->get();
                    // Where the drag ended, exactly.
                    if (p.scrubPending.has_value())
                    {
                        _scrubSeek(p.scrubPending.value());
                    }
                    if (!p.stopOnScrub && p.player)
                    {
                        p.player->setPlayback(p.pressPlayback);
                    }
                }
                p.scrubPending.reset();
            }
            p.scrub->setIfChanged(false);
            p.mouseMode = Private::MouseMode::None;
        }

        bool TimelineItem::_scrubCaughtUp() const
        {
            FTK_P();
            bool out = true;
            if (p.player)
            {
                const auto& frames = p.player->observeCurrentVideo()->get();
                if (!frames.empty())
                {
                    out = frames.front().time == p.player->getCurrentTime();
                }
                // A frame that never comes -- a gap, a read error -- would
                // hold the drag forever; after a while it goes on anyway.
                out |= std::chrono::steady_clock::now() - p.scrubSeekTime >
                    std::chrono::milliseconds(500);
            }
            return out;
        }

        void TimelineItem::_scrubSeek(const OTIO_NS::RationalTime& time)
        {
            FTK_P();
            p.scrubPending.reset();
            p.scrubSeekTime = std::chrono::steady_clock::now();
            p.player->seek(time);
        }

        void TimelineItem::mouseLeaveEvent()
        {
            IMouseWidget::mouseLeaveEvent();
            FTK_P();
            p.hoverSuppress.reset();
            p.timeHover->setIfChanged(std::nullopt);
        }

        void TimelineItem::_timeUnitsUpdate()
        {
            _textUpdate();
            setSizeUpdate();
            setDrawUpdate();
        }

        const OTIO_NS::TimeRange& TimelineItem::getTimeRange() const
        {
            return _timeRange;
        }

        void TimelineItem::setOptions(const ItemOptions& value)
        {
            _options = value;
        }

        OTIO_NS::RationalTime TimelineItem::posToTime(float value) const
        {
            // Before the widget is laid out there is no position to read,
            // so the start of the range stands in: it is inside the range,
            // which everything downstream assumes.
            OTIO_NS::RationalTime out = _timeRange.start_time();
            const ftk::Box2I& g = getGeometry();
            if (g.w() > 0)
            {
                const double normalized =
                    (value - g.min.x - _offset.rescaled_to(1.0).value() * _scale) /
                    static_cast<double>(_timeRange.duration().rescaled_to(1.0).value() * _scale);
                out = OTIO_NS::RationalTime(
                    _timeRange.start_time() +
                    OTIO_NS::RationalTime(
                        _timeRange.duration().value() * normalized,
                        _timeRange.duration().rate())).
                    round();
                out = ftk::clamp(
                    out,
                    _timeRange.start_time(),
                    _timeRange.end_time_inclusive());
            }
            return out;
        }

        int TimelineItem::timeToPos(const OTIO_NS::RationalTime& value) const
        {
            const ftk::Box2I& g = getGeometry();
            const OTIO_NS::RationalTime t = value - _timeRange.start_time();
            return g.min.x +
                (t.rescaled_to(1.0).value() +
                    _offset.rescaled_to(1.0).value()) * _scale;
        }

        ftk::Box2I TimelineItem::_getClipRect(
            const ftk::Box2I& value,
            double scale)
        {
            ftk::Box2I out;
            const ftk::V2I c = ftk::center(value);
            out.min.x = (value.min.x - c.x) * scale + c.x;
            out.min.y = (value.min.y - c.y) * scale + c.y;
            out.max.x = (value.max.x - c.x) * scale + c.x;
            out.max.y = (value.max.y - c.y) * scale + c.y;
            return out;
        }


        std::string TimelineItem::_getDurationLabel(const OTIO_NS::RationalTime& value) const
        {
            const OTIO_NS::RationalTime rescaled = value.rescaled_to(_data->speed);
            return ftk::Format("{0}").
                arg(_data->timeUnitsModel->getDurationLabel(rescaled));
        }

        bool TimelineItem::_isTrackVisible(int index) const
        {
            FTK_P();
            bool out = true;
            if (_displayOptions.minimize)
            {
                out &= index == p.firstVideoTrack || index == p.firstAudioTrack;
            }
            return out;
        }



        void TimelineItem::_itemsInit(const std::shared_ptr<ftk::Context>& context)
        {
            FTK_P();

            auto timeline = p.timeline;
            const auto otioTimeline = timeline->getOTIOTimeline();
            for (const auto& child : otioTimeline->tracks()->children())
            {
                auto otioTrack = OTIO_NS::dynamic_retainer_cast<OTIO_NS::Track>(child);
                if (!otioTrack)
                    continue;

                Private::Track track;
                track.index = static_cast<int>(p.tracks.size());
                std::string trackLabel = otioTrack->name();
                std::string screenshotTag;
                if (OTIO_NS::Track::Kind::video == otioTrack->kind())
                {
                    track.type = TrackType::Video;
                    if (trackLabel.empty())
                    {
                        trackLabel = "Video Track";
                    }
                    if (-1 == p.firstVideoTrack)
                    {
                        p.firstVideoTrack = track.index;
                        screenshotTag = "Timeline.VideoTrack";
                    }
                }
                else if (OTIO_NS::Track::Kind::audio == otioTrack->kind())
                {
                    track.type = TrackType::Audio;
                    if (trackLabel.empty())
                    {
                        trackLabel = "Audio Track";
                    }
                    if (-1 == p.firstAudioTrack)
                    {
                        p.firstAudioTrack = track.index;
                        screenshotTag = "Timeline.AudioTrack";
                    }
                }
                track.timeRange = otioTrack->trimmed_range();
                track.label = ftk::Label::create(
                    context,
                    trackLabel,
                    shared_from_this());
                track.label->setMarginRole(ftk::SizeRole::MarginInside);
                track.label->setEnabled(otioTrack->enabled());
                if (!screenshotTag.empty())
                {
                    ftk::setScreenshotTag(track.label, screenshotTag);
                }
                track.durationLabel = ftk::Label::create(
                    context,
                    shared_from_this());
                track.durationLabel->setMarginRole(ftk::SizeRole::MarginInside);
                track.durationLabel->setEnabled(otioTrack->enabled());

                // OTIO works out an item's range in its track by summing the
                // duration of every preceding sibling, so asking each child
                // for its own range makes building the items quadratic: twenty
                // thousand clips took seconds and a hundred thousand never
                // finished. One pass gives the same answer for all of them.
                std::map<const OTIO_NS::Composable*, OTIO_NS::TimeRange> childRanges;
                {
                    OTIO_NS::ErrorStatus errorStatus;
                    for (const auto& i :
                        otioTrack->range_of_all_children(&errorStatus))
                    {
                        if (const auto trimmed =
                            otioTrack->trim_child_range(i.second))
                        {
                            childRanges[i.first] = trimmed.value();
                        }
                    }
                }

                for (const auto& trackChild : otioTrack->children())
                {
                    Private::Item item;
                    const OTIO_NS::Item* otioItem = nullptr;
                    if (auto clip = OTIO_NS::dynamic_retainer_cast<OTIO_NS::Clip>(trackChild))
                    {
                        switch (track.type)
                        {
                        case TrackType::Video:
                            item.type = ItemType::Video;
                            item.defaultColor = ftk::Color4F(.2F, .4F, .4F);
                            break;
                        case TrackType::Audio:
                            item.type = ItemType::Audio;
                            item.defaultColor = ftk::Color4F(.3F, .25F, .4F);
                            break;
                        default:
                            continue;
                        }
                        otioItem = clip.value;

                        // Resolved through the timeline rather than taken from
                        // the clip, so that the item follows the media
                        // reference key instead of the reference the clip was
                        // authored with.
                        const auto mediaReference = timeline->getMediaReference(clip.value);
                        item.sequenceOffset = getSequenceOffset(mediaReference);
                        item.path = getPath(
                            mediaReference,
                            _data->dir,
                            _data->options.pathOptions);
                        item.timelinePath = timeline->getPath();
                        item.timelineAudioPath = timeline->getAudioPath();
                        item.label = !clip->name().empty() ?
                            clip->name() :
                            item.path.getFileName();
                        item.ioOptions = _data->options.ioOptions;
                        if (ItemType::Video == item.type)
                        {
                            item.ioOptions["USD/CameraName"] = clip->name();
                        }
                    }
                    else if (auto gap = OTIO_NS::dynamic_retainer_cast<OTIO_NS::Gap>(trackChild))
                    {
                        item.type = ItemType::Gap;
                        item.defaultColor = TrackType::Video == track.type ?
                            ftk::Color4F(.25F, .31F, .31F) :
                            ftk::Color4F(.25F, .24F, .3F);
                        item.label = !gap->name().empty() ? gap->name() : "Gap";
                        otioItem = gap.value;
                    }
                    if (!otioItem)
                        continue;

                    if (const auto childRange = childRanges.find(otioItem);
                        childRange != childRanges.end())
                    {
                        item.timeRange = childRange->second;
                    }
                    else if (const auto timeRangeOpt =
                        otioItem->trimmed_range_in_parent())
                    {
                        item.timeRange = timeRangeOpt.value();
                    }
                    item.availableRange = otioItem->available_range();
                    item.trimmedRange = otioItem->trimmed_range();
#if TLRENDER_OTIO_ITEM_COLOR
                    if (const auto color = otioItem->color())
                    {
                        item.otioColor = toColor(color.value());
                    }
#endif // TLRENDER_OTIO_ITEM_COLOR
                    item.enabled = otioTrack->enabled();
                    track.items.push_back(std::move(item));
                }

                p.tracks.push_back(std::move(track));
            }

            p.itemColorsUpdate();

            // The items are data rather than widgets and cannot be tagged, so
            // zero size widgets stand in for them and the documentation tool
            // can still point at an example of each kind.
            p.tagProxies.videoClip = ftk::Spacer::create(
                context,
                ftk::Orientation::Horizontal,
                shared_from_this());
            ftk::setScreenshotTag(p.tagProxies.videoClip, "Timeline.VideoClip");
            p.tagProxies.audioClip = ftk::Spacer::create(
                context,
                ftk::Orientation::Horizontal,
                shared_from_this());
            ftk::setScreenshotTag(p.tagProxies.audioClip, "Timeline.AudioClip");
            p.tagProxies.gap = ftk::Spacer::create(
                context,
                ftk::Orientation::Horizontal,
                shared_from_this());
            ftk::setScreenshotTag(p.tagProxies.gap, "Timeline.Gap");
        }

        void TimelineItem::_itemsScaleUpdate()
        {
            FTK_P();
            for (auto& track : p.tracks)
            {
                for (auto& item : track.items)
                {
                    item.x =
                        (item.timeRange.start_time().rescaled_to(1.0).value() +
                            _offset.rescaled_to(1.0).value()) * _scale;
                    item.w = item.timeRange.duration().rescaled_to(1.0).value() * _scale;
                }
            }
        }

        void TimelineItem::_itemsTextUpdate(const ftk::SizeHintEvent& event)
        {
            FTK_P();
            for (auto& track : p.tracks)
            {
                for (auto& item : track.items)
                {
                    item.labelSize = !_displayOptions.minimize ?
                        event.fontSystem->getSize(item.label, p.size.itemFontInfo) :
                        ftk::Size2I();
                    item.durationSize = !_displayOptions.minimize ?
                        event.fontSystem->getSize(item.durationLabel, p.size.itemFontInfo) :
                        ftk::Size2I();
                    item.labelGlyphs.clear();
                    item.durationGlyphs.clear();
                }
            }
        }

        void TimelineItem::_visibleUpdate(const ftk::Box2I& drawRect)
        {
            FTK_P();
            const ftk::Box2I& g = getGeometry();

            // Ask for a wider band than is drawn so that scrolling does not
            // reveal clips whose thumbnails have not been started yet.
            p.activeRect = _getClipRect(drawRect, _displayOptions.clipRectScale);
            const ftk::Box2I& activeRect = p.activeRect;

            p.activePrev = p.active;
            p.visible.assign(p.tracks.size(), Private::Range());
            p.active.assign(p.tracks.size(), Private::Range());
            for (size_t i = 0; i < p.tracks.size(); ++i)
            {
                const auto& track = p.tracks[i];
                if (!track.visible || track.items.empty())
                    continue;
                p.visible[i] = Private::getRange(
                    track.items,
                    drawRect.min.x - g.min.x,
                    drawRect.max.x - g.min.x);
                p.active[i] = Private::getRange(
                    track.items,
                    activeRect.min.x - g.min.x,
                    activeRect.max.x - g.min.x);
            }
        }

        void TimelineItem::_requestsUpdate()
        {
            FTK_P();
            const ftk::Box2I& g = getGeometry();
            const ftk::Box2I& activeRect = p.activeRect;

            // Let go of the items that have left the band. Only the items on
            // the edges of the band are looked at, so a long timeline does not
            // cost a walk of every item.
            for (size_t i = 0; i < p.activePrev.size() && i < p.active.size(); ++i)
            {
                auto& track = p.tracks[i];
                const auto& prev = p.activePrev[i];
                const auto& active = p.active[i];
                for (size_t j = prev.begin; j < prev.end; ++j)
                {
                    if (j >= active.begin && j < active.end)
                        continue;
                    auto& item = track.items[j];
                    p.cancelRequests(item);
                    item.thumbnails.clear();
                    item.thumbnailFades.clear();
                    item.waveforms.clear();
                    item.waveformsStale.clear();
                    item.waveformFades.clear();
                    item.media.clear();
                }
            }

            for (size_t i = 0; i < p.tracks.size() && i < p.active.size(); ++i)
            {
                auto& track = p.tracks[i];
                for (size_t j = p.active[i].begin; j < p.active[i].end; ++j)
                {
                    auto& item = track.items[j];
                    const bool wantsThumbnails =
                        ItemType::Video == item.type && _displayOptions.thumbnails;
                    const bool wantsWaveforms =
                        ItemType::Audio == item.type && _displayOptions.waveforms;
                    if (!wantsThumbnails && !wantsWaveforms)
                        continue;

                    const ftk::Box2I geom = Private::getGeom(track, item, g.min);
                    const ftk::Box2I insideGeom = Private::getInsideGeom(geom, p.size.border);
                    if (insideGeom.w() <= 0)
                        continue;

                    if (!item.ioInfo.has_value())
                    {
                        if (!item.infoRequest.future.valid())
                        {
                            item.infoRequest = p.thumbnailSystem->getInfo(
                                item.timelinePath,
                                item.path,
                                item.ioOptions,
                                item.timelineAudioPath);
                        }
                        continue;
                    }

                    const ftk::Box2I mediaGeom = p.getMediaGeom(
                        insideGeom,
                        _displayOptions,
                        wantsThumbnails ?
                        _displayOptions.thumbnailHeight :
                        _displayOptions.waveformHeight);
                    if (wantsThumbnails)
                    {
                        p.requestThumbnails(
                            item,
                            mediaGeom,
                            activeRect,
                            _displayOptions,
                            *_data);
                    }
                    else
                    {
                        p.requestWaveforms(
                            item,
                            mediaGeom,
                            activeRect,
                            _displayOptions,
                            *_data);
                    }
                }
            }
        }

        void TimelineItem::Private::requestThumbnails(
            Item& item,
            const ftk::Box2I& mediaGeom,
            const ftk::Box2I& activeRect,
            const DisplayOptions& displayOptions,
            const ItemData& data)
        {
            item.media.clear();
            const int thumbnailWidth = getThumbnailWidth(item, displayOptions);
            if (thumbnailWidth <= 0 ||
                item.ioInfo->video.empty() ||
                !item.ioInfo->videoTime.has_value())
                return;

            // As the timeline reads it, so a thumbnail is the frame played.
            const OTIO_NS::TimeRange trimmedRange = getMediaTrimmedRange(
                item.trimmedRange,
                item.availableRange,
                item.sequenceOffset,
                item.ioInfo->videoTime,
                data.options.compat);

            const int w = mediaGeom.w();
            const double duration = item.timeRange.duration().
                rescaled_to(item.timeRange.start_time()).value();
            if (w <= 0 || duration <= 0.0)
                return;

            const double perFrame = w / duration;
            const int64_t start = static_cast<int64_t>(
                std::floor(item.timeRange.start_time().value()));
            const int64_t end = start + static_cast<int64_t>(duration);
            const double framesPerThumbnail = thumbnailWidth / perFrame;

            std::map<OTIO_NS::RationalTime, std::shared_ptr<ftk::Image> > thumbnails;
            std::set<OTIO_NS::RationalTime> wanted;
            const auto now = std::chrono::steady_clock::now();

            // A frame's thumbnail, asked for unless it is here or on its
            // way, and how far it has faded in.
            const auto getThumbnail = [&](int64_t frame)
            {
                const OTIO_NS::RationalTime time(
                    static_cast<double>(frame),
                    item.timeRange.start_time().rate());
                const OTIO_NS::RationalTime mediaTime = toVideoMediaTime(
                    time,
                    item.timeRange,
                    trimmedRange,
                    item.ioInfo->videoTime->duration().rate());

                std::shared_ptr<ftk::Image> image;
                if (const auto i = item.thumbnails.find(mediaTime);
                    i != item.thumbnails.end())
                {
                    image = i->second;
                    thumbnails[mediaTime] = i->second;
                }
                else if (const auto i = thumbnails.find(mediaTime);
                    i != thumbnails.end())
                {
                    image = i->second;
                }
                else if (item.thumbnailRequests.find(mediaTime) == item.thumbnailRequests.end())
                {
                    auto request = thumbnailSystem->getThumbnail(
                        item.timelinePath,
                        item.path,
                        displayOptions.thumbnailHeight,
                        mediaTime,
                        item.ioOptions,
                        ThumbnailType::Timeline,
                        item.timelineAudioPath);
                    // One the thumbnail system still has is here at once,
                    // and is not faded in.
                    if (request.future.valid() &&
                        request.future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                    {
                        image = request.future.get();
#if defined(__EMSCRIPTEN__)
                        // See tickEvent().
                        if (image)
#endif // __EMSCRIPTEN__
                        {
                            thumbnails[mediaTime] = image;
                        }
                    }
                    else
                    {
                        item.thumbnailRequests[mediaTime] = std::move(request);
                    }
                }
                wanted.insert(mediaTime);
                const float alpha = getFade(
                    item.thumbnailFades, mediaTime, displayOptions.fade, now, fading);
                return std::make_pair(image, alpha);
            };

            // Only what can reach the band is walked. Walking the whole item
            // and testing each one costs time in proportion to the zoom -- on
            // a long movie zoomed in, thousands of frames on every draw for
            // the handful in view -- and the draw is what playback shares.
            const double xFirst =
                activeRect.min.x - mediaGeom.min.x - thumbnailWidth;

            if (framesPerThumbnail >= 1.0)
            {
                // A thumbnail is as wide as a frame or wider: whole
                // thumbnails edge to edge from the item's start, each of the
                // frame at or before its place on a grid of a power of two
                // frames from the item's start, the most that fit in a
                // thumbnail's width. The frames of one scale are then among
                // those of every scale further in, so a change of scale keeps
                // the thumbnails it has and asks only for the frames
                // between; stepped by whatever number of frames a thumbnail
                // was wide, every change of scale wanted other frames, and
                // the strip was read again from nothing. A thumbnail is
                // within its own width of its frame, which is nothing to see
                // at a scale where it covers several.
                int64_t grid = 1;
                while (grid * 2 <= framesPerThumbnail)
                {
                    grid *= 2;
                }
                int64_t tile = 0;
                if (xFirst > 0.0)
                {
                    tile = static_cast<int64_t>(xFirst / thumbnailWidth);
                }
                for (;; ++tile)
                {
                    const int x = static_cast<int>(tile * thumbnailWidth);
                    if (x >= w || mediaGeom.min.x + x > activeRect.max.x)
                        break;
                    const ftk::Box2I box(
                        mediaGeom.min.x + x,
                        mediaGeom.min.y,
                        thumbnailWidth,
                        displayOptions.thumbnailHeight);
                    if (!ftk::intersects(box, activeRect))
                        continue;
                    const int64_t frame = std::min(
                        start + static_cast<int64_t>(x / perFrame) / grid * grid,
                        end - 1);
                    const auto thumbnail = getThumbnail(frame);
                    Item::Media media;
                    media.x = x;
                    media.w = thumbnailWidth;
                    media.visibleW = thumbnailWidth;
                    media.image = thumbnail.first;
                    media.alpha = thumbnail.second;
                    item.media.push_back(std::move(media));
                }
            }
            else
            {
                // A frame is wider than a thumbnail: every frame, each
                // thumbnail where its own frame is. Stepping pixels instead
                // and asking afterwards which frame each one landed on would
                // leave the image as much as a frame away from the frame it
                // shows, which here is most of the view, and the thumbnail
                // under the playhead not the frame being played.
                int64_t frame = start;
                if (xFirst > 0.0)
                {
                    // Truncated, so this can only land on or before the first
                    // frame that is wanted.
                    frame = start + static_cast<int64_t>(xFirst / perFrame);
                }
                for (; frame < end; ++frame)
                {
                    const int x = static_cast<int>(
                        std::round((frame - start) * perFrame));
                    if (mediaGeom.min.x + x > activeRect.max.x)
                        break;
                    // The span this frame covers: its own place up to the
                    // next one's. The same image tiles across the span, so
                    // the strip stays filled instead of trailing black after
                    // each frame.
                    const int xNext = static_cast<int>(
                        std::round((std::min(frame + 1, end) - start) * perFrame));
                    const ftk::Box2I spanBox(
                        mediaGeom.min.x + x,
                        mediaGeom.min.y,
                        std::max(xNext - x, thumbnailWidth),
                        displayOptions.thumbnailHeight);
                    if (!ftk::intersects(spanBox, activeRect))
                        continue;

                    // The tiles share the one image and the one request, and
                    // the last is cut where the next frame's place starts.
                    const auto thumbnail = getThumbnail(frame);
                    for (int tileX = x;;)
                    {
                        const ftk::Box2I box(
                            mediaGeom.min.x + tileX,
                            mediaGeom.min.y,
                            thumbnailWidth,
                            displayOptions.thumbnailHeight);
                        if (ftk::intersects(box, activeRect))
                        {
                            Item::Media media;
                            media.x = tileX;
                            media.w = thumbnailWidth;
                            media.visibleW = std::max(1, std::min(thumbnailWidth, xNext - tileX));
                            media.image = thumbnail.first;
                            media.alpha = thumbnail.second;
                            item.media.push_back(std::move(media));
                        }
                        tileX += thumbnailWidth;
                        if (tileX >= xNext ||
                            mediaGeom.min.x + tileX > activeRect.max.x)
                            break;
                    }
                }
            }
            // Those no longer wanted go, and what was known of their fading
            // in with them.
            auto fade = item.thumbnailFades.begin();
            while (fade != item.thumbnailFades.end())
            {
                if (thumbnails.find(fade->first) == thumbnails.end())
                {
                    fade = item.thumbnailFades.erase(fade);
                }
                else
                {
                    ++fade;
                }
            }
            item.thumbnails = std::move(thumbnails);

            // Let go of the frames that have gone out of the band. Cancelling
            // only when an item leaves it is not enough: a movie is one item
            // that never does, so a zoomed in timeline being played would
            // leave every thumbnail it ever asked for in the queue, and the
            // thumbnail thread decoding frames long since gone by instead of
            // the ones now on screen.
            std::vector<uint64_t> cancel;
            auto i = item.thumbnailRequests.begin();
            while (i != item.thumbnailRequests.end())
            {
                if (wanted.find(i->first) == wanted.end())
                {
                    cancel.push_back(i->second.id);
                    i = item.thumbnailRequests.erase(i);
                }
                else
                {
                    ++i;
                }
            }
            if (!cancel.empty())
            {
                thumbnailSystem->cancelRequests(cancel);
            }
        }

        void TimelineItem::Private::requestWaveforms(
            Item& item,
            const ftk::Box2I& mediaGeom,
            const ftk::Box2I& activeRect,
            const DisplayOptions& displayOptions,
            const ItemData& data)
        {
            item.media.clear();
            if (displayOptions.waveformWidth <= 0 || !item.ioInfo->audio.isValid())
                return;

            OTIO_NS::TimeRange trimmedRange = item.trimmedRange;
            if (data.options.compat &&
                item.ioInfo->audioTime.has_value() &&
                trimmedRange.start_time() < item.ioInfo->audioTime->start_time())
            {
                //! \bug If the trimmed range is less than the media time,
                //! assume the media time is wrong (e.g., ALab trailer) and
                //! compensate for it.
                trimmedRange = OTIO_NS::TimeRange(
                    item.ioInfo->audioTime->start_time() + trimmedRange.start_time(),
                    trimmedRange.duration());
            }

            const int w = mediaGeom.w();
            // As for the thumbnails above: only the chunks that can reach the
            // band, rather than every chunk of the item on every draw.
            int x = 0;
            const int xFirst =
                activeRect.min.x - mediaGeom.min.x - displayOptions.waveformWidth;
            if (xFirst > 0)
            {
                x = (xFirst / displayOptions.waveformWidth) *
                    displayOptions.waveformWidth;
            }

            std::map<OTIO_NS::RationalTime, Item::Waveform> waveforms;
            bool usedStale = false;
            const auto now = std::chrono::steady_clock::now();
            for (; x < w; x += displayOptions.waveformWidth)
            {
                if (mediaGeom.min.x + x > activeRect.max.x)
                    break;
                // The chunk is clipped to the end of the item rather than being
                // drawn past it and masked, so that all of a track's waveforms
                // can go into one mesh.
                const int width = std::min(displayOptions.waveformWidth, w - x);
                const ftk::Box2I box(
                    mediaGeom.min.x + x,
                    mediaGeom.min.y,
                    width,
                    displayOptions.waveformHeight);
                if (!ftk::intersects(box, activeRect))
                    continue;

                const OTIO_NS::RationalTime time = OTIO_NS::RationalTime(
                    item.timeRange.start_time().value() +
                    (x / static_cast<double>(w)) *
                    item.timeRange.duration().rescaled_to(item.timeRange.start_time()).value(),
                    item.timeRange.start_time().rate()).
                    round();
                const OTIO_NS::RationalTime time2 = OTIO_NS::RationalTime(
                    item.timeRange.start_time().value() +
                    ((x + width) / static_cast<double>(w)) *
                    item.timeRange.duration().rescaled_to(item.timeRange.start_time()).value(),
                    item.timeRange.start_time().rate()).
                    round();
                const OTIO_NS::TimeRange mediaRange = toAudioMediaTime(
                    OTIO_NS::TimeRange::range_from_start_end_time(time, time2),
                    item.timeRange,
                    trimmedRange,
                    item.ioInfo->audio.sampleRate);
                Item::Media media;
                media.x = x;
                media.w = width;
                if (const auto i = item.waveforms.find(mediaRange.start_time());
                    i != item.waveforms.end())
                {
                    media.mesh = i->second.mesh;
                    waveforms[mediaRange.start_time()] = i->second;
                }
                else if (item.waveformRequests.find(mediaRange.start_time()) == item.waveformRequests.end())
                {
                    auto request = thumbnailSystem->getWaveform(
                        item.timelinePath,
                        item.path,
                        ftk::Size2I(width, displayOptions.waveformHeight),
                        mediaRange,
                        data.options.ioOptions,
                        item.timelineAudioPath);
                    // As for the thumbnails: one the thumbnail system still
                    // has is here at once, and is not faded in.
                    if (request.future.valid() &&
                        request.future.wait_for(std::chrono::seconds(0)) == std::future_status::ready)
                    {
                        Item::Waveform waveform;
                        waveform.mesh = request.future.get();
                        waveform.width = width;
                        waveform.duration = mediaRange.duration().rescaled_to(
                            item.timeRange.start_time().rate()).value();
#if defined(__EMSCRIPTEN__)
                        // See tickEvent().
                        if (waveform.mesh)
#endif // __EMSCRIPTEN__
                        {
                            media.mesh = waveform.mesh;
                            waveforms[mediaRange.start_time()] = waveform;
                        }
                    }
                    else
                    {
                        item.waveformRequests[mediaRange.start_time()] = std::move(request);
                    }
                }
                if (!media.mesh && !item.waveformsStale.empty())
                {
                    usedStale = true;
                }
                media.alpha = getFade(
                    item.waveformFades, mediaRange.start_time(), displayOptions.fade, now, fading);
                item.media.push_back(std::move(media));
            }
            // The waveforms from before the scale changed, each where its
            // own time now is and as wide as that time now is, under the new
            // chunks as they come: the same sound, a little soft or a
            // little sharp. One that would be drawn more than twice or less
            // than half as wide as it was made is let go of instead, since
            // it would be blocks, or more detail than there are pixels
            // for, and nothing is drawn there until the new one comes. So
            // are those out of the band, so a long zoom does not keep every
            // chunk it passed.
            if (usedStale)
            {
                const double rate = item.timeRange.start_time().rate();
                const double trimmedStart =
                    trimmedRange.start_time().rescaled_to(rate).value();
                const double duration = item.timeRange.duration().
                    rescaled_to(item.timeRange.start_time()).value();
                std::vector<Item::Media> stale;
                auto k = item.waveformsStale.begin();
                while (k != item.waveformsStale.end())
                {
                    const double f = k->first.rescaled_to(rate).value() - trimmedStart;
                    const int sx = duration > 0.0 ?
                        static_cast<int>(std::round(f / duration * w)) :
                        0;
                    const int sw = duration > 0.0 ?
                        static_cast<int>(std::round(k->second.duration / duration * w)) :
                        0;
                    const float scaleX = k->second.width > 0 ?
                        sw / static_cast<float>(k->second.width) :
                        0.F;
                    const ftk::Box2I box(
                        mediaGeom.min.x + sx,
                        mediaGeom.min.y,
                        std::max(sw, 1),
                        displayOptions.waveformHeight);
                    if (k->second.mesh &&
                        scaleX >= .5F &&
                        scaleX <= 2.F &&
                        ftk::intersects(box, activeRect))
                    {
                        Item::Media media;
                        media.x = sx;
                        media.w = sw;
                        media.mesh = k->second.mesh;
                        media.scaleX = scaleX;
                        stale.push_back(std::move(media));
                        ++k;
                    }
                    else
                    {
                        k = item.waveformsStale.erase(k);
                    }
                }
                item.media.insert(item.media.begin(), stale.begin(), stale.end());
            }
            else
            {
                item.waveformsStale.clear();
            }
            auto fade = item.waveformFades.begin();
            while (fade != item.waveformFades.end())
            {
                if (waveforms.find(fade->first) == waveforms.end())
                {
                    fade = item.waveformFades.erase(fade);
                }
                else
                {
                    ++fade;
                }
            }
            item.waveforms = std::move(waveforms);
        }

        void TimelineItem::_cancelRequests()
        {
            FTK_P();
            // One cancellation for the whole timeline: cancelling per item
            // costs a walk of every pending request each time; on a hundred
            // thousand clips that took longer than the rest of shutdown.
            std::vector<uint64_t> ids;
            for (auto& track : p.tracks)
            {
                for (auto& item : track.items)
                {
                    p.takeRequests(item, ids);
                    item.thumbnails.clear();
                    item.thumbnailFades.clear();
                    item.waveforms.clear();
                    item.waveformsStale.clear();
                    item.waveformFades.clear();
                    item.media.clear();
                }
            }
            if (!ids.empty())
            {
                p.thumbnailSystem->cancelRequests(ids);
            }
            p.active.assign(p.tracks.size(), Private::Range());
            p.activePrev = p.active;
        }

        void TimelineItem::_scaleRequests()
        {
            FTK_P();
            // Only the items in the band have any. The waveforms asked for
            // are chunks of the old scale; the ones here stand in for the
            // new, over any from scales before. The thumbnails and the
            // requests for them stay: requestThumbnails() lets go of the
            // frames the new scale does not want.
            std::vector<uint64_t> ids;
            for (size_t i = 0; i < p.tracks.size() && i < p.active.size(); ++i)
            {
                auto& track = p.tracks[i];
                for (size_t j = p.active[i].begin;
                    j < p.active[i].end && j < track.items.size();
                    ++j)
                {
                    auto& item = track.items[j];
                    for (const auto& k : item.waveformRequests)
                    {
                        ids.push_back(k.second.id);
                    }
                    item.waveformRequests.clear();
                    for (const auto& k : item.waveforms)
                    {
                        item.waveformsStale[k.first] = k.second;
                    }
                    item.waveforms.clear();
                    item.waveformFades.clear();
                    item.media.clear();
                }
            }
            if (!ids.empty())
            {
                p.thumbnailSystem->cancelRequests(ids);
            }
        }

        void TimelineItem::_drawItems(
            const ftk::Box2I& drawRect,
            const ftk::DrawEvent& event)
        {
            FTK_P();
            const ftk::Box2I& g = getGeometry();
            const bool enabled = isEnabled();

            clearMesh(p.draw.items);
            clearMesh(p.draw.markers);
            clearMesh(p.draw.mediaBackgrounds);
            clearMesh(p.draw.waveforms);
            p.draw.waveformsFading.clear();

            // The rectangles for every item in view go into one mesh with a
            // color per vertex, and the media backgrounds and waveforms into one
            // mesh each. Three draw calls cover the whole timeline; a widget
            // per item would cost two or three each.
            for (size_t i = 0; i < p.tracks.size() && i < p.visible.size(); ++i)
            {
                const auto& track = p.tracks[i];
                for (size_t j = p.visible[i].begin; j < p.visible[i].end; ++j)
                {
                    const auto& item = track.items[j];
                    const ftk::Box2I geom = Private::getGeom(track, item, g.min);
                    const ftk::Box2I insideGeom = Private::getInsideGeom(geom, p.size.border);
                    const ftk::Color4F color = Private::getColor(
                        item,
                        _displayOptions,
                        enabled && item.enabled);
                    addRect(p.draw.items, insideGeom, &color);
                    if (item.markerColor.has_value())
                    {
                        addOutline(
                            p.draw.markers,
                            insideGeom,
                            p.size.border * 3,
                            item.markerColor.value());
                    }

                    if (ItemType::Video == item.type && _displayOptions.thumbnails)
                    {
                        addRect(
                            p.draw.mediaBackgrounds,
                            p.getMediaGeom(
                                insideGeom,
                                _displayOptions,
                                _displayOptions.thumbnailHeight));
                    }
                    else if (ItemType::Audio == item.type && _displayOptions.waveforms)
                    {
                        const ftk::Box2I mediaGeom = p.getMediaGeom(
                            insideGeom,
                            _displayOptions,
                            _displayOptions.waveformHeight);
                        addRect(p.draw.mediaBackgrounds, mediaGeom);
                        for (const auto& media : item.media)
                        {
                            if (!media.mesh)
                                continue;
                            const ftk::Box2I box(
                                mediaGeom.min.x + media.x,
                                mediaGeom.min.y,
                                media.w,
                                _displayOptions.waveformHeight);
                            if (!ftk::intersects(box, drawRect))
                                continue;
                            if (media.alpha < 1.F)
                            {
                                ftk::TriMesh2F mesh;
                                addMesh(
                                    mesh,
                                    *media.mesh,
                                    ftk::V2F(box.min.x, box.min.y),
                                    media.scaleX);
                                p.draw.waveformsFading.push_back(
                                    std::make_pair(std::move(mesh), media.alpha));
                            }
                            else
                            {
                                addMesh(
                                    p.draw.waveforms,
                                    *media.mesh,
                                    ftk::V2F(box.min.x, box.min.y),
                                    media.scaleX);
                            }
                        }
                    }
                }
            }

            if (!p.draw.items.triangles.empty())
            {
                event.render->drawColorMesh(p.draw.items);
            }
            if (!p.draw.mediaBackgrounds.triangles.empty())
            {
                event.render->drawMesh(
                    p.draw.mediaBackgrounds,
                    ftk::Color4F(0.F, 0.F, 0.F));
            }
            if (!p.draw.waveforms.triangles.empty())
            {
                event.render->drawMesh(
                    p.draw.waveforms,
                    ftk::Color4F(1.F, 1.F, 1.F));
            }
            for (const auto& i : p.draw.waveformsFading)
            {
                event.render->drawMesh(
                    i.first,
                    ftk::Color4F(1.F, 1.F, 1.F, i.second));
            }

            // Thumbnails are one draw call each because each is its own
            // texture, but they are cached by the renderer instead of being
            // uploaded again on every frame.
            if (_displayOptions.thumbnails)
            {
                _drawThumbnails(drawRect, event);
            }

            if (!p.draw.markers.triangles.empty())
            {
                event.render->drawColorMesh(p.draw.markers);
            }

            if (!_displayOptions.minimize)
            {
                _drawItemLabels(drawRect, event);
            }
        }

        void TimelineItem::_drawThumbnails(
            const ftk::Box2I& drawRect,
            const ftk::DrawEvent& event)
        {
            FTK_P();
            auto render = std::dynamic_pointer_cast<IRender>(event.render);
            if (!render)
                return;
            const ftk::Box2I& g = getGeometry();

            std::unique_ptr<ftk::ClipRectEnabledState> clipRectEnabledState;
            std::unique_ptr<ftk::ClipRectState> clipRectState;
            ftk::ImageOptions imageOptions;

            // Let the renderer cache the thumbnail textures, so the same
            // thumbnail is uploaded once rather than on every frame.
            //
            // The video draw path deliberately does the opposite, because a
            // decoded frame is a new image every time and caching it would only
            // fill the cache with textures that are never looked up again.
            // Thumbnails are the other case: the same images are held for as
            // long as their items are in view and drawn on every frame, so they
            // are worth keying a cache on. On a 198 item timeline with the
            // tracks expanded this is the difference between 3ms and 15ms a
            // frame, for about 5MB of texture memory.
            imageOptions.cache = true;

            for (size_t i = 0; i < p.tracks.size() && i < p.visible.size(); ++i)
            {
                const auto& track = p.tracks[i];
                if (TrackType::Video != track.type)
                    continue;
                for (size_t j = p.visible[i].begin; j < p.visible[i].end; ++j)
                {
                    const auto& item = track.items[j];
                    if (ItemType::Video != item.type || item.media.empty())
                        continue;

                    const ftk::Box2I geom = Private::getGeom(track, item, g.min);
                    const ftk::Box2I insideGeom = Private::getInsideGeom(geom, p.size.border);
                    const ftk::Box2I mediaGeom = p.getMediaGeom(
                        insideGeom,
                        _displayOptions,
                        _displayOptions.thumbnailHeight);

                    for (const auto& media : item.media)
                    {
                        if (!media.image)
                            continue;
                        const ftk::Box2I box(
                            mediaGeom.min.x + media.x,
                            mediaGeom.min.y,
                            media.w,
                            _displayOptions.thumbnailHeight);
                        if (!ftk::intersects(box, drawRect))
                            continue;

                        if (!clipRectEnabledState)
                        {
                            clipRectEnabledState.reset(new ftk::ClipRectEnabledState(render));
                            clipRectState.reset(new ftk::ClipRectState(render));
                            render->setClipRectEnabled(true);
                        }

                        // A thumbnail at the end of an item runs past it, so
                        // the item masks its own thumbnails, and each is cut
                        // where the next starts; see requestThumbnails().
                        const ftk::Box2I visibleBox(
                            box.min.x,
                            box.min.y,
                            media.visibleW > 0 ? media.visibleW : media.w,
                            box.h());
                        render->setClipRect(ftk::intersect(
                            ftk::intersect(mediaGeom, visibleBox),
                            ftk::intersect(clipRectState->getClipRect(), drawRect)));

                        render->drawImage(
                            p.colors.get(media.image),
                            box,
                            ftk::Color4F(1.F, 1.F, 1.F, media.alpha),
                            imageOptions);
                    }
                }
            }

            p.colors.prune();
        }

        void TimelineItem::_drawItemLabels(
            const ftk::Box2I& drawRect,
            const ftk::DrawEvent& event)
        {
            FTK_P();
            const ftk::Box2I& g = getGeometry();
            const bool enabled = isEnabled();

            for (size_t i = 0; i < p.tracks.size() && i < p.visible.size(); ++i)
            {
                auto& track = p.tracks[i];
                for (size_t j = p.visible[i].begin; j < p.visible[i].end; ++j)
                {
                    auto& item = track.items[j];
                    const ftk::Box2I geom = Private::getGeom(track, item, g.min);
                    const ftk::Box2I insideGeom = Private::getInsideGeom(geom, p.size.border);
                    const ftk::Box2I labelGeom(
                        insideGeom.min.x + p.size.margin,
                        insideGeom.min.y + p.size.margin,
                        item.labelSize.w,
                        p.size.itemFontMetrics.lineHeight);
                    const ftk::Box2I durationGeom(
                        insideGeom.max.x - item.durationSize.w - p.size.margin,
                        insideGeom.min.y + p.size.margin,
                        item.durationSize.w,
                        p.size.itemFontMetrics.lineHeight);

                    // The text is masked to the item, so a label that falls
                    // outside it draws nothing. Narrow items are the common
                    // case in a long timeline, and testing this rather than
                    // just the draw rectangle keeps them from costing a draw
                    // call each to render nothing.
                    const ftk::Box2I textRect = ftk::intersect(insideGeom, drawRect);
                    const bool drawLabel = ftk::intersects(labelGeom, textRect);
                    const bool drawDuration =
                        ftk::intersects(durationGeom, textRect) &&
                        !ftk::intersects(durationGeom, labelGeom);
                    if (!drawLabel && !drawDuration)
                        continue;

                    std::unique_ptr<ftk::ClipRectEnabledState> clipRectEnabledState;
                    std::unique_ptr<ftk::ClipRectState> clipRectState;
                    if (!ftk::contains(insideGeom, labelGeom) ||
                        !ftk::contains(insideGeom, durationGeom))
                    {
                        clipRectEnabledState.reset(new ftk::ClipRectEnabledState(event.render));
                        clipRectState.reset(new ftk::ClipRectState(event.render));
                        event.render->setClipRectEnabled(true);
                        event.render->setClipRect(textRect);
                    }

                    // Black or white from the clip's own color rather than
                    // the style's text color: the clip colors are the same
                    // in every style, dark by default and often light when
                    // they come from the file.
                    const ftk::Color4F color = (enabled && item.enabled) ?
                        ftk::contrastColor(Private::getColor(item, _displayOptions, true)) :
                        event.style->getColorRole(ftk::ColorRole::TextDisabled);
                    if (drawLabel)
                    {
                        if (!item.label.empty() && item.labelGlyphs.empty())
                        {
                            item.labelGlyphs = event.fontSystem->getGlyphs(
                                item.label,
                                p.size.itemFontInfo);
                        }
                        event.render->drawText(
                            item.labelGlyphs,
                            p.size.itemFontMetrics,
                            labelGeom.min,
                            color);
                    }
                    if (drawDuration)
                    {
                        if (!item.durationLabel.empty() && item.durationGlyphs.empty())
                        {
                            item.durationGlyphs = event.fontSystem->getGlyphs(
                                item.durationLabel,
                                p.size.itemFontInfo);
                        }
                        event.render->drawText(
                            item.durationGlyphs,
                            p.size.itemFontMetrics,
                            durationGeom.min,
                            color);
                    }
                }
            }
        }







        void TimelineItem::_tracksUpdate()
        {
            FTK_P();
            for (const auto& track : p.tracks)
            {
                const bool visible = _isTrackVisible(track.index);
                track.label->setVisible(!_displayOptions.minimize && visible);
                track.durationLabel->setVisible(!_displayOptions.minimize && visible);
            }
        }

        void TimelineItem::_textUpdate()
        {
            FTK_P();
            for (auto& track : p.tracks)
            {
                const OTIO_NS::RationalTime duration = track.timeRange.duration();
                const bool khz =
                    TrackType::Audio == track.type ?
                    (duration.rate() >= 1000.0) :
                    false;
                const OTIO_NS::RationalTime rescaled = duration.rescaled_to(_data->speed);
                const std::string label = ftk::Format("{0}, {1}{2}").
                    arg(_data->timeUnitsModel->getDurationLabel(rescaled)).
                    arg(khz ? (duration.rate() / 1000.0) : duration.rate()).
                    arg(khz ? "kHz" : "FPS");
                track.durationLabel->setText(label);

                for (auto& item : track.items)
                {
                    item.durationLabel = _getDurationLabel(item.timeRange.duration());
                }
            }
            p.size.init = true;
            setSizeUpdate();
            setDrawUpdate();
        }
    }
}
