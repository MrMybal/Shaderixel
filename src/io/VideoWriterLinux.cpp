#include "io/VideoWriter.h"
#include <spawn.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <cerrno>
#include <cstring>

extern char **environ;
namespace sx {
struct VideoWriter::Impl {
    int fd = -1;
    pid_t pid = 0;
    u32 w = 0, h = 0;
    bool ok = true;
};
bool VideoWriter::Open(const std::string &path, u32 width, u32 height, u32 fps, std::string *error) {
    Close();
    width &= ~1u;
    height &= ~1u;
    if (!width || !height || !fps)
        return false;
    std::vector<std::string> args = {"ffmpeg",
                                     "-nostdin",
                                     "-loglevel",
                                     "error",
                                     "-y",
                                     "-f",
                                     "rawvideo",
                                     "-pixel_format",
                                     "rgba",
                                     "-video_size",
                                     std::to_string(width) + "x" + std::to_string(height),
                                     "-framerate",
                                     std::to_string(fps),
                                     "-i",
                                     "pipe:0",
                                     "-an",
                                     "-c:v",
                                     "libx264",
                                     "-pix_fmt",
                                     "yuv420p",
                                     "-movflags",
                                     "+faststart",
                                     path};
    std::vector<char *> argv;
    for (auto &a : args)
        argv.push_back(a.data());
    argv.push_back(nullptr);
    int fds[2];
    if (pipe2(fds, O_CLOEXEC)) {
        if (error)
            *error = strerror(errno);
        return false;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, fds[0], 0);
    posix_spawn_file_actions_addclose(&actions, fds[0]);
    posix_spawn_file_actions_addclose(&actions, fds[1]);
    pid_t pid;
    int e = posix_spawnp(&pid, "ffmpeg", &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(fds[0]);
    if (e) {
        close(fds[1]);
        if (error)
            *error = "Install ffmpeg with the libx264 encoder to export MP4: " + std::string(strerror(e));
        return false;
    }
    impl = new Impl{fds[1], pid, width, height, true};
    return true;
}
bool VideoWriter::Write(const u8 *rgba, u32 w, u32 h) {
    if (!impl || !rgba)
        return false;
    std::vector<u8> row(size_t(impl->w) * 4, 0);
    for (u32 y = 0; y < impl->h; ++y) {
        std::fill(row.begin(), row.end(), 0);
        if (y < h)
            memcpy(row.data(), rgba + size_t(y) * w * 4, size_t(std::min(w, impl->w)) * 4);
        size_t offset = 0;
        while (offset < row.size()) {
            auto n = write(impl->fd, row.data() + offset, row.size() - offset);
            if (n < 0 && errno == EINTR)
                continue;
            if (n <= 0) {
                impl->ok = false;
                return false;
            }
            offset += n;
        }
    }
    return true;
}
bool VideoWriter::Close() {
    if (!impl)
        return true;
    auto p = impl;
    impl = nullptr;
    close(p->fd);
    int status = 0;
    pid_t r;
    do {
        r = waitpid(p->pid, &status, 0);
    } while (r < 0 && errno == EINTR);
    bool ok = p->ok && r == p->pid && WIFEXITED(status) && WEXITSTATUS(status) == 0;
    delete p;
    return ok;
}
} // namespace sx
