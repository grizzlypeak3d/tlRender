// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/Timeline/Export.h>

#include <opentimelineio/timeline.h>

#include <functional>
#include <string>
#include <vector>

namespace tl
{
    //! \name OTIO Bundles
    //!
    //! Written here rather than with OTIO's bundle writer, which puts every
    //! file in one folder and gives up when two share a name -- every shot's
    //! frame.0001.exr -- and stops at the first file that is not there.
    //!
    //! Each file is looked for where its reference says, a relative one in
    //! the timeline's folder, and then under the media folder by name, the
    //! file whose folders match the most of the end of the reference
    //! winning: an editor's paths are of its own machine.
    ///@{

    //! How far writing has got: minus one now and then while the media
    //! folder is being looked through, then the fraction of the media's
    //! bytes copied, zero to one, when the copying starts and after each
    //! piece of it. Called on the writing thread. Return false to stop.
    typedef std::function<bool(double)> BundleProgress;

    //! What writing a bundle did.
    struct TL_TIMELINE_API_TYPE BundleResult
    {
        //! Whether it was written, whether media was missing or not.
        bool written = false;

        //! The media files the timeline uses, an image sequence counting
        //! as one.
        size_t media = 0;

        //! The references not found, by their own paths. They are left as
        //! they were.
        std::vector<std::string> missing;

        //! Why it was not written, empty when it was.
        std::string error;
    };

    //! Write a timeline and the media it uses as an .otiod bundle: a folder
    //! of the timeline as content.otio and the media under media/, the
    //! media references rewritten to point there. An image sequence keeps
    //! a folder of its own. The output must not exist, and is removed
    //! again if the bundle cannot be written or is stopped. The timeline
    //! is not changed. Relative references are found from the timeline's
    //! folder, timelineDir. Can be called from any thread.
    TL_TIMELINE_API BundleResult writeOTIODBundle(
        const OTIO_NS::Timeline*,
        const std::string& timelineDir,
        const std::string& mediaFolder,
        const std::string& out,
        const BundleProgress& = nullptr);

    //! Write an .otio file and the media it uses as an .otiod bundle.
    TL_TIMELINE_API BundleResult writeOTIODBundle(
        const std::string& otio,
        const std::string& mediaFolder,
        const std::string& out,
        const BundleProgress& = nullptr);

    //! Relink a timeline rather than bundle it: its media found as for a
    //! bundle, nothing copied, and the timeline written to out (a .otio)
    //! with each reference pointing at the file found -- by its path from
    //! the media folder when it is under it, which a caller makes whole
    //! again wherever the folder is next, and where it is otherwise.
    //! Missing media is left as it was. For media played where it is, on
    //! a drive or a share.
    TL_TIMELINE_API BundleResult relinkOTIO(
        const OTIO_NS::Timeline*,
        const std::string& timelineDir,
        const std::string& mediaFolder,
        const std::string& out,
        const BundleProgress& = nullptr);

    //! Relink an .otio file rather than bundle it.
    TL_TIMELINE_API BundleResult relinkOTIO(
        const std::string& otio,
        const std::string& mediaFolder,
        const std::string& out,
        const BundleProgress& = nullptr);

    ///@}
}
