// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/IO/EXRPrivate.h>

#include <ftk/Core/Error.h>
#include <ftk/Core/Format.h>
#include <ftk/Core/String.h>

#include <ImfBoxAttribute.h>
#include <ImfChannelList.h>
#include <ImfChannelListAttribute.h>
#include <ImfChromaticitiesAttribute.h>
#include <ImfCompressionAttribute.h>
#include <ImfDoubleAttribute.h>
#include <ImfFloatAttribute.h>
#include <ImfFloatVectorAttribute.h>
#include <ImfFramesPerSecond.h>
#include <ImfIntAttribute.h>
#include <ImfKeyCodeAttribute.h>
#include <ImfLineOrderAttribute.h>
#include <ImfMatrixAttribute.h>
#include <ImfPreviewImageAttribute.h>
#include <ImfRationalAttribute.h>
#include <ImfStandardAttributes.h>
#include <ImfStdIO.h>
#include <ImfStringAttribute.h>
#include <ImfStringVectorAttribute.h>
#include <ImfThreading.h>
#include <ImfTileDescriptionAttribute.h>
#include <ImfTimeCodeAttribute.h>
#include <ImfVecAttribute.h>

#include <algorithm>
#include <array>
#include <sstream>
#include <thread>

namespace tl
{
    namespace exr
    {
        namespace
        {
            //! Frames are read in parallel already, by the timeline's read
            //! threads, so a frame is decoded on the thread that reads it.
            //! OpenEXR's pool is for the one frame that is waited for: the
            //! frame at a playhead standing still, asked for with the
            //! "SeqIO/Parallel" option. The pool takes the newest task first,
            //! so the frames read ahead must not share it: the frames asked
            //! for first -- the ones nearest the playhead -- waited behind
            //! every frame asked for after them, and reading a sequence from
            //! its start, the first frames were among the last to be ready.
            void setThreadCount()
            {
#if defined(__EMSCRIPTEN__)
                // The web build's workers are a fixed pool, made for the
                // readers and the player: none to spare for a frame's blocks.
                Imf::setGlobalThreadCount(0);
#else
                Imf::setGlobalThreadCount(std::max(
                    1U,
                    std::min(8U, std::thread::hardware_concurrency() / 2)));
#endif // __EMSCRIPTEN__
            }
        }

        FTK_ENUM_IMPL(
            Compression,
            "None",
            "RLE",
            "ZIPS",
            "ZIP",
            "PIZ",
            "PXR24",
            "B44",
            "B44A",
            "DWAA",
            "DWAB");

        std::set<std::string> getDefaultChannels(const std::set<std::string>& value)
        {
            std::set<std::string> out;
            for (const auto& i : value)
            {
                const auto j = i.find('.');
                if (j == std::string::npos)
                {
                    out.insert(i);
                }
                else
                {
                    const auto k = i.find('.', j + 1);
                    if (k == std::string::npos)
                    {
                        if (j == 0 || (j > 0 && j == i.size() - 1))
                        {
                            out.insert(i);
                        }
                    }
                }
            }
            return out;
        }

        namespace
        {
            std::list<std::string>::iterator find(std::list<std::string>& list, char c)
            {
                std::list<std::string>::iterator out = list.end();
                for (auto i = list.begin(); i != list.end(); ++i)
                {
                    const std::string s = ftk::toLower(*i);
                    const size_t size = s.size();
                    if (1 == size && s[0] == c)
                    {
                        out = i;
                        break;
                    }
                    else if (size > 1 && s[size - 1] == c && s[size - 2] == '.')
                    {
                        out = i;
                        break;
                    }
                }
                return out;
            }
        }

        void reorderChannels(std::vector<std::string>& channels)
        {
            std::list tmp(channels.begin(), channels.end());

            auto r = find(tmp, 'r');
            auto g = find(tmp, 'g');
            auto b = find(tmp, 'b');
            auto a = find(tmp, 'a');
            if (r != tmp.end() &&
                g != tmp.end() &&
                b != tmp.end() &&
                a != tmp.end())
            {
                tmp.push_front(*a);
                tmp.push_front(*b);
                tmp.push_front(*g);
                tmp.push_front(*r);
                tmp.erase(r);
                tmp.erase(g);
                tmp.erase(b);
                tmp.erase(a);
            }
            else if (r != tmp.end() &&
                g != tmp.end() &&
                b != tmp.end())
            {
                tmp.push_front(*b);
                tmp.push_front(*g);
                tmp.push_front(*r);
                tmp.erase(r);
                tmp.erase(g);
                tmp.erase(b);
            }

            channels.clear();
            channels.insert(channels.end(), tmp.begin(), tmp.end());
        }

