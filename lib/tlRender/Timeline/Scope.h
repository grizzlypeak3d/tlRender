// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/Timeline/Export.h>

#include <ftk/Core/Image.h>
#include <ftk/Core/Util.h>
#include <ftk/Core/Vector.h>

#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace tl
{
    //! \name Scopes
    ///@{

    //! Scopes.
    enum class TL_TIMELINE_API_TYPE Scope
    {
        Waveform,    //!< The luma down each column, with Rec. 709 weights
        RGBWaveform, //!< The red, green and blue channels over one another
        RGBParade,   //!< The red, green and blue channels side by side
        Vectorscope, //!< The chroma, Cb across and Cr up, Rec. 709
        Histogram,   //!< How many pixels have each value, for each channel

        Count,
        First = Waveform
    };
    FTK_ENUM(TL_TIMELINE_API, Scope);

    //! Draw a scope of a picture, brighter where more pixels are.
    //!
    //! - The waveforms: each column is the picture's values in that
    //!   column, zero at the bottom and one at the top.
    //! - The vectorscope: each pixel at its chroma, neutral in the middle,
    //!   Cb to the right and Cr up, each from -0.5 to 0.5. It is drawn
    //!   square, in the middle of the size given.
    //! - The histogram: values from zero at the left to one at the right,
    //!   and for each channel a bar as tall as the number of pixels with
    //!   the value, scaled so that the tallest bar inside the ends fills
    //!   the height.
    //!
    //! Values outside zero to one are drawn at the ends, and pixels with
    //! no alpha are left out.
    //!
    //! The picture is RGBA_U8 or RGBA_F32, in the values to measure: for
    //! what a viewer shows, the picture as it is drawn there. The scope is
    //! RGBA_U8, of the given size, the top row first. Nothing is given for
    //! a picture of another type or a size that is not valid.
    //!
    //! This is arithmetic on pixels in memory, so the same scope can be
    //! had of anything that can be read back or is already there: a
    //! viewport's picture, a frame on its way to a video output.
    TL_TIMELINE_API std::shared_ptr<ftk::Image> drawScope(
        const std::shared_ptr<ftk::Image>& picture,
        const ftk::Size2I&,
        Scope);

    //! What is drawn over a scope to read it by.
    struct TL_TIMELINE_API_TYPE ScopeGraticule
    {
        //! Lines, from zero to one across and down the scope.
        std::vector<std::pair<ftk::V2F, ftk::V2F> > lines;

        //! Labels and where they are.
        std::vector<std::pair<ftk::V2F, std::string> > labels;

        //! Whether the scope is drawn square, as the vectorscope is: the
        //! positions are then within the square in the middle.
        bool square = false;
    };

    //! Get the graticule of a scope. The waveforms and the histogram have a
    //! line at each quarter of the values; the vectorscope has its axes, a
    //! circle at the chroma of the 75% color bars, and a mark for each of
    //! the bars, red, magenta, blue, cyan, green and yellow.
    TL_TIMELINE_API ScopeGraticule getScopeGraticule(Scope);

    ///@}
}
