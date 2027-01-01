// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/Timeline/DisplayOptions.h>

#include <ftk/Core/Error.h>
#include <ftk/Core/Format.h>
#include <ftk/Core/String.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <sstream>

namespace tl
{

    ftk::M44F color(const Color& in)
    {
        return
            ftk::brightness(in.brightness) *
            ftk::contrast(in.contrast) *
            ftk::saturation(in.saturation) *
            ftk::hue(in.hue);
    }

    AspectRatio::AspectRatio(float num, float den) :
        num(num),
        den(den)
    {}
    
    bool AspectRatio::isValid() const
    {
        return num > 0.F && den > 0.F;
    }

    AspectRatio::operator float() const
    {
        return den > 0.F ? (num / den) : 0.F;
    }

    FTK_ENUM_IMPL(
        AspectRatioType,
        "Pixel",
        "Display");

    std::string getLabel(const AspectRatio& value)
    {
        return ftk::Format("{0}:{1}").
            arg(value.num).
            arg(value.den);
    }

    namespace
    {
        bool parsePositive(const std::string& s, float& out)
        {
            const size_t first = s.find_first_not_of(" \t");
            if (std::string::npos == first)
                return false;
            const size_t last = s.find_last_not_of(" \t");
            const std::string t = s.substr(first, last - first + 1);
            char* end = nullptr;
            const float v = std::strtof(t.c_str(), &end);
            if (end != t.c_str() + t.size() || !std::isfinite(v) || v <= 0.F)
                return false;
            out = v;
            return true;
        }
    }

    bool parseAspectRatio(const std::string& value, AspectRatio& out)
    {
        const auto pieces = ftk::split(value, ':', ftk::SplitOptions::KeepEmpty);
        AspectRatio tmp;
        if (1 == pieces.size())
        {
            if (!parsePositive(pieces[0], tmp.num))
                return false;
            tmp.den = 1.F;
        }
        else if (2 == pieces.size())
        {
            if (!parsePositive(pieces[0], tmp.num) ||
                !parsePositive(pieces[1], tmp.den))
                return false;
        }
        else
        {
            return false;
        }
        out = tmp;
        return true;
    }

    AspectRatioOptions::AspectRatioOptions(const AspectRatio& value, AspectRatioType type) :
        value(value),
        type(type)
    {}

    float getAspectRatio(
        const ftk::ImageInfo& info,
        const AspectRatioOptions& options)
    {
        float out = 0.F;
        if (options.value.isValid())
        {
            switch (options.type)
            {
            case AspectRatioType::Pixel:
                out = ftk::aspectRatio(info.size) * options.value;
                break;
            case AspectRatioType::Display:
                out = options.value;
                break;
            default: break;
            }
        }
        else
        {
            out = info.getAspect();
        }
        return out;
    }

    ftk::Size2I getRenderSize(
        const ftk::ImageInfo& info,
        const AspectRatioOptions& options)
    {
        ftk::Size2I out;
        if (options.value.isValid())
        {
            switch (options.type)
            {
            case AspectRatioType::Pixel:
                out.w = info.size.w * options.value;
                out.h = info.size.h;
                break;
            case AspectRatioType::Display:
                out.w = info.size.h * options.value;
                out.h = info.size.h;
                break;
            default: break;
            }
        }
        else
        {
            out.w = info.size.w * info.pixelAspectRatio;
            out.h = info.size.h;
        }
        return out;
    }

    ftk::Box2I getBox(
        const ftk::Box2I& box,
        const ftk::ImageInfo& info,
        const AspectRatioOptions& options,
        BoxHAlign hAlign,
        BoxVAlign vAlign)
    {
        ftk::Box2I out;
        const ftk::Size2I boxSize = box.size();
        const float boxAspect = ftk::aspectRatio(boxSize);
        const float aspect = getAspectRatio(info, options);
        if (boxAspect > aspect)
        {
            const int w = boxSize.h * aspect;
            const int h = boxSize.h;
            int x = box.min.x;
            switch (hAlign)
            {
                case BoxHAlign::Center:
                    x += boxSize.w / 2.F - (boxSize.h * aspect) / 2.F;
                    break;
                case BoxHAlign::Right:
                    x += boxSize.w - w;
                    break;
                default: break;
            }
            out = ftk::Box2I(x, box.min.y, w, h);
        }
        else
        {
            const int w = boxSize.w;
            const int h = boxSize.w / aspect;
            int y = box.min.y;
            switch (vAlign)
            {
                case BoxVAlign::Center:
                    y += boxSize.h / 2.F - (boxSize.w / aspect) / 2.F;
                    break;
                case BoxVAlign::Bottom:
                    y += boxSize.h - h;
                    break;
                default: break;
            }
            out = ftk::Box2I(box.min.x, y, w, h);
        }
        return out;
    }