        namespace
        {
            template<typename T>
            std::string serialize(const T& value)
            {
                std::stringstream ss;
                ss << value;
                return ss.str();
            }

            template<typename T>
            void deserialize(const std::string& s, T& value)
            {
                std::stringstream ss(s);
                ss >> value;
            }

            template<typename T>
            std::string serialize(const Imath::Vec2<T>& value)
            {
                std::stringstream ss;
                ss << value.x << " " << value.y;
                return ss.str();
            }

            template<>
            void deserialize(const std::string& s, Imath::V2f& value)
            {
                std::stringstream ss(s);
                ss >> value.x;
                ss >> value.y;
            }

            template<typename T>
            std::string serialize(const Imath::Box<Imath::Vec2<T> >& value)
            {
                std::stringstream ss;
                ss << value.min.x << " " <<
                    value.min.y << " " <<
                    value.max.x << " " <<
                    value.max.y;
                return ss.str();
            }

            template<>
            void deserialize(const std::string& s, Imath::Box2i& value)
            {
                std::stringstream ss(s);
                ss >> value.min.x;
                ss >> value.min.y;
                ss >> value.max.x;
                ss >> value.max.y;
            }

            template<typename T>
            std::string serialize(const Imath::Vec3<T>& value)
            {
                std::stringstream ss;
                ss << value.x << " " << value.y << " " << value.z;
                return ss.str();
            }

            //! Imath's own output of a 3x3 matrix runs over several lines,
            //! in parentheses; this is the 4x4 matrix's form.
            template<typename T>
            std::string serialize(const Imath::Matrix33<T>& value)
            {
                std::vector<std::string> s;
                for (size_t j = 0; j < 3; ++j)
                {
                    for (size_t i = 0; i < 3; ++i)
                    {
                        s.push_back(ftk::Format("{0}").arg(value.x[j][i]));
                    }
                }
                return ftk::join(s, ' ');
            }

            std::string serialize(const std::vector<float>& value)
            {
                std::vector<std::string> s;
                for (const float i : value)
                {
                    s.push_back(ftk::Format("{0}").arg(i));
                }
                return ftk::join(s, ' ');
            }

            //! The names OpenEXR gives them, which are the writer's
            //! options too.
            std::string getCompressionLabel(Imf::Compression value)
            {
                switch (value)
                {
                case Imf::NO_COMPRESSION: return "None";
                case Imf::RLE_COMPRESSION: return "RLE";
                case Imf::ZIPS_COMPRESSION: return "ZIPS";
                case Imf::ZIP_COMPRESSION: return "ZIP";
                case Imf::PIZ_COMPRESSION: return "PIZ";
                case Imf::PXR24_COMPRESSION: return "PXR24";
                case Imf::B44_COMPRESSION: return "B44";
                case Imf::B44A_COMPRESSION: return "B44A";
                case Imf::DWAA_COMPRESSION: return "DWAA";
                case Imf::DWAB_COMPRESSION: return "DWAB";
#if TLRENDER_OPENEXR_VERSION >= 30400
                case Imf::HTJ2K256_COMPRESSION: return "HTJ2K256";
                case Imf::HTJ2K32_COMPRESSION: return "HTJ2K32";
#endif // TLRENDER_OPENEXR_VERSION
                default: break;
                }
                return ftk::Format("{0}").arg(static_cast<int>(value));
            }

            std::string getLineOrderLabel(Imf::LineOrder value)
            {
                switch (value)
                {
                case Imf::INCREASING_Y: return "Increasing Y";
                case Imf::DECREASING_Y: return "Decreasing Y";
                case Imf::RANDOM_Y: return "Random Y";
                default: break;
                }
                return ftk::Format("{0}").arg(static_cast<int>(value));
            }

            std::string getChannelNames(const Imf::ChannelList& value)
            {
                std::vector<std::string> names;
                for (auto i = value.begin(); i != value.end(); ++i)
                {
                    names.push_back(i.name());
                }
                return ftk::join(names, " ");
            }

            template<typename T>
            std::string serialize(const Imath::Matrix44<T>& value)
            {
                std::vector<std::string> s;
                for (size_t j = 0; j < 4; ++j)
                {
                    for (size_t i = 0; i < 4; ++i)
                    {
                        s.push_back(ftk::Format("{0}").arg(value.x[j][i]));
                    }
                }
                return ftk::join(s, ' ');
            }

