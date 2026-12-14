// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#include <tlRender/IO/FFmpegCmdPrivate.h>

#include <ftk/Core/Format.h>
#include <ftk/Core/LogSystem.h>
#include <ftk/Core/OS.h>
#include <ftk/Core/String.h>

#include <nlohmann/json.hpp>

#include <subprocess.h>

#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <mutex>
#include <thread>
#if !defined(_WIN32)
#include <unistd.h>
#endif // _WIN32

#include <regex>

namespace tl
{
    namespace ffmpeg_cmd
    {
        Options::Options(const IOOptions& value)
        {
            // Taken whole: read through a stream they stopped at the first
            // space, and "C:/Program Files/ffmpeg/bin/ffmpeg.exe" became
            // "C:/Program".
            if (auto i = value.find("FFmpeg/FFmpegPath"); i != value.end())
            {
                ffmpegPath = i->second;
            }
            if (auto i = value.find("FFmpeg/FFprobePath"); i != value.end())
            {
                ffprobePath = i->second;
            }
        }

        IOOptions Options::getIOOptions() const
        {
            IOOptions out;
            out["FFmpeg/FFmpegPath"] = ffmpegPath;
            out["FFmpeg/FFprobePath"] = ffprobePath;
            return out;
        }

        Rational toRational(const std::string& value)
        {
            Rational out;
            const auto s = ftk::split(value, '/');
            if (2 == s.size())
            {
                out.first = atoi(s[0].c_str());
                out.second = atoi(s[1].c_str());
            }
            return out;
        }

        double toDouble(const Rational& value)
        {
            return value.second != 0 ?
                (value.first / static_cast<double>(value.second)) :
                0.0;
        }

        ftk::ImageType toImageType(const std::string& value)
        {
            ftk::ImageType out = ftk::ImageType::None;
            if ("gray8" == value)
            {
                out = ftk::ImageType::L_U8;
            }
            else if ("rgb24" == value)
            {
                out = ftk::ImageType::RGB_U8;
            }
            else if ("rgba" == value)
            {
                out = ftk::ImageType::RGBA_U8;
            }
            return out;
        }

        std::string fromImageType(ftk::ImageType value)
        {
            std::string out;
            switch (value)
            {
            case ftk::ImageType::L_U8: out = "gray8"; break;
            case ftk::ImageType::RGB_U8: out = "rgb24"; break;
            case ftk::ImageType::RGBA_U8: out = "rgba"; break;
            default: break;
            }
            return out;
        }

        AudioType toAudioType(const std::string& value)
        {
            AudioType out = AudioType::None;
            if ("s16" == value || "s16p" == value)
            {
                out = AudioType::S16;
            }
            else if ("s32" == value || "s32p" == value)
            {
                out = AudioType::S32;
            }
            else if ("flt" == value || "fltp" == value)
            {
                out = AudioType::F32;
            }
            else if ("dbl" == value || "dblp" == value)
            {
                out = AudioType::F64;
            }
            return out;
        }

        std::string fromAudioType(AudioType value)
        {
            std::string out;
            switch (value)
            {
                case AudioType::S16: out = "s16"; break;
                case AudioType::S32: out = "s32"; break;
                case AudioType::F32: out = "f32"; break;
                case AudioType::F64: out = "f64"; break;
                default: break;
            }
            if (!out.empty())
            {
                switch (ftk::getEndian())
                {
                    case ftk::Endian::LSB: out += "le"; break;
                    case ftk::Endian::MSB: out += "be"; break;
                    default: break;
                }
            }
            return out;
        }

        struct Pipe::Private
        {
            subprocess_s subprocess;
            bool joined = false;

