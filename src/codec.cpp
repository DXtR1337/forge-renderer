// SPDX-License-Identifier: MIT
#include "film.hpp"
#include <algorithm>
#include <fstream>
#include <cstdlib>
#include <mutex>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace forge::film {
using std::runtime_error;

namespace {
#ifdef _WIN32
struct Handle {
    HANDLE value = nullptr;
    void reset() {
        if (value && value != INVALID_HANDLE_VALUE)
            CloseHandle(value);
        value = nullptr;
    }
    ~Handle() { reset(); }
};
std::wstring quote(const std::wstring& word) {
    std::wstring result = L"\"";
    size_t slash = 0;
    for (wchar_t c : word) {
        if (c == L'\\')
            ++slash;
        else {
            result.append(c == L'"' ? 2 * slash + 1 : slash, L'\\');
            result += c;
            slash = 0;
        }
    }
    return result.append(slash * 2, L'\\') + L'"';
}
fs::path ffmpeg() {
    // Search absolute PATH entries only. Never probe the shot's directory implicitly.
    std::wstring path(32768, 0);
    DWORD n = GetEnvironmentVariableW(L"PATH", path.data(), DWORD(path.size()));
    if (n && n < path.size()) {
        path.resize(n);
        std::wistringstream paths(path);
        for (std::wstring dir; std::getline(paths, dir, L';');) {
            if (dir.size() >= 2 && dir.front() == L'"' && dir.back() == L'"')
                dir = dir.substr(1, dir.size() - 2);
            auto program = fs::path(dir) / L"ffmpeg.exe";
            std::error_code e;
            if (program.is_absolute() && fs::is_regular_file(program, e))
                return program;
        }
    }
    throw runtime_error("Install FFmpeg with libx264 on PATH, or use preview");
}
#else
fs::path ffmpeg() {
    const char* path = std::getenv("PATH");
    std::istringstream paths(path ? path : "");
    for (string dir; std::getline(paths, dir, ':');) {
        fs::path p = fs::path(dir) / "ffmpeg";
        std::error_code e;
        if (p.is_absolute() && fs::is_regular_file(p, e) && access(p.c_str(), X_OK) == 0)
            return p;
    }
    throw runtime_error("Install FFmpeg with libx264 on PATH, or use preview");
}
#endif
} // namespace

// Stream bytes to a child with fixed arguments. No shell, no user-supplied flags.
// The first pass produces independently reusable access units. The second just
// timestamps and copies them into one MP4, optionally adding the soundtrack.
struct Encoder::Impl {
#ifdef _WIN32
    Handle child, sink, answer;
#else
    pid_t pid = -1;
    int sink = -1, answer = -1;
#endif
    bool running = false;
    // With `listen` the output of the child comes back through receive().
    explicit Impl(const std::vector<string>& args, bool listen = false) {
        // Children that start at the same time must not get the pipes of each other: a pipe ends only when
        // nobody holds it any more, and two decoders would wait for each other for ever.
        static std::mutex one;
        const std::lock_guard<std::mutex> lock(one);
#ifdef _WIN32
        auto exe = ffmpeg();
        auto command = quote(exe.wstring());
        for (const auto& a : args)
            command += L" " + quote(fs::u8path(a).wstring());
        SECURITY_ATTRIBUTES sa{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
        Handle source, err;
        if (!CreatePipe(&source.value, &sink.value, &sa, 0) ||
            !SetHandleInformation(sink.value, HANDLE_FLAG_INHERIT, 0))
            throw runtime_error("Cannot initialize the FFmpeg pipe");
        HANDLE self = GetCurrentProcess();
        if (!DuplicateHandle(self, GetStdHandle(STD_ERROR_HANDLE), self, &err.value, 0, TRUE,
                             DUPLICATE_SAME_ACCESS))
            err.value = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
        Handle out;
        if (listen && (!CreatePipe(&answer.value, &out.value, &sa, 0) ||
                       !SetHandleInformation(answer.value, HANDLE_FLAG_INHERIT, 0)))
            throw runtime_error("Cannot initialize the FFmpeg pipe");
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = source.value;
        startup.hStdError = err.value;
        startup.hStdOutput = listen ? out.value : err.value;
        PROCESS_INFORMATION proc{};
        if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                            nullptr, &startup, &proc))
            throw runtime_error("Could not start FFmpeg");
        CloseHandle(proc.hThread);
        child.value = proc.hProcess;
#else
        auto exe = ffmpeg();
        std::vector<char*> argv{const_cast<char*>(exe.c_str())};
        for (const auto& a : args)
            argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);
        int ends[2], back[2]{-1, -1};
        if (pipe(ends))
            throw runtime_error("Cannot initialize the FFmpeg pipe");
        if (listen && pipe(back)) {
            ::close(ends[0]);
            ::close(ends[1]);
            throw runtime_error("Cannot initialize the FFmpeg pipe");
        }
        for (int end : {ends[1], back[0]})
            if (end >= 0)
                fcntl(end, F_SETFD, FD_CLOEXEC);
        posix_spawn_file_actions_t actions;
        int ec = posix_spawn_file_actions_init(&actions);
        if (!ec) {
            ec = posix_spawn_file_actions_adddup2(&actions, ends[0], STDIN_FILENO);
            if (!ec && ends[0] != STDIN_FILENO)
                ec = posix_spawn_file_actions_addclose(&actions, ends[0]);
            if (!ec)
                ec = posix_spawn_file_actions_addclose(&actions, ends[1]);
            if (!ec && listen) {
                ec = posix_spawn_file_actions_adddup2(&actions, back[1], STDOUT_FILENO);
                for (int end : back)
                    if (!ec && end != STDOUT_FILENO)
                        ec = posix_spawn_file_actions_addclose(&actions, end);
            }
            if (!ec)
                ec = posix_spawn(&pid, exe.c_str(), &actions, nullptr, argv.data(), environ);
            posix_spawn_file_actions_destroy(&actions);
        }
        ::close(ends[0]);
        if (listen)
            ::close(back[1]);
        if (ec) {
            ::close(ends[1]);
            if (listen)
                ::close(back[0]);
            throw runtime_error("Could not start FFmpeg");
        }
        std::signal(SIGPIPE, SIG_IGN);
        sink = ends[1];
        answer = back[0];
