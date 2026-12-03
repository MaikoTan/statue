#include "app/daemon.hpp"

#include <giomm/dbusownname.h>
#include <glibmm/main.h>

namespace statue::app {

namespace {

constexpr const char* kBusName = "org.statue.Daemon";
constexpr const char* kObjPath = "/org/statue/Daemon";
constexpr const char* kIfaceName = "org.statue.Daemon";

constexpr const char* kIntrospectionXml = R"xml(
<node>
  <interface name="org.statue.Daemon">
    <method name="Capture"/>
    <method name="OcrCapture"/>
    <method name="PinClipboard"/>
    <method name="TogglePins"/>
    <method name="TogglePassthrough"/>
    <method name="CloseAllPins"/>
  </interface>
</node>
)xml";

}  // namespace

DaemonDbusService::DaemonDbusService(DaemonHandlers handlers)
    : handlers_(std::move(handlers)) {
    introspection_ = Gio::DBus::NodeInfo::create_for_xml(kIntrospectionXml);

    owner_id_ = Gio::DBus::own_name(
        Gio::DBus::BusType::SESSION,
        kBusName,
        [this](const Glib::RefPtr<Gio::DBus::Connection>& conn, const Glib::ustring&) {
            reg_id_ = conn->register_object(
                kObjPath,
                introspection_->lookup_interface(kIfaceName),
                [this](const Glib::RefPtr<Gio::DBus::Connection>&,
                       const Glib::ustring&,
                       const Glib::ustring&,
                       const Glib::ustring&,
                       const Glib::ustring& method_name,
                       const Glib::VariantContainerBase&,
                       const Glib::RefPtr<Gio::DBus::MethodInvocation>& invocation) {
                    if (method_name == "Capture" && handlers_.on_capture) {
                        Glib::signal_idle().connect_once(handlers_.on_capture);
                    } else if (method_name == "OcrCapture" && handlers_.on_ocr_capture) {
                        Glib::signal_idle().connect_once(handlers_.on_ocr_capture);
                    } else if (method_name == "PinClipboard" && handlers_.on_pin_clipboard) {
                        Glib::signal_idle().connect_once(handlers_.on_pin_clipboard);
                    } else if (method_name == "TogglePins" && handlers_.on_toggle_pins) {
                        Glib::signal_idle().connect_once(handlers_.on_toggle_pins);
                    } else if (method_name == "TogglePassthrough" && handlers_.on_toggle_passthrough) {
                        Glib::signal_idle().connect_once(handlers_.on_toggle_passthrough);
                    } else if (method_name == "CloseAllPins" && handlers_.on_close_all_pins) {
                        Glib::signal_idle().connect_once(handlers_.on_close_all_pins);
                    }
                    invocation->return_value({});
                },
                {},
                {});
        });
}

DaemonDbusService::~DaemonDbusService() {
    if (reg_id_ != 0) {
        try {
            auto conn = Gio::DBus::Connection::get_sync(Gio::DBus::BusType::SESSION);
            conn->unregister_object(reg_id_);
        } catch (...) {
        }
    }
    if (owner_id_ != 0) {
        Gio::DBus::unown_name(owner_id_);
    }
}

bool try_invoke_daemon(const std::string& method_name) {
    try {
        auto conn = Gio::DBus::Connection::get_sync(Gio::DBus::BusType::SESSION);
        conn->call_sync(
            kObjPath,
            kIfaceName,
            method_name,
            {},
            kBusName,
            2000);
        return true;
    } catch (...) {
        return false;
    }
}

}  // namespace statue::app
