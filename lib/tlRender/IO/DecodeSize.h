// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/IO/Export.h>
#include <tlRender/IO/IO.h>

#include <optional>

namespace tl
{
    //! The size pictures are decoded at: their own, or a half, a quarter or
    //! an eighth of it each way.
    //!
    //! A smaller picture takes less to decode where the reader can decode
    //! less (a camera format whose library does), and everywhere takes less
    //! memory to keep and less to draw, so more frames fit in a cache and a
    //! slower machine keeps up. The picture is still laid out, measured and
    //! drawn on at its own size (VideoData::size).
    enum class TL_IO_API_TYPE DecodeSize
    {
        Full,
        Half,
        Quarter,
        Eighth,

        Count,
        First = Full
    };
    FTK_ENUM(TL_IO_API, DecodeSize);

    //! Get what a size divides a picture's width and height by.
    TL_IO_API int getDivisor(DecodeSize);

    //! Get the size a picture of a given size is decoded at, rounded up.
    TL_IO_API ftk::Size2I getDecodedSize(const ftk::Size2I&, int divisor);

    //! Get the I/O options that ask for a size, as "DecodeSize".
    TL_IO_API IOOptions getOptions(DecodeSize);

    //! Get the size the I/O options ask for. Nothing when they do not say,
    //! which leaves it to the reader: the picture's own size, unless the
    //! reader knows the machine cannot keep up with that.
    TL_IO_API std::optional<DecodeSize> getDecodeSize(const IOOptions&);

    //! Reduce an image, each pixel the average of the pixels it stands
    //! for. The type, the layout and the tags are kept. Returns nothing
    //! for an image that cannot be reduced: one kept on the GPU, one in
    //! another byte order, or a type this does not know.
    TL_IO_API std::shared_ptr<ftk::Image> reduceImage(
        const std::shared_ptr<ftk::Image>&,
        int divisor);

    //! Give a decoded frame the size the options ask for: for a reader
    //! that cannot decode smaller, called where the frame was decoded. A
    //! frame its reader already decoded smaller, and one that cannot be
    //! reduced, are left as they are.
    TL_IO_API void applyDecodeSize(VideoData&, const IOOptions&);
}