#endif
        running = true;
    }
    // Close the input and take everything the child has to say.
    Bytes receive() {
        Bytes all;
#ifdef _WIN32
        sink.reset();
        for (DWORD n = 0;;) {
            const size_t size = all.size();
            all.resize(size + (1 << 20));
            if (!ReadFile(answer.value, all.data() + size, 1 << 20, &n, nullptr))
                n = 0;
            all.resize(size + n);
            if (!n)
                return all;
        }
#else
        ::close(sink);
        sink = -1;
        for (;;) {
            const size_t size = all.size();
            all.resize(size + (1 << 20));
            const auto n = ::read(answer, all.data() + size, 1 << 20);
            all.resize(size + size_t(std::max<decltype(n + 0)>(n, 0)));
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0)
                return all;
        }
#endif
    }
    int finish() {
        if (!running)
            return 0;
        running = false;
#ifdef _WIN32
        sink.reset();
        answer.reset();
        DWORD result = 1;
        if (WaitForSingleObject(child.value, INFINITE) == WAIT_OBJECT_0)
            GetExitCodeProcess(child.value, &result);
        child.reset();
        return int(result);
#else
        if (sink >= 0)
            ::close(sink);
        if (answer >= 0)
            ::close(answer);
        int result = 0;
        pid_t ended;
        do {
            ended = waitpid(pid, &result, 0);
        } while (ended < 0 && errno == EINTR);
        return ended == pid && WIFEXITED(result) ? WEXITSTATUS(result) : 1;
#endif
    }
    ~Impl() { finish(); }
};

void Encoder::preflight() {
    (void)ffmpeg();
}

Encoder::Encoder() = default;
void Encoder::decodeMark(const Bytes& png, const fs::path& rgba) {
    // The operator provided one bounded PNG, not a URL, a filename pattern or a filter.
    // Decode the exact bytes that identified this cache variant, once per cold export.
    Encoder picture;
    picture.p = std::make_unique<Impl>(std::vector<string>{"-hide_banner",
                                                           "-loglevel",
                                                           "error",
                                                           "-xerror",
                                                           "-nostdin",
                                                           "-n",
                                                           "-protocol_whitelist",
                                                           "pipe",
                                                           "-f",
                                                           "image2pipe",
                                                           "-c:v",
                                                           "png",
                                                           "-threads",
                                                           "1",
                                                           "-noautorotate",
                                                           "-i",
                                                           "pipe:0",
                                                           "-map",
                                                           "0:v:0",
                                                           "-an",
                                                           "-frames:v",
                                                           "1",
                                                           "-threads",
                                                           "1",
                                                           "-pix_fmt",
                                                           "rgba",
                                                           "-f",
                                                           "rawvideo",
                                                           fs::absolute(rgba).u8string()});
    picture.push(png);
    picture.close();
}

