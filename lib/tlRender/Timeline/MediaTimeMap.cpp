// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/Timeline/MediaTimeMap.h>

#include <algorithm>
#include <cmath>

namespace tl
{
    namespace
    {
        int64_t toFrame(const OTIO_NS::RationalTime& value, double rate)
        {
            return static_cast<int64_t>(std::llround(value.rescaled_to(rate).value()));
        }

        OTIO_NS::TimeRange toRange(int64_t first, int64_t last, double rate)
        {
            return OTIO_NS::TimeRange(
                OTIO_NS::RationalTime(static_cast<double>(first), rate),
                OTIO_NS::RationalTime(static_cast<double>(std::max<int64_t>(last - first + 1, 1)), rate));
        }
    }

    bool MediaTimeMap::isIdentity() const
    {
        return pieces.empty() || rate <= 0.0;
    }

    OTIO_NS::RationalTime MediaTimeMap::toMedia(const OTIO_NS::RationalTime& value) const
    {
        if (isIdentity())
        {
            return value;
        }
        const int64_t frame = toFrame(value, rate);
        // The last piece that starts at or before the frame; the first
        // piece for a frame before them all.
        const Piece* piece = &pieces.front();
        for (const auto& i : pieces)
        {
            if (i.timeline <= frame)
            {
                piece = &i;
            }
        }
        return OTIO_NS::RationalTime(
            static_cast<double>(piece->media + (frame - piece->timeline)),
            rate);
    }

    OTIO_NS::RationalTime MediaTimeMap::fromMedia(const OTIO_NS::RationalTime& value) const
    {
        if (isIdentity())
        {
            return value;
        }
        const int64_t frame = toFrame(value, rate);
        const Piece* piece = &pieces.front();
        for (const auto& i : pieces)
        {
            if (i.media <= frame)
            {
                piece = &i;
            }
        }
        int64_t offset = frame - piece->media;
        if (offset >= piece->count && piece != &pieces.back())
        {
            // A frame that was left out: the one showing before it.
            offset = piece->count - 1;
        }
        return OTIO_NS::RationalTime(
            static_cast<double>(piece->timeline + offset),
            rate);
    }

    OTIO_NS::TimeRange MediaTimeMap::toMedia(const OTIO_NS::TimeRange& value) const
    {
        if (isIdentity())
        {
            return value;
        }
        return toRange(
            toFrame(toMedia(value.start_time()), rate),
            toFrame(toMedia(value.end_time_inclusive()), rate),
            rate);
    }

    OTIO_NS::TimeRange MediaTimeMap::fromMedia(const OTIO_NS::TimeRange& value) const
    {
        if (isIdentity())
        {
            return value;
        }
        return toRange(
            toFrame(fromMedia(value.start_time()), rate),
            toFrame(fromMedia(value.end_time_inclusive()), rate),
            rate);
    }
}
