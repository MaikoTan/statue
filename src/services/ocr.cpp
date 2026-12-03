#include "services/ocr.hpp"

#include "services/clipboard.hpp"

#include <cairomm/context.h>

#include <cerrno>
#include <stdexcept>
#include <string>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

namespace statue::services {

namespace {

// 放大 2x 提升小字号截图的 OCR 识别率
Cairo::RefPtr<Cairo::ImageSurface> upscale_for_ocr(const Cairo::RefPtr<Cairo::ImageSurface>& src) {
    const int w = src->get_width() * 2;
    const int h = src->get_height() * 2;
    auto dst = Cairo::ImageSurface::create(Cairo::Surface::Format::ARGB32, w, h);
    auto cr = Cairo::Context::create(dst);
    cr->set_operator(Cairo::Context::Operator::SOURCE);
    cr->scale(2.0, 2.0);
    cr->set_source(src, 0.0, 0.0);
    cr->paint();
    return dst;
}

}  // namespace

std::string recognize_text_ocr(const Cairo::RefPtr<Cairo::ImageSurface>& surface,
                               const std::string& lang) {
    if (!surface || surface->get_width() <= 0 || surface->get_height() <= 0) {
        return {};
    }

    auto scaled = upscale_for_ocr(surface);
    const auto png = encode_surface_to_png(scaled);

    int in_fds[2]{-1, -1};
    int out_fds[2]{-1, -1};
    if (::pipe(in_fds) != 0) {
        throw std::runtime_error("pipe() failed for tesseract stdin");
    }
    if (::pipe(out_fds) != 0) {
        ::close(in_fds[0]);
        ::close(in_fds[1]);
        throw std::runtime_error("pipe() failed for tesseract stdout");
    }

    const pid_t pid = ::fork();
    if (pid < 0) {
        ::close(in_fds[0]);
        ::close(in_fds[1]);
        ::close(out_fds[0]);
        ::close(out_fds[1]);
        throw std::runtime_error("fork() failed for tesseract");
    }

    if (pid == 0) {
        ::dup2(in_fds[0], STDIN_FILENO);
        ::dup2(out_fds[1], STDOUT_FILENO);
        ::close(in_fds[0]);
        ::close(in_fds[1]);
        ::close(out_fds[0]);
        ::close(out_fds[1]);

        const char* const argv[] = {
            "tesseract", "stdin", "stdout", "-l", lang.c_str(), "--psm", "6", nullptr};
        ::execvp("tesseract", const_cast<char* const*>(argv));
        _exit(127);
    }

    ::close(in_fds[0]);
    ::close(out_fds[1]);

    // 写入 PNG 到 stdin（若图像较大且阻塞则应先写后关，tesserect 读完 EOF 才会输出）
    std::size_t offset = 0;
    while (offset < png.size()) {
        const ssize_t n = ::write(in_fds[1], png.data() + offset, png.size() - offset);
        if (n > 0) {
            offset += static_cast<std::size_t>(n);
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else {
            break;
        }
    }
    ::close(in_fds[1]);

    std::string text;
    char buf[4096];
    while (true) {
        const ssize_t n = ::read(out_fds[0], buf, sizeof(buf));
        if (n > 0) {
            text.append(buf, static_cast<std::size_t>(n));
        } else if (n == 0) {
            break;
        } else if (errno != EINTR) {
            break;
        }
    }
    ::close(out_fds[0]);

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (!WIFEXITED(status) || WEXITSTATUS(status) != 0) {
        throw std::runtime_error("tesseract exited with non-zero status");
    }

    while (!text.empty() && (text.back() == '\n' || text.back() == '\r' || text.back() == ' ')) {
        text.pop_back();
    }
    return text;
}

}  // namespace statue::services
