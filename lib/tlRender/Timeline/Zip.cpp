// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/Timeline/ZipPrivate.h>

#include <ftk/Core/FileIO.h>
#include <ftk/Core/Format.h>
#include <ftk/Core/Path.h>

#if defined(__EMSCRIPTEN__)
#include <emscripten/fetch.h>
#endif // __EMSCRIPTEN__

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <functional>
#include <mutex>
#include <vector>

namespace tl
{
    namespace
    {
        uint16_t readLE16(const uint8_t* p)
        {
            return
                static_cast<uint16_t>(p[0]) |
                (static_cast<uint16_t>(p[1]) << 8);
        }

        uint32_t readLE32(const uint8_t* p)
        {
            return
                static_cast<uint32_t>(p[0]) |
                (static_cast<uint32_t>(p[1]) << 8) |
                (static_cast<uint32_t>(p[2]) << 16) |
                (static_cast<uint32_t>(p[3]) << 24);
        }

        constexpr uint32_t zipHeaderMagic = 0x04034b50u;
        constexpr size_t zipHeaderNameOffset = 26;
        constexpr size_t zipHeaderExtraLenOffset = 28;
        constexpr size_t zipHeaderSize = 30;

        //! The general purpose flag saying a data descriptor follows the data.
        constexpr uint16_t zipFlagDataDescriptor = 0x8;

        //! The extra field is the only unknown between a local header and its
        //! data, and it is length prefixed with sixteen bits.
        constexpr int64_t zipMaxExtraSize = 65535;

        //! The largest size a thirty-two bit field can hold. An entry above
        //! it needs sixty-four bit sizes, which makes its data descriptor
        //! eight bytes longer.
        constexpr int64_t zipMaxU32 = 0xFFFFFFFF;

        //! How many bundles keep their entry table once nothing is reading
        //! them. Opening a bundle walks its whole central directory, which
        //! for 25,000 entries costs seconds, and the thumbnails come back for
        //! the same bundle over and over. A handful covers the files a
        //! session has open without holding tables for bundles long gone.
        constexpr size_t zipEntryCacheMax = 4;

        //! What identifies a bundle: not the name alone, since a file written
        //! again in place is a different archive at the same path.
        std::string entryCacheKey(const std::string& fileName, size_t fileSize)
        {
#if defined(__EMSCRIPTEN__)
            // A URL has no modification time to ask for; a bundle on a
            // server is taken to be the same for as long as the page lives.
            return ftk::Format("{0};{1}").arg(fileName).arg(fileSize);
#else // __EMSCRIPTEN__
            int64_t modified = 0;
            std::error_code ec;
            const auto time = std::filesystem::last_write_time(
                ftk::toFileSystem(fileName), ec);
            if (!ec)
            {
                modified = time.time_since_epoch().count();
            }
            return ftk::Format("{0};{1};{2}").
                arg(fileName).arg(fileSize).arg(modified);
#endif // __EMSCRIPTEN__
        }

        std::mutex entryCacheMutex;
        //! Least recently used last, so the oldest is the one to go.
        std::vector<std::pair<std::string, std::shared_ptr<const ZipReader::EntryMap> > >
            entryCache;

        std::shared_ptr<const ZipReader::EntryMap> entryCacheGet(const std::string& key)
        {
            std::unique_lock<std::mutex> lock(entryCacheMutex);
            for (size_t i = 0; i < entryCache.size(); ++i)
            {
                if (entryCache[i].first == key)
                {
                    auto out = entryCache[i].second;
                    auto entry = std::move(entryCache[i]);
                    entryCache.erase(entryCache.begin() + i);
                    entryCache.push_back(std::move(entry));
                    return out;
                }
            }
            return nullptr;
        }

        void entryCacheAdd(
            const std::string& key,
            const std::shared_ptr<const ZipReader::EntryMap>& value)
        {
            std::unique_lock<std::mutex> lock(entryCacheMutex);
            for (const auto& i : entryCache)
            {
                if (i.first == key)
                {
                    return;
                }
            }
            entryCache.push_back(std::make_pair(key, value));
            while (entryCache.size() > zipEntryCacheMax)
            {
                entryCache.erase(entryCache.begin());
            }
        }

