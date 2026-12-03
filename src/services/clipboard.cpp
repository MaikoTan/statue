#include "services/clipboard.hpp"

#include <cairo.h>
#include <glibmm/spawn.h>

#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <sys/wait.h>
#include <unistd.h>

namespace statue::services {

namespace {

// 通过 pipe 向外部命令 stdin 写入数据并等待退出码
bool run_pipe_stdin(const char* prog, const char* const argv[], const std::uint8_t* data, std::size_t size) {
    int fds[2]{-1, -1};
    if (::pipe(fds) != 0) {
        return false;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(fds[0]);
        ::close(fds[1]);
        return false;
    }

    if (pid == 0) {
        ::dup2(fds[0], STDIN_FILENO);
        ::close(fds[0]);
        ::close(fds[1]);
        ::execvp(prog, const_cast<char* const*>(argv));
        _exit(127);
    }

    ::close(fds[0]);
    std::size_t offset = 0;
    while (offset < size) {
        const ssize_t n = ::write(fds[1], data + offset, size - offset);
        if (n > 0) {
            offset += static_cast<std::size_t>(n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
    ::close(fds[1]);

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

}  // namespace

std::vector<std::uint8_t> encode_surface_to_png(const Cairo::RefPtr<Cairo::ImageSurface>& surface) {
    if (!surface) {
        throw std::invalid_argument("Cannot encode null Cairo surface");
    }

    std::vector<std::uint8_t> out;
    surface->write_to_png_stream([&out](const unsigned char* data, unsigned int length) -> Cairo::ErrorStatus {
        out.insert(out.end(), data, data + length);
        return CAIRO_STATUS_SUCCESS;
    });
    return out;
}

Cairo::RefPtr<Cairo::ImageSurface> decode_png_to_surface(const std::vector<std::uint8_t>& png_bytes) {
    if (png_bytes.empty()) {
        return {};
    }

    struct ReadState {
        const std::uint8_t* data;
        std::size_t size;
        std::size_t offset;
    } state{png_bytes.data(), png_bytes.size(), 0};

    cairo_surface_t* raw = cairo_image_surface_create_from_png_stream(
        [](void* closure, unsigned char* data, unsigned int length) -> cairo_status_t {
            auto* s = static_cast<ReadState*>(closure);
            if (s->offset + length > s->size) {
                return CAIRO_STATUS_READ_ERROR;
            }
            std::memcpy(data, s->data + s->offset, length);
            s->offset += length;
            return CAIRO_STATUS_SUCCESS;
        },
        &state);

    if (!raw || cairo_surface_status(raw) != CAIRO_STATUS_SUCCESS) {
        if (raw) {
            cairo_surface_destroy(raw);
        }
        return {};
    }
    return Cairo::make_refptr_for_instance<Cairo::ImageSurface>(new Cairo::ImageSurface(raw, true));
}

bool copy_png_to_clipboard(const std::vector<std::uint8_t>& png_bytes) {
    if (png_bytes.empty()) {
        return false;
    }
    const char* const argv[] = {"wl-copy", "--type", "image/png", nullptr};
    return run_pipe_stdin("wl-copy", argv, png_bytes.data(), png_bytes.size());
}

bool copy_text_to_clipboard(const std::string& text) {
    const char* const argv[] = {"wl-copy", "--type", "text/plain;charset=utf-8", nullptr};
    return run_pipe_stdin(
        "wl-copy", argv, reinterpret_cast<const std::uint8_t*>(text.data()), text.size());
}

std::optional<std::vector<std::uint8_t>> read_png_from_clipboard() {
    int fds[2]{-1, -1};
    if (::pipe(fds) != 0) {
        return std::nullopt;
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(fds[0]);
        ::close(fds[1]);
        return std::nullopt;
    }

    if (pid == 0) {
        ::dup2(fds[1], STDOUT_FILENO);
        ::close(fds[0]);
        ::close(fds[1]);
        const char* const argv[] = {"wl-paste", "--no-newline", "--type", "image/png", nullptr};
        ::execvp("wl-paste", const_cast<char* const*>(argv));
        _exit(127);
    }

    ::close(fds[1]);
    std::vector<std::uint8_t> out;
    std::uint8_t buf[65536];
    while (true) {
        const ssize_t n = ::read(fds[0], buf, sizeof(buf));
        if (n > 0) {
            out.insert(out.end(), buf, buf + n);
        } else if (n == 0) {
            break;
        } else if (errno != EINTR) {
            break;
        }
    }
    ::close(fds[0]);

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0 || out.empty()) {
        return std::nullopt;
    }
    return out;
}

}  // namespace statue::services
