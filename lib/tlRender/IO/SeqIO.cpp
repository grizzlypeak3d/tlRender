// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/IO/SeqIO.h>

#include <ftk/Core/Format.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <sstream>
#include <thread>

namespace tl
{
    FTK_ENUM_IMPL(
        MissingFrames,
        "Error",
        "Hold",
        "Black",
        "Skip",
        "Gaps");

    bool isStructural(MissingFrames value)
    {
        return
            MissingFrames::Skip == value ||
            MissingFrames::Gaps == value;
    }

    SeqOptions::SeqOptions()
    {}

    IOOptions getOptions(const SeqOptions& value)
    {
        IOOptions out;
        out["SeqIO/DefaultSpeed"] = ftk::Format("{0}").arg(value.defaultSpeed);
        out["SeqIO/MissingFrames"] = to_string(value.missingFrames);
        return out;
    }

    MissingFrames getMissingFrames(const IOOptions& value)
    {
        MissingFrames out = SeqOptions().missingFrames;
        if (const auto i = value.find("SeqIO/MissingFrames"); i != value.end())
        {
            from_string(i->second, out);
        }
        return out;
    }

    int getStep(const IOOptions& value)
    {
        int out = 1;
        if (const auto i = value.find("SeqIO/Step"); i != value.end())
        {
            out = std::max(1, std::atoi(i->second.c_str()));
        }
        return out;
    }

    bool isStepFrame(int64_t frame, int64_t start, int step)
    {
        return step < 2 || frame < start || 0 == (frame - start) % step;
    }

    void to_json(nlohmann::json& json, const SeqOptions& value)
    {
        json["DefaultSpeed"] = value.defaultSpeed;
        json["MissingFrames"] = to_string(value.missingFrames);
    }

    void from_json(const nlohmann::json& json, SeqOptions& value)
    {
        json.at("DefaultSpeed").get_to(value.defaultSpeed);
        // Added later than the rest, so settings written by an earlier version
        // do not carry it. Insisting on it would throw away every other
        // sequence setting along with it.
        if (const auto i = json.find("MissingFrames"); i != json.end())
        {
            from_string(i->get<std::string>(), value.missingFrames);
        }
    }
}