        //! Entries are grouped by what follows their data, since that is what
        //! the derivation has to account for.
        enum Group
        {
            GroupNone,      // nothing between the data and the next header
            GroupTrailer,   // a data descriptor with thirty-two bit sizes
            GroupTrailer64, // a data descriptor with sixty-four bit sizes
            GroupCount
        };

        //! The largest data descriptor: a signature, a CRC and two eight
        //! byte sizes.
        constexpr int64_t zipMaxTrailerSize = 24;

        //! How many entries to measure against the file.
        //!
        //! Measuring every one would be the scattered read per entry that
        //! deriving them exists to avoid. A bundle is written by one writer in
        //! one pass, so entries are laid out the same way throughout, and a
        //! sample spread across the file sees a writer that does otherwise.
        constexpr size_t zipVerifySamples = 64;

        //! Read a range of the bundle: from the file, or on the web from
        //! its URL.
        using ReadAt = std::function<void(uint8_t*, int64_t, size_t)>;

        //! Read a local header to get where an entry's data actually starts.
        int64_t readDataOffset(
            const ReadAt& readAt,
            const std::string& fileName,
            int64_t headerOffset)
        {
            uint8_t hdr[zipHeaderSize];
            readAt(hdr, headerOffset, zipHeaderSize);
            if (readLE32(hdr) != zipHeaderMagic)
            {
                throw std::runtime_error(ftk::Format(
                    "Bad local zip header: \"{0}\"").arg(fileName));
            }
            return
                headerOffset +
                zipHeaderSize +
                readLE16(hdr + zipHeaderNameOffset) +
                readLE16(hdr + zipHeaderExtraLenOffset);
        }
    }

#if defined(__EMSCRIPTEN__)
    //! A bundle on a server, read as ranges of its URL.
    //!
    //! The archive's directory is at its end, and where the end is the
    //! server may not say: the size of a file on another origin is only
    //! readable when the server exposes the header that carries it. So the
    //! last of the file is asked for as a suffix, and the size follows from
    //! the end of central directory record found in it, which says where
    //! the directory starts and how long it is.
    //!
    //! The ranges read are kept: a timeline opens the bundle, and then the
    //! thumbnails open it again.
    struct ZipReader::HttpFile
    {
        std::string url;
        int64_t size = 0;

        struct Chunk
        {
            int64_t offset = 0;
            std::vector<uint8_t> data;
        };
        std::mutex mutex;
        //! The directory first, which stays; the rest are the least
        //! recently fetched last.
        std::vector<Chunk> chunks;

        static bool fetch(
            const std::string& url,
            const std::string& range,
            std::vector<uint8_t>& out,
            bool& whole)
        {
            emscripten_fetch_attr_t attr;
            emscripten_fetch_attr_init(&attr);
            strcpy(attr.requestMethod, "GET");
            attr.attributes =
                EMSCRIPTEN_FETCH_LOAD_TO_MEMORY |
                EMSCRIPTEN_FETCH_SYNCHRONOUS;
            const char* headers[] = { "Range", range.c_str(), nullptr };
            attr.requestHeaders = headers;
            bool ok = false;
            if (emscripten_fetch_t* fetch = emscripten_fetch(&attr, url.c_str()))
            {
                // A server that ignores ranges answers with the file.
                if (206 == fetch->status || 200 == fetch->status)
                {
                    out.assign(
                        reinterpret_cast<const uint8_t*>(fetch->data),
                        reinterpret_cast<const uint8_t*>(fetch->data) +
                            fetch->numBytes);
                    whole = 200 == fetch->status;
                    ok = true;
                }
                emscripten_fetch_close(fetch);
            }
            return ok;
        }