            // Standard error is read for as long as the process runs. Left
            // unread it fills: ffmpeg then blocks writing its log and stops
            // reading its input, and a writer feeding it blocks with it. On
            // Windows the pipe holds 4096 bytes, which ffmpeg's progress
            // output fills in seconds.
            std::thread errorsThread;
            std::mutex errorsMutex;
            std::string errors;
        };

#if !defined(_WIN32)
        // An app launched from the Finder or a desktop gets a PATH without
        // the package managers' directories, so a bare command name is also
        // searched for in the usual places. PATH comes first so an
        // installation on it keeps precedence, and a name that already has a
        // directory in it is taken as given.
        std::string findCommand(const std::string& name)
        {
            if (name.empty())
            {
                return std::string();
            }
            if (name.find('/') != std::string::npos)
            {
                return ::access(name.c_str(), X_OK) == 0 ?
                    name :
                    std::string();
            }
            std::vector<std::string> dirs;
            if (const char* env = std::getenv("PATH"))
            {
                dirs = ftk::split(env, ':');
            }
#if defined(__APPLE__)
            dirs.push_back("/opt/homebrew/bin");
            dirs.push_back("/opt/local/bin");
#endif
            dirs.push_back("/usr/local/bin");
            for (const auto& dir : dirs)
            {
                if (!dir.empty())
                {
                    const std::string path = dir + '/' + name;
                    if (::access(path.c_str(), X_OK) == 0)
                    {
                        return path;
                    }
                }
            }
            return std::string();
        }
#else // _WIN32
        // A Windows GUI app inherits the user's PATH, which the sub-process
        // search already covers; this is here to answer whether the command
        // is there at all. What counts as runnable is the extension:
        // PATHEXT, or the one the name already carries.
        std::string findCommand(const std::string& name)
        {
            if (name.empty())
            {
                return std::string();
            }
            std::vector<std::string> exts = { std::string() };
            if (!std::filesystem::path(ftk::toFileSystem(name)).has_extension())
            {
                exts.clear();
                std::string pathExt = ".COM;.EXE;.BAT;.CMD";
                if (const char* env = std::getenv("PATHEXT"))
                {
                    pathExt = env;
                }
                exts = ftk::split(pathExt, ';');
            }
            const auto exists = [](const std::string& path)
            {
                std::error_code ec;
                return std::filesystem::is_regular_file(
                    ftk::toFileSystem(path), ec);
            };
            if (name.find_first_of("\\/:") != std::string::npos)
            {
                for (const auto& ext : exts)
                {
                    if (exists(name + ext))
                    {
                        return name + ext;
                    }
                }
                return std::string();
            }
            std::vector<std::string> dirs;
            if (const char* env = std::getenv("PATH"))
            {
                dirs = ftk::split(env, ';');
            }
            for (const auto& dir : dirs)
            {
                if (!dir.empty())
                {
                    for (const auto& ext : exts)
                    {
                        const std::string path = dir + '\\' + name + ext;
                        if (exists(path))
                        {
                            return path;
                        }
                    }
                }
            }
            return std::string();
        }
#endif // _WIN32

        namespace
        {
            // Where it was found, or the name as given: the sub-process
            // search has rules of its own, and a name it can still run is
            // better than nothing.
            std::string resolveCommand(const std::string& name)
            {
                const std::string out = findCommand(name);
                return out.empty() ? name : out;
            }

            // Starting a process is serialized.
            //
            // subprocess_create() now makes its POSIX pipes close-on-exec, so
            // a process started later no longer inherits the pipes of one
            // still running:
            // https://github.com/sheredom/subprocess.h/issues/114
            // Without that a decoder, which lives as long as the movie is
            // open, ended up holding the pipe of a probe that had already
            // exited; the pipe never reached the end of the file and whoever
            // was reading it waited forever.
            //
            // The lock is still needed. Upstream asks for the flag atomically
            // only where pipe2() exists, and macOS has none, so there it makes
            // the pipes and then sets the flag -- a gap another thread
            // starting a process fits through.
            std::mutex& createMutex()
            {
                static std::mutex out;
                return out;
            }

        }

        Pipe::Pipe(const std::vector<std::string>& cmd) :
            _p(new Private)
        {
            FTK_P();
            const std::string command =
                !cmd.empty() ? resolveCommand(cmd[0]) : std::string();
            std::vector<const char*> args;
            if (!cmd.empty())
            {
                args.push_back(command.c_str());
            }
            for (size_t i = 1; i < cmd.size(); ++i)
            {
                args.push_back(cmd[i].c_str());
            }
            args.push_back(nullptr);
            int r = 0;
            {
                std::unique_lock<std::mutex> lock(createMutex());
#if !defined(_WIN32)
                // A process that exits early leaves its end of the pipe
                // closed, and writing to a pipe nobody is reading raises
                // SIGPIPE, whose default is to kill the process where it
                // stands. DJV died without a word whenever ffmpeg refused
                // what it was given -- an export at a size the encoder
                // cannot take, for one (DJV #897).
                //
                // Ignored for the process, which is the only place this can
                // be set: the write then fails instead, and the writers here
                // already report that with whatever the process said on its
                // way out. Done beside the creation so it is in force before
                // there is anything to write to.
                static std::once_flag sigPipeInit;
                std::call_once(
                    sigPipeInit,
                    []
                    {
                        std::signal(SIGPIPE, SIG_IGN);
                    });
#endif // _WIN32
                r = subprocess_create(
                    args.data(),
                    subprocess_option_inherit_environment |
                    subprocess_option_search_user_path |
                    subprocess_option_enable_async |
                    subprocess_option_no_window,
                    &p.subprocess);
            }
            if (r != 0)
            {
                throw CommandError(ftk::Format("Cannot run command: \"{0}\"").
                    arg(ftk::join(cmd, ' ')));
            }

            p.errorsThread = std::thread(
                [this]
                {
                    FTK_P();
                    ftk::setCurrentThreadName("tl:ffcmd-errors");
                    // Only the end is kept: that is where an error is.
                    const size_t errorsMax = 64 * 1024;
                    const size_t chunkSize = 1024;
                    std::string chunk(chunkSize, 0);
                    size_t size = 0;
                    do
                    {
                        size = subprocess_read_stderr(&p.subprocess, chunk.data(), chunkSize);
                        if (size > 0)
                        {
                            std::lock_guard<std::mutex> lock(p.errorsMutex);
                            p.errors.append(chunk.data(), size);
                            if (p.errors.size() > errorsMax)
                            {
                                p.errors.erase(0, p.errors.size() - errorsMax);
                            }
                        }
                    } while (size > 0);
                });
        }

