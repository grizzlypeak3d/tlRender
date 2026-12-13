// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <ftk/Core/LogSystem.h>

#include <map>
#include <memory>
#include <optional>
#include <string>

#include <mz.h>
#include <mz_strm.h>
#include <mz_zip.h>
#include <mz_zip_rw.h>

namespace tl
{
    class ZipReader
    {
        FTK_NON_COPYABLE(ZipReader);

        struct MZReaderDeleter
        {
            void operator()(void*) const;
        };
        using MZReaderPtr = std::unique_ptr<void, MZReaderDeleter>;

        struct MZEntryScope
        {
            MZEntryScope(void*);
            ~MZEntryScope();
            void* p = nullptr;
        };

#if defined(__EMSCRIPTEN__)
        struct HttpStreamDeleter
        {
            void operator()(void*) const;
        };
        using HttpStreamPtr = std::unique_ptr<void, HttpStreamDeleter>;
#endif // __EMSCRIPTEN__

    public:
        ZipReader(const std::shared_ptr<ftk::LogSystem>&);

#if defined(__EMSCRIPTEN__)
        struct HttpFile;
        static std::shared_ptr<HttpFile> httpFileGet(const std::string& url);
        static void* httpStreamCreate(const std::shared_ptr<HttpFile>&);
#endif // __EMSCRIPTEN__

        struct Entry { int64_t offset; int64_t size; };

        //! Where every stored entry of a bundle lives. Immutable once built,
        //! so that readers of the same bundle can share one.
        using EntryMap = std::map<std::string, Entry>;

        //! Open a bundle. On the web the name is a URL, and the size is
        //! found rather than given.
        void open(
            const std::string& fileName,
            size_t fileSize);

        std::optional<Entry> find(const std::string& name) const;

        std::string readText(const std::string& name);

    private:
        std::shared_ptr<ftk::LogSystem> _logSystem;
        std::string _fileName;
        size_t _fileSize = 0;
#if defined(__EMSCRIPTEN__)
        // Before the reader, so that the reader is destroyed first.
        std::shared_ptr<HttpFile> _http;
        HttpStreamPtr _stream;
#endif // __EMSCRIPTEN__
        MZReaderPtr _reader;
        std::shared_ptr<const EntryMap> _entries;
    };
}
