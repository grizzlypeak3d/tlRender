// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/UI/Export.h>
#include <tlRender/Timeline/ColorOptions.h>
#include <tlRender/Timeline/OTIOVersion.h>
#include <tlRender/Timeline/TimeUnits.h>
#include <tlRender/Timeline/Timeline.h>

#include <ftk/UI/Style.h>

#include <ftk/Core/Color.h>
#include <ftk/Core/Util.h>

#include <opentimelineio/item.h>

namespace tl
{
    namespace ui
    {
        //! Item data.
        struct TL_UI_API_TYPE ItemData
        {
            //! The timeline's frame rate, which durations are shown at.
            double speed = 0.0;
            //! The directory relative media paths are read against: the
            //! timeline's protocol and directory.
            std::string dir;
            //! The options the timeline was opened with. The items read their
            //! thumbnails and waveforms with its path and I/O options.
            Options options;
            //! The time units model the time and duration labels are shown in.
            std::shared_ptr<ITimeUnitsModel> timeUnitsModel;

            //! How to turn a time on the timeline into the time to show for
            //! it, which are not always the same: a sequence read with frames
            //! left out is played at the length of the frames it has, so
            //! counting from the start does not name the frame. Left unset the
            //! two are the same. Only positions go through this; a duration is
            //! a length either way.
            std::function<
                OTIO_NS::RationalTime(const OTIO_NS::RationalTime&)> toMediaTime;
        };

        //! In/out points display options.
        enum class TL_UI_API_TYPE InOutDisplay
        {
            //! Mark the range between the in and out points.
            InsideRange,
            //! Mark the parts of the timeline outside the in and out points.
            OutsideRange,

            Count,
            First = InsideRange
        };
        FTK_ENUM(TL_UI_API, InOutDisplay);

        //! Get the color the in/out range is shown in.
        TL_UI_API ftk::Color4F getInOutColor();
        
        //! Cache display options.
        enum class TL_UI_API_TYPE CacheDisplay
        {
            VideoAndAudio,
            VideoOnly,

            Count,
            First = VideoAndAudio
        };
        FTK_ENUM(TL_UI_API, CacheDisplay);

        //! Waveform primitive type.
        enum class TL_UI_API_TYPE WaveformPrim
        {
            Mesh,
            Image,

            Count,
            First = Mesh
        };
        FTK_ENUM(TL_UI_API, WaveformPrim);

        //! Item options.
        struct TL_UI_API_TYPE ItemOptions
        {
            //! Whether the items take the mouse and keyboard, to seek, scroll,
            //! and zoom. Off for a timeline that is only looked at.
            bool inputEnabled = true;

            bool operator == (const ItemOptions&) const = default;
        };

        //! Colors for timeline items, keyed by track and then by where the
        //! item starts within that track. Both are needed: tracks run over
        //! the same times, so a start time on its own would color a video
        //! clip and whatever the audio track happens to have beside it.
        //! Drawn as an outline around the item rather than as its color.
        typedef std::map<int, std::map<OTIO_NS::RationalTime, ftk::Color4F> > ItemColors;

        //! Display options.
        struct TL_UI_API_TYPE DisplayOptions
        {
            //! How the in and out points are drawn on the ruler.
            InOutDisplay inOutDisplay = InOutDisplay::InsideRange;
            //! Which of the cache is drawn on the ruler.
            CacheDisplay cacheDisplay = CacheDisplay::VideoAndAudio;

            //! Show only the first video and first audio track, as strips
            //! without labels, and scroll horizontally only.
            bool minimize = true;

            //! Background of the timeline area; None lets whatever is
            //! underneath show through, for overlay layouts.
            ftk::ColorRole background = ftk::ColorRole::Window;

            //! Color items using the color the OTIO item carries, where it
            //! has one. Items without a color are unaffected.
            bool clipColors = true;

            //! Whether video clips show thumbnails.
            bool thumbnails = true;
            //! Thumbnail height in pixels, not scaled by the display scale.
            //! The width follows from the media's aspect ratio.
            int thumbnailHeight = 100;
            //! Whether audio clips show waveforms.
            bool waveforms = true;
            //! Width in pixels of each waveform tile.
            int waveformWidth = 50;
            //! Waveform height in pixels, not scaled by the display scale.
            int waveformHeight = 50;
            //! Waveform primitive type. Waveforms are drawn as meshes whatever
            //! it is set to; a change only requests them again.
            WaveformPrim waveformPrim = WaveformPrim::Mesh;

            //! The size of the band thumbnails and waveforms are requested for,
            //! as a multiple of the visible area about its center, so that
            //! scrolling finds them started. Items that leave the band let
            //! theirs go.
            float clipRectScale = 2.F;

            //! How long a thumbnail or a waveform takes to fade in when it
            //! comes, in seconds; zero for at once.
            float fade = .5F;

            //! The OpenColorIO options thumbnails are colored with.
            OCIOOptions ocio;
            //! The LUT options thumbnails are colored with.
            LUTOptions lut;
            //! The look thumbnails are colored with; see IRender::setLook().
            std::vector<LookItem> look;

            bool operator == (const DisplayOptions&) const = default;
        };

        //! Marker.
        struct TL_UI_API_TYPE Marker
        {
            //! Marker name.
            std::string name;
            //! Marker color; see getMarkerColor().
            ftk::Color4F color;
            //! The marked range, in the time of the item the marker is on.
            OTIO_NS::TimeRange range;

            TL_UI_API bool operator == (const Marker&) const;
            TL_UI_API bool operator != (const Marker&) const;
        };

        //! Get the markers from an item.
        TL_UI_API std::vector<Marker> getMarkers(const OTIO_NS::Item*);

#if TLRENDER_OTIO_ITEM_COLOR
        //! Convert an OTIO color.
        //!
        //! The components are sRGB encoded and range from zero to one, which
        //! is what the user interface works in, so they are used as they are.
        TL_UI_API ftk::Color4F toColor(const OTIO_NS::Color&);
#endif // TLRENDER_OTIO_ITEM_COLOR

#if TLRENDER_OTIO_MARKER_COLOR
        //! Convert a marker color, which is optional; markers without one are
        //! given the color OTIO uses by default.
        TL_UI_API ftk::Color4F getMarkerColor(const std::optional<OTIO_NS::Color>&);
#else // TLRENDER_OTIO_MARKER_COLOR
        //! Convert a marker color, which older OpenTimelineIO gives by name.
        TL_UI_API ftk::Color4F getMarkerColor(const std::string&);
#endif // TLRENDER_OTIO_MARKER_COLOR

        //! Get a marker's color, with the exact color tlRender writes beside
        //! the name brought back (see tl::getOTIOMarkerColor()).
        TL_UI_API ftk::Color4F getMarkerColor(const OTIO_NS::Marker*);

        //! Get the color for an item, which is the color the OTIO item carries
        //! where it has one, and the given default otherwise.
        TL_UI_API ftk::Color4F getItemColor(
            const OTIO_NS::Item*,
            const ftk::Color4F& defaultColor,
            const DisplayOptions&);

        //! \name Serialize
        ///@{

        TL_UI_API void to_json(nlohmann::json&, const ItemOptions&);
        TL_UI_API void to_json(nlohmann::json&, const DisplayOptions&);

        TL_UI_API void from_json(const nlohmann::json&, ItemOptions&);
        TL_UI_API void from_json(const nlohmann::json&, DisplayOptions&);

        ///@}
    }
}
