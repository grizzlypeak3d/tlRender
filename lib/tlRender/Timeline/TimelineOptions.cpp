// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/Timeline/TimelineOptions.h>

#include <ftk/Core/Error.h>
#include <ftk/Core/String.h>

#include <algorithm>
#include <array>
#include <sstream>
#include <thread>

namespace tl
{
    FTK_ENUM_IMPL(
        ImageSeqAudio,
        "None",
        "Ext",
        "FileName");

    FTK_ENUM_IMPL(
        Spatial,
        "None",
        "Coordinates",
        "Normalize");

    size_t getDefaultReadThreadCount()
    {
        return getDefaultReadThreadCount(std::thread::hardware_concurrency());
    }

    size_t getDefaultReadThreadCount(size_t cores)
    {
        // Decoding a compressed frame is work for the processor, and on a
        // machine with many cores it goes on scaling past eight threads: a
        // 1080p multi-channel OpenEXR sequence read 45 frames a second with
        // eight, 74 with sixteen. Not more than sixteen: where the disk is
        // the limit, more reads in flight only make each of them take longer.
        // Zero cores is what hardware_concurrency() gives when it cannot say.
#if defined(__EMSCRIPTEN__)
        // The web build's workers are a fixed pool, shared by every timeline.
        const size_t max = 8;
#else
        const size_t max = 16;
#endif // __EMSCRIPTEN__
        return std::max({
            std::min(cores, size_t(8)),
            std::min(cores / 2, max),
            size_t(1) });
    }

}
