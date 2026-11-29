// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/Timeline/OTIOCompat.h>

#include <opentimelineio/anyDictionary.h>
#include <opentimelineio/anyVector.h>
#include <opentimelineio/item.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <limits>

namespace tl
{
    namespace
    {
        // The latest OpenTimelineIO release; see OTIOCompat.h.
        const std::string otioRelease = "0.18.1";

        // Where the exact marker color is kept in the marker's metadata.
        const std::string metadataKey = "tlRender";
        const std::string colorKey = "color";

#if TLRENDER_OTIO_MARKER_COLOR
        // The colors a marker can be named in the release's format. Pink
        // is left out: OpenTimelineIO gives it the same RGBA as magenta.
        const std::array<const OTIO_NS::Color*, 11>& getKnownColors()
        {
            static const std::array<const OTIO_NS::Color*, 11> out =
            {
                &OTIO_NS::Color::red,
                &OTIO_NS::Color::orange,
                &OTIO_NS::Color::yellow,
                &OTIO_NS::Color::green,
                &OTIO_NS::Color::cyan,
                &OTIO_NS::Color::blue,
                &OTIO_NS::Color::purple,
                &OTIO_NS::Color::magenta,
                &OTIO_NS::Color::black,
                &OTIO_NS::Color::white,
                &OTIO_NS::Color::transparent
            };
            return out;
        }

        bool sameRGBA(const OTIO_NS::Color& a, const OTIO_NS::Color& b)
        {
            return a.r() == b.r() && a.g() == b.g() && a.b() == b.b() && a.a() == b.a();
        }

        std::string toUpper(std::string value)
        {
            std::transform(
                value.begin(),
                value.end(),
                value.begin(),
                [](unsigned char c) { return std::toupper(c); });
            return value;
        }

        // The known color nearest in RGB; transparent only for a color
        // with no alpha.
        const OTIO_NS::Color& getNearestColor(const OTIO_NS::Color& value)
        {
            if (value.a() <= 0.0)
                return OTIO_NS::Color::transparent;
            const OTIO_NS::Color* out = &OTIO_NS::Color::green;
            double min = std::numeric_limits<double>::max();
            for (const OTIO_NS::Color* color : getKnownColors())
            {
                if (color == &OTIO_NS::Color::transparent)
                    continue;
                const double r = value.r() - color->r();
                const double g = value.g() - color->g();
                const double b = value.b() - color->b();
                const double d = r * r + g * g + b * b;
                if (d < min)
                {
                    min = d;
                    out = color;
                }
            }
            return *out;
        }

        bool toDouble(const std::any& value, double& out)
        {
            if (value.type() == typeid(double))
            {
                out = std::any_cast<double>(value);
                return true;
            }
            if (value.type() == typeid(int64_t))
            {
                out = static_cast<double>(std::any_cast<int64_t>(value));
                return true;
            }
            if (value.type() == typeid(int))
            {
                out = static_cast<double>(std::any_cast<int>(value));
                return true;
            }
            return false;
        }

        // Name a marker's color for the release's format, keeping the exact
        // color in the metadata when the name's is not the same.
        void nameMarkerColor(OTIO_NS::Marker* marker)
        {
            const std::optional<OTIO_NS::Color> color = marker->color();
            if (!color.has_value())
                return;
            const OTIO_NS::Color& nearest = getNearestColor(*color);
            marker->set_color(nearest);
            OTIO_NS::AnyDictionary& metadata = marker->metadata();
            OTIO_NS::AnyDictionary dict;
            const auto i = metadata.find(metadataKey);
            if (i != metadata.end() && i->second.type() == typeid(OTIO_NS::AnyDictionary))
            {
                dict = std::any_cast<OTIO_NS::AnyDictionary>(i->second);
            }
            if (sameRGBA(*color, nearest))
            {
                dict.erase(colorKey);
            }
            else
            {
                OTIO_NS::AnyVector rgba;
                rgba.push_back(color->r());
                rgba.push_back(color->g());
                rgba.push_back(color->b());
                rgba.push_back(color->a());
                dict[colorKey] = rgba;
            }
            if (dict.empty())
            {
                metadata.erase(metadataKey);
            }
            else
            {
                metadata[metadataKey] = dict;
            }
        }
#endif // TLRENDER_OTIO_MARKER_COLOR

