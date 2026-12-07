// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/IOTest/OIIOTest.h>

#include <tlRender/IO/OIIO.h>
#include <tlRender/IO/PNG.h>
#include <tlRender/IO/System.h>

#include <ftk/Core/Assert.h>
#include <ftk/Core/Context.h>
#include <ftk/Core/FileIO.h>
#include <ftk/Core/Format.h>
#include <ftk/Core/Path.h>

#include <cstring>
#include <sstream>
#include <vector>

namespace tl
{
    namespace io_tests
    {
        OIIOTest::OIIOTest(const std::shared_ptr<ftk::Context>& context) :
            ITest(context, "io_tests::OIIOTest")
        {}

        std::shared_ptr<OIIOTest> OIIOTest::create(const std::shared_ptr<ftk::Context>& context)
        {
            return std::shared_ptr<OIIOTest>(new OIIOTest(context));
        }

        void OIIOTest::write(
            const std::shared_ptr<IWritePlugin>& plugin,
            const std::shared_ptr<ftk::Image>& image,
            const ftk::Path& path,
            const ftk::ImageInfo& imageInfo,
            const IOOptions& options)
        {
            IOInfo info;
            info.video.push_back(imageInfo);
            info.videoTime = OTIO_NS::TimeRange(OTIO_NS::RationalTime(0.0, 24.0), OTIO_NS::RationalTime(1.0, 24.0));
            auto write = plugin->write(path, info, options);
            write->writeVideo(OTIO_NS::RationalTime(0.0, 24.0), image);
        }

        void OIIOTest::read(
            const std::shared_ptr<IReadPlugin>& plugin,
            const std::shared_ptr<ftk::Image>& image,
            const ftk::Path& path,
            bool memoryIO,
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
        }

        void OIIOTest::readError(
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

        void OIIOTest::_straightAlpha()
        {
            // A straight alpha PNG reads back as written, a color under alpha
            // 0 included (DJV #993). Written with the PNG plugin, which gives
            // libpng the pixels as they are; read with OIIO's, which takes
            // ".png" ahead of the PNG plugin where both are built.
            auto pngWrite = _context->getSystem<WriteSystem>()->getPlugin<png::WritePlugin>();
            auto oiioRead = _context->getSystem<ReadSystem>()->getPlugin<oiio::ReadPlugin>();
            if (!pngWrite || !oiioRead)
            {
                _print("Skipped: no PNG writer or OIIO reader");
                return;
            }
            const ftk::ImageInfo imageInfo(2, 1, ftk::ImageType::RGBA_U8);
            auto image = ftk::Image::create(imageInfo);
            const uint8_t pixels[] =
            {
                200, 100, 50, 0,
                200, 100, 50, 128
            };
            std::memcpy(image->getData(), pixels, sizeof(pixels));
            const ftk::Path path(ftk::fromFileSystem(_getTempDir() / "OIIOTest straight alpha.0.png"));
            write(pngWrite, image, path, imageInfo, IOOptions());
            auto decode = oiioRead->decode(IOOptions());
            FTK_CHECK(decode);
            // From the file, and from memory as a bundle reads it: the
            // configuration that keeps the alpha has to carry the memory
            // reader too.
            auto fileIO = ftk::FileIO::create(path.get(), ftk::FileMode::Read);
            std::vector<uint8_t> bytes(fileIO->getSize());
            fileIO->read(bytes.data(), bytes.size());
            const ftk::MemFile memory(nullptr, bytes.data(), bytes.size());
            for (const ftk::MemFile* mem : { static_cast<const ftk::MemFile*>(nullptr), &memory })
            {
                const auto videoData = decode->readVideo(
                    path.get(), mem, OTIO_NS::RationalTime(0.0, 24.0), IOOptions());
                FTK_CHECK(videoData.image);
                FTK_CHECK(videoData.image->getType() == ftk::ImageType::RGBA_U8);
                const uint8_t* p = videoData.image->getData();
                _print(ftk::Format("Read from {0}: {1} {2} {3} {4}, {5} {6} {7} {8}").
                    arg(mem ? "memory" : "file").
                    arg(int(p[0])).arg(int(p[1])).arg(int(p[2])).arg(int(p[3])).
                    arg(int(p[4])).arg(int(p[5])).arg(int(p[6])).arg(int(p[7])));
                FTK_CHECK(0 == std::memcmp(p, pixels, sizeof(pixels)));
            }
        }

        void OIIOTest::run()
        {
            _straightAlpha();
            auto readSystem = _context->getSystem<ReadSystem>();
            auto readPlugin = readSystem->getPlugin<oiio::ReadPlugin>();
            auto writeSystem = _context->getSystem<WriteSystem>();
            auto writePlugin = writeSystem->getPlugin<oiio::WritePlugin>();

            const std::vector<std::string> fileNames =
            {
                "OIIOTest",
                "大平原"
            };
            const std::vector<std::string> extensions =
            {
                ".png",
                //".exr"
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
            const std::vector<IOOptions> optionsList =
            {
                {},
                /*{
                    { "OpenEXR/Compression", "none" }
                },
                {
                    { "OpenEXR/Compression", "zip" }
                },
                {
                    { "OpenEXR/Compression", "dwaa" },
                    { "OpenEXR/DWACompressionLevel", "50" },
                }*/
            };
            size_t count = 0;
            for (const auto& fileName : fileNames)
            {
                for (const auto& extension : extensions)
                {
                    for (const bool memoryIO : memoryIOList)
                    {
                        for (const auto& size : sizes)
                        {
                            for (const auto pixelType : ftk::getImageTypeEnums())
                            {
                                for (const auto& options : optionsList)
                                {
                                    const auto imageInfo = writePlugin->getInfo(ftk::ImageInfo(size, pixelType));
                                    if (imageInfo.isValid())
                                    {
                                        ftk::Path path;
                                        {
                                            std::stringstream ss;
                                            ss << fileName << ' ' << count << ' ' << size << ' ' << pixelType << ".0" << extension;
                                            _print(ss.str());
                                            path = ftk::Path(ftk::fromFileSystem(_getTempDir() / ss.str()));
                                        }
                                        const auto image = ftk::Image::create(imageInfo);
                                        image->zero();
                                        try
                                        {
                                            write(writePlugin, image, path, imageInfo, options);
                                            read(readPlugin, image, path, memoryIO, options);
                                            readError(readPlugin, image, path, memoryIO, options);
                                        }
                                        catch (const std::exception& e)
                                        {
                                            _error(e.what());
                                        }

                                        ++count;
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}
