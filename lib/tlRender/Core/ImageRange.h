// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/Core/Export.h>

#include <ftk/Core/Image.h>

#include <list>
#include <optional>

namespace tl
{
    //! The least and the greatest of an image's color values.
    struct TL_CORE_API_TYPE ImageRange
    {
        float min = 0.F;
        float max = 0.F;

        bool operator == (const ImageRange&) const = default;
    };

    //! Get the range of an image's color: the least and the greatest value
    //! of its channels taken together, as the renderers draw them, integer
    //! types from zero to one. The alpha is left out, and so is what is not
    //! a finite number.
    //!
    //! Unset for an image whose pixels are not in memory, for the YUV and
    //! packed types, and for an image with nothing finite in it.
    TL_CORE_API std::optional<ImageRange> getImageRange(const std::shared_ptr<ftk::Image>&);

    //! The ranges of the images last asked about, so that an image drawn
    //! more than once is read once.
    class TL_CORE_API_TYPE ImageRangeCache
    {
    public:
        //! Get the range of an image.
        TL_CORE_API std::optional<ImageRange> get(const std::shared_ptr<ftk::Image>&);

    private:
        struct Item
        {
            std::weak_ptr<ftk::Image> image;
            const ftk::Image* key = nullptr;
            std::optional<ImageRange> range;
        };
        std::list<Item> _items;
    };
}