        void open()
        {
            constexpr size_t tailSize = 64 * 1024;
            constexpr uint32_t endMagic = 0x06054b50u;
            constexpr uint32_t locator64Magic = 0x07064b50u;
            constexpr uint32_t end64Magic = 0x06064b50u;
            constexpr size_t endSize = 22;
            constexpr size_t locator64Size = 20;
            constexpr int64_t directoryMax = 64 * 1024 * 1024;

            Chunk tail;
            bool whole = false;
            if (!fetch(url, ftk::Format("bytes=-{0}").arg(tailSize), tail.data, whole))
            {
                throw std::runtime_error(ftk::Format(
                    "Cannot read: \"{0}\"").arg(url));
            }
            if (whole)
            {
                size = tail.data.size();
                chunks.push_back(std::move(tail));
                return;
            }

            // The end of central directory record: the last one in the
            // file, with only the archive's comment after it.
            const auto& d = tail.data;
            int64_t end = -1;
            for (int64_t i = static_cast<int64_t>(d.size()) - endSize; i >= 0; --i)
            {
                if (readLE32(d.data() + i) == endMagic)
                {
                    end = i;
                    break;
                }
            }
            if (end < 0)
            {
                throw std::runtime_error(ftk::Format(
                    "Cannot find the zip directory: \"{0}\"").arg(url));
            }
            int64_t directorySize = readLE32(d.data() + end + 12);
            int64_t directoryOffset = readLE32(d.data() + end + 16);
            // Where the record itself is in the file.
            int64_t endOffset = directoryOffset + directorySize;
            if (end >= static_cast<int64_t>(locator64Size) &&
                readLE32(d.data() + end - locator64Size) == locator64Magic)
            {
                // A sixty-four bit archive: the locator before the record
                // says where the sixty-four bit record is, which is
                // followed by the locator and then by this record.
                const uint8_t* locator = d.data() + end - locator64Size;
                const int64_t end64Offset =
                    static_cast<int64_t>(readLE32(locator + 8)) |
                    (static_cast<int64_t>(readLE32(locator + 12)) << 32);
                const int64_t end64 =
                    end - static_cast<int64_t>(locator64Size) - 56;
                if (end64 >= 0 && readLE32(d.data() + end64) == end64Magic)
                {
                    const uint8_t* record = d.data() + end64;
                    const int64_t recordSize =
                        static_cast<int64_t>(readLE32(record + 4)) |
                        (static_cast<int64_t>(readLE32(record + 8)) << 32);
                    directorySize =
                        static_cast<int64_t>(readLE32(record + 40)) |
                        (static_cast<int64_t>(readLE32(record + 44)) << 32);
                    directoryOffset =
                        static_cast<int64_t>(readLE32(record + 48)) |
                        (static_cast<int64_t>(readLE32(record + 52)) << 32);
                    endOffset = end64Offset + 12 + recordSize + locator64Size;
                }
            }
            size = endOffset + (static_cast<int64_t>(d.size()) - end);
            tail.offset = size - static_cast<int64_t>(d.size());
            if (tail.offset < 0 || directoryOffset < 0 || directoryOffset > size)
            {
                throw std::runtime_error(ftk::Format(
                    "Cannot read the zip directory: \"{0}\"").arg(url));
            }

            // A directory longer than what was fetched is fetched whole,
            // rather than piece by piece as it is walked.
            if (directoryOffset < tail.offset &&
                tail.offset - directoryOffset <= directoryMax)
            {
                Chunk directory;
                directory.offset = directoryOffset;
                if (fetch(
                    url,
                    ftk::Format("bytes={0}-{1}").
                        arg(directoryOffset).arg(tail.offset - 1),
                    directory.data,
                    whole) && !whole)
                {
                    directory.data.insert(
                        directory.data.end(),
                        tail.data.begin(),
                        tail.data.end());
                    tail = std::move(directory);
                }
            }
            chunks.push_back(std::move(tail));
        }

        bool read(int64_t offset, uint8_t* out, size_t count)
        {
            constexpr int64_t fetchSize = 256 * 1024;
            constexpr size_t chunksMax = 9;

            std::unique_lock<std::mutex> lock(mutex);
            while (count > 0)
            {
                if (offset < 0 || offset >= size)
                {
                    return false;
                }
                const Chunk* found = nullptr;
                for (const auto& chunk : chunks)
                {
                    if (offset >= chunk.offset &&
                        offset < chunk.offset +
                            static_cast<int64_t>(chunk.data.size()))
                    {
                        found = &chunk;
                        break;
                    }
                }
                if (!found)
                {
                    Chunk chunk;
                    chunk.offset = offset;
                    const int64_t last = std::min(
                        size,
                        offset + std::max(
                            static_cast<int64_t>(count), fetchSize)) - 1;
                    bool whole = false;
                    if (!fetch(
                        url,
                        ftk::Format("bytes={0}-{1}").arg(offset).arg(last),
                        chunk.data,
                        whole) || whole || chunk.data.empty())
                    {
                        return false;
                    }
                    chunks.push_back(std::move(chunk));
                    if (chunks.size() > chunksMax)
                    {
                        chunks.erase(chunks.begin() + 1);
                    }
                    found = &chunks.back();
                }
                const size_t skip = offset - found->offset;
                const size_t n = std::min(count, found->data.size() - skip);
                memcpy(out, found->data.data() + skip, n);
                out += n;
                offset += n;
                count -= n;
            }
            return true;
        }
    };

