// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/IO/SeqDecode.h>

#include <tlRender/IO/DecodeSize.h>
#include <tlRender/IO/SeqIO.h>

#include <ftk/Core/FileIO.h>
#include <ftk/Core/Format.h>
#include <ftk/Core/Math.h>
#include <ftk/Core/Path.h>

#include <algorithm>
#include <filesystem>
#include <sstream>
#include <stdexcept>

namespace tl
{
    namespace
    {
        //! A window on a file -- a member of a bundle that is not mapped --
        //! read into memory for a decoder, which takes memory alone. Memory
        //! is returned as it is.
        ftk::MemFile readWindow(const ftk::MemFile& mem)
        {
            if (mem.p)
            {
                return mem;
            }
            auto io = ftk::FileIO::create(
                mem.path,
                ftk::FileMode::Read,
                ftk::FileRead::Normal,
                ftk::FileAccess::Random);
            auto buffer = std::make_shared<std::vector<uint8_t> >(mem.size);
            io->seek(mem.offset, ftk::SeekMode::Set);
            io->read(buffer->data(), mem.size);
            ftk::MemFile out(buffer, buffer->data(), mem.size);
            out.path = mem.path;
            out.offset = mem.offset;
            return out;
        }

        //! The tag for how large a file is: the file's size for a file on
        //! its own, the frame's for a file of a sequence, whose frames each
        //! have their own. From the memory when the file is in memory, a
        //! member of a bundle; nothing for a file whose size cannot be
        //! found.
        void sizeTag(
            ftk::ImageTags& tags,
            bool seq,
            const std::string& fileName,
            const ftk::MemFile* mem)
        {
            uint64_t size = 0;
            if (mem)
            {
                size = mem->size;
            }
            else
            {
                std::error_code error;
                const auto fileSize = std::filesystem::file_size(
                    ftk::toFileSystem(fileName),
                    error);
                if (!error)
                {
                    size = fileSize;
                }
            }
            if (size > 0)
            {
                tags[seq ? "File/Frame Size" : "File/Size"] = getByteSizeLabel(size);
            }
        }
    }

    void SeqDecode::_init(
        const ftk::Path& path,
        const std::vector<ftk::MemFile>& mem,
        const std::shared_ptr<IDecode>& decode,
        const IOOptions& options)
    {
        _path = path;
        _mem = mem;
        _decode = decode;
        _options = options;

        // Where the sequence starts and ends. Memory comes from a bundle,
        // which holds exactly the frames it holds; otherwise the path carries
        // the range it was found with.
        const std::string& num = path.getNum();
        if (!num.empty())
        {
            if (!_mem.empty())
            {
                std::stringstream ss(num);
                ss >> _startFrame;
                _endFrame = _startFrame + _mem.size() - 1;
            }
            else if (path.getFrames().has_value())
            {
                const ftk::RangeI64& frames = path.getFrames().value();
                _startFrame = frames.min();
                _endFrame = frames.max();
            }
        }

        double defaultSpeed = SeqOptions().defaultSpeed;
        if (const auto i = options.find("SeqIO/DefaultSpeed");
            i != options.end())
        {
            std::stringstream ss(i->second);
            ss >> defaultSpeed;
        }

        _info = _probeInfo();
        double speed = _decode->getSpeed(_info, defaultSpeed);
        if (const auto i = options.find("SeqIO/Speed"); i != options.end())
        {
            std::stringstream ss(i->second);
            double value = 0.0;
            ss >> value;
            if (value > 0.0)
            {
                speed = value;
            }
        }

        // The range the sequence covers, whether or not every frame in it is
        // there. A policy that leaves frames out is settled by the timeline
        // that is built over this, which is the only thing that can shorten a
        // sequence or move its frames; here a frame number is a frame number.
        _info.videoTime = OTIO_NS::TimeRange::range_from_start_end_time_inclusive(
            OTIO_NS::RationalTime(_startFrame, speed),
            OTIO_NS::RationalTime(_endFrame, speed));
    }

    SeqDecode::SeqDecode()
    {}

    SeqDecode::~SeqDecode()
    {}

    std::shared_ptr<SeqDecode> SeqDecode::create(
        const ftk::Path& path,
        const std::vector<ftk::MemFile>& mem,
        const std::shared_ptr<IDecode>& decode,
        const IOOptions& options)
    {
        auto out = std::shared_ptr<SeqDecode>(new SeqDecode);
        out->_init(path, mem, decode, options);
        return out;
    }

    const ftk::Path& SeqDecode::getPath() const
    {
        return _path;
    }

    const IOInfo& SeqDecode::getInfo() const
    {
        return _info;
    }

