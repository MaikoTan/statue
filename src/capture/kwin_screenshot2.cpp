#include "capture/kwin_screenshot2.hpp"

#include "util/pixel_format.hpp"

#include <giomm/dbusconnection.h>
#include <giomm/unixfdlist.h>
#include <glibmm/variant.h>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <stdexcept>
#include <thread>
#include <unistd.h>
#include <vector>

namespace statue::capture {

CapturedImage KWinScreenShot2Backend::capture_workspace(bool include_cursor) {
    int fds[2]{-1, -1};
    if (pipe2(fds, O_CLOEXEC) != 0) {
        throw std::runtime_error(std::string("pipe2 failed: ") + std::strerror(errno));
    }
    const int r_fd = fds[0];
    const int w_fd = fds[1];

    std::vector<std::uint8_t> raw_bytes;
    std::exception_ptr read_error;

    // 必须在 D-Bus 调用前启动异步读取线程，防止 >64KiB 像素流写满管道导致死锁
    std::thread reader_thread([r_fd, &raw_bytes, &read_error]() {
        try {
            std::uint8_t buf[65536];
            while (true) {
                const ssize_t n = ::read(r_fd, buf, sizeof(buf));
                if (n > 0) {
                    raw_bytes.insert(raw_bytes.end(), buf, buf + n);
                } else if (n == 0) {
                    break;
                } else if (errno != EINTR) {
                    throw std::runtime_error(std::string("pipe read failed: ") + std::strerror(errno));
                }
            }
        } catch (...) {
            read_error = std::current_exception();
        }
        ::close(r_fd);
    });

    Glib::RefPtr<Gio::DBus::Connection> bus;
    Glib::VariantContainerBase reply;
    try {
        bus = Gio::DBus::Connection::get_sync(Gio::DBus::BusType::SESSION);

        auto fd_list = Gio::UnixFDList::create();
        const int fd_idx = fd_list->append(w_fd);
        // append 已 dup 该描述符，立即关闭本地写端，确保对端关闭后读端能收到 EOF
        ::close(w_fd);

        std::map<Glib::ustring, Glib::VariantBase> options;
        options["native-resolution"] = Glib::Variant<bool>::create(true);
        options["include-cursor"] = Glib::Variant<bool>::create(include_cursor);
        options["hide-caller-windows"] = Glib::Variant<bool>::create(true);

        auto opts_var = Glib::Variant<std::map<Glib::ustring, Glib::VariantBase>>::create(options);
        auto handle_var = Glib::wrap(g_variant_new_handle(fd_idx), false);
        auto params = Glib::VariantContainerBase::create_tuple({opts_var, handle_var});

        Glib::RefPtr<Gio::UnixFDList> out_fd_list;
        reply = bus->call_sync(
            "/org/kde/KWin/ScreenShot2",
            "org.kde.KWin.ScreenShot2",
            "CaptureWorkspace",
            params,
            Glib::RefPtr<Gio::Cancellable>{},
            fd_list,
            out_fd_list,
            "org.kde.KWin",
            10000);
    } catch (...) {
        ::close(w_fd);
        if (reader_thread.joinable()) {
            reader_thread.join();
        }
        throw;
    }

    reader_thread.join();
    if (read_error) {
        std::rethrow_exception(read_error);
    }

    auto result_var = reply.get_child(0);
    auto result_map =
        Glib::VariantBase::cast_dynamic<Glib::Variant<std::map<Glib::ustring, Glib::VariantBase>>>(
            result_var)
            .get();

    auto get_u32 = [&result_map](const char* key) -> std::uint32_t {
        auto it = result_map.find(key);
        if (it == result_map.end()) {
            throw std::runtime_error(std::string("Missing ScreenShot2 result field: ") + key);
        }
        return Glib::VariantBase::cast_dynamic<Glib::Variant<guint32>>(it->second).get();
    };

    const int width = static_cast<int>(get_u32("width"));
    const int height = static_cast<int>(get_u32("height"));
    const int stride = static_cast<int>(get_u32("stride"));
    const std::uint32_t format = get_u32("format");

    double scale = 1.0;
    if (auto it = result_map.find("scale"); it != result_map.end()) {
        scale = Glib::VariantBase::cast_dynamic<Glib::Variant<double>>(it->second).get();
    }

    const std::size_t expected_min = static_cast<std::size_t>(stride) * height;
    if (raw_bytes.size() < expected_min) {
        throw std::runtime_error("Incomplete pixel stream from KWin ScreenShot2");
    }

    CapturedImage img;
    img.width = width;
    img.height = height;
    img.scale = scale;
    img.argb32_data = util::convert_to_cairo_argb32(
        raw_bytes.data(), width, height, stride, format);
    return img;
}

}  // namespace statue::capture