            template<>
            void deserialize(const std::string& s, Imath::M44f& value)
            {
                std::stringstream ss(s);
                for (size_t j = 0; j < 4; ++j)
                {
                    for (size_t i = 0; i < 4; ++i)
                    {
                        ss >> value.x[j][i];
                    }
                }
            }

            template<>
            std::string serialize(const Imf::TileDescription& value)
            {
                std::string out = ftk::Format("{0} x {1}").
                    arg(value.xSize).
                    arg(value.ySize);
                switch (value.mode)
                {
                case Imf::ONE_LEVEL: out += ", one level"; break;
                case Imf::MIPMAP_LEVELS: out += ", mipmap levels"; break;
                case Imf::RIPMAP_LEVELS: out += ", ripmap levels"; break;
                default: break;
                }
                if (value.mode != Imf::ONE_LEVEL)
                {
                    out += Imf::ROUND_UP == value.roundingMode ?
                        ", rounded up" :
                        ", rounded down";
                }
                return out;
            }

            template<>
            std::string serialize(const Imf::Chromaticities& value)
            {
                std::stringstream ss;
                ss << value.red.x << " " << value.red.y << " " <<
                    value.green.x << " " << value.green.y << " " <<
                    value.blue.x << " " << value.blue.y << " " <<
                    value.white.x << " " << value.white.y;
                return ss.str();
            }

            template<>
            void deserialize(const std::string& s, Imf::Chromaticities& value)
            {
                std::stringstream ss(s);
                ss >> value.red.x;
                ss >> value.red.y;
                ss >> value.green.x;
                ss >> value.green.y;
                ss >> value.blue.x;
                ss >> value.blue.y;
                ss >> value.white.x;
                ss >> value.white.y;
            }

            template<>
            std::string serialize(const Imf::Rational& value)
            {
                std::stringstream ss;
                ss << value.n << " " << value.d;
                return ss.str();
            }

            template<>
            void deserialize(const std::string& s, Imf::Rational& value)
            {
                std::stringstream ss(s);
                ss >> value.n;
                ss >> value.d;
            }

            template<>
            std::string serialize(const Imf::KeyCode& value)
            {
                return ftk::Format("{0}:{1}:{2}:{3}:{4}:{5}:{6}").
                    arg(value.filmMfcCode()).
                    arg(value.filmType()).
                    arg(value.prefix()).
                    arg(value.count()).
                    arg(value.perfOffset()).
                    arg(value.perfsPerFrame()).
                    arg(value.perfsPerCount());
            }

            template<>
            void deserialize(const std::string& s, Imf::KeyCode& value)
            {
                auto split = ftk::split(s, ':');
                if (split.size() != 7)
                {
                    throw ftk::ParseError();
                }
                value.setFilmMfcCode(std::atoi(split[0].c_str()));
                value.setFilmType(std::atoi(split[1].c_str()));
                value.setPrefix(std::atoi(split[2].c_str()));
                value.setCount(std::atoi(split[3].c_str()));
                value.setPerfOffset(std::atoi(split[4].c_str()));
                value.setPerfsPerFrame(std::atoi(split[5].c_str()));
                value.setPerfsPerCount(std::atoi(split[6].c_str()));
            }

            template<>
            std::string serialize(const Imf::TimeCode& value)
            {
                return ftk::Format("{0}:{1}:{2}:{3}").
                    arg(value.hours(), 2, '0').
                    arg(value.minutes(), 2, '0').
                    arg(value.seconds(), 2, '0').
                    arg(value.frame(), 2, '0');
            }

            template<>
            void deserialize(const std::string& s, Imf::TimeCode& value)
            {
                auto split = ftk::split(s, ':');
                if (split.size() != 4)
                {
                    throw ftk::ParseError();
                }
                value.setHours(std::atoi(split[0].c_str()));
                value.setMinutes(std::atoi(split[1].c_str()));
                value.setSeconds(std::atoi(split[2].c_str()));
                value.setFrame(std::atoi(split[3].c_str()));
            }

            template<>
            std::string serialize(const Imf::Envmap& value)
            {
                std::stringstream ss;
                ss << value;
                return ss.str();
            }

            template<>
            void deserialize(const std::string& s, Imf::Envmap& value)
            {
                std::stringstream ss(s);
                int tmp = 0;
                ss >> tmp;
                value = static_cast<Imf::Envmap>(tmp);
            }