    IOInfo SeqDecode::_probeInfo() const
    {
        if (_path.getNum().empty())
        {
            // Not a sequence, so there is one file to probe -- and it still
            // comes from the bundle when there is one.
            const ftk::MemFile* mem = _memFile(0);
            IOInfo out;
            if (mem && !mem->p)
            {
                const ftk::MemFile read = readWindow(*mem);
                out = _decode->getInfo(_path.getFileName(true), &read);
            }
            else
            {
                out = _decode->getInfo(_path.getFileName(true), mem);
            }
            sizeTag(out.tags, false, _path.getFileName(true), mem);
            return out;
        }

        // The first frame that is actually there. Usually that is the frame
        // the path names, but it need not be: a bundle can be missing frames,
        // and a sequence can be opened over a range that begins before the
        // frames rendered so far.
        std::exception_ptr error;
        for (int64_t frame = _startFrame; frame <= _endFrame; ++frame)
        {
            const std::string fileName = _path.getFrame(frame, true);
            const ftk::MemFile* mem = nullptr;
            if (!_mem.empty())
            {
                mem = _memFile(frame);
                if (!mem)
                {
                    continue;
                }
            }
            else if (!std::filesystem::exists(
                ftk::toFileSystem(fileName)))
            {
                continue;
            }
            try
            {
                IOInfo out;
                if (mem && !mem->p)
                {
                    const ftk::MemFile read = readWindow(*mem);
                    out = _decode->getInfo(fileName, &read);
                }
                else
                {
                    out = _decode->getInfo(fileName, mem);
                }
                sizeTag(out.tags, true, fileName, mem);
                return out;
            }
            catch (const std::exception&)
            {
                // There but half written, most likely. Keep looking, and
                // keep the first failure in case none of them read.
                if (!error)
                {
                    error = std::current_exception();
                }
            }
        }
        if (error)
        {
            std::rethrow_exception(error);
        }

        // Nothing at all, so fail against the frame the path names rather
        // than inventing a message about one the caller never asked for.
        return _decode->getInfo(_path.getFileName(true), nullptr);
    }

    const ftk::MemFile* SeqDecode::_memFile(int64_t frame) const
    {
        const int64_t i = !_path.getNum().empty() ?
            (frame - _startFrame) :
            0;
        const ftk::MemFile* out =
            i >= 0 && i < static_cast<int64_t>(_mem.size()) ?
            &_mem[i] :
            nullptr;
        // Memory, or a window on the file to read when the frame is.
        return out && (out->p || (out->size > 0 && !out->path.empty())) ? out : nullptr;
    }

    int64_t SeqDecode::_holdFrame(int64_t frame) const
    {
        for (int64_t i = frame - 1; i >= _startFrame; --i)
        {
            const bool exists = !_mem.empty() ?
                _memFile(i) != nullptr :
                // Only reached once a frame has already failed to read, so
                // this costs nothing while a sequence is complete, and while
                // it is not it costs one test per frame of the gap. Asking
                // the file system each time rather than caching what was
                // there at open is deliberate: a render in progress gains
                // frames while it is being watched.
                std::filesystem::exists(
                    ftk::toFileSystem(_path.getFrame(i, true)));
            if (exists)
            {
                return i;
            }
        }
        return frame;
    }

    VideoData SeqDecode::_missingVideo(
        const OTIO_NS::RationalTime& time,
        MissingFrames missingFrames) const
    {
        std::shared_ptr<ftk::Image> image;
        if (MissingFrames::Black == missingFrames && !_info.video.empty())
        {
            image = ftk::Image::create(_info.video[0]);
            image->zero();
        }
        VideoData out(time, 0, image);
        out.missing = true;
        return out;
    }

    VideoData SeqDecode::_readCached(
        const std::string& name,
        const ftk::MemFile* mem,
        const OTIO_NS::RationalTime& time,
        const IOOptions& options) const
    {
        // Only a single file repeats. The options are part of the key because
        // they choose what is decoded, a layer among several for one.
        const bool reuse = _path.getNum().empty();
        // How a still is decoded does not change the image.
        IOOptions key;
        if (reuse)
        {
            key = options;
            key.erase("SeqIO/Parallel");
            std::unique_lock<std::mutex> lock(_cacheMutex);
            if (_cacheImage && name == _cacheName && key == _cacheOptions)
            {
                // The time is the frame being asked for rather than the one
                // the image was decoded for: the picture is the same, where
                // it sits in the timeline is not.
                VideoData out(time, _cacheLayer, _cacheImage);
                out.size = _cacheSize;
                return out;
            }
        }
        VideoData out = _decode->readVideo(name, mem, time, options);
        if (out.image)
        {
            ftk::ImageTags tags = out.image->getTags();
            sizeTag(tags, !reuse, name, mem);
            out.image->setTags(tags);
        }
        // At the size the options ask for, here where it was decoded: on
        // the thread that decoded it, and before it is kept.
        applyDecodeSize(out, options);
        if (reuse && out.image)
        {
            std::unique_lock<std::mutex> lock(_cacheMutex);
            _cacheName = name;
            _cacheOptions = key;
            _cacheLayer = out.layer;
            _cacheImage = out.image;
            _cacheSize = out.size;
        }
        return out;
    }