        // A copy of the timeline ready to write in the release's format.
        OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> prepare(
            const OTIO_NS::Timeline* timeline,
            OTIO_NS::ErrorStatus* errorStatus)
        {
            OTIO_NS::SerializableObject::Retainer<OTIO_NS::Timeline> out;
            if (!timeline)
                return out;
            out = dynamic_cast<OTIO_NS::Timeline*>(timeline->clone(errorStatus));
#if TLRENDER_OTIO_MARKER_COLOR
            if (out)
            {
                if (auto stack = out->tracks())
                {
                    for (const auto& marker : stack->markers())
                    {
                        nameMarkerColor(marker.value);
                    }
                }
                for (const auto& item : out->find_children<OTIO_NS::Item>(errorStatus))
                {
                    for (const auto& marker : item->markers())
                    {
                        nameMarkerColor(marker.value);
                    }
                }
            }
#endif // TLRENDER_OTIO_MARKER_COLOR
            return out;
        }
    }

    const OTIO_NS::schema_version_map* getOTIOWriteVersions()
    {
#if TLRENDER_OTIO_MARKER_COLOR
        const auto i = OTIO_NS::CORE_VERSION_MAP.find(otioRelease);
        return i != OTIO_NS::CORE_VERSION_MAP.end() ? &i->second : nullptr;
#else // TLRENDER_OTIO_MARKER_COLOR
        // Built with a release: its own format is the one.
        return nullptr;
#endif // TLRENDER_OTIO_MARKER_COLOR
    }

    std::string toOTIOJSONString(
        const OTIO_NS::Timeline* timeline,
        OTIO_NS::ErrorStatus* errorStatus)
    {
        std::string out;
        if (const auto copy = prepare(timeline, errorStatus))
        {
            out = copy->to_json_string(errorStatus, getOTIOWriteVersions());
        }
        return out;
    }

    bool toOTIOJSONFile(
        const OTIO_NS::Timeline* timeline,
        const std::string& fileName,
        OTIO_NS::ErrorStatus* errorStatus)
    {
        bool out = false;
        if (const auto copy = prepare(timeline, errorStatus))
        {
            out = copy->to_json_file(fileName, errorStatus, getOTIOWriteVersions());
        }
        return out;
    }

#if TLRENDER_OTIO_MARKER_COLOR
    std::optional<OTIO_NS::Color> getOTIOMarkerColor(const OTIO_NS::Marker* marker)
    {
        std::optional<OTIO_NS::Color> out;
        if (!marker)
            return out;
        out = marker->color();
        if (!out.has_value())
            return out;
        const OTIO_NS::AnyDictionary& metadata = marker->metadata();
        const auto i = metadata.find(metadataKey);
        if (i == metadata.end() || i->second.type() != typeid(OTIO_NS::AnyDictionary))
            return out;
        const auto& dict = std::any_cast<const OTIO_NS::AnyDictionary&>(i->second);
        const auto j = dict.find(colorKey);
        if (j == dict.end() || j->second.type() != typeid(OTIO_NS::AnyVector))
            return out;
        const auto& rgba = std::any_cast<const OTIO_NS::AnyVector&>(j->second);
        double v[4] = { 0.0, 0.0, 0.0, 1.0 };
        if (rgba.size() != 4)
            return out;
        for (size_t k = 0; k < 4; ++k)
        {
            if (!toDouble(rgba[k], v[k]))
                return out;
        }
        const OTIO_NS::Color exact(v[0], v[1], v[2], v[3]);
        // Only while the color is still the named one written with it.
        const OTIO_NS::Color& nearest = getNearestColor(exact);
        if (toUpper(nearest.name()) == toUpper(out->name()) &&
            sameRGBA(nearest, *out))
        {
            out = exact;
        }
        return out;
    }
#endif // TLRENDER_OTIO_MARKER_COLOR
}
