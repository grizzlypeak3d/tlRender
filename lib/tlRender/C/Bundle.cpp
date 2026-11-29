// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/C/Engine.h>

#include <tlRender/Timeline/Bundle.h>

#include <cstring>
#include <string>

// The bundle writer is tl::writeOTIODBundle() and tl::relinkOTIO(); these
// hand them over to C.

namespace
{
    void copyString(const std::string& value, char* out, size_t size)
    {
        std::strncpy(out, value.c_str(), size - 1);
        out[size - 1] = 0;
    }

    //! A reference's file name: the last piece of its path, split at either
    //! separator, since the editor may have been on Windows.
    std::string fileName(const std::string& path)
    {
        const size_t i = path.find_last_of("/\\");
        return i != std::string::npos ? path.substr(i + 1) : path;
    }

    int toC(const tl::BundleResult& in, tl_bundle_result* out)
    {
        if (out)
        {
            std::memset(out, 0, sizeof(tl_bundle_result));
            out->media = static_cast<int>(in.media);
            out->missing = static_cast<int>(in.missing.size());
            std::string names;
            for (const auto& i : in.missing)
            {
                const std::string name = fileName(i);
                const std::string line = (name.empty() ? i : name) + "\n";
                if (names.size() + line.size() >= sizeof(out->missingNames))
                    break;
                names += line;
            }
            copyString(names, out->missingNames, sizeof(out->missingNames));
            copyString(in.error, out->error, sizeof(out->error));
        }
        return in.written ? 1 : 0;
    }

    tl::BundleProgress toCpp(tl_bundle_progress callback, void* user)
    {
        tl::BundleProgress out;
        if (callback)
        {
            out = [callback, user](double value)
            {
                return callback(value, user) != 0;
            };
        }
        return out;
    }
}

int tl_bundle_write_otiod(
    const char* otio,
    const char* mediaFolder,
    const char* out,
    tl_bundle_progress progressCallback,
    void* progressUser,
    tl_bundle_result* result)
{
    return toC(
        tl::writeOTIODBundle(
            otio ? otio : "",
            mediaFolder ? mediaFolder : "",
            out ? out : "",
            toCpp(progressCallback, progressUser)),
        result);
}

int tl_bundle_relink_otio(
    const char* otio,
    const char* mediaFolder,
    const char* out,
    tl_bundle_progress progressCallback,
    void* progressUser,
    tl_bundle_result* result)
{
    return toC(
        tl::relinkOTIO(
            otio ? otio : "",
            mediaFolder ? mediaFolder : "",
            out ? out : "",
            toCpp(progressCallback, progressUser)),
        result);
}
