// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <tlRender/IO/Export.h>
#include <tlRender/IO/Read.h>
#include <tlRender/IO/Write.h>

namespace tl
{
    //! FFmpeg video and audio with the command line application
    namespace ffmpeg_cmd
    {
        //! FFmpeg command line options.
        //!
        //! References:
        //! * https://academysoftwarefoundation.github.io/EncodingGuidelines/EncodeVP9.html
        struct TL_IO_API_TYPE Options
        {
            Options() = default;
            TL_IO_API Options(const IOOptions&);

            std::string ffmpegPath  = "ffmpeg";
            std::string ffprobePath = "ffprobe";

            TL_IO_API IOOptions getIOOptions() const;

            bool operator == (const Options&) const = default;
        };

        //! Find a command, the way the sub-processes here do: a name with a
        //! directory in it is taken as given, and a bare name is searched
        //! for on the path. Returns where it was found, or an empty string
        //! when it was not, which is what tells a person whether they have
        //! the command at all (DJV #893).
        TL_IO_API std::string findCommand(const std::string&);

        //! FFmpeg command line video reader.
        //!
        //! The video and audio readers each run their own ffmpeg process;
        //! they share nothing but the file name.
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
                const IOOptions&,
                const std::shared_ptr<ftk::LogSystem>&);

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
            TL_IO_API std::string getError() const override;
            TL_IO_API size_t getErrorCount() const override;
            TL_IO_API void cancelRequests() override;

        private:
            void _run();

            FTK_PRIVATE();
        };

        //! FFmpeg command line audio reader.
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
                const IOOptions&,
                const std::shared_ptr<ftk::LogSystem>&);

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
            TL_IO_API std::string getError() const override;
            TL_IO_API size_t getErrorCount() const override;
            TL_IO_API void cancelRequests() override;

        private:
            void _run();

            FTK_PRIVATE();
        };

        //! A named set of video encoding arguments for the command line
        //! writer, drawn from the Academy Software Foundation encoding
        //! guidelines.
        struct TL_IO_API_TYPE WritePreset
        {
            std::string name;
            std::vector<std::string> args;
        };

        //! Get the video encoding presets.
        TL_IO_API const std::vector<WritePreset>& getWritePresets();

        //! Get the YUV matrix for a file whose caller names none, by
        //! FFmpeg's name: BT.2020's for BT.2020 primaries, or else the
        //! one a reader takes from the size.
        TL_IO_API std::string getWriteMatrix(
            const std::string& primaries,
            const std::string& pixelFormat,
            const ftk::Size2I&);

        //! What the command line writer converts the frames to and
        //! describes the file as.
        struct TL_IO_API_TYPE WriteColor
        {
            //! The YUV matrix, by FFmpeg's name: "bt709".
            std::string matrix;
            //! The primaries and transfer function, by FFmpeg's names.
            //! Empty when the caller has not said what the pixels are.
            std::string primaries;
            std::string transfer;
            //! The pixel format and the encoder the file is written with.
            std::string pixelFormat;
            std::string codec;
            //! Whether the frames given to the application are 16-bit.
            bool        input16 = false;
            //! Whether the application has the zscale filter.
            bool        zscale  = false;
        };

        //! Get the arguments that convert the frames to YUV and say what
        //! the result is, after the Academy Software Foundation encoding
        //! guidelines:
        //!
        //! * The conversion is done by the zscale filter where the
        //!   application has it. The scale filter writes white three
        //!   levels high in ten bits from a 16-bit picture; it is used
        //!   only where there is no zscale.
        //! * The chroma of 4:2:2 and 4:2:0 is put on the left luma sample
        //!   of each pair, where readers take it to be, and centered for
        //!   JPEG. HDR10 (PQ) 4:2:0 from x265 is put on the top left luma
        //!   sample of each four, and the stream says so.
        //! * The primaries and transfer function are set on the frames,
        //!   with setparams: from FFmpeg 7.1 the flags that name them are
        //!   ignored, and a file written with the flags alone says
        //!   nothing.
        //! * An 8-bit file from a 16-bit picture is dithered, as the scale
        //!   filter does without being asked, so that gradients do not
        //!   band.
        //!
        //! References:
        //! * https://academysoftwarefoundation.github.io/EncodingGuidelines/FFmpegChanges.html
        //! * https://academysoftwarefoundation.github.io/EncodingGuidelines/EncodeZscale.html
        //! * https://academysoftwarefoundation.github.io/EncodingGuidelines/ChromaSiting.html
        TL_IO_API std::vector<std::string> getWriteColorArgs(const WriteColor&);

        //! FFmpeg command line video writer. Video only: the frames stream
        //! to the process as raw video, and the process encodes and writes
        //! the file -- so the encoders are the user's, not this build's.
        class TL_IO_API_TYPE Write : public IWrite
        {
        protected:
            void _init(
                const ftk::Path&,
                const IOOptions&,
                const IOInfo&,
                const std::shared_ptr<ftk::LogSystem>&);

            Write();

        public:
            TL_IO_API virtual ~Write();

            //! Create a new writer.
            TL_IO_API static std::shared_ptr<Write> create(
                const ftk::Path&,
                const IOInfo&,
                const IOOptions&,
                const std::shared_ptr<ftk::LogSystem>&);

            TL_IO_API void writeVideo(
                const OTIO_NS::RationalTime&,
                const std::shared_ptr<ftk::Image>&,
                const IOOptions& = IOOptions()) override;
            TL_IO_API void finish() override;

        private:
            void _removeEmpty();

            FTK_PRIVATE();
        };

        //! Get the version of the command line application, or nothing
        //! when there is none to ask.
        TL_IO_API std::string getVersion(
            const IOOptions&,
            const std::shared_ptr<ftk::LogSystem>&);

        //! Get the names of the command line application's encoders, or
        //! nothing when there is none to ask. Asking runs the application,
        //! so the list is kept for each path once found; with none found it
        //! is asked again, for an application installed since.
        TL_IO_API std::vector<std::string> getEncoders(
            const IOOptions&,
            const std::shared_ptr<ftk::LogSystem>&);

        //! Get the names of the command line application's filters, or
        //! nothing when there is none to ask. Kept for each path, as the
        //! encoders are.
        TL_IO_API std::vector<std::string> getFilters(
            const IOOptions&,
            const std::shared_ptr<ftk::LogSystem>&);

        //! \name Serialize
        ///@{

        TL_IO_API void to_json(nlohmann::json&, const Options&);

        TL_IO_API void from_json(const nlohmann::json&, Options&);

        ///@}
    }
}