            template<>
            std::string serialize(const Imf::StringVector& value)
            {
                std::stringstream ss;
                for (const auto& i : value)
                {
                    ss << std::string(ftk::Format("{0}:{1}").arg(i.size()).arg(i));
                }
                return ss.str();
            }

            template<>
            void deserialize(const std::string& s, Imf::StringVector& value)
            {
                std::string tmp = s;
                while (!tmp.empty())
                {
                    auto split = ftk::split(tmp, ':');
                    if (split.size() < 2)
                    {
                        throw ftk::ParseError();
                    }
                    int size = std::atoi(split[0].c_str());
                    split.erase(split.begin());
                    tmp = ftk::join(split, ':');
                    value.push_back(tmp.substr(0, size));
                    tmp.erase(0, size);
                }
            }

            template<>
            std::string serialize(const Imf::DeepImageState& value)
            {
                std::stringstream ss;
                ss << value;
                return ss.str();
            }

            template<>
            void deserialize(const std::string& s, Imf::DeepImageState& value)
            {
                std::stringstream ss(s);
                int tmp = 0;
                ss >> tmp;
                value = static_cast<Imf::DeepImageState>(tmp);
            }

#define TLRENDER_SERIALIZE_STD_ATTR(NAME, NAME_LOWER) \
    do \
    { \
        if (has##NAME(header)) \
        { \
            tags[#NAME] = serialize(NAME_LOWER##Attribute(header).value()); \
        } \
        handled.insert(#NAME_LOWER); \
    } while (0)

#define TLRENDER_DESERIALIZE_STD_ATTR(NAME, TYPE) \
    { \
        auto i = tags.find(#NAME); \
        if (i != tags.end()) \
        { \
            TYPE v; \
            deserialize(i->second, v); \
            add##NAME(header, v); \
        } \
    }

// The camera, lens and sensor attributes arrived in OpenEXR 3.2; a build
// against an older library, as a distribution's package can be, has no
// accessors for them and leaves them alone.
#if TLRENDER_OPENEXR_VERSION >= 30200
#define TLRENDER_SERIALIZE_STD_ATTR_3_2(NAME, NAME_LOWER) \
    TLRENDER_SERIALIZE_STD_ATTR(NAME, NAME_LOWER)
#define TLRENDER_DESERIALIZE_STD_ATTR_3_2(NAME, TYPE) \
    TLRENDER_DESERIALIZE_STD_ATTR(NAME, TYPE)
#else // TLRENDER_OPENEXR_VERSION
#define TLRENDER_SERIALIZE_STD_ATTR_3_2(NAME, NAME_LOWER)
#define TLRENDER_DESERIALIZE_STD_ATTR_3_2(NAME, TYPE)
#endif // TLRENDER_OPENEXR_VERSION

// Some OpenEXR standard attributes are deprecated but still commonly present
// in real-world files (e.g. the ACES rendering/look transforms). We still
// want to read and write them, so locally silence the deprecation warnings
// rather than break a -Werror build.
#if defined(_MSC_VER)
#  define TLRENDER_PUSH_IGNORE_DEPRECATED \
    __pragma(warning(push)) __pragma(warning(disable : 4996))
#  define TLRENDER_POP_IGNORE_DEPRECATED __pragma(warning(pop))
#elif defined(__clang__)
#  define TLRENDER_PUSH_IGNORE_DEPRECATED \
    _Pragma("clang diagnostic push") \
    _Pragma("clang diagnostic ignored \"-Wdeprecated-declarations\"")
#  define TLRENDER_POP_IGNORE_DEPRECATED _Pragma("clang diagnostic pop")
#elif defined(__GNUC__)
#  define TLRENDER_PUSH_IGNORE_DEPRECATED \
    _Pragma("GCC diagnostic push") \
    _Pragma("GCC diagnostic ignored \"-Wdeprecated-declarations\"")
#  define TLRENDER_POP_IGNORE_DEPRECATED _Pragma("GCC diagnostic pop")
#else
#  define TLRENDER_PUSH_IGNORE_DEPRECATED
#  define TLRENDER_POP_IGNORE_DEPRECATED
#endif

        } // namespace

        void readTags(const Imf::Header& header, ftk::ImageTags& tags)
        {
            // Track the raw OpenEXR attribute names that are captured below
            // under friendlier keys, so the generic pass at the end does not
            // duplicate them.
            std::set<std::string> handled =
            {
                "displayWindow",
                "dataWindow",
                "pixelAspectRatio",
                "screenWindowCenter",
                "screenWindowWidth",
                "channels",
                "lineOrder",
                "compression",
                "name",
                "type",
                "version",
                "chunkCount",
                "view",
                "tiles"
            };

            // Predefined attributes.
            tags["Display Window"] = serialize(header.displayWindow());
            tags["Data Window"] = serialize(header.dataWindow());
            tags["Pixel Aspect Ratio"] = serialize(header.pixelAspectRatio());
            tags["Screen Window Center"] = serialize(header.screenWindowCenter());
            tags["Screen Window Width"] = serialize(header.screenWindowWidth());
            tags["Channels"] = getChannelNames(header.channels());
            tags["Line Order"] = getLineOrderLabel(header.lineOrder());
            tags["Compression"] = getCompressionLabel(header.compression());

            // Multipart attributes.
            if (header.hasName())
            {
                tags["Name"] = header.name();
            }
            if (header.hasType())
            {
                tags["Type"] = header.type();
            }
            if (header.hasVersion())
            {
                tags["Version"] = serialize(header.version());
            }
            if (header.hasChunkCount())
            {
                tags["Chunk Count"] = serialize(header.chunkCount());
            }
            if (header.hasView())
            {
                tags["View"] = header.view();
            }

            // Tile description.
            if (header.hasTileDescription())
            {
                tags["Tile"] = serialize(header.tileDescription());
            }

            // Standard attributes.
            TLRENDER_SERIALIZE_STD_ATTR(AdoptedNeutral, adoptedNeutral);
            TLRENDER_SERIALIZE_STD_ATTR(Altitude, altitude);
            TLRENDER_SERIALIZE_STD_ATTR(Aperture, aperture);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(AscFramingDecisionList, ascFramingDecisionList);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(CameraCCTSetting, cameraCCTSetting);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(CameraColorBalance, cameraColorBalance);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(CameraFirmwareVersion, cameraFirmwareVersion);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(CameraLabel, cameraLabel);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(CameraMake, cameraMake);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(CameraModel, cameraModel);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(CameraSerialNumber, cameraSerialNumber);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(CameraTintSetting, cameraTintSetting);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(CameraUuid, cameraUuid);
            TLRENDER_SERIALIZE_STD_ATTR(CapDate, capDate);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(CaptureRate, captureRate);
            TLRENDER_SERIALIZE_STD_ATTR(Chromaticities, chromaticities);
            TLRENDER_SERIALIZE_STD_ATTR(Comments, comments);
            TLRENDER_SERIALIZE_STD_ATTR(DeepImageState, deepImageState);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(EffectiveFocalLength, effectiveFocalLength);
            TLRENDER_SERIALIZE_STD_ATTR(Envmap, envmap);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(EntrancePupilOffset, entrancePupilOffset);
            TLRENDER_SERIALIZE_STD_ATTR(ExpTime, expTime);
            TLRENDER_SERIALIZE_STD_ATTR(Focus, focus);
            TLRENDER_SERIALIZE_STD_ATTR(FramesPerSecond, framesPerSecond);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(ImageCounter, imageCounter);
            TLRENDER_SERIALIZE_STD_ATTR(IsoSpeed, isoSpeed);
            TLRENDER_SERIALIZE_STD_ATTR(KeyCode, keyCode);
            TLRENDER_SERIALIZE_STD_ATTR(Latitude, latitude);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(LensFirmwareVersion, lensFirmwareVersion);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(LensMake, lensMake);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(LensModel, lensModel);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(LensSerialNumber, lensSerialNumber);
            TLRENDER_SERIALIZE_STD_ATTR(Longitude, longitude);
            TLRENDER_PUSH_IGNORE_DEPRECATED
            TLRENDER_SERIALIZE_STD_ATTR(LookModTransform, lookModTransform);
            TLRENDER_POP_IGNORE_DEPRECATED
            TLRENDER_SERIALIZE_STD_ATTR(MultiView, multiView);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(NominalFocalLength, nominalFocalLength);
            TLRENDER_SERIALIZE_STD_ATTR(OriginalDataWindow, originalDataWindow);
            TLRENDER_SERIALIZE_STD_ATTR(Owner, owner);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(PinholeFocalLength, pinholeFocalLength);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(ReelName, reelName);
            TLRENDER_PUSH_IGNORE_DEPRECATED
            TLRENDER_SERIALIZE_STD_ATTR(RenderingTransform, renderingTransform);
            TLRENDER_POP_IGNORE_DEPRECATED
            TLRENDER_SERIALIZE_STD_ATTR_3_2(SensorAcquisitionRectangle, sensorAcquisitionRectangle);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(SensorCenterOffset, sensorCenterOffset);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(SensorOverallDimensions, sensorOverallDimensions);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(SensorPhotositePitch, sensorPhotositePitch);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(ShutterAngle, shutterAngle);
            TLRENDER_SERIALIZE_STD_ATTR_3_2(TStop, tStop);
            TLRENDER_SERIALIZE_STD_ATTR(TimeCode, timeCode);
            TLRENDER_SERIALIZE_STD_ATTR(UtcOffset, utcOffset);
            TLRENDER_SERIALIZE_STD_ATTR(WhiteLuminance, whiteLuminance);
            TLRENDER_SERIALIZE_STD_ATTR(WorldToCamera, worldToCamera);
            TLRENDER_SERIALIZE_STD_ATTR(WorldToNDC, worldToNDC);
            TLRENDER_SERIALIZE_STD_ATTR(Wrapmodes, wrapmodes);
            TLRENDER_SERIALIZE_STD_ATTR(XDensity, xDensity);

            // Capture any remaining attributes, including custom/non-standard
            // ones written by renderers and compositing applications. Known
            // types are decoded to a readable string; for unknown types the
            // attribute type name is recorded so its presence is still visible.
            for (auto i = header.begin(); i != header.end(); ++i)
            {
                const std::string name = i.name();
                if (handled.find(name) != handled.end() ||
                    tags.find(name) != tags.end())
                {
                    continue;
                }
                const Imf::Attribute& attr = i.attribute();
                const std::string type = attr.typeName();
                if (type == Imf::StringAttribute::staticTypeName())
                {
                    tags[name] = static_cast<const Imf::StringAttribute&>(attr).value();
                }
                else if (type == Imf::IntAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::IntAttribute&>(attr).value());
                }
                else if (type == Imf::FloatAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::FloatAttribute&>(attr).value());
                }
                else if (type == Imf::DoubleAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::DoubleAttribute&>(attr).value());
                }
                else if (type == Imf::V2iAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::V2iAttribute&>(attr).value());
                }
                else if (type == Imf::V2fAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::V2fAttribute&>(attr).value());
                }
                else if (type == Imf::V3iAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::V3iAttribute&>(attr).value());
                }
                else if (type == Imf::V3fAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::V3fAttribute&>(attr).value());
                }
                else if (type == Imf::V2dAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::V2dAttribute&>(attr).value());
                }
                else if (type == Imf::V3dAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::V3dAttribute&>(attr).value());
                }
                else if (type == Imf::Box2iAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::Box2iAttribute&>(attr).value());
                }
                else if (type == Imf::Box2fAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::Box2fAttribute&>(attr).value());
                }
                else if (type == Imf::M33dAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::M33dAttribute&>(attr).value());
                }
                else if (type == Imf::M44dAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::M44dAttribute&>(attr).value());
                }
                else if (type == Imf::FloatVectorAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::FloatVectorAttribute&>(attr).value());
                }
                else if (type == Imf::PreviewImageAttribute::staticTypeName())
                {
                    const auto& preview = static_cast<const Imf::PreviewImageAttribute&>(attr).value();
                    tags[name] = ftk::Format("{0} x {1} preview image").
                        arg(preview.width()).
                        arg(preview.height());
                }
                else if (type == Imf::ChannelListAttribute::staticTypeName())
                {
                    tags[name] = getChannelNames(static_cast<const Imf::ChannelListAttribute&>(attr).value());
                }
                else if (type == Imf::CompressionAttribute::staticTypeName())
                {
                    tags[name] = getCompressionLabel(static_cast<const Imf::CompressionAttribute&>(attr).value());
                }
                else if (type == Imf::LineOrderAttribute::staticTypeName())
                {
                    tags[name] = getLineOrderLabel(static_cast<const Imf::LineOrderAttribute&>(attr).value());
                }
                else if (type == Imf::TileDescriptionAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::TileDescriptionAttribute&>(attr).value());
                }
                else if (type == Imf::M33fAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::M33fAttribute&>(attr).value());
                }
                else if (type == Imf::M44fAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::M44fAttribute&>(attr).value());
                }
                else if (type == Imf::ChromaticitiesAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::ChromaticitiesAttribute&>(attr).value());
                }
                else if (type == Imf::RationalAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::RationalAttribute&>(attr).value());
                }
                else if (type == Imf::KeyCodeAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::KeyCodeAttribute&>(attr).value());
                }
                else if (type == Imf::TimeCodeAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::TimeCodeAttribute&>(attr).value());
                }
                else if (type == Imf::StringVectorAttribute::staticTypeName())
                {
                    tags[name] = serialize(static_cast<const Imf::StringVectorAttribute&>(attr).value());
                }
                else
                {
                    // Unknown type: record at least its presence and
                    // type, in parentheses so it is not taken for a value.
                    tags[name] = "(" + type + ")";
                }
            }
        }

        const std::vector<std::string>& getPartHeaderTags()
        {
            static const std::vector<std::string> out =
            {
                "Name",
                "Type",
                "View",
                "Data Window",
                "Display Window",
                "Channels",
                "Compression",
                "Tile"
            };
            return out;
        }

        void readPartTags(const std::vector<const Imf::Header*>& headers, ftk::ImageTags& tags)
        {
            if (headers.size() < 2)
            {
                return;
            }
            const ftk::ImageTags first = tags;
            tags["Parts"] = ftk::Format("{0}").arg(headers.size());
            const auto& headerTags = getPartHeaderTags();
            for (size_t part = 1; part < headers.size(); ++part)
            {
                ftk::ImageTags partTags;
                readTags(*headers[part], partTags);
                const std::string prefix = ftk::Format("Part {0}/").arg(part);
                for (const auto& tag : partTags)
                {
                    const auto i = first.find(tag.first);
                    if (std::find(headerTags.begin(), headerTags.end(), tag.first) != headerTags.end() ||
                        i == first.end() ||
                        i->second != tag.second)
                    {
                        tags[prefix + tag.first] = tag.second;
                    }
                }
            }
        }

        void writeTags(const ftk::ImageTags& tags, double speed, Imf::Header& header)
        {
            // Standard attributes.
            TLRENDER_DESERIALIZE_STD_ATTR(AdoptedNeutral, Imath::V2f);
            TLRENDER_DESERIALIZE_STD_ATTR(Altitude, float);
            TLRENDER_DESERIALIZE_STD_ATTR(Aperture, float);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(AscFramingDecisionList, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(CameraCCTSetting, float);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(CameraColorBalance, Imath::V2f);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(CameraFirmwareVersion, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(CameraLabel, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(CameraMake, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(CameraModel, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(CameraSerialNumber, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(CameraTintSetting, float);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(CameraUuid, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(CapDate, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(CaptureRate, Imf::Rational);
            TLRENDER_DESERIALIZE_STD_ATTR(Chromaticities, Imf::Chromaticities);
            TLRENDER_DESERIALIZE_STD_ATTR(Comments, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(DeepImageState, Imf::DeepImageState);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(EffectiveFocalLength, float);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(EntrancePupilOffset, float);
            TLRENDER_DESERIALIZE_STD_ATTR(Envmap, Imf::Envmap);
            TLRENDER_DESERIALIZE_STD_ATTR(ExpTime, float);
            TLRENDER_DESERIALIZE_STD_ATTR(Focus, float);
            TLRENDER_DESERIALIZE_STD_ATTR(FramesPerSecond, Imf::Rational);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(ImageCounter, int);
            TLRENDER_DESERIALIZE_STD_ATTR(IsoSpeed, float);
            TLRENDER_DESERIALIZE_STD_ATTR(KeyCode, Imf::KeyCode);
            TLRENDER_DESERIALIZE_STD_ATTR(Latitude, float);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(LensFirmwareVersion, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(LensMake, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(LensModel, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(LensSerialNumber, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(Longitude, float);
            TLRENDER_PUSH_IGNORE_DEPRECATED
            TLRENDER_DESERIALIZE_STD_ATTR(LookModTransform, std::string);
            TLRENDER_POP_IGNORE_DEPRECATED
            TLRENDER_DESERIALIZE_STD_ATTR(MultiView, Imf::StringVector);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(NominalFocalLength, float);
            TLRENDER_DESERIALIZE_STD_ATTR(OriginalDataWindow, Imath::Box2i);
            TLRENDER_DESERIALIZE_STD_ATTR(Owner, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(PinholeFocalLength, float);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(ReelName, std::string);
            TLRENDER_PUSH_IGNORE_DEPRECATED
            TLRENDER_DESERIALIZE_STD_ATTR(RenderingTransform, std::string);
            TLRENDER_POP_IGNORE_DEPRECATED
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(SensorAcquisitionRectangle, Imath::Box2i);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(SensorCenterOffset, Imath::V2f);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(SensorOverallDimensions, Imath::V2f);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(SensorPhotositePitch, float);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(ShutterAngle, float);
            TLRENDER_DESERIALIZE_STD_ATTR_3_2(TStop, float);
            TLRENDER_DESERIALIZE_STD_ATTR(TimeCode, Imf::TimeCode);
            TLRENDER_DESERIALIZE_STD_ATTR(UtcOffset, float);
            TLRENDER_DESERIALIZE_STD_ATTR(WhiteLuminance, float);
            TLRENDER_DESERIALIZE_STD_ATTR(WorldToCamera, Imath::M44f);
            TLRENDER_DESERIALIZE_STD_ATTR(WorldToNDC, Imath::M44f);
            TLRENDER_DESERIALIZE_STD_ATTR(Wrapmodes, std::string);
            TLRENDER_DESERIALIZE_STD_ATTR(XDensity, float);
            {
                const auto speedRational = toRational(speed);
                addFramesPerSecond(
                    header,
                    Imf::Rational(speedRational.first, speedRational.second));
            }
        }

        Imf::Compression toImf(Compression value)
        {
            const std::array<Imf::Compression, 10> data =
            {
                Imf::NO_COMPRESSION,
                Imf::RLE_COMPRESSION,
                Imf::ZIPS_COMPRESSION,
                Imf::ZIP_COMPRESSION,
                Imf::PIZ_COMPRESSION,
                Imf::PXR24_COMPRESSION,
                Imf::B44_COMPRESSION,
                Imf::B44A_COMPRESSION,
                Imf::DWAA_COMPRESSION,
                Imf::DWAB_COMPRESSION
            };
            return data[static_cast<size_t>(value)];
        }

        ftk::Box2I fromImath(const Imath::Box2i& value)
        {
            return ftk::Box2I(ftk::V2I(value.min.x, value.min.y), ftk::V2I(value.max.x, value.max.y));
        }

        void ReadPlugin::_init(const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            IReadPlugin::_init(
                "OpenEXR",
                { { ".exr", FileType::Seq } },
                logSystem);

            setThreadCount();
        }

        ReadPlugin::ReadPlugin()
        {}
            
        std::shared_ptr<ReadPlugin> ReadPlugin::create(
            const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            auto out = std::shared_ptr<ReadPlugin>(new ReadPlugin);
            out->_init(logSystem);
            return out;
        }



        std::shared_ptr<IDecode> ReadPlugin::decode(const IOOptions&)
        {
            return Decode::create();
        }

        std::string ReadPlugin::getPluginInfo(const IOOptions&) const
        {
            return ftk::Format("{0}.{1}.{2}").
                arg(OPENEXR_VERSION_MAJOR).
                arg(OPENEXR_VERSION_MINOR).
                arg(OPENEXR_VERSION_PATCH);
        }

        void WritePlugin::_init(
            const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            IWritePlugin::_init(
                "OpenEXR",
                { { ".exr", FileType::Seq } },
                logSystem);

            setThreadCount();
        }

        WritePlugin::WritePlugin()
        {}

        std::shared_ptr<WritePlugin> WritePlugin::create(
            const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            auto out = std::shared_ptr<WritePlugin>(new WritePlugin);
            out->_init(logSystem);
            return out;
        }

        ftk::ImageInfo WritePlugin::getInfo(
            const ftk::ImageInfo& info,
            const IOOptions& options) const
        {
            ftk::ImageInfo out;
            out.size = info.size;
            out.type = ftk::ImageType::RGBA_F16;
            return out;
        }

        std::shared_ptr<IWrite> WritePlugin::write(
            const ftk::Path& path,
            const IOInfo& info,
            const IOOptions& options)
        {
            if (info.video.empty() || (!info.video.empty() && !_isCompatible(info.video[0], options)))
            {
                throw std::runtime_error(ftk::Format("Unsupported video: \"{0}\"").
                    arg(path.get()));
            }
            return Write::create(path, info, options, _logSystem.lock());
        }

        std::string WritePlugin::getPluginInfo(const IOOptions&) const
        {
            return ftk::Format("{0}.{1}.{2}").
                arg(OPENEXR_VERSION_MAJOR).
                arg(OPENEXR_VERSION_MINOR).
                arg(OPENEXR_VERSION_PATCH);
        }
    }
}
