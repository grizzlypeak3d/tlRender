// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/TimelinePy/Bindings.h>

#include <tlRender/Timeline/Scope.h>

#include <ftk/CorePy/Bindings.h>

#include <nanobind/operators.h>
#include <nanobind/stl/pair.h>
#include <nanobind/stl/shared_ptr.h>
#include <nanobind/stl/string.h>
#include <nanobind/stl/vector.h>

namespace nb = nanobind;

namespace tl
{
    namespace python
    {
        void scope(nb::module_& m)
        {
            FTK_ENUM_PY(m, Scope);
            FTK_ENUM_BIND(m, Scope);

            FTK_ENUM_PY(m, ScopeScale);
            FTK_ENUM_BIND(m, ScopeScale);

            m.def(
                "getScopeScaleMax",
                &getScopeScaleMax,
                nb::arg("scale"),
                "The value a scale gives the picture's one: 100, 10000 nits, "
                "or the highest code value.");

            m.def(
                "drawScope",
                &drawScope,
                nb::arg("picture"),
                nb::arg("size"),
                nb::arg("scope"),
                nb::arg("scale") = ScopeScale::Percent,
                "Draw a scope of a picture, an RGBA_U8 or RGBA_F32 image in "
                "the values to measure: an RGBA_U8 image of the size, the top "
                "row first, brighter where more pixels are. None for a "
                "picture of another type.");

            nb::class_<ScopeMark>(m, "ScopeMark",
                "A value to mark on a scope, in what the scale is labelled "
                "in.")
                .def(nb::init<>())
                .def_rw("value", &ScopeMark::value)
                .def_rw("label", &ScopeMark::label)
                .def(nb::self == nb::self);

            nb::class_<ScopeGraticule>(m, "ScopeGraticule",
                "What is drawn over a scope to read it by: lines and "
                "labels, from zero to one across and down the scope.")
                .def(nb::init<>())
                .def_rw("lines", &ScopeGraticule::lines)
                .def_rw("labels", &ScopeGraticule::labels)
                .def_rw("markLines", &ScopeGraticule::markLines)
                .def_rw("markLabels", &ScopeGraticule::markLabels)
                .def_rw("square", &ScopeGraticule::square,
                    "Whether the scope is drawn square, as the vectorscope "
                    "is.");

            m.def(
                "getScopeGraticule",
                &getScopeGraticule,
                nb::arg("scope"),
                nb::arg("scale") = ScopeScale::Percent,
                nb::arg("marks") = std::vector<ScopeMark>(),
                "The graticule of a scope, with a line for each mark that "
                "is on the scale.");
        }
    }
}