        Pipe::~Pipe()
        {
            FTK_P();
            if (p.joined)
            {
                // finish() already reaped the child; there is nothing left
                // to wait for.
                if (p.errorsThread.joinable())
                {
                    p.errorsThread.join();
                }
                subprocess_destroy(&p.subprocess);
                return;
            }
            // Reap the child without risking a hang or a stray signal.
            //
            // subprocess_destroy() never waitpid()s on POSIX, so on its own it
            // leaks a zombie. subprocess_join() reaps, but its waitpid() blocks
            // until the child exits -- and a child does not reliably exit just
            // because we closed its stdout (a stalled input, a slow flush), so
            // joining unconditionally can hang teardown.
            //
            // So: if the child is still running, kill it first, which makes the
            // join immediate. The subprocess_alive() check both reaps a child
            // that already exited and guards the terminate: once a child has
            // been reaped its pid is 0, and subprocess_terminate() would then
            // become kill(0, SIGKILL), signalling our entire process group. We
            // only terminate while the child is genuinely alive (a valid pid).
            // This is a read-only decode, so killing ffmpeg cannot corrupt any
            // output.
            if (0 != subprocess_alive(&p.subprocess))
            {
                subprocess_terminate(&p.subprocess);
            }
            subprocess_join(&p.subprocess, nullptr);
            // The process is gone, so its standard error has ended and the
            // thread reading it returns.
            if (p.errorsThread.joinable())
            {
                p.errorsThread.join();
            }
            subprocess_destroy(&p.subprocess);
        }

        bool Pipe::write(const uint8_t* data, size_t size)
        {
            FTK_P();
            FILE* f = subprocess_stdin(&p.subprocess);
            if (!f)
            {
                return false;
            }
            return fwrite(data, 1, size, f) == size;
        }

        int Pipe::finish()
        {
            FTK_P();
            if (p.joined)
            {
                return 0;
            }
            // Joining closes the process's standard input, which is what
            // tells it the stream is over; it then finalizes its output and
            // exits, and the join returns its exit code.
            int code = -1;
            subprocess_join(&p.subprocess, &code);
            p.joined = true;
            if (p.errorsThread.joinable())
            {
                p.errorsThread.join();
            }
            return code;
        }

        std::string Pipe::readAllErrors()
        {
            FTK_P();
            // All of it once the process has exited; a process still running
            // has only written so much.
            if (p.errorsThread.joinable() &&
                (p.joined || 0 == subprocess_alive(&p.subprocess)))
            {
                p.errorsThread.join();
            }
            std::lock_guard<std::mutex> lock(p.errorsMutex);
            return p.errors;
        }

        size_t Pipe::read(uint8_t* data, size_t size)
        {
            FTK_P();
            // Read until the buffer is full or the process closes its stdout.
            // With subprocess_option_enable_async a return of 0 means the
            // process has finished (true EOF), so a short result here signals
            // end-of-stream or a decode error -- the caller checks for it. Note
            // we do NOT precheck subprocess_alive: the process can exit with its
            // output still buffered in the pipe, and refusing to read it would
            // discard valid data.
            size_t out = 0;
            size_t r = 0;
            do
            {
                r = subprocess_read_stdout(
                    &p.subprocess,
                    reinterpret_cast<char*>(data + out),
                    size - out);
                out += r;
            } while (out < size && r > 0);
            return out;
        }

