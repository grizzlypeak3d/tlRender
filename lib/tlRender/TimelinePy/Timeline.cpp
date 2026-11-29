// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/TimelinePy/Bindings.h>

#include <tlRender/Timeline/OTIOCompat.h>
#include <tlRender/Timeline/Timeline.h>

#include <ftk/Core/Context.h>

#include <tlRender/TimelinePy/OTIOCasters.h>

#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>
#include <nanobind/stl/list.h>
#include <nanobind/stl/map.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/optional.h>
#include <nanobind/stl/array.h>
#include <nanobind/stl/set.h>
#include <nanobind/stl/shared_ptr.h>
#include <nanobind/stl/filesystem.h>

namespace nb = nanobind;

namespace tl
{
    namespace python
    {
        void timeline(nb::module_& m)
        {
            nb::class_<Timeline>(
                m, "Timeline",
                "A timeline opened for playback: an OpenTimelineIO file, a "
                "movie, an image sequence, or an opentimelineio Timeline "
                "object, with its media found and its video and audio "
                "described in ioInfo. Played by a Player.\n"
                "\n"
                "One frame of a sequence, such as render.0001.exr, opens "
                "that frame alone. For the whole sequence pass "
                "ftk.expandSeq(path, ftk.PathOptions()), which finds the "
                "frames beside it on disk.")
                .def(nb::new_(nb::overload_cast<
                        const std::shared_ptr<ftk::Context>&,
                        const ftk::Path&,
                        const Options&>(&Timeline::create)),
                    nb::arg("context"),
                    nb::arg("path"),
                    nb::arg("options") = Options())
                .def(nb::new_(nb::overload_cast<
                        const std::shared_ptr<ftk::Context>&,
                        const ftk::Path&,
                        const ftk::Path&,
                        const Options&>(&Timeline::create)),
                    nb::arg("context"),
                    nb::arg("path"),
                    nb::arg("audioPath"),
                    nb::arg("options") = Options())
                .def(nb::new_(nb::overload_cast<
                        const std::shared_ptr<ftk::Context>&,
                        const std::string&,
                        const Options&>(&Timeline::create)),
                    nb::arg("context"),
                    nb::arg("fileName"),
                    nb::arg("options") = Options())
                .def(nb::new_(nb::overload_cast<
                        const std::shared_ptr<ftk::Context>&,
                        const std::string&,
                        const std::string&,
                        const Options&>(&Timeline::create)),
                    nb::arg("context"),
                    nb::arg("fileName"),
                    nb::arg("audioFileName"),
                    nb::arg("options") = Options())
                // From an opentimelineio Timeline object, by JSON
                // round-trip: tlRender's own OTIO parses the string, so
                // this works with any opentimelineio wheel (see
                // OTIOCasters.h for why the objects cannot be shared
                // directly). Last so the path and string overloads match
                // their own arguments first.
                .def(
                    nb::new_([](
                        const std::shared_ptr<ftk::Context>& context,
                        nb::handle otioTimeline,
                        const Options& options)
                    {
                        const std::string json = nb::cast<std::string>(
                            otioTimeline.attr("to_json_string")());
                        OTIO_NS::ErrorStatus errorStatus;
                        OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> otio(
                            dynamic_cast<OTIO_NS::Timeline*>(
                                OTIO_NS::Timeline::from_json_string(
                                    json, &errorStatus)));
                        if (!otio)
                        {
                            throw std::runtime_error(
                                "Cannot read the timeline: " +
                                errorStatus.details);
                        }
                        return Timeline::create(context, otio, options);
                    }),
                    nb::arg("context"),
                    nb::arg("otioTimeline"),
                    nb::arg("options") = Options(),
                    "From an opentimelineio Timeline object, without a file: "
                    "a timeline built or edited in Python is played as it "
                    "is. The object is copied, so later changes to it are not "
                    "seen; make a new Timeline from it again.")
                .def_prop_ro("context", &Timeline::getContext)
                // The reverse trip: hand Python an object made by its
                // own opentimelineio package.
                .def_prop_ro(
                    "otioTimeline",
                    [](const Timeline& self)
                    {
                        return nb::module_::import_("opentimelineio.adapters")
                            .attr("read_from_string")(
                                // In the latest release's format, which
                                // every opentimelineio package reads.
                                toOTIOJSONString(self.getOTIOTimeline().value),
                                "otio_json");
                    })
                .def_prop_ro("path", &Timeline::getPath, nb::rv_policy::copy)
                .def_prop_ro("audioPath", &Timeline::getAudioPath, nb::rv_policy::copy)
                .def_prop_ro("options", &Timeline::getOptions, nb::rv_policy::copy)
                .def_prop_ro("timeRange", &Timeline::getTimeRange, nb::rv_policy::copy)
                .def_prop_ro("duration", &Timeline::getDuration)
                .def_prop_ro("ioInfo", &Timeline::getIOInfo, nb::rv_policy::copy)
                .def("getMediaTime", &Timeline::getMediaTime, nb::arg("time"))
                .def(
                    "getTimelineTime",
                    &Timeline::getTimelineTime,
                    nb::arg("time"),
                    nb::arg("mediaTime"))
                .def("getMediaFrame", &Timeline::getMediaFrame, nb::arg("time"))
                .def(
                    "getMediaFrameTime",
                    &Timeline::getMediaFrameTime,
                    nb::arg("time"),
                    nb::arg("frame"))
                .def("isMediaTimeContinuous", &Timeline::isMediaTimeContinuous)
                // The future is waited on with the interpreter released:
                // the decode runs on the timeline's threads and needs
                // nothing from Python.
                .def(
                    "getVideo",
                    [](Timeline& self,
                        const OTIO_NS::RationalTime& time,
                        const IOOptions& options)
                    {
                        auto request = self.getVideo(time, options);
                        nb::gil_scoped_release release;
                        return request.future.get();
                    },
                    nb::arg("time"),
                    nb::arg("options") = IOOptions(),
                    "The video at a time, decoded: returns once it is, with "
                    "no Player and no Context.tick(). For a script that "
                    "wants frames rather than playback. Each call decodes "
                    "its frame; nothing is read ahead or kept, as a Player "
                    "does for playback. Frames for OffscreenRender.render() "
                    "are a list of these, one per timeline. A time with no "
                    "clip gives a frame with no layers, and a frame that "
                    "cannot be read a layer whose image is None.");
        }
    }
}
