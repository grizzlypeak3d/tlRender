// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/IO/Read.h>
#include <tlRender/IO/Write.h>

#include <ftk/TestLib/ITest.h>

namespace tl
{
    namespace io_tests
    {
        class FFmpegTest : public ftk::test::ITest
        {
        protected:
            FFmpegTest(const std::shared_ptr<ftk::Context>&);

        public:
            static std::shared_ptr<FFmpegTest> create(const std::shared_ptr<ftk::Context>&);

            void run() override;

        private:
            void _findCommand();
            void _writeType();
            void _conversionColor();
            void _conversionDepth();
            void _conversionRead();
            void _commandLine();
            void _commandLineTimecode();
            void _presetsTimecode();
            void _commandMissing();
            void _errorCapture();
            void _gif();
            void _gifRate();
            void _webp();
            void _subfileSeek();
            void _pixelAspectRatio();
            void _streamTags();
            void _hdrData();
            void _hdrWrite();
            void _pulldown();
            void _droppedFrames();
            void _presets();
            void _frameOrder();
            void _decoderLimit();
            void _packedRows();
            void _conversionEdges();
            void _chromaSiting();
            void _writeColorArgs();
            // Members rather than free helpers so they can report a
            // failed check, which goes through the test.
            void write(
                const std::shared_ptr<IWritePlugin>& plugin,
                const std::shared_ptr<ftk::Image>& image,
                const ftk::Path& path,
                const ftk::ImageInfo& imageInfo,
                const ftk::ImageTags& tags,
                const OTIO_NS::RationalTime& duration,
                const IOOptions& options);
            void read(
                const std::shared_ptr<IReadPlugin>& plugin,
                const std::shared_ptr<ftk::Image>& image,
                const ftk::Path& path,
                bool memoryIO,
                const ftk::ImageTags& tags,
                const OTIO_NS::RationalTime& duration,
                const IOOptions& options);
            void readError(
                const std::shared_ptr<IReadPlugin>& plugin,
                const std::shared_ptr<ftk::Image>& image,
                const ftk::Path& path,
                bool memoryIO,
                const IOOptions& options);

            void _convert();
            void _io();
            void _audio();
            void _audioMerge();
            void _split();
        };
    }
}