    VideoData SeqDecode::readVideo(
        const OTIO_NS::RationalTime& time,
        const IOOptions& options) const
    {
        const IOOptions merged = merge(options, _options);
        // Taken per read rather than held from when this was created, so that
        // changing the policy takes effect on what is already open. The
        // options this was created with are the base of the merge, so a
        // caller that says nothing still gets what the media asked for.
        MissingFrames missingFrames = getMissingFrames(merged);
        const bool structural = isStructural(missingFrames);
        if (structural)
        {
            // Structure decided those, and it laid clips only over frames that
            // are there, so one that will not read here is a real failure
            // rather than something to fill in.
            missingFrames = MissingFrames::Error;
        }
        const bool seq = !_path.getNum().empty();
        const int64_t frame = static_cast<int64_t>(time.value());

        if (!_mem.empty())
        {
            // Memory is indexed by frame number, and a frame the bundle does
            // not hold leaves an empty entry. Reading that frame from its path
            // would be reading a different file than the bundle describes, so
            // it is missing whatever is on disk.
            int64_t readFrame = frame;
            const ftk::MemFile* mem = _memFile(frame);
            if (!mem && seq && MissingFrames::Hold == missingFrames)
            {
                readFrame = _holdFrame(frame);
                mem = _memFile(readFrame);
            }
            if (!mem)
            {
                if (MissingFrames::Error == missingFrames)
                {
                    // The same as a frame that will not read from disk, so
                    // that the policy means one thing everywhere.
                    throw std::runtime_error(
                        ftk::Format("Frame not in the bundle: \"{0}\"").
                        arg(_path.getFrame(frame, true)).str());
                }
                return _missingVideo(time, missingFrames);
            }

            // A window on a bundle that is not mapped is read now, for this
            // frame alone.
            ftk::MemFile window;
            if (!mem->p)
            {
                window = readWindow(*mem);
                mem = &window;
            }

            // Faulting a mapped range in a page at a time costs several times
            // what asking for the whole range costs, and the faults contend
            // when several frames are read at once.
            ftk::prefetch(mem->p, mem->size);

            // And let go of it once the frame is read. The image is a copy,
            // and a bundle of large frames played through otherwise keeps
            // every frame it has read mapped: tens of gigabytes that memory
            // reclaim will not take, so the player's own memory, the audio
            // with it, was swapped out instead, and the audio stalled
            // waiting for it to come back.
            //
            // Only a mapping of the file, which reading again brings back:
            // memory handed in by the caller is its own, and releasing that
            // throws it away.
            struct Release
            {
                const ftk::MemFile* mem;
                ~Release()
                {
                    if (mem->mapped)
                    {
                        ftk::release(mem->p, mem->size);
                    }
                }
            } release{ mem };

            VideoData out = _readCached(
                seq ? _path.getFrame(readFrame, true) : _path.getFileName(true),
                mem,
                time,
                merged);
            if (readFrame != frame)
            {
                out.missing = true;
                out.heldFrom = readFrame;
            }
            return out;
        }

        if (!seq)
        {
            return _readCached(
                _path.getFileName(true), nullptr, time, merged);
        }

        // A frame the step leaves out is missing whatever is on disk, and
        // is not read. Under a structural policy no clip covers one.
        const int step = getStep(merged);
        if (!structural && !isStepFrame(frame, _startFrame, step))
        {
            switch (missingFrames)
            {
            case MissingFrames::Hold:
            {
                const int64_t held = frame - (frame - _startFrame) % step;
                try
                {
                    VideoData out = _readCached(
                        _path.getFrame(held, true), nullptr, time, merged);
                    out.missing = true;
                    out.heldFrom = held;
                    return out;
                }
                catch (const std::exception&)
                {
                    return _missingVideo(time, missingFrames);
                }
            }
            case MissingFrames::Black:
                return _missingVideo(time, missingFrames);
            default:
                throw std::runtime_error(
                    ftk::Format("Frame left out by the frame step: \"{0}\"").
                    arg(_path.getFrame(frame, true)).str());
            }
        }

        try
        {
            return _readCached(
                _path.getFrame(frame, true), nullptr, time, merged);
        }
        catch (const std::exception&)
        {
            // The frame did not read. Which frames a sequence has is only
            // discovered by trying, so that a complete sequence pays nothing
            // for this. A frame that is there but half written counts as
            // missing too, which is the case while it is being rendered.
            switch (missingFrames)
            {
            case MissingFrames::Hold:
            {
                // Walk back a frame at a time rather than holding whichever
                // one is nearest: with several frames being written at once,
                // more than one of them can fail to read.
                for (int64_t i = frame; ; )
                {
                    const int64_t prev = _holdFrame(i);
                    if (prev == i)
                    {
                        break;
                    }
                    try
                    {
                        VideoData out = _readCached(
                            _path.getFrame(prev, true), nullptr, time, merged);
                        // Which frame is being looked at rather than the one
                        // asked for, so it can be said rather than guessed.
                        out.missing = true;
                        out.heldFrom = prev;
                        return out;
                    }
                    catch (const std::exception&)
                    {}
                    i = prev;
                }
                return _missingVideo(time, missingFrames);
            }
            case MissingFrames::Black:
                return _missingVideo(time, missingFrames);
            default:
                throw;
            }
        }
    }
}