        std::string Pipe::readAll()
        {
            FTK_P();
            // Read until EOF; see the note in read() on why we do not precheck
            // subprocess_alive (a fast process can exit with its output still
            // buffered, and the precheck would throw it away).
            std::string out;
            size_t size = 0;
            do
            {
                const size_t chunkSize = 1024;
                std::string chunk(chunkSize, 0);
                size = subprocess_read_stdout(&p.subprocess, chunk.data(), chunkSize);
                chunk.resize(size);
                out.insert(out.end(), chunk.begin(), chunk.end());
            }
            while (size > 0);
            return out;
        }

        std::string getVersion(
            const IOOptions& ioOptions,
            const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            std::string out;
            try
            {
                const Options options(ioOptions);
                std::vector<std::string> cmd;
                cmd.push_back(options.ffmpegPath);
                cmd.push_back("-v");
                cmd.push_back("quiet");
                cmd.push_back("-version");
                const auto text = ftk::split(Pipe(cmd).readAll(), '\n');
                if (!text.empty())
                {
                    const auto words = ftk::split(text[0], ' ');
                    if (words.size() >= 3)
                    {
                        out = words[2];
                    }
                }
            }
            catch (const std::exception& e)
            {
                // No ffmpeg to ask, which is not an error in itself, nor
                // worth a warning each time the application starts: it is
                // only wanted for what the library cannot decode.
                if (logSystem)
                {
                    logSystem->print("tl::ffmpeg_cmd", e.what());
                }
            }
            return out;
        }

        std::vector<std::string> getEncoders(
            const IOOptions& ioOptions,
            const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            static std::mutex mutex;
            static std::map<std::string, std::vector<std::string> > found;
            const Options options(ioOptions);
            {
                std::unique_lock<std::mutex> lock(mutex);
                const auto i = found.find(options.ffmpegPath);
                if (i != found.end())
                {
                    return i->second;
                }
            }
            std::vector<std::string> out;
            try
            {
                std::vector<std::string> cmd;
                cmd.push_back(options.ffmpegPath);
                cmd.push_back("-v");
                cmd.push_back("quiet");
                cmd.push_back("-hide_banner");
                cmd.push_back("-encoders");
                // A legend first, ending in a row of dashes; then a line for
                // each encoder, its flags and then its name.
                bool listed = false;
                for (const auto& line : ftk::splitLines(Pipe(cmd).readAll()))
                {
                    const auto words = ftk::split(line, ' ');
                    if (!listed)
                    {
                        listed = !words.empty() && "------" == words[0];
                    }
                    else if (words.size() >= 2)
                    {
                        out.push_back(words[1]);
                    }
                }
            }
            catch (const std::exception& e)
            {
                // As for the version: no ffmpeg is not an error.
                if (logSystem)
                {
                    logSystem->print("tl::ffmpeg_cmd", e.what());
                }
            }
            if (!out.empty())
            {
                std::unique_lock<std::mutex> lock(mutex);
                found[options.ffmpegPath] = out;
            }
            return out;
        }

        std::vector<std::string> getFilters(
            const IOOptions& ioOptions,
            const std::shared_ptr<ftk::LogSystem>& logSystem)
        {
            static std::mutex mutex;
            static std::map<std::string, std::vector<std::string> > found;
            const Options options(ioOptions);
            {
                std::unique_lock<std::mutex> lock(mutex);
                const auto i = found.find(options.ffmpegPath);
                if (i != found.end())
                {
                    return i->second;
                }
            }
            std::vector<std::string> out;
            try
            {
                std::vector<std::string> cmd;
                cmd.push_back(options.ffmpegPath);
                cmd.push_back("-v");
                cmd.push_back("quiet");
                cmd.push_back("-hide_banner");
                cmd.push_back("-filters");
                // A legend first; then a line for each filter: its flags,
                // its name, and what it takes and gives, "V->V".
                for (const auto& line : ftk::splitLines(Pipe(cmd).readAll()))
                {
                    const auto words = ftk::split(line, ' ');
                    if (words.size() >= 3 && words[2].find("->") != std::string::npos)
                    {
                        out.push_back(words[1]);
                    }
                }
            }
            catch (const std::exception& e)
            {
                // As for the version: no ffmpeg is not an error.
                if (logSystem)
                {
                    logSystem->print("tl::ffmpeg_cmd", e.what());
                }
            }
            if (!out.empty())
            {
                std::unique_lock<std::mutex> lock(mutex);
                found[options.ffmpegPath] = out;
            }
            return out;
        }

        void to_json(nlohmann::json& json, const Options& value)
        {
            json["FFprobe"] = value.ffprobePath;
            json["FFmpeg"] = value.ffmpegPath;
        }

        void from_json(const nlohmann::json& json, Options& value)
        {
            json.at("FFprobe").get_to(value.ffprobePath);
            json.at("FFmpeg").get_to(value.ffmpegPath);
        }
    }
}
