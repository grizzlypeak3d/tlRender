// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/IO/Export.h>
#include <tlRender/IO/Read.h>

namespace tl
{
    //! Movie reading in the browser, with WAV audio and JPEG stills.
    //!
    //! The browser supplies the decoders through WebCodecs and mp4box.js
    //! supplies the demuxer, so the page's shell has to include
    //! mp4box.js. The path is fetched as a URL relative to the page; a
    //! member of a bundle is fetched as a range of the bundle's URL.
    //! Everything asynchronous runs on the main thread; the reader's
    //! thread requests a frame and waits, and the completion crosses
    //! back over shared memory.
    namespace webcodecs
    {
        //! WebCodecs video reader.
        class TL_IO_API_TYPE VideoRead : public IVideoRead
        {
        protected:
            void _init(
                const ftk::Path&,
                const std::vector<ftk::MemFile>&,
                const IOOptions&,
                const std::shared_ptr<ftk::LogSystem>&);

            VideoRead();

        public:
            TL_IO_API virtual ~VideoRead();

            //! Create a new reader.
            TL_IO_API static std::shared_ptr<VideoRead> create(
                const ftk::Path&,
                const std::vector<ftk::MemFile>&,
                const IOOptions&,
                const std::shared_ptr<ftk::LogSystem>&);

            TL_IO_API std::future<IOInfo> getInfo() override;
            TL_IO_API std::future<VideoData> readVideo(
                const OTIO_NS::RationalTime&,
                const IOOptions& = IOOptions()) override;
            TL_IO_API void cancelRequests() override;
            TL_IO_API std::string getError() const override;
            TL_IO_API size_t getErrorCount() const override;

        private:
            void _run();

            FTK_PRIVATE();
        };

        //! WebCodecs audio reader. Every AAC frame is a key frame, and
        //! WAV samples are read as they are stored, so any range of
        //! samples can be asked for.
        class TL_IO_API_TYPE AudioRead : public IAudioRead
        {
        protected:
            void _init(
                const ftk::Path&,
                const std::vector<ftk::MemFile>&,
                const IOOptions&,
                const std::shared_ptr<ftk::LogSystem>&);

            AudioRead();

        public:
            TL_IO_API virtual ~AudioRead();

            //! Create a new reader.
            TL_IO_API static std::shared_ptr<AudioRead> create(
                const ftk::Path&,
                const std::vector<ftk::MemFile>&,
                const IOOptions&,
                const std::shared_ptr<ftk::LogSystem>&);

            TL_IO_API std::future<IOInfo> getInfo() override;
            TL_IO_API std::future<AudioData> readAudio(
                const OTIO_NS::TimeRange&,
                const IOOptions& = IOOptions()) override;
            TL_IO_API void cancelRequests() override;
            TL_IO_API std::string getError() const override;
            TL_IO_API size_t getErrorCount() const override;

        private:
            void _run();

            FTK_PRIVATE();
        };

        //! WebCodecs read plugin.
        class TL_IO_API_TYPE ReadPlugin : public IReadPlugin
        {
        protected:
            void _init(const std::shared_ptr<ftk::LogSystem>&);

            ReadPlugin();

        public:
            TL_IO_API virtual ~ReadPlugin();

            //! Create a new plugin.
            TL_IO_API static std::shared_ptr<ReadPlugin> create(
                const std::shared_ptr<ftk::LogSystem>&);

            TL_IO_API std::shared_ptr<IVideoRead> videoRead(
                const ftk::Path&,
                const std::vector<ftk::MemFile>&,
                const IOOptions& = IOOptions()) override;
            TL_IO_API std::shared_ptr<IAudioRead> audioRead(
                const ftk::Path&,
                const std::vector<ftk::MemFile>&,
                const IOOptions& = IOOptions()) override;
        };
    }
}
