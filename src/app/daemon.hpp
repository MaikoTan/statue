#pragma once

#include <giomm/dbusconnection.h>
#include <giomm/dbusintrospection.h>
#include <gtkmm/application.h>

#include <functional>
#include <string>

namespace statue::app {

struct DaemonHandlers {
    std::function<void()> on_capture;
    std::function<void()> on_ocr_capture;
    std::function<void()> on_pin_clipboard;
    std::function<void()> on_toggle_pins;
    std::function<void()> on_toggle_passthrough;
    std::function<void()> on_close_all_pins;
};

// 注册 org.statue.Daemon 会话 D-Bus 服务，返回 owner_id（进程退出时应 unown_name）
class DaemonDbusService {
public:
    explicit DaemonDbusService(DaemonHandlers handlers);
    ~DaemonDbusService();

    DaemonDbusService(const DaemonDbusService&) = delete;
    DaemonDbusService& operator=(const DaemonDbusService&) = delete;

private:
    DaemonHandlers handlers_;
    guint owner_id_ = 0;
    guint reg_id_ = 0;
    Glib::RefPtr<Gio::DBus::NodeInfo> introspection_;
};

// 若守护进程已在运行，则通过 D-Bus 触发对应方法并返回 true；否则返回 false
bool try_invoke_daemon(const std::string& method_name);

}  // namespace statue::app