    namespace
    {
        constexpr size_t httpFileCacheMax = 4;
        std::mutex httpFileCacheMutex;
        std::vector<std::shared_ptr<ZipReader::HttpFile> > httpFileCache;

        //! minizip reads the archive through this.
        struct HttpStream
        {
            mz_stream stream;
            std::shared_ptr<ZipReader::HttpFile> file;
            int64_t pos = 0;
        };

        int32_t httpStreamOpen(void*, const char*, int32_t)
        {
            return MZ_OK;
        }

        int32_t httpStreamIsOpen(void*)
        {
            return MZ_OK;
        }

        int32_t httpStreamRead(void* stream, void* buf, int32_t size)
        {
            auto s = static_cast<HttpStream*>(stream);
            const int64_t count = std::min(
                static_cast<int64_t>(size),
                std::max(s->file->size - s->pos, static_cast<int64_t>(0)));
            if (count <= 0)
            {
                return 0;
            }
            if (!s->file->read(s->pos, static_cast<uint8_t*>(buf), count))
            {
                return MZ_READ_ERROR;
            }
            s->pos += count;
            return static_cast<int32_t>(count);
        }

        int32_t httpStreamWrite(void*, const void*, int32_t)
        {
            return MZ_WRITE_ERROR;
        }

        int64_t httpStreamTell(void* stream)
        {
            return static_cast<HttpStream*>(stream)->pos;
        }

        int32_t httpStreamSeek(void* stream, int64_t offset, int32_t origin)
        {
            auto s = static_cast<HttpStream*>(stream);
            int64_t pos = 0;
            switch (origin)
            {
            case MZ_SEEK_SET: pos = offset; break;
            case MZ_SEEK_CUR: pos = s->pos + offset; break;
            case MZ_SEEK_END: pos = s->file->size + offset; break;
            default: return MZ_SEEK_ERROR;
            }
            if (pos < 0 || pos > s->file->size)
            {
                return MZ_SEEK_ERROR;
            }
            s->pos = pos;
            return MZ_OK;
        }

        int32_t httpStreamClose(void*)
        {
            return MZ_OK;
        }

        int32_t httpStreamError(void*)
        {
            return MZ_OK;
        }

        mz_stream_vtbl httpStreamVtbl =
        {
            httpStreamOpen,
            httpStreamIsOpen,
            httpStreamRead,
            httpStreamWrite,
            httpStreamTell,
            httpStreamSeek,
            httpStreamClose,
            httpStreamError,
            nullptr,
            nullptr,
            nullptr,
            nullptr
        };
    }

    std::shared_ptr<ZipReader::HttpFile> ZipReader::httpFileGet(
        const std::string& url)
    {
        std::unique_lock<std::mutex> lock(httpFileCacheMutex);
        for (size_t i = 0; i < httpFileCache.size(); ++i)
        {
            if (httpFileCache[i]->url == url)
            {
                auto out = httpFileCache[i];
                httpFileCache.erase(httpFileCache.begin() + i);
                httpFileCache.push_back(out);
                return out;
            }
        }
        // Opened with the cache held: a second reader of the same bundle
        // waits for the first one's fetch and does not repeat it.
        auto out = std::make_shared<HttpFile>();
        out->url = url;
        out->open();
        httpFileCache.push_back(out);
        while (httpFileCache.size() > httpFileCacheMax)
        {
            httpFileCache.erase(httpFileCache.begin());
        }
        return out;
    }

    void* ZipReader::httpStreamCreate(const std::shared_ptr<HttpFile>& file)
    {
        auto out = new HttpStream;
        out->stream.vtbl = &httpStreamVtbl;
        out->stream.base = nullptr;
        out->file = file;
        return out;
    }

    void ZipReader::HttpStreamDeleter::operator()(void* p) const
    {
        delete static_cast<HttpStream*>(p);
    }
#endif // __EMSCRIPTEN__

    void ZipReader::MZReaderDeleter::operator()(void* p) const
    {
        if (p) mz_zip_reader_delete(&p);
    }

