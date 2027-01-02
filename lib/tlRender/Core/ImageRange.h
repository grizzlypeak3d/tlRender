// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/Core/Export.h>

#include <ftk/Core/Image.h>

#include <array>
#include <list>
#include <optional>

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

    //! The ranges of the images last asked about, so that an image drawn
    //! more than once is read once.
    class TL_CORE_API_TYPE ImageRangeCache
    {
    public:
        //! Get the ranges of an image.
        TL_CORE_API ImageRanges get(const std::shared_ptr<ftk::Image>&);

    private:
        struct Item
        {
            std::weak_ptr<ftk::Image> image;
            const ftk::Image* key = nullptr;
            ImageRanges ranges;
        };
        std::list<Item> _items;
    };
}