Picture decodePicture(const Bytes& file) {
    // Only bytes reach the child: no names, no filters. It answers with a PAM image, which says its size.
    Encoder picture;
    picture.p = std::make_unique<Encoder::Impl>(
        std::vector<string>{"-hide_banner", "-loglevel", "error",      "-xerror",  "-protocol_whitelist",
                            "pipe",         "-f",        "image2pipe", "-threads", "1",
                            "-i",           "pipe:0",    "-map",       "0:v:0",    "-an",
                            "-frames:v",    "1",         "-threads",   "1",        "-pix_fmt",
                            "rgba",         "-c:v",      "pam",        "-f",       "image2pipe",
                            "pipe:1"},
        true);
    picture.push(file);
    const Bytes pam = picture.p->receive();
    picture.close();
    Picture p;
    const char mark[] = "ENDHDR\n";
    const auto end = std::search(pam.begin(), pam.end(), mark, mark + 7);
    std::istringstream head(string(pam.begin(), end));
    string word;
    int depth = 0, most = 0;
    for (head >> word; head >> word;) {
        if (word == "WIDTH")
            head >> p.width;
        else if (word == "HEIGHT")
            head >> p.height;
        else if (word == "DEPTH")
            head >> depth;
        else if (word == "MAXVAL")
            head >> most;
    }
    if (end == pam.end() || p.width < 1 || p.height < 1 || p.width > 32768 || p.height > 32768 ||
        depth != 4 || most != 255 || size_t(pam.end() - end) != 7 + size_t(p.width) * size_t(p.height) * 4)
        throw runtime_error("FFmpeg could not decode a picture");
    p.rgba.assign(end + 7, pam.end());
    return p;
}

