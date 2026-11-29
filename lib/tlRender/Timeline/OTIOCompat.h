// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/Timeline/Export.h>
#include <tlRender/Timeline/OTIOVersion.h>

#include <opentimelineio/marker.h>
#include <opentimelineio/timeline.h>
#include <opentimelineio/typeRegistry.h>

#include <optional>
#include <string>

namespace tl
{
    //! \name OpenTimelineIO Files
    //!
    //! tlRender may be built with an OpenTimelineIO newer than its latest
    //! release, and a newer OTIO writes schemas a released one cannot read:
    //! "unsupported schema version". Files are written in the format of the
    //! latest release instead, so that tools on it, and the opentimelineio
    //! Python package from PyPI, read them. Drop this with the move to an
    //! OTIO release that has the newer schemas.
    //!
    //! A marker's color is the one that needs care. Markers in the release's
    //! format name their color (RED, CYAN, ...), where newer ones carry any
    //! RGBA color, and the downgrade leaves a color without a known name as
    //! an object the release fails to read the whole file on. So each marker
    //! color is written as the nearest known name, which other tools show,
    //! and the exact color goes in the marker's metadata, under "tlRender",
    //! for getOTIOMarkerColor() to bring back.
    ///@{

    //! Get the schema versions files are written with, or null to write
    //! the build's own.
    TL_TIMELINE_API const OTIO_NS::schema_version_map* getOTIOWriteVersions();

    //! Write a timeline as JSON in the format of the latest OTIO release.
    //! The timeline itself is not changed.
    TL_TIMELINE_API std::string toOTIOJSONString(
        const OTIO_NS::Timeline*,
        OTIO_NS::ErrorStatus* = nullptr);

    //! Write a timeline to a file in the format of the latest OTIO release.
    //! The timeline itself is not changed.
    TL_TIMELINE_API bool toOTIOJSONFile(
        const OTIO_NS::Timeline*,
        const std::string& fileName,
        OTIO_NS::ErrorStatus* = nullptr);

#if TLRENDER_OTIO_MARKER_COLOR
    //! Get a marker's color, with the exact color written with the name
    //! brought back. The name decides: when another tool has changed it,
    //! the color is that name's.
    TL_TIMELINE_API std::optional<OTIO_NS::Color> getOTIOMarkerColor(
        const OTIO_NS::Marker*);
#endif // TLRENDER_OTIO_MARKER_COLOR

    ///@}
}