    ZipReader::MZEntryScope::MZEntryScope(void* p) :
        p(p)
    {}

    ZipReader::MZEntryScope::~MZEntryScope()
    { 
        if (p) mz_zip_reader_entry_close(p);
    }

    ZipReader::ZipReader(const std::shared_ptr<ftk::LogSystem>& logSystem) :
        _logSystem(logSystem)
    {}

    void ZipReader::open(
        const std::string& fileName,
        size_t fileSize)
    {
        if (_reader)
        {
            _reader.reset();
            _entries.reset();
        }

        _fileName = fileName;
        _fileSize = fileSize;

#if defined(__EMSCRIPTEN__)
        // The name is a URL. The size is not asked of the server but
        // worked out from the end of the archive, see HttpFile.
        _http = httpFileGet(fileName);
        _fileSize = fileSize = _http->size;
        _stream.reset(httpStreamCreate(_http));
#endif // __EMSCRIPTEN__

        _reader.reset(mz_zip_reader_create());
        if (!_reader.get())
        {
            throw std::runtime_error(ftk::Format(
                "Cannot create zip reader: \"{0}\"").arg(fileName));
        }
#if defined(__EMSCRIPTEN__)
        int32_t err = mz_zip_reader_open(_reader.get(), _stream.get());
#else // __EMSCRIPTEN__
        int32_t err = mz_zip_reader_open_file(_reader.get(), fileName.c_str());
#endif // __EMSCRIPTEN__
        if (err != MZ_OK)
        {
            throw std::runtime_error(ftk::Format(
                "Cannot open zip reader: \"{0}\"").arg(fileName));
        }

        // The entry table is the expensive part of opening a bundle, and it
        // does not change while the file does not. A reader that follows
        // another over the same bundle -- a thumbnail after a thumbnail --
        // takes the table it built rather than walking the directory again.
        // Only the table is shared: this reader still has its own handle, so
        // nothing is kept open on its behalf.
        const std::string cacheKey = entryCacheKey(fileName, fileSize);
        if (auto cached = entryCacheGet(cacheKey))
        {
            _entries = cached;
            _logSystem->print("tl::ZipReader", ftk::Format(
                "Opened \"{0}\": {1} entries, from the entry cache").
                arg(fileName).arg(_entries->size()),
                ftk::LogType::Message);
            return;
        }

        err = mz_zip_reader_goto_first_entry(_reader.get());
        if (err != MZ_OK)
        {
            throw std::runtime_error(ftk::Format(
                "Cannot goto first zip entry: \"{0}\"").arg(fileName));
        }

        // Collect the central directory, which minizip has already read as one
        // contiguous region at the end of the file. Nothing here touches the
        // rest of the bundle.
        struct Record
        {
            std::string name;
            int64_t     headerOffset = 0;
            int64_t     size = 0;
            int64_t     minDataOffset = 0;
            bool        trailer = false;
            int64_t     dataOffset = -1;
            int         group = GroupNone;
        };
        std::vector<Record> records;
        // Where every entry's local header starts, including the entries this
        // reader cannot use. An entry's data ends at the next header
        // whatever kind of entry that is, so leaving out the compressed ones
        // would put the boundary past them and derive an offset that is
        // wrong by their size -- small enough, for a small entry, to pass the
        // bounds check below.
        std::vector<int64_t> boundaries;
        bool derivable = true;
        while (MZ_OK == err)
        {
            mz_zip_file* fileInfo = nullptr;
            err = mz_zip_reader_entry_get_info(_reader.get(), &fileInfo);
            if (err != MZ_OK || !fileInfo)
            {
                throw std::runtime_error(ftk::Format(
                    "Cannot get zip entry information: \"{0}\"").arg(fileName));
            }
            if (fileInfo->disk_offset >= 0 &&
                static_cast<size_t>(fileInfo->disk_offset) + zipHeaderSize <= _fileSize)
            {
                boundaries.push_back(fileInfo->disk_offset);
            }
            if (fileInfo->disk_number != 0)
            {
                // Split across volumes, so an offset is relative to a disk
                // rather than to this file.
                derivable = false;
            }
            if (mz_zip_reader_entry_is_dir(_reader.get()) != MZ_OK &&
                0 == fileInfo->compression_method)
            {
                if (fileInfo->disk_offset < 0 ||
                    static_cast<size_t>(fileInfo->disk_offset) + zipHeaderSize > _fileSize)
                {
                    throw std::runtime_error(ftk::Format(
                        "Local zip header entry out of bounds: \"{0}\"").arg(fileName));
                }
                Record record;
                record.name          = fileInfo->filename;
                record.headerOffset  = fileInfo->disk_offset;
                record.size          = fileInfo->uncompressed_size;
                record.minDataOffset =
                    fileInfo->disk_offset + zipHeaderSize + fileInfo->filename_size;
                record.trailer       = (fileInfo->flag & zipFlagDataDescriptor) != 0;
                records.push_back(record);
            }
            err = mz_zip_reader_goto_next_entry(_reader.get());
            if (err != MZ_OK && err != MZ_END_OF_LIST)
            {
                throw std::runtime_error(ftk::Format(
                    "Cannot goto next zip entry: \"{0}\"").arg(fileName));
            }
        }

        std::sort(
            records.begin(),
            records.end(),
            [](const Record& a, const Record& b)
            {
                return a.headerOffset < b.headerOffset;
            });

        // Where an entry's data starts is only recorded in its local header,
        // and those sit one before each file's data, spread across the whole
        // bundle. Reading them all is what made opening a large bundle take
        // minutes: measured on Windows, 25,000 headers of thirty bytes each
        // pulled tens of gigabytes from disk at 0% CPU.
        //
        // They do not have to be read. An entry's data ends where the next
        // entry's local header begins, so the offset follows from the size in
        // the central directory. That leaves the last entry, and any entry
        // whose data is followed by a descriptor, to be read.
#if defined(__EMSCRIPTEN__)
        const auto httpFile = _http;
        const ReadAt io = [httpFile, fileName](
            uint8_t* out, int64_t offset, size_t size)
        {
            if (!httpFile->read(offset, out, size))
            {
                throw std::runtime_error(ftk::Format(
                    "Cannot read zip entry header: \"{0}\"").arg(fileName));
            }
        };
#else // __EMSCRIPTEN__
        auto fileIO = ftk::FileIO::create(
            fileName,
            ftk::FileMode::Read,
            ftk::FileRead::Normal,
            ftk::FileAccess::Random);
        const ReadAt io = [fileIO](uint8_t* out, int64_t offset, size_t size)
        {
            fileIO->readAt(out, offset, size);
        };
#endif // __EMSCRIPTEN__
        size_t readCount = 0;

        // How many bytes sit between an entry's data and the next local
        // header. Nothing, for an entry written to a file. An entry written
        // to a stream is followed by a data descriptor, whose size depends on
        // the writer and on whether that entry needed zip64 -- so rather than
        // guess it, measure it. A handful of entries say what the whole
        // archive does. Measured on a bundle of 25,099 streamed entries the
        // gap is sixteen bytes throughout.
        std::sort(boundaries.begin(), boundaries.end());
        const auto nextBoundary = [&boundaries](int64_t headerOffset) -> int64_t
        {
            const auto i = std::upper_bound(
                boundaries.begin(), boundaries.end(), headerOffset);
            return i != boundaries.end() ? *i : -1;
        };
        // Which descriptor a streamed entry gets follows from its own size,
        // so group by that rather than hoping a sample lands on the few large
        // entries in an archive of mostly small ones.
        std::array<std::vector<size_t>, GroupCount> groups;
        for (size_t i = 0; i < records.size(); ++i)
        {
            records[i].group = !records[i].trailer ?
                GroupNone :
                (records[i].size > zipMaxU32 ? GroupTrailer64 : GroupTrailer);
            if (nextBoundary(records[i].headerOffset) >= 0)
            {
                groups[records[i].group].push_back(i);
            }
        }
        const auto measureGap =
            [&](const std::vector<size_t>& group, int64_t& gap) -> bool
        {
            if (group.empty())
            {
                return true;
            }
            const size_t count = std::min(zipVerifySamples, group.size());
            for (size_t s = 0; s < count; ++s)
            {
                const size_t i = group[s * group.size() / count];
                const int64_t dataOffset =
                    readDataOffset(io, fileName, records[i].headerOffset);
                ++readCount;
                const int64_t measured =
                    nextBoundary(records[i].headerOffset) -
                    records[i].size -
                    dataOffset;
                if (measured < 0 || measured > zipMaxTrailerSize)
                {
                    return false;
                }
                if (0 == s)
                {
                    gap = measured;
                }
                else if (measured != gap)
                {
                    return false;
                }
            }
            return true;
        };
        std::array<int64_t, GroupCount> gaps = { 0, 0, 0 };
        for (int i = 0; i < GroupCount && derivable; ++i)
        {
            derivable = measureGap(groups[i], gaps[i]);
        }
        if (derivable)
        {
            for (size_t i = 0; i < records.size(); ++i)
            {
                Record& record = records[i];
                const int64_t next = nextBoundary(record.headerOffset);
                if (next < 0)
                {
                    continue;
                }
                const int64_t derived = next - record.size - gaps[record.group];
                if (derived >= record.minDataOffset &&
                    derived - record.minDataOffset <= zipMaxExtraSize)
                {
                    record.dataOffset = derived;
                }
            }
        }
        else
        {
            // The archive is not laid out the way the derivation describes,
            // so every offset has to come from its own header.
            _logSystem->print("tl::ZipReader", ftk::Format(
                "Zip entry offsets cannot be derived, reading {0} local "
                "headers: \"{1}\"").arg(records.size()).arg(fileName),
                ftk::LogType::Warning);
        }

        // Whatever is left: the last entry, which has no successor, and any
        // entry the bounds check rejected.
        for (auto& record : records)
        {
            if (record.dataOffset < 0)
            {
                record.dataOffset =
                    readDataOffset(io, fileName, record.headerOffset);
                ++readCount;
            }
        }

        auto entries = std::make_shared<EntryMap>();
        for (const auto& record : records)
        {
            if (record.dataOffset < 0 ||
                static_cast<size_t>(record.dataOffset) > _fileSize ||
                record.size < 0 ||
                static_cast<size_t>(record.size) > _fileSize - record.dataOffset)
            {
                throw std::runtime_error(ftk::Format(
                    "Local zip entry out of bounds: \"{0}\"").arg(fileName));
            }
            Entry entry{ record.dataOffset, record.size };
            if (!entries->emplace(record.name, entry).second)
            {
                _logSystem->print("tl::ZipReader", ftk::Format(
                    "Duplicate zip entry, ignoring subsequent: \"{0}\"").arg(record.name),
                    ftk::LogType::Warning);
            }
        }

        _entries = entries;
        entryCacheAdd(cacheKey, entries);

        _logSystem->print("tl::ZipReader", ftk::Format(
            "Opened \"{0}\": {1} entries, {2} local headers read").
            arg(fileName).arg(records.size()).arg(readCount),
            ftk::LogType::Message);
    }

