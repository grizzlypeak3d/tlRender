// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/Timeline/Export.h>

#include <opentimelineio/version.h>
#include <opentime/timeRange.h>

#include <cstdint>
#include <vector>

namespace tl
{
    //! How a timeline's times correspond to its media's, for a timeline whose
    //! media times increase all the way through (see
    //! Timeline::isMediaTimeContinuous()): one media, played in pieces. A
    //! sequence read with its missing frames left out is a piece for each run
    //! of frames it has, put end to end; a clip trimmed at its head is one
    //! piece that starts part way into its media.
    //!
    //! What is said about a frame -- a marker, a drawing -- is kept in the
    //! media's time, so that it stays with the frame however the timeline is
    //! cut, and shown at the timeline's.
    //!
    //! A map with no pieces is a timeline whose times are its media's
    //! already, or one that has no single media time: times pass through as
    //! they are.
    struct TL_TIMELINE_API_TYPE MediaTimeMap
    {
        //! A run of frames: where it starts in the timeline and in the
        //! media, and how many frames it is.
        struct TL_TIMELINE_API_TYPE Piece
        {
            int64_t timeline = 0;
            int64_t media = 0;
            int64_t count = 0;

            bool operator == (const Piece&) const = default;
        };

        //! The rate of both times.
        double rate = 0.0;
        //! The pieces, in order.
        std::vector<Piece> pieces;

        //! Whether times pass through as they are.
        TL_TIMELINE_API bool isIdentity() const;

        //! The media time of a timeline time. A time before the first piece
        //! or after the last counts on from it.
        TL_TIMELINE_API OTIO_NS::RationalTime toMedia(const OTIO_NS::RationalTime&) const;

        //! The timeline time that shows a media time. A frame the timeline
        //! leaves out is at the frame showing before it; one before the
        //! first piece or after the last counts on from it, off the end of
        //! the timeline, so that it comes back as it was.
        TL_TIMELINE_API OTIO_NS::RationalTime fromMedia(const OTIO_NS::RationalTime&) const;

        //! The media times of a range of timeline times, by its first and
        //! last frames.
        TL_TIMELINE_API OTIO_NS::TimeRange toMedia(const OTIO_NS::TimeRange&) const;

        //! The timeline times of a range of media times, by its first and
        //! last frames.
        TL_TIMELINE_API OTIO_NS::TimeRange fromMedia(const OTIO_NS::TimeRange&) const;

        bool operator == (const MediaTimeMap&) const = default;
    };
}
