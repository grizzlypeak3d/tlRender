// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/UI/TimelineItem.h>

#include <tlRender/UI/ThumbnailColors.h>
#include <tlRender/UI/ThumbnailSystem.h>

#include <ftk/UI/Label.h>
#include <ftk/UI/Spacer.h>

#include <chrono>

namespace tl
{
    namespace ui
    {
        //! Item kinds the timeline draws.
        enum class ItemType
        {
            Video,
            Audio,
            Gap
        };

        struct TimelineItem::Private
        {
            std::shared_ptr<Timeline> timeline;

            //! The thumbnails in the display's color.
            ThumbnailColors colors;

            //! Null when the item is drawn from a timeline that is not being
            //! played. Everything the player provides -- the current time, the
            //! in/out range, the cache -- is drawn only when it has a value,
            //! so leaving it out draws a timeline without them.
            std::shared_ptr<Player> player;
            std::optional<OTIO_NS::RationalTime> currentTime;
            std::optional<OTIO_NS::TimeRange> inOutRange;
            PlayerCacheInfo cacheInfo;
            bool stopOnScrub = true;
            std::shared_ptr<ftk::Observable<bool> > scrub;
            std::shared_ptr<ftk::Observable<std::optional<OTIO_NS::RationalTime> > > timeScrub;
            std::shared_ptr<ftk::Observable<std::optional<OTIO_NS::RationalTime> > > timeHover;
            //! See TimelineRuler: the hover stays unset at the time a click
            //! landed on until the cursor reaches another.
            std::optional<OTIO_NS::RationalTime> hoverSuppress;
            //! Where the pointer was when the scale changed: the time under
            //! it is not said again until it has moved from there.
            std::optional<ftk::V2I> hoverSuppressPos;
            std::vector<int> frameMarkers;
            ItemColors itemColors;

            //! Names the timeline when there is more than one of them drawn.
            //! Empty otherwise, and then it takes up no room.
            std::string label;

            //! A clip or gap.
            struct Item
            {
                ItemType type = ItemType::Gap;
                OTIO_NS::TimeRange timeRange;
                OTIO_NS::TimeRange availableRange;
                OTIO_NS::TimeRange trimmedRange;
                //! For an image sequence, how far its file numbers are from
                //! its media time (getSequenceOffset()).
                std::optional<OTIO_NS::RationalTime> sequenceOffset;

                //! Both colors are kept so that toggling DisplayOptions
                //! clipColors is a redraw rather than a rebuild.
                ftk::Color4F defaultColor;
                std::optional<ftk::Color4F> otioColor;

                //! Set from outside the timeline: the caller knows something
                //! about this item that the timeline does not. Drawn as an
                //! outline rather than as the item's color, which already
                //! says what kind of item it is and may carry a color the
                //! timeline was authored with.
                std::optional<ftk::Color4F> markerColor;

                bool enabled = true;
                std::string label;
                std::string durationLabel;

                //! Media, for clips. Resolved through the timeline so the item
                //! follows the media reference key.
                ftk::Path path;
                //! The timeline the media lives in. A bundle's media are
                //! byte ranges rather than files, so a thumbnail is asked for
                //! by naming the timeline as well as the media, and nothing
                //! has to carry the byte ranges around.
                ftk::Path timelinePath;

                //! The audio file chosen alongside the timeline's own file.
                //! The video file does not record it, so a thumbnail or a
                //! waveform asked for without it is about a timeline that
                //! has no audio.
                ftk::Path timelineAudioPath;
                IOOptions ioOptions;

                //! Horizontal placement relative to the timeline origin. This
                //! depends only on the scale, so scrolling does not invalidate
                //! it.
                int x = 0;
                int w = 0;

                //! Text, measured when the style or the display options change.
                ftk::Size2I labelSize;
                ftk::Size2I durationSize;
                std::vector<std::shared_ptr<ftk::Glyph> > labelGlyphs;
                std::vector<std::shared_ptr<ftk::Glyph> > durationGlyphs;

