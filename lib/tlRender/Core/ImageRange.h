// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/Core/Export.h>

#include <ftk/Core/Image.h>

#include <array>
#include <optional>
#include <vector>

namespace tl
{
    //! The least and the greatest of the values of a channel.
    struct TL_CORE_API_TYPE ImageRange
    {
        float min = 0.F;
        float max = 0.F;

        bool operator == (const ImageRange&) const = default;
    };

    //! The ranges of an image's channels as they are drawn: red, green,
    //! blue and alpha. An image of one channel is drawn as gray, so its
    //! range is that of all three. A channel's is unset where there is
    //! none: an image with no alpha channel, or a channel with nothing
    //! finite in it.
    struct TL_CORE_API_TYPE ImageRanges
    {
        std::array<std::optional<ImageRange>, 4> channels;

        bool operator == (const ImageRanges&) const = default;
    };

    //! Get the ranges of an image's channels: the least and the greatest
    //! value of each, as the renderers draw them, integer types from zero
    //! to one. What is not a finite number is left out.
    //!
    //! All are unset for an image whose pixels are not in memory, and for
    //! the YUV and packed types.
    TL_CORE_API ImageRanges getImageRanges(const std::shared_ptr<ftk::Image>&);

    //! Get the range of an RGBA_F32 image's red, green and blue taken
    //! together, for setting levels by. A value at either end that stands
    //! apart is left out: one that is farther from the rest than so many
    //! times the rest's own extent, such as the ten billion a renderer
    //! writes for depth where there is nothing. A picture of two values
    //! has nothing apart. Unset for an image of another type, or with
    //! nothing finite in it.
    TL_CORE_API std::optional<ImageRange> getImageColorRange(
        const std::shared_ptr<ftk::Image>&,
        float apart = 1000.F);

    //! How many of an image's pixels have each value: a count for each of
    //! so many equal steps across a range, for each of red, green and blue.
    struct TL_CORE_API_TYPE ImageHistogram
    {
        //! The range the steps are across.
        ImageRange range;
        //! The counts for red, green and blue. Empty when there is nothing
        //! to count.
        std::array<std::vector<uint32_t>, 3> channels;

        bool operator == (const ImageHistogram&) const = default;
    };

    //! Get the histogram of an RGBA_F32 image, in so many steps across the
    //! range given. Values outside the range are counted at its ends, and
    //! what is not a finite number is left out. Nothing is counted for an
    //! image of another type, a range with no width, or no steps.
    TL_CORE_API ImageHistogram getImageHistogram(
        const std::shared_ptr<ftk::Image>&,
        const ImageRange&,
        size_t steps = 256);
}