Encoder::Encoder(const fs::path& out, int w, int h, int fps, const fs::path& audio, int start, int frames,
                 bool nvenc) {
    std::vector<string> args{"-hide_banner", "-loglevel", "error", "-nostdin", "-n"};
    string rate = std::to_string(fps);
    if (w && nvenc) {
        // Keep a self-contained key frame for every cache entry, just like
        // the software route. The muxer can reorder or trim without encoding.
        args.insert(args.end(), {"-f",
                                 "rawvideo",
                                 "-pixel_format",
                                 "nv12",
                                 "-video_size",
                                 std::to_string(w) + "x" + std::to_string(h),
                                 "-framerate",
                                 rate,
                                 "-color_range",
                                 "tv",
                                 "-colorspace",
                                 "bt709",
                                 "-color_trc",
                                 "bt709",
                                 "-color_primaries",
                                 "bt709",
                                 "-chroma_sample_location",
                                 "center",
                                 "-i",
                                 "pipe:0",
                                 "-an",
                                 "-c:v",
                                 "h264_nvenc",
                                 "-preset",
                                 "p4",
                                 "-tune",
                                 "hq",
                                 "-rc",
                                 "constqp",
                                 "-qp",
                                 "16",
                                 "-g",
                                 "2",
                                 "-bf",
                                 "0",
                                 "-aud",
                                 "1",
                                 "-forced-idr",
                                 "1",
                                 "-force_key_frames",
                                 "expr:gte(n,0)",
                                 "-zerolatency",
                                 "1",
                                 "-pix_fmt",
                                 "nv12",
                                 "-colorspace",
                                 "bt709",
                                 "-color_trc",
                                 "bt709",
                                 "-color_primaries",
                                 "bt709",
                                 "-color_range",
                                 "tv",
                                 "-chroma_sample_location",
                                 "center",
                                 "-bsf:v",
                                 "h264_metadata=colour_primaries=1:transfer_characteristics=1:matrix_"
                                 "coefficients=1:video_full_range_flag=0:chroma_sample_loc_type=1",
                                 "-f",
                                 "h264"});
    } else if (w != 0) {
        args.insert(args.end(), {"-f",
                                 "rawvideo",
                                 "-pixel_format",
                                 "rgba",
                                 "-video_size",
                                 std::to_string(w) + "x" + std::to_string(h),
                                 "-framerate",
                                 rate,
                                 "-i",
                                 "pipe:0",
                                 "-an",
                                 "-vf",
                                 "scale=out_color_matrix=bt709:out_range=tv",
                                 "-pix_fmt",
                                 "yuv420p",
                                 "-colorspace",
                                 "bt709",
                                 "-color_trc",
                                 "bt709",
                                 "-color_primaries",
                                 "bt709",
                                 "-color_range",
                                 "tv",
                                 "-c:v",
                                 "libx264",
                                 "-preset",
                                 "fast",
                                 "-tune",
                                 "zerolatency",
                                 "-threads",
                                 "2",
                                 "-qp",
                                 "16",
                                 "-g",
                                 "1",
                                 "-bf",
                                 "0",
                                 "-x264-params",
                                 "aud=1:repeat-headers=1:stitchable=1",
                                 "-f",
                                 "h264"});
    } else {
        args.insert(args.end(), {"-f", "h264", "-r", rate, "-i", "pipe:0"});
        if (!audio.empty()) {
            // Derive both endpoints from the global clock so adjacent excerpts also line up at 29 fps.
            auto tick = [&](int i) { return (U64(i) * 48000 + fps / 2) / fps; };
            auto begin = tick(start), end = tick(start + frames);
            auto filter = "aresample=48000,atrim=start_sample=" + std::to_string(begin) +
                          ":end_sample=" + std::to_string(end) +
                          ",apad=whole_len=" + std::to_string(end - begin) + ",asetpts=N/SR/TB";
            args.insert(args.end(),
                        {"-protocol_whitelist", "file", "-i", fs::absolute(audio).u8string(), "-map", "0:v:0",
                         "-map", "1:a:0", "-af", filter, "-c:a", "aac", "-b:a", "256k", "-ar", "48000"});
        }
        args.insert(args.end(),
                    {"-map_metadata", "-1", "-c:v", "copy", "-movflags", "+faststart", "-f", "mp4"});
    }
    args.push_back(fs::absolute(out).u8string());
    p = std::make_unique<Impl>(args);
}
void Encoder::push(const Bytes& data) {
    if (!p->running)
        throw runtime_error("The video pipe is already closed");
    for (size_t i = 0; i < data.size();) {
        size_t n = std::min<size_t>(data.size() - i, 1 << 20);
#ifdef _WIN32
        DWORD sent = 0;
        bool ok = WriteFile(p->sink.value, data.data() + i, DWORD(n), &sent, nullptr) && sent;
#else
        auto sent = ::write(p->sink, data.data() + i, n);
        if (sent < 0 && errno == EINTR)
            continue;
        bool ok = sent > 0;
#endif
        if (!ok)
            throw runtime_error("FFmpeg closed its input. Check codec availability and disk space");
        i += size_t(sent);
    }
}
void Encoder::close() {
    if (p->finish())
        throw runtime_error("FFmpeg failed. Check the selected encoder, audio and disk space");
}
Encoder::~Encoder() = default;

std::vector<Bytes> packets(const fs::path& file, size_t count) {
    auto size = fs::file_size(file);
    if (size == 0 || size > (512ull << 20))
        throw runtime_error("Invalid encoded block size");
    std::ifstream input(file, std::ios::binary);
    Bytes buf(static_cast<size_t>(size));
    if (!input.read(reinterpret_cast<char*>(buf.data()), std::streamsize(size)))
        throw runtime_error("Short encoded block");
    std::vector<Bytes> out;
    size_t start = 0;
    bool sps = false, pps = false, aud = false, idr = false;
    auto save = [&](size_t end) {
        if (!(sps && pps && aud && idr) || end <= start || out.size() >= count)
            throw runtime_error("Frame is not an independent H.264 access unit");
        out.emplace_back(buf.begin() + start, buf.begin() + end);
        start = end;
        sps = pps = aud = idr = false;
    };
    for (size_t i = 0; i + 3 < buf.size(); ++i) {
        if (buf[i] || buf[i + 1] || buf[i + 2] != 1)
            continue;
        auto at = i && !buf[i - 1] ? i - 1 : i;
        int kind = buf[i + 3] & 31;
        if (kind == 9) {
            if (aud)
                save(at);
            aud = true;
        }
        sps |= kind == 7;
        pps |= kind == 8;
        idr |= kind == 5;
        if (kind == 1)
            throw runtime_error("Unexpected predicted frame");
        i += 2;
    }
    save(buf.size());
    if (out.size() != count)
        throw runtime_error("Missing encoded frames");
    return out;
}
} // namespace forge::film