                //! Thumbnails and waveforms. The timeline requests these for
                //! the items in view and cancels the rest, so a long timeline
                //! does not queue work it will never draw.
                std::optional<IOInfo> ioInfo;
                InfoRequest infoRequest;
                std::map<OTIO_NS::RationalTime, ThumbnailRequest> thumbnailRequests;
                //! Kept through a change of scale: they are of frames on a
                //! grid, and most of those wanted at the new scale are
                //! among them; see requestThumbnails().
                std::map<OTIO_NS::RationalTime, std::shared_ptr<ftk::Image> > thumbnails;
                //! When each thumbnail that is still fading in came.
                std::map<OTIO_NS::RationalTime, std::chrono::steady_clock::time_point> thumbnailFades;

                //! A waveform chunk: its mesh, as wide as it was asked for,
                //! and how long it is of, in the item's time.
                struct Waveform
                {
                    std::shared_ptr<ftk::TriMesh2F> mesh;
                    int width = 0;
                    double duration = 0.0;
                };
                std::map<OTIO_NS::RationalTime, WaveformRequest> waveformRequests;
                std::map<OTIO_NS::RationalTime, Waveform> waveforms;
                //! The waveforms from before the scale changed, drawn as
                //! wide as their time now is until the chunks of the new
                //! scale have theirs: dropped at once, the strip flickered
                //! empty for every frame of a resize.
                std::map<OTIO_NS::RationalTime, Waveform> waveformsStale;
                //! When each waveform that is still fading in came.
                std::map<OTIO_NS::RationalTime, std::chrono::steady_clock::time_point> waveformFades;

                //! One thumbnail or waveform chunk, placed relative to the
                //! item's media area. The place is kept with the thumbnail
                //! rather than counted off while drawing, so that a chunk that
                //! has not arrived yet leaves a hole instead of shifting the
                //! ones after it.
                struct Media
                {
                    int x = 0;
                    int w = 0;

                    //! How much of it shows: a thumbnail is cut where the
                    //! next one starts.
                    int visibleW = 0;

                    std::shared_ptr<ftk::Image> image;
                    std::shared_ptr<ftk::TriMesh2F> mesh;

                    //! How far it has faded in.
                    float alpha = 1.F;

                    //! How much wider than it was made a waveform is drawn.
                    float scaleX = 1.F;
                };
                std::vector<Media> media;
            };

            struct Track
            {
                int index = 0;
                TrackType type = TrackType::None;
                OTIO_NS::TimeRange timeRange;
                std::shared_ptr<ftk::Label> label;
                std::shared_ptr<ftk::Label> durationLabel;
                std::vector<Item> items;
                ftk::Size2I size;
                ftk::Box2I geom;
                int clipHeight = 0;
                bool visible = true;
            };
            std::vector<Track> tracks;
            int firstVideoTrack = -1;
            int firstAudioTrack = -1;

            //! Stamp the item colors onto the items. Done when either the
            //! colors or the tracks change, so that a color asked for before
            //! the timeline was read is not lost.
            void itemColorsUpdate();

            //! A half open range of item indices within a track. Items within a
            //! track are ordered by time, so these come from a binary search
            //! rather than a scan.
            struct Range
            {
                size_t begin = 0;
                size_t end = 0;
            };

            //! The items to draw, and the wider band of items to ask the
            //! thumbnail system for so that scrolling does not reveal empty
            //! clips. Items that fall out of the active band have their
            //! requests cancelled.
            std::vector<Range> visible;
            std::vector<Range> active;
            std::vector<Range> activePrev;
            ftk::Box2I activeRect;

            //! Zero size widgets that carry the screenshot tags for the items,
            //! which are data rather than widgets, so the documentation tool
            //! can still find an example of each kind.
            struct TagProxies
            {
                std::shared_ptr<ftk::Spacer> videoClip;
                std::shared_ptr<ftk::Spacer> audioClip;
                std::shared_ptr<ftk::Spacer> gap;
            };
            TagProxies tagProxies;

            struct SizeData
            {
                bool init = true;
                int margin = 0;
                int spacing = 0;
                int border = 0;
                int handle = 0;
                ftk::FontInfo fontInfo;
                ftk::FontMetrics fontMetrics;

