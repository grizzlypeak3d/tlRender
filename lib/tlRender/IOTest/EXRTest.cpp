// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/IOTest/EXRTest.h>

#include <tlRender/IO/EXR.h>
#include <tlRender/IO/SeqDecode.h>
#include <tlRender/IO/System.h>

#include <ImfBoxAttribute.h>
#include <ImfChannelList.h>
#include <ImfFloatVectorAttribute.h>
#include <ImfFrameBuffer.h>
#include <ImfHeader.h>
#include <ImfMatrixAttribute.h>
#include <ImfMultiPartOutputFile.h>
#include <ImfOutputPart.h>
#include <ImfPartType.h>
#include <ImfStringAttribute.h>
#include <ImfThreading.h>
#include <ImfTileDescription.h>
#include <ImfTiledOutputPart.h>
#include <ImfVecAttribute.h>
#include <half.h>

#include <ftk/Core/Assert.h>
#include <ftk/Core/Context.h>
#include <ftk/Core/FileIO.h>
#include <ftk/Core/Format.h>
#include <ftk/Core/Image.h>
#include <ftk/Core/Path.h>

#include <algorithm>
#include <cstring>
#include <sstream>
#include <thread>

namespace tl
{
    namespace io_tests
    {
        EXRTest::EXRTest(const std::shared_ptr<ftk::Context>& context) :
            ITest(context, "io_tests::EXRTest")
        {}

        std::shared_ptr<EXRTest> EXRTest::create(const std::shared_ptr<ftk::Context>& context)
        {
            return std::shared_ptr<EXRTest>(new EXRTest(context));
        }

        void EXRTest::run()
        {
            _partial();
            _parallel();
            _lineStep();
            _multipart();
            _dataWindowOutside();
            _enums();
            _util();
            _io();
        }

        void EXRTest::_enums()
        {
            using namespace exr;
            FTK_TEST_ENUM(Compression);
        }

        void EXRTest::_util()
        {
            {
                const std::set<std::string> data =
                {
                    "R",
                    ".G",
                    "B.",
                    "A",
                    "diffuse.R",
                    "diffuse.left.R"
                };
                const auto defaultChannels = exr::getDefaultChannels(data);
                const std::set<std::string> result = { ".G", "A", "B.", "R" };
                FTK_CHECK(defaultChannels == result);
            }
            {
                std::vector<std::string> data = { "A", "b", "g", "r" };
                exr::reorderChannels(data);
                const std::vector<std::string> result = { "r", "g", "b", "A" };
                FTK_CHECK(data == result);
            }
            {
                std::vector<std::string> data = { "z", "b", "G", "r" };
                exr::reorderChannels(data);
                const std::vector<std::string> result = { "r", "G", "b", "z" };
                FTK_CHECK(data == result);
            }
            {
                std::vector<std::string> data = { "diffuse.B", "diffuse.G", "diffuse.R" };
                exr::reorderChannels(data);
                const std::vector<std::string> result = { "diffuse.R", "diffuse.G", "diffuse.B" };
                FTK_CHECK(data == result);
            }
        }

        void EXRTest::write(
            const std::shared_ptr<IWritePlugin>& plugin,
            const std::shared_ptr<ftk::Image>& image,
            const ftk::Path& path,
            const ftk::ImageInfo& imageInfo,
            const ftk::ImageTags& tags,
            const IOOptions& options)
        {
            IOInfo info;
            info.video.push_back(imageInfo);
            info.videoTime = OTIO_NS::TimeRange(OTIO_NS::RationalTime(0.0, 24.0), OTIO_NS::RationalTime(1.0, 24.0));
            info.tags = tags;
            auto write = plugin->write(path, info, options);
            write->writeVideo(OTIO_NS::RationalTime(0.0, 24.0), image);
        }

        void EXRTest::read(
            const std::shared_ptr<IReadPlugin>& plugin,
            const std::shared_ptr<ftk::Image>& image,
            const ftk::Path& path,
            bool memoryIO,
            const ftk::ImageTags& tags,
            const IOOptions& options)
        {
            std::vector<uint8_t> memoryData;
            std::vector<ftk::MemFile> memory;
            if (memoryIO)
            {
                auto fileIO = ftk::FileIO::create(path.get(), ftk::FileMode::Read);
                memoryData.resize(fileIO->getSize());
                fileIO->read(memoryData.data(), memoryData.size());
                memory.push_back(ftk::MemFile(nullptr, memoryData.data(), memoryData.size()));
            }
            // A sequence has no reader: one file is one decode.
            auto decode = plugin->decode(options);
            FTK_CHECK(decode);
            const ftk::MemFile* mem = !memory.empty() ? &memory[0] : nullptr;
            const auto ioInfo = decode->getInfo(path.get(), mem);
            FTK_CHECK(!ioInfo.video.empty());
            const auto videoData = decode->readVideo(
                path.get(), mem, OTIO_NS::RationalTime(0.0, 24.0), options);
            FTK_CHECK(videoData.image);
            FTK_CHECK(videoData.image->getSize() == image->getSize());
            //! \todo Compare image data.
            //FTK_CHECK(0 == memcmp(
            //    videoData.image->getData(),
            //    image->getData(),
            //    image->getDataByteCount()));
            const auto frameTags = videoData.image->getTags();
            for (const auto& j : frameTags)
            {
                if (const auto k = tags.find(j.first); k != tags.end())
                {
                    FTK_CHECK(k->second == j.second);
                }
            }
        }

