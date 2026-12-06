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

    //! What a scope's values are read as.
    enum class TL_TIMELINE_API_TYPE ScopeScale
    {
        //! The picture's values as they are, zero to one, labelled 0 to
        //! 100.
        Percent,

        //! For a picture encoded for an HDR display, SMPTE ST 2084 (PQ)
        //! with Rec. 2020 primaries: the values are still drawn as they
        //! are, which spaces them as the eye sees them, and labelled with
        //! the luminance they stand for, in nits. The waveform's luma is
        //! the luminance, with Rec. 2020's weights on the light itself,
        //! and the vectorscope's chroma is Rec. 2020's.
        Nits,

        //! The values as the code values of video of a bit depth: zero to
        //! one labelled 0 to 255, 1023 or 4095.
        Code8,
        Code10,
        Code12,

        Count,
        First = Percent
    };
    FTK_ENUM(TL_TIMELINE_API, ScopeScale);

    //! Get the value a scale gives the picture's one: 100, 10000 nits, or
    //! the highest code value.
    TL_TIMELINE_API float getScopeScaleMax(ScopeScale);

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
        Scope,
        ScopeScale = ScopeScale::Percent);

    //! A value to mark on a scope, in what the scale is labelled in: a
    //! limit to judge the picture against, such as a light level.
    struct TL_TIMELINE_API_TYPE ScopeMark
    {
        float value = 0.F;
        std::string label;

        bool operator == (const ScopeMark&) const = default;
    };

    //! What is drawn over a scope to read it by.
    struct TL_TIMELINE_API_TYPE ScopeGraticule
    {
        //! Lines, from zero to one across and down the scope.
        std::vector<std::pair<ftk::V2F, ftk::V2F> > lines;

        //! Labels and where they are.
        std::vector<std::pair<ftk::V2F, std::string> > labels;

        //! The lines and labels of the marks, apart from the scale's so
        //! that they can be told from it.
        std::vector<std::pair<ftk::V2F, ftk::V2F> > markLines;
        std::vector<std::pair<ftk::V2F, std::string> > markLabels;

        //! Whether the scope is drawn square, as the vectorscope is: the
        //! positions are then within the square in the middle.
        bool square = false;
    };

    //! Get the graticule of a scope. The waveforms and the histogram have a
    //! line at each quarter of the values; the vectorscope has its axes, a
    //! circle at the chroma of the 75% color bars, and a mark for each of
    //! the bars, red, magenta, blue, cyan, green and yellow.
    //!
    //! In nits the lines are at 0, 1, 10, 100, 1000 and 10000, and in code
    //! values at each quarter of them. Marks are
    //! lines across the waveforms and the histogram at their values;
    //! the vectorscope has none, and one outside the scale is left out.
    TL_TIMELINE_API ScopeGraticule getScopeGraticule(
        Scope,
        ScopeScale = ScopeScale::Percent,
        const std::vector<ScopeMark>& = {});

    ///@}
}