    std::optional<ZipReader::Entry> ZipReader::find(const std::string& name) const
    {
        if (!_entries)
        {
            return std::nullopt;
        }
        const auto i = _entries->find(name);
        return i != _entries->end() ? std::optional<Entry>(i->second) : std::nullopt;
    }

    std::string ZipReader::readText(const std::string& name)
    {
        int32_t err = mz_zip_reader_locate_entry(
            _reader.get(),
            name.c_str(),
            0);
        if (err != MZ_OK)
        {
            throw std::runtime_error(ftk::Format(
                "Cannot find zip entry: \"{0}\"").arg(name));
        }
        err = mz_zip_reader_entry_open(_reader.get());
        if (err != MZ_OK)
        {
            throw std::runtime_error(ftk::Format(
                "Cannot open zip entry: \"{0}\"").arg(name));
        }
        MZEntryScope entry(_reader.get());
        mz_zip_file* fileInfo = nullptr;
        err = mz_zip_reader_entry_get_info(_reader.get(), &fileInfo);
        if (err != MZ_OK || !fileInfo)
        {
            throw std::runtime_error(ftk::Format(
                "Cannot get zip entry information: \"{0}\"").arg(name));
        }
        if (fileInfo->uncompressed_size > INT32_MAX)
        {
            throw std::runtime_error(ftk::Format(
                "Text zip entry exceeds max size: \"{0}\"").arg(name));
        }
        std::string out(fileInfo->uncompressed_size, 0);
        err = mz_zip_reader_entry_read(
            _reader.get(),
            out.data(),
            fileInfo->uncompressed_size);
        if (err != fileInfo->uncompressed_size)
        {
            throw std::runtime_error(ftk::Format(
                "Cannot read zip entry: \"{0}\"").arg(name));
        }
        return out;
    }

}