        void EXRTest::readError(
            const std::shared_ptr<IReadPlugin>& plugin,
            const std::shared_ptr<ftk::Image>& image,
            const ftk::Path& path,
            bool memoryIO,
            const IOOptions& options)
        {
            {
                auto fileIO = ftk::FileIO::create(path.get(), ftk::FileMode::Read);
                const size_t size = fileIO->getSize();
                fileIO.reset();
                ftk::truncateFile(path.get(), size / 2);
            }
            std::vector<uint8_t> memoryData;
            std::vector<ftk::MemFile> memory;
            if (memoryIO)
            {
                auto fileIO = ftk::FileIO::create(path.get(), ftk::FileMode::Read);
                memoryData.resize(fileIO->getSize());
                fileIO->read(memoryData.data(), memoryData.size());
                memory.push_back(ftk::MemFile(nullptr, memoryData.data(), memoryData.size()));
            }
            // The file has been truncated, so this is expected to fail;
            // a reader swallowed that, a decoder reports it.
            try
            {
                auto decode = plugin->decode(options);
                decode->readVideo(
                    path.get(),
                    !memory.empty() ? &memory[0] : nullptr,
                    OTIO_NS::RationalTime(0.0, 24.0),
                    options);
            }
            catch (const std::exception&)
            {}
        }

        void EXRTest::_io()
        {
            auto readSystem = _context->getSystem<ReadSystem>();
            auto readPlugin = readSystem->getPlugin<exr::ReadPlugin>();
            auto writeSystem = _context->getSystem<WriteSystem>();
            auto writePlugin = writeSystem->getPlugin<exr::WritePlugin>();

            const ftk::ImageTags tags =
            {
                //{ "Name", "Name" },
                //{ "Type", "scanlineimage" },
                //{ "Version", "1" },
                //{ "Chunk Count", "1" },
                //{ "View", "View" },
                //{ "Tile", "1 2 1 1" },
                { "AdoptedNeutral", "0 1" },
                { "Altitude", "1" },
                { "Aperture", "1" },
                { "AscFramingDecisionList", "AscFramingDecisionList" },
                { "CameraCCTSetting", "1" },
                { "CameraColorBalance", "1 2" },
                { "CameraFirmwareVersion", "CameraFirmwareVersion" },
                { "CameraLabel", "CameraLabel" },
                { "CameraMake", "CameraMake" },
                { "CameraModel", "CameraModel" },
                { "CameraSerialNumber", "CameraSerialNumber" },
                { "CameraTintSetting", "1" },
                { "CameraTintSetting", "CameraTintSetting" },
                { "CapDate", "CapDate" },
                { "CaptureRate", "24 1" },
                { "Chromaticities", "0 1 2 3 4 5 6 7" },
                { "Comments", "Comments" },
                { "EffectiveFocalLength", "1" },
                { "EntrancePupilOffset", "1" },
                { "Envmap", "1" },
                { "ExpTime", "1" },
                { "Focus", "1" },
                { "FramesPerSecond", "24 1" },
                { "ImageCounter", "1" },
                { "IsoSpeed", "1" },
                { "KeyCode", "1:2:3:4:5:6:20" },
                { "Latitude", "1" },
                { "LensFirmwareVersion", "LensFirmwareVersion" },
                { "LensMake", "LensMake" },
                { "LensModel", "LensModel" },
                { "LensSerialNumber", "LensSerialNumber" },
                { "Longitude", "1" },
                { "NominalFocalLength", "1" },
                { "OriginalDataWindow", "0 1 2 3" },
                { "Owner", "Owner" },
                { "PinholeFocalLength", "1" },
                { "ReelName", "ReelName" },
                { "SensorAcquisitionRectangle", "0 1 2 3" },
                { "SensorCenterOffset", "0 1" },
                { "SensorPhotositePitch", "1" },
                { "ShutterAngle", "1" },
                { "TStop", "1" },
                { "TimeCode", "01:00:00:00" },
                { "UtcOffset", "1" },
                { "WhiteLuminance", "1" },
                { "WorldToCamera", "0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15" },
                { "WorldToNDC", "0 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15" },
                { "XDensity", "1" },

                { "Wrapmodes", "Wrapmodes" },
                { "MultiView", "5:hello0:5:world" },
                { "DeepImageState", "1" },

                /*{ "X Density", "1" },
                { "Owner", "Owner" },
                { "Comments", "Comments" },
                { "Capture Date", "Capture Date" },
                { "UTC Offset", "1" },
                { "Longitude", "1" },
                { "Latitude", "1" },
                { "Altitude", "1" },
                { "Focus", "1" },
                { "Exposure Time", "1" },
                { "Aperture", "1" },
                { "ISO Speed", "1" },
                { "Environment Map", "1" },
                { "Keycode", "1 2 3 4 5 6 7" },
                { "Timecode", "01:02:03:04" },
                { "Wrap Modes", "Wrap Modes" }*/
            };
            const std::vector<std::string> fileNames =
            {
                "EXRTest",
                "大平原"
            };
            const std::vector<bool> memoryIOList =
            {
                false,
                true
            };
            const std::vector<ftk::Size2I> sizes =
            {
                ftk::Size2I(16, 16),
                ftk::Size2I(1, 1),
                ftk::Size2I(0, 0)
            };
            const std::vector<std::pair<std::string, std::string> > options =
            {
                { "OpenEXR/ChannelGrouping", "None" },
                { "OpenEXR/ChannelGrouping", "Known" },
                { "OpenEXR/ChannelGrouping", "All" },
                { "OpenEXR/Compression", "None" },
                { "OpenEXR/Compression", "RLE" },
                { "OpenEXR/Compression", "ZIPS" },
                { "OpenEXR/Compression", "ZIP" },
                { "OpenEXR/Compression", "PIZ" },
                { "OpenEXR/Compression", "PXR24" },
                { "OpenEXR/Compression", "B44" },
                { "OpenEXR/Compression", "B44A" },
                { "OpenEXR/Compression", "DWAA" },
                { "OpenEXR/Compression", "DWAB" },
                { "OpenEXR/DWACompressionLevel", "45" },
                { "OpenEXR/DWACompressionLevel", "100" }
            };

            // These dimensions do not interact: a compression setting
            // behaves the same on a non-ASCII path, and a pixel type behaves
            // the same under either channel grouping. Crossing all of them
            // would run thousands of round trips to cover what sweeping each
            // one covers, and dominate how long the suite takes.
            struct Case
            {
                std::string fileName;
                bool memoryIO = false;
                ftk::Size2I size;
                ftk::ImageType pixelType = ftk::ImageType::RGBA_F16;
                std::pair<std::string, std::string> option;
            };
            Case base;
            base.fileName = fileNames[0];
            base.size = ftk::Size2I(16, 16);
            base.option = { "OpenEXR/Compression", "ZIP" };

            std::vector<Case> cases;
            // Every pixel type at every size, from a file and from memory.
            for (const bool memoryIO : memoryIOList)
            {
                for (const auto& size : sizes)
                {
                    for (const auto pixelType : ftk::getImageTypeEnums())
                    {
                        Case c = base;
                        c.memoryIO = memoryIO;
                        c.size = size;
                        c.pixelType = pixelType;
                        cases.push_back(c);
                    }
                }
            }
            // Every option, from a file and from memory.
            for (const bool memoryIO : memoryIOList)
            {
                for (const auto& option : options)
                {
                    Case c = base;
                    c.memoryIO = memoryIO;
                    c.option = option;
                    cases.push_back(c);
                }
            }
            // Every path.
            for (const auto& fileName : fileNames)
            {
                Case c = base;
                c.fileName = fileName;
                cases.push_back(c);
            }

            for (const auto& c : cases)
            {
                IOOptions ioOptions;
                ioOptions[c.option.first] = c.option.second;
                const auto imageInfo = writePlugin->getInfo(
                    ftk::ImageInfo(c.size, c.pixelType));
                if (imageInfo.isValid())
                {
                    ftk::Path path;
                    {
                        std::stringstream ss;
                        ss << c.fileName << ' ' << c.size << ' ' <<
                            c.pixelType << ".0.exr";
                        _print(ss.str());
                        path = ftk::Path(ftk::fromFileSystem(_getTempDir() / ss.str()));
                    }
                    auto image = ftk::Image::create(imageInfo);
                    image->zero();
                    image->setTags(tags);
                    try
                    {
                        write(writePlugin, image, path, imageInfo, tags, ioOptions);
                        read(readPlugin, image, path, c.memoryIO, tags, ioOptions);
                        readError(readPlugin, image, path, c.memoryIO, ioOptions);
                    }
                    catch (const std::exception& e)
                    {
                        _error(e.what());
                    }
                }
            }
        }