    std::string getLabel(const AspectRatioOptions& value)
    {
        // A display aspect ratio is conventionally written as a ratio
        // ("2.39:1"), a pixel aspect ratio as a scalar ("2.00"). Writing a
        // pixel aspect ratio as "2:1" reads like a display ratio, which is
        // how it gets mistaken for one. Entry stays a ratio: broadcast pixel
        // aspect ratios such as 10:11 have no exact decimal.
        if (AspectRatioType::Pixel == value.type)
        {
            return ftk::Format("{0} {1}").
                arg(static_cast<float>(value.value), 2).
                arg(value.type);
        }
        return ftk::Format("{0} {1}").
            arg(getLabel(value.value)).
            arg(value.type);
    }

    void to_json(nlohmann::json& json, const Color& in)
    {
        json["Enabled"] = in.enabled;
        json["Add"] = in.add;
        json["Brightness"] = in.brightness;
        json["Contrast"] = in.contrast;
        json["Saturation"] = in.saturation;
        json["Hue"] = in.hue;
    }

    void to_json(nlohmann::json& json, const Levels& in)
    {
        json["Enabled"] = in.enabled;
        json["InLow"] = in.inLow;
        json["InHigh"] = in.inHigh;
        json["Gamma"] = in.gamma;
        json["OutLow"] = in.outLow;
        json["OutHigh"] = in.outHigh;
    }

    void to_json(nlohmann::json& json, const Exposure& in)
    {
        json["Enabled"] = in.enabled;
        json["Exposure"] = in.exposure;
    }

    void to_json(nlohmann::json& json, const SoftClip& in)
    {
        json["Enabled"] = in.enabled;
        json["Value"] = in.value;
    }

    void to_json(nlohmann::json& json, const AspectRatio& in)
    {
        json["Num"] = in.num;
        json["Den"] = in.den;
    }

    void to_json(nlohmann::json& json, const AspectRatioOptions& in)
    {
        json["Value"] = in.value;
        json["Type"] = to_string(in.type);
    }

    void to_json(nlohmann::json& json, const DisplayOptions& in)
    {
        json["Channels"] = to_string(in.channels);
        json["Normalize"] = in.normalize;
        json["Negative"] = in.negative;
        json["AspectRatio"] = in.aspectRatio;
        json["Mirror"] = in.mirror;
        json["Color"] = in.color;
        json["Levels"] = in.levels;
        json["Exposure"] = in.exposure;
        json["SoftClip"] = in.softClip;
    }

    void from_json(const nlohmann::json& json, Color& out)
    {
        json.at("Enabled").get_to(out.enabled);
        json.at("Add").get_to(out.add);
        json.at("Brightness").get_to(out.brightness);
        json.at("Contrast").get_to(out.contrast);
        json.at("Saturation").get_to(out.saturation);
        json.at("Hue").get_to(out.hue);
    }

    void from_json(const nlohmann::json& json, Levels& out)
    {
        json.at("Enabled").get_to(out.enabled);
        json.at("InLow").get_to(out.inLow);
        json.at("InHigh").get_to(out.inHigh);
        json.at("Gamma").get_to(out.gamma);
        json.at("OutLow").get_to(out.outLow);
        json.at("OutHigh").get_to(out.outHigh);
    }

    void from_json(const nlohmann::json& json, Exposure& out)
    {
        json.at("Enabled").get_to(out.enabled);
        json.at("Exposure").get_to(out.exposure);
    }

    void from_json(const nlohmann::json& json, SoftClip& out)
    {
        json.at("Enabled").get_to(out.enabled);
        json.at("Value").get_to(out.value);
    }

    void from_json(const nlohmann::json& json, AspectRatio& out)
    {
        json.at("Num").get_to(out.num);
        json.at("Den").get_to(out.den);
    }

    void from_json(const nlohmann::json& json, AspectRatioOptions& out)
    {
        json.at("Value").get_to(out.value);
        from_string(json.at("Type").get<std::string>(), out.type);
    }

    void from_json(const nlohmann::json& json, DisplayOptions& out)
    {
        from_string(json.at("Channels").get<std::string>(), out.channels);
        // Not in what was written before there was one.
        if (json.contains("Normalize"))
        {
            json.at("Normalize").get_to(out.normalize);
        }
        json.at("Negative").get_to(out.negative);
        json.at("Mirror").get_to(out.mirror);
        json.at("AspectRatio").get_to(out.aspectRatio);
        json.at("Color").get_to(out.color);
        json.at("Levels").get_to(out.levels);
        json.at("Exposure").get_to(out.exposure);
        json.at("SoftClip").get_to(out.softClip);
    }
}