                //! Bold, so a timeline's name reads as a heading over its
                //! tracks rather than as more of the writing in them.
                ftk::FontInfo labelFontInfo;
                ftk::FontMetrics labelFontMetrics;

                //! Wider than the margin inside the tracks: the name sits on
                //! a band of its own with drawing above and below it, and
                //! needs the room to read as separate from both.
                int labelMargin = 0;

                ftk::FontInfo itemFontInfo;
                ftk::FontMetrics itemFontMetrics;
                int labelHeight = 0;
                ftk::Box2I scrollArea;
                ftk::Size2I sizeHint;
            };
            SizeData size;

            //! Meshes reused between frames so that batching does not allocate
            //! every time the playhead moves.
            struct DrawData
            {
                ftk::TriMesh2F items;
                ftk::TriMesh2F markers;
                ftk::TriMesh2F mediaBackgrounds;
                ftk::TriMesh2F waveforms;
                //! The waveforms that are fading in, a draw call each, and
                //! how far each has.
                std::vector<std::pair<ftk::TriMesh2F, float> > waveformsFading;
                ftk::TriMesh2F cache;
            };
            DrawData draw;

            //! Whether a thumbnail or a waveform drawn last was fading in:
            //! drawn again at the next tick.
            bool fading = false;

            enum class MouseMode
            {
                None,
                CurrentTime
            };
            MouseMode mouseMode = MouseMode::None;

            // Where the press found the player, for a press that is
            // cancelled: the first finger of a touch gesture is not
            // scrubbing, and puts back what it changed.
            std::optional<OTIO_NS::RationalTime> pressTime;
            Playback pressPlayback = Playback::Stop;

            // Where a drag has got to while the frame it last asked for is
            // still being read, and when it asked; see mouseMoveEvent().
            std::optional<OTIO_NS::RationalTime> scrubPending;
            std::chrono::steady_clock::time_point scrubSeekTime;

            std::shared_ptr<ThumbnailSystem> thumbnailSystem;

            std::shared_ptr<ftk::Observer<OTIO_NS::RationalTime> > currentTimeObserver;
            std::shared_ptr<ftk::Observer<OTIO_NS::TimeRange> > inOutRangeObserver;
            std::shared_ptr<ftk::Observer<PlayerCacheInfo> > cacheInfoObserver;
            std::shared_ptr<ftk::Observer<bool> > timeUnitsObserver;

            //! Get the items of a track that cover the given horizontal span,
            //! relative to the timeline origin.
            static Range getRange(
                const std::vector<Item>&,
                int x0,
                int x1);

            //! Get the color to draw an item with.
            static ftk::Color4F getColor(
                const Item&,
                const DisplayOptions&,
                bool enabled);

            //! Get an item's place on screen.
            static ftk::Box2I getGeom(
                const Track&,
                const Item&,
                const ftk::V2I& origin);

            //! Get the part of an item inside its border, which is what is
            //! actually drawn.
            static ftk::Box2I getInsideGeom(
                const ftk::Box2I&,
                int border);

            //! Get the part of an item that thumbnails or a waveform occupy.
            ftk::Box2I getMediaGeom(
                const ftk::Box2I& insideGeom,
                const DisplayOptions&,
                int height) const;

            //! Get the width one thumbnail occupies, from the media's aspect
            //! ratio. Zero until the media information arrives.
            static int getThumbnailWidth(
                const Item&,
                const DisplayOptions&);

            //! Ask the thumbnail system for the thumbnails or the waveform
            //! chunks an item needs, and let go of the ones it no longer does.
            void requestThumbnails(
                Item&,
                const ftk::Box2I& mediaGeom,
                const ftk::Box2I& activeRect,
                const DisplayOptions&,
                const ItemData&);
            void requestWaveforms(
                Item&,
                const ftk::Box2I& mediaGeom,
                const ftk::Box2I& activeRect,
                const DisplayOptions&,
                const ItemData&);

            void cancelRequests(Item&);
            //! Take an item's request ids without cancelling them, so that a
            //! whole timeline's worth can be cancelled in one call.
            void takeRequests(Item&, std::vector<uint64_t>&);
        };
    }
}