        void EXRTest::_multipart()
        {
            // Two parts, as a renderer writes its passes: the beauty, and
            // a depth pass of its own data window, compression, and
            // attributes.
            const ftk::Path path(ftk::fromFileSystem(_getTempDir() / "EXRMultipart.exr"));
            const Imath::Box2i displayWindow(Imath::V2i(0, 0), Imath::V2i(15, 15));
            const Imath::Box2i depthWindow(Imath::V2i(2, 3), Imath::V2i(9, 12));
            try
            {
                std::vector<Imf::Header> headers;
                {
                    Imf::Header header(displayWindow, displayWindow);
                    header.setName("beauty");
                    header.setType(Imf::SCANLINEIMAGE);
                    header.compression() = Imf::ZIP_COMPRESSION;
                    for (const auto& c : { "R", "G", "B", "A" })
                    {
                        header.channels().insert(c, Imf::Channel(Imf::HALF));
                    }
                    header.insert("shared", Imf::StringAttribute("same"));
                    header.insert("differs", Imf::StringAttribute("beauty"));
                    header.insert("v2d", Imf::V2dAttribute(Imath::V2d(1.5, 2.5)));
                    header.insert("v3f", Imf::V3fAttribute(Imath::V3f(1.F, 2.F, 3.F)));
                    header.insert("m33f", Imf::M33fAttribute(Imath::M33f()));
                    header.insert("m44d", Imf::M44dAttribute(Imath::M44d()));
                    header.insert("box2f", Imf::Box2fAttribute(
                        Imath::Box2f(Imath::V2f(0.F, 1.F), Imath::V2f(2.F, 3.F))));
                    header.insert("floats", Imf::FloatVectorAttribute(
                        Imf::FloatVector({ 1.F, 2.F, 3.F })));
                    headers.push_back(header);
                }
                {
                    Imf::Header header(displayWindow, depthWindow);
                    header.setName("depth");
                    header.setType(Imf::SCANLINEIMAGE);
                    header.compression() = Imf::PIZ_COMPRESSION;
                    header.channels().insert("Z", Imf::Channel(Imf::FLOAT));
                    header.insert("shared", Imf::StringAttribute("same"));
                    header.insert("differs", Imf::StringAttribute("depth"));
                    headers.push_back(header);
                }
                Imf::MultiPartOutputFile file(
                    path.get().c_str(),
                    headers.data(),
                    static_cast<int>(headers.size()));
                {
                    std::vector<uint16_t> pixels(16 * 16 * 4, 0);
                    Imf::FrameBuffer frameBuffer;
                    const char* names[] = { "R", "G", "B", "A" };
                    for (size_t c = 0; c < 4; ++c)
                    {
                        frameBuffer.insert(names[c], Imf::Slice(
                            Imf::HALF,
                            reinterpret_cast<char*>(pixels.data() + c),
                            sizeof(uint16_t) * 4,
                            sizeof(uint16_t) * 4 * 16));
                    }
                    Imf::OutputPart part(file, 0);
                    part.setFrameBuffer(frameBuffer);
                    part.writePixels(16);
                }
                {
                    const int w = depthWindow.max.x - depthWindow.min.x + 1;
                    const int h = depthWindow.max.y - depthWindow.min.y + 1;
                    std::vector<float> pixels(w * h, 1.F);
                    Imf::FrameBuffer frameBuffer;
                    // The slice is addressed from pixel (0, 0), which lies
                    // outside the data window.
                    frameBuffer.insert("Z", Imf::Slice(
                        Imf::FLOAT,
                        reinterpret_cast<char*>(
                            pixels.data() - depthWindow.min.x - depthWindow.min.y * w),
                        sizeof(float),
                        sizeof(float) * w));
                    Imf::OutputPart part(file, 1);
                    part.setFrameBuffer(frameBuffer);
                    part.writePixels(h);
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
                return;
            }

            auto readSystem = _context->getSystem<ReadSystem>();
            auto readPlugin = readSystem->getPlugin<exr::ReadPlugin>();
            auto decode = readPlugin->decode();
            const IOInfo info = decode->getInfo(path.get(), nullptr);
            auto tag = [](const ftk::ImageTags& tags, const std::string& key)
            {
                const auto i = tags.find(key);
                return i != tags.end() ? i->second : std::string("<none>");
            };
            FTK_CHECK("2" == tag(info.tags, "Parts"));
            FTK_CHECK("beauty" == tag(info.tags, "Name"));
            FTK_CHECK("ZIP" == tag(info.tags, "Compression"));
            FTK_CHECK("Increasing Y" == tag(info.tags, "Line Order"));
            FTK_CHECK("A B G R" == tag(info.tags, "Channels"));
            FTK_CHECK("0 0 15 15" == tag(info.tags, "Data Window"));
            FTK_CHECK("depth" == tag(info.tags, "Part 1/Name"));
            FTK_CHECK("PIZ" == tag(info.tags, "Part 1/Compression"));
            FTK_CHECK("Z" == tag(info.tags, "Part 1/Channels"));
            FTK_CHECK("2 3 9 12" == tag(info.tags, "Part 1/Data Window"));
            // Given for each part, though it is the same.
            FTK_CHECK("0 0 15 15" == tag(info.tags, "Part 1/Display Window"));
            // Given only when it differs.
            FTK_CHECK("depth" == tag(info.tags, "Part 1/differs"));
            FTK_CHECK("<none>" == tag(info.tags, "Part 1/shared"));
            FTK_CHECK("<none>" == tag(info.tags, "Part 1/Line Order"));
            // The types that were only named.
            FTK_CHECK("1.5 2.5" == tag(info.tags, "v2d"));
            FTK_CHECK("1 2 3" == tag(info.tags, "v3f"));
            FTK_CHECK("1 0 0 0 1 0 0 0 1" == tag(info.tags, "m33f"));
            FTK_CHECK("1 0 0 0 0 1 0 0 0 0 1 0 0 0 0 1" == tag(info.tags, "m44d"));
            FTK_CHECK("0 1 2 3" == tag(info.tags, "box2f"));
            FTK_CHECK("1 2 3" == tag(info.tags, "floats"));

            // Each layer's frame says which part it is read from, and
            // getDataWindow() gives that part's windows.
            int depthLayer = -1;
            for (size_t i = 0; i < info.video.size(); ++i)
            {
                if ("Z" == info.video[i].name)
                {
                    depthLayer = static_cast<int>(i);
                }
            }
            FTK_CHECK(depthLayer > 0);
            {
                const auto videoData = decode->readVideo(
                    path.get(), nullptr, OTIO_NS::RationalTime(0.0, 24.0), {});
                FTK_CHECK(videoData.image);
                const auto& tags = videoData.image->getTags();
                FTK_CHECK("0" == tag(tags, "Part"));
                ftk::Box2I data;
                ftk::Box2I display;
                FTK_CHECK(getDataWindow(tags, data, display));
                FTK_CHECK(ftk::Box2I(0, 0, 16, 16) == data);
                FTK_CHECK(ftk::Box2I(0, 0, 16, 16) == display);
            }
            {
                IOOptions options;
                options["Layer"] = ftk::Format("{0}").arg(depthLayer);
                const auto videoData = decode->readVideo(
                    path.get(), nullptr, OTIO_NS::RationalTime(0.0, 24.0), options);
                FTK_CHECK(videoData.image);
                const auto& tags = videoData.image->getTags();
                FTK_CHECK("1" == tag(tags, "Part"));
                ftk::Box2I data;
                ftk::Box2I display;
                FTK_CHECK(getDataWindow(tags, data, display));
                FTK_CHECK(ftk::Box2I(ftk::V2I(2, 3), ftk::V2I(9, 12)) == data);
                FTK_CHECK(ftk::Box2I(0, 0, 16, 16) == display);
            }
            {
                // A single part file has neither.
                ftk::ImageTags tags;
                tags["Data Window"] = "1 2 3 4";
                tags["Display Window"] = "0 0 9 9";
                ftk::Box2I data;
                ftk::Box2I display;
                FTK_CHECK(getDataWindow(tags, data, display));
                FTK_CHECK(ftk::Box2I(ftk::V2I(1, 2), ftk::V2I(3, 4)) == data);
                FTK_CHECK(!getDataWindow(ftk::ImageTags(), data, display));
            }
        }

        void EXRTest::_dataWindowOutside()
        {
            // A data window that lies wholly outside the display window, as
            // a renderer writes it for an object that has left the frame:
            // nothing is in view, so the frame reads black.
            const Imath::Box2i displayWindow(Imath::V2i(0, 0), Imath::V2i(15, 15));
            const std::vector<std::pair<std::string, Imath::Box2i> > dataWindows =
            {
                { "Right", Imath::Box2i(Imath::V2i(32, 0), Imath::V2i(47, 15)) },
                { "Left", Imath::Box2i(Imath::V2i(-32, 4), Imath::V2i(-17, 11)) },
                { "Above", Imath::Box2i(Imath::V2i(0, -32), Imath::V2i(15, -17)) },
                { "Below", Imath::Box2i(Imath::V2i(0, 32), Imath::V2i(15, 47)) },
                { "Corner", Imath::Box2i(Imath::V2i(32, 32), Imath::V2i(47, 47)) }
            };
            auto readSystem = _context->getSystem<ReadSystem>();
            auto readPlugin = readSystem->getPlugin<exr::ReadPlugin>();
            for (const auto& i : dataWindows)
            {
                const ftk::Path path(ftk::fromFileSystem(
                    _getTempDir() / ("EXRDataWindow" + i.first + ".exr")));
                const Imath::Box2i& dataWindow = i.second;
                try
                {
                    Imf::Header header(displayWindow, dataWindow);
                    header.setType(Imf::SCANLINEIMAGE);
                    header.compression() = Imf::ZIPS_COMPRESSION;
                    for (const auto& c : { "R", "G", "B", "A" })
                    {
                        header.channels().insert(c, Imf::Channel(Imf::HALF));
                    }
                    Imf::MultiPartOutputFile file(path.get().c_str(), &header, 1);
                    const int w = dataWindow.max.x - dataWindow.min.x + 1;
                    const int h = dataWindow.max.y - dataWindow.min.y + 1;
                    // Every channel at 1.0.
                    std::vector<uint16_t> pixels(w * h * 4, 0x3c00);
                    Imf::FrameBuffer frameBuffer;
                    const char* names[] = { "R", "G", "B", "A" };
                    for (size_t c = 0; c < 4; ++c)
                    {
                        // The slice is addressed from pixel (0, 0).
                        frameBuffer.insert(names[c], Imf::Slice(
                            Imf::HALF,
                            reinterpret_cast<char*>(
                                pixels.data() + c -
                                (dataWindow.min.x + dataWindow.min.y * w) * 4),
                            sizeof(uint16_t) * 4,
                            sizeof(uint16_t) * 4 * w));
                    }
                    Imf::OutputPart part(file, 0);
                    part.setFrameBuffer(frameBuffer);
                    part.writePixels(h);
                }
                catch (const std::exception& e)
                {
                    _error(e.what());
                    return;
                }

                _print(ftk::Format("Data window: {0}").arg(i.first));
                auto decode = readPlugin->decode();
                const auto videoData = decode->readVideo(
                    path.get(), nullptr, OTIO_NS::RationalTime(0.0, 24.0), {});
                FTK_CHECK(videoData.image);
                if (videoData.image)
                {
                    FTK_CHECK(ftk::Size2I(16, 16) == videoData.image->getSize());
                    const uint8_t* data = videoData.image->getData();
                    FTK_CHECK(std::all_of(
                        data,
                        data + videoData.image->getByteCount(),
                        [](uint8_t value) { return 0 == value; }));
                }
            }
        }

        namespace
        {
            struct Part
            {
                Imath::Box2i displayWindow;
                Imath::Box2i dataWindow;
                Imf::Compression compression = Imf::ZIP_COMPRESSION;
                std::vector<std::string> channels = { "R", "G", "B" };
                Imf::PixelType pixelType = Imf::HALF;
                bool tiled = false;
            };

            // Write parts with pixels that differ from each other, so that a
            // row or a channel in the wrong place shows.
            void writeParts(const std::string& fileName, const std::vector<Part>& parts)
            {
                std::vector<Imf::Header> headers;
                for (size_t i = 0; i < parts.size(); ++i)
                {
                    const Part& part = parts[i];
                    Imf::Header header(part.displayWindow, part.dataWindow);
                    header.setName("part" + std::to_string(i));
                    header.setType(part.tiled ? Imf::TILEDIMAGE : Imf::SCANLINEIMAGE);
                    header.compression() = part.compression;
                    if (part.tiled)
                    {
                        header.setTileDescription(
                            Imf::TileDescription(32, 32, Imf::ONE_LEVEL));
                    }
                    for (const auto& c : part.channels)
                    {
                        // Parts of a file cannot share a channel name and a
                        // layer, so the later parts have their own.
                        header.channels().insert(
                            i > 0 ? "p" + std::to_string(i) + "." + c : c,
                            Imf::Channel(part.pixelType));
                    }
                    headers.push_back(header);
                }
                Imf::MultiPartOutputFile file(
                    fileName.c_str(),
                    headers.data(),
                    static_cast<int>(headers.size()),
                    false,
                    0);
                for (size_t i = 0; i < parts.size(); ++i)
                {
                    const Part& part = parts[i];
                    const Imath::Box2i& dw = part.dataWindow;
                    const size_t w = dw.max.x - dw.min.x + 1;
                    const size_t h = dw.max.y - dw.min.y + 1;
                    const size_t depth = Imf::HALF == part.pixelType ? 2 : 4;
                    std::vector<std::vector<uint8_t> > planes;
                    Imf::FrameBuffer frameBuffer;
                    for (size_t c = 0; c < part.channels.size(); ++c)
                    {
                        std::vector<uint8_t> plane(w * h * depth);
                        for (size_t j = 0; j < w * h; ++j)
                        {
                            const float value =
                                ((j % w) * 7 + (j / w) * 13 + c * 31 + i * 57) % 101 / 101.F;
                            if (Imf::HALF == part.pixelType)
                            {
                                const half v(value);
                                std::memcpy(plane.data() + j * depth, &v, depth);
                            }
                            else
                            {
                                std::memcpy(plane.data() + j * depth, &value, depth);
                            }
                        }
                        planes.push_back(std::move(plane));
                        const std::string& name = part.channels[c];
                        frameBuffer.insert(
                            i > 0 ? "p" + std::to_string(i) + "." + name : name,
                            Imf::Slice(
                                part.pixelType,
                                reinterpret_cast<char*>(planes.back().data()) -
                                    static_cast<ptrdiff_t>(dw.min.x) * static_cast<ptrdiff_t>(depth) -
                                    static_cast<ptrdiff_t>(dw.min.y) * static_cast<ptrdiff_t>(w * depth),
                                depth,
                                w * depth));
                    }
                    if (part.tiled)
                    {
                        Imf::TiledOutputPart out(file, static_cast<int>(i));
                        out.setFrameBuffer(frameBuffer);
                        out.writeTiles(0, out.numXTiles() - 1, 0, out.numYTiles() - 1);
                    }
                    else
                    {
                        Imf::OutputPart out(file, static_cast<int>(i));
                        out.setFrameBuffer(frameBuffer);
                        out.writePixels(static_cast<int>(h));
                    }
                }
            }
        }

        void EXRTest::_parallel()
        {
            // A frame decoded with OpenEXR's threads is the frame decoded
            // without them, to the byte.
            auto readSystem = _context->getSystem<ReadSystem>();
            auto readPlugin = readSystem->getPlugin<exr::ReadPlugin>();
            auto decode = readPlugin->decode();
            if (std::thread::hardware_concurrency() >= 4)
            {
                FTK_CHECK(Imf::globalThreadCount() > 1);
            }
            const int threadCount = Imf::globalThreadCount();
            Imf::setGlobalThreadCount(4);

            int count = 0;
            const auto compare = [this, &decode, &count](const std::string& fileName)
            {
                IOInfo info;
                try
                {
                    info = decode->getInfo(fileName, nullptr);
                }
                catch (const std::exception&)
                {
                    return;
                }
                for (size_t layer = 0; layer < info.video.size(); ++layer)
                {
                    IOOptions options;
                    options["Layer"] = std::to_string(layer);
                    VideoData data[2];
                    bool failed[2] = { false, false };
                    for (int i = 0; i < 2; ++i)
                    {
                        if (i > 0)
                        {
                            options["SeqIO/Parallel"] = "1";
                        }
                        try
                        {
                            data[i] = decode->readVideo(
                                fileName,
                                nullptr,
                                OTIO_NS::RationalTime(0.0, 24.0),
                                options);
                        }
                        catch (const std::exception&)
                        {
                            failed[i] = true;
                        }
                    }
                    FTK_CHECK(failed[0] == failed[1]);
                    if (!failed[0] && !failed[1])
                    {
                        FTK_CHECK(data[0].image->getInfo() == data[1].image->getInfo());
                        FTK_CHECK(0 == std::memcmp(
                            data[0].image->getData(),
                            data[1].image->getData(),
                            data[0].image->getByteCount()));
                    }
                    ++count;
                }
            };

            // Enough scanlines for several of the largest blocks.
            const int w = 64;
            const int h = 600;
            const Imath::Box2i full(Imath::V2i(0, 0), Imath::V2i(w - 1, h - 1));
            const Imath::Box2i over(Imath::V2i(-10, -10), Imath::V2i(w + 9, h + 9));
            const Imath::Box2i crop(Imath::V2i(7, 13), Imath::V2i(w - 20, h - 30));
            const Imath::Box2i offset(Imath::V2i(100, 50), Imath::V2i(100 + w - 1, 50 + h - 1));
            // Wholly to the right of the display window, to the left, and
            // below it.
            const Imath::Box2i right(Imath::V2i(w + 5, 0), Imath::V2i(w + 20, h - 1));
            const Imath::Box2i left(Imath::V2i(-30, 0), Imath::V2i(-10, h - 1));
            const Imath::Box2i below(Imath::V2i(0, h + 5), Imath::V2i(w - 1, h + 40));
            const std::filesystem::path dir = _getTempDir() / "EXRParallel";
            std::filesystem::create_directories(dir);
            int file = 0;
            const auto next = [&dir, &file]
            {
                return ftk::fromFileSystem(
                    dir / ("Parallel" + std::to_string(file++) + ".exr"));
            };
            try
            {
                for (int i = 0; i < Imf::NUM_COMPRESSION_METHODS; ++i)
                {
                    Part part;
                    part.compression = static_cast<Imf::Compression>(i);
                    part.displayWindow = full;
                    for (const auto& dataWindow : { full, over, crop })
                    {
                        part.dataWindow = dataWindow;
                        const std::string fileName = next();
                        writeParts(fileName, { part });
                        compare(fileName);

                        // Cut short, as a file still being written is.
                        std::vector<uint8_t> whole;
                        {
                            auto io = ftk::FileIO::create(fileName, ftk::FileMode::Read);
                            whole.resize(io->getSize());
                            io->read(whole.data(), whole.size());
                        }
                        for (const size_t tenths : { 3, 9 })
                        {
                            const std::string cutName = next();
                            {
                                auto io = ftk::FileIO::create(cutName, ftk::FileMode::Write);
                                io->write(whole.data(), whole.size() * tenths / 10);
                            }
                            compare(cutName);
                        }
                    }
                }

                // Other channels, windows and layouts.
                std::vector<Part> parts;
                {
                    Part part;
                    part.displayWindow = full;
                    part.dataWindow = full;
                    part.channels = { "R", "G", "B", "A" };
                    parts.push_back(part);
                    part.pixelType = Imf::FLOAT;
                    part.compression = Imf::PIZ_COMPRESSION;
                    parts.push_back(part);
                    part.displayWindow = offset;
                    part.dataWindow = offset;
                    parts.push_back(part);
                    part.dataWindow = full;
                    parts.push_back(part);
                    part.displayWindow = full;
                    for (const auto& dataWindow : { right, left, below })
                    {
                        part.dataWindow = dataWindow;
                        parts.push_back(part);
                    }
                    part.tiled = true;
                    part.dataWindow = full;
                    parts.push_back(part);
                    part.dataWindow = over;
                    parts.push_back(part);
                }
                for (const auto& part : parts)
                {
                    const std::string fileName = next();
                    writeParts(fileName, { part });
                    compare(fileName);
                }

                // More than one part.
                {
                    Part a;
                    a.displayWindow = full;
                    a.dataWindow = full;
                    Part b = a;
                    b.dataWindow = crop;
                    b.compression = Imf::PIZ_COMPRESSION;
                    const std::string fileName = next();
                    writeParts(fileName, { a, b });
                    compare(fileName);
                }

                // A still reads once, however it was asked for.
                {
                    Part part;
                    part.displayWindow = full;
                    part.dataWindow = full;
                    const std::string fileName = ftk::fromFileSystem(dir / "Still.exr");
                    writeParts(fileName, { part });
                    auto seq = SeqDecode::create(ftk::Path(fileName), {}, decode);
                    const OTIO_NS::RationalTime time(0.0, 24.0);
                    IOOptions parallel;
                    parallel["SeqIO/Parallel"] = "1";
                    const auto first = seq->readVideo(time, parallel).image;
                    FTK_CHECK(first);
                    FTK_CHECK(first == seq->readVideo(time).image);
                    FTK_CHECK(first == seq->readVideo(time, parallel).image);
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }
            _print(ftk::Format("Parallel EXR decoding: {0} layers compared").arg(count));
            Imf::setGlobalThreadCount(threadCount);
            std::filesystem::remove_all(dir);
        }

        void EXRTest::_lineStep()
        {
            // Every Nth line, repeated over the lines left out, where each
            // line is a block of its own; the whole frame otherwise.
            auto readSystem = _context->getSystem<ReadSystem>();
            auto decode = readSystem->getPlugin<exr::ReadPlugin>()->decode();
            const std::filesystem::path dir = _getTempDir() / "EXRLineStep";
            std::filesystem::create_directories(dir);
            int file = 0;
            const auto next = [&dir, &file]
            {
                return ftk::fromFileSystem(
                    dir / ("LineStep" + std::to_string(file++) + ".exr"));
            };
            const auto read = [&decode](const std::string& fileName, const IOOptions& options)
            {
                return decode->readVideo(
                    fileName, nullptr, OTIO_NS::RationalTime(0.0, 24.0), options).image;
            };

            // A height that leaves the last step short.
            const int w = 64;
            const int h = 101;
            const Imath::Box2i full(Imath::V2i(0, 0), Imath::V2i(w - 1, h - 1));
            const Imath::Box2i over(Imath::V2i(-10, -10), Imath::V2i(w + 9, h + 9));
            const Imath::Box2i crop(Imath::V2i(7, 13), Imath::V2i(w - 20, h - 30));
            int count = 0;
            try
            {
                std::vector<Part> parts;
                for (const auto compression :
                    {
                        Imf::NO_COMPRESSION,
                        Imf::RLE_COMPRESSION,
                        Imf::ZIPS_COMPRESSION,
                        Imf::ZIP_COMPRESSION,
                        Imf::PIZ_COMPRESSION,
                        Imf::DWAA_COMPRESSION
                    })
                {
                    for (const auto& dataWindow : { full, over, crop })
                    {
                        Part part;
                        part.compression = compression;
                        part.displayWindow = full;
                        part.dataWindow = dataWindow;
                        parts.push_back(part);
                        part.channels = { "R", "G", "B", "A" };
                        parts.push_back(part);
                    }
                }
                {
                    Part part;
                    part.compression = Imf::ZIPS_COMPRESSION;
                    part.displayWindow = full;
                    part.dataWindow = full;
                    part.tiled = true;
                    parts.push_back(part);
                }

                for (const auto& part : parts)
                {
                    const std::string fileName = next();
                    writeParts(fileName, { part });
                    const auto whole = read(fileName, IOOptions());
                    const bool stepped = !part.tiled &&
                        (Imf::NO_COMPRESSION == part.compression ||
                            Imf::RLE_COMPRESSION == part.compression ||
                            Imf::ZIPS_COMPRESSION == part.compression);
                    for (const int step : { 2, 4 })
                    {
                        IOOptions options;
                        options["SeqIO/LineStep"] = std::to_string(step);
                        const auto image = read(fileName, options);
                        const ftk::ImageInfo& info = image->getInfo();
                        FTK_CHECK(info == whole->getInfo());
                        const bool planar = ftk::ImageType::RGB_F16_P == info.type;
                        const size_t planes = planar ? 3 : 1;
                        const size_t row = static_cast<size_t>(w) *
                            (planar ? 1 : ftk::getChannelCount(info.type)) *
                            ftk::getBitDepth(info.type) / 8;
                        const int top = std::max(part.dataWindow.min.y, 0);
                        const int bottom = std::min(part.dataWindow.max.y, h - 1);
                        bool same = true;
                        for (size_t p = 0; p < planes; ++p)
                        {
                            for (int y = 0; y < h; ++y)
                            {
                                const int from = stepped && y >= top && y <= bottom ?
                                    top + (y - top) / step * step :
                                    y;
                                same = same && 0 == std::memcmp(
                                    image->getData() + (p * h + y) * row,
                                    whole->getData() + (p * h + from) * row,
                                    row);
                            }
                        }
                        FTK_CHECK(same);

                        // A frame that is waited for is read whole.
                        options["SeqIO/Parallel"] = "1";
                        FTK_CHECK(0 == std::memcmp(
                            read(fileName, options)->getData(),
                            whole->getData(),
                            whole->getByteCount()));
                        ++count;
                    }

                    // Cut short, as a file still being written is: what reads
                    // whole also reads by steps.
                    std::vector<uint8_t> bytes;
                    {
                        auto io = ftk::FileIO::create(fileName, ftk::FileMode::Read);
                        bytes.resize(io->getSize());
                        io->read(bytes.data(), bytes.size());
                    }
                    const std::string cutName = next();
                    {
                        auto io = ftk::FileIO::create(cutName, ftk::FileMode::Write);
                        io->write(bytes.data(), bytes.size() * 2 / 3);
                    }
                    bool cutReads = true;
                    try
                    {
                        read(cutName, IOOptions());
                    }
                    catch (const std::exception&)
                    {
                        cutReads = false;
                    }
                    if (cutReads)
                    {
                        IOOptions options;
                        options["SeqIO/LineStep"] = "4";
                        FTK_CHECK(read(cutName, options));
                    }
                }

                // A still is read once, and whole.
                {
                    Part part;
                    part.compression = Imf::ZIPS_COMPRESSION;
                    part.displayWindow = full;
                    part.dataWindow = full;
                    const std::string fileName = ftk::fromFileSystem(dir / "Still.exr");
                    writeParts(fileName, { part });
                    auto seq = SeqDecode::create(ftk::Path(fileName), {}, decode);
                    IOOptions options;
                    options["SeqIO/LineStep"] = "4";
                    const auto image = seq->readVideo(
                        OTIO_NS::RationalTime(0.0, 24.0), options).image;
                    const auto whole = read(fileName, IOOptions());
                    FTK_CHECK(0 == std::memcmp(
                        image->getData(), whole->getData(), whole->getByteCount()));
                }
            }
            catch (const std::exception& e)
            {
                _error(e.what());
            }
            _print(ftk::Format("EXR line steps: {0} reads compared").arg(count));
            std::filesystem::remove_all(dir);
        }

        void EXRTest::_partial()
        {
            // An EXR still being written. The header is there and so are the
            // first scanlines, and DJV 1.x showed those rather than nothing;
            // losing the whole frame is what issue #308 is about.
            auto readSystem = _context->getSystem<ReadSystem>();
            auto writeSystem = _context->getSystem<WriteSystem>();
            const ftk::Path path(ftk::fromFileSystem(_getTempDir() / "EXRPartial.exr"));
            auto writePlugin = writeSystem->getPlugin(path);
            auto readPlugin = readSystem->getPlugin(path);
            if (!writePlugin || !readPlugin)
            {
                return;
            }
            auto decode = readPlugin->decode();
            if (!decode)
            {
                return;
            }

            // Written with no compression, so that cutting the file leaves
            // whole scanlines behind rather than half of a compressed block.
            const ftk::Size2I size(64, 64);
            const ftk::ImageInfo imageInfo = writePlugin->getInfo(
                ftk::ImageInfo(size, ftk::ImageType::RGB_F16));
            IOInfo writeInfo;
            writeInfo.video.push_back(imageInfo);
            auto image = ftk::Image::create(imageInfo);
            std::memset(image->getData(), 0xff, image->getByteCount());
            IOOptions writeOptions;
            writeOptions["OpenEXR/Compression"] = "None";
            writeSystem->write(path, writeInfo, writeOptions)->writeVideo(
                OTIO_NS::RationalTime(0.0, 24.0), image);

            std::vector<uint8_t> whole;
            {
                auto fileIO = ftk::FileIO::create(path.get(), ftk::FileMode::Read);
                whole.resize(fileIO->getSize());
                fileIO->read(whole.data(), whole.size());
            }

            // Two thirds of the file: the header and most of the scanlines.
            const ftk::Path partialPath(
                ftk::fromFileSystem(_getTempDir() / "EXRPartialCut.exr"));
            {
                auto fileIO = ftk::FileIO::create(partialPath.get(), ftk::FileMode::Write);
                fileIO->write(whole.data(), whole.size() * 2 / 3);
            }
            try
            {
                const VideoData v = decode->readVideo(
                    partialPath.get(), nullptr, OTIO_NS::RationalTime(0.0, 24.0));
                FTK_CHECK(v.image);
                FTK_CHECK(v.image->getSize() == size);

                // Some of it was read, and some of it was not.
                const uint8_t* data = v.image->getData();
                const size_t byteCount = v.image->getByteCount();
                size_t set = 0;
                for (size_t i = 0; i < byteCount; ++i)
                {
                    if (data[i] != 0)
                    {
                        ++set;
                    }
                }
                _print(ftk::Format("Partial EXR: {0} of {1} bytes read").
                    arg(set).arg(byteCount));
                FTK_CHECK(set > 0);
                FTK_CHECK(set < byteCount);
            }
            catch (const std::exception& e)
            {
                _error(ftk::Format("A partial EXR should still read: {0}").
                    arg(e.what()));
            }

            // Only the header, so there is not one scanline to show. That is
            // an unreadable file rather than one part way through, and it has
            // to say so instead of handing back a blank frame.
            const ftk::Path headerPath(
                ftk::fromFileSystem(_getTempDir() / "EXRHeaderOnly.exr"));
            {
                auto fileIO = ftk::FileIO::create(headerPath.get(), ftk::FileMode::Write);
                fileIO->write(whole.data(), std::min<size_t>(whole.size(), 200));
            }
            {
                bool threw = false;
                try
                {
                    decode->readVideo(
                        headerPath.get(), nullptr, OTIO_NS::RationalTime(0.0, 24.0));
                }
                catch (const std::exception&)
                {
                    threw = true;
                }
                FTK_CHECK(threw);
            }
        }
    }
}
