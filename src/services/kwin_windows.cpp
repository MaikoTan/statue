#include "services/kwin_windows.hpp"

#include "plasma-window-management-client-protocol.h"

#include <wayland-client.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <memory>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace statue::services {

namespace {

struct WindowEntry {
    std::string uuid;
    std::string title;
    std::string app_id;
    std::uint32_t state = 0;
    util::RectI geometry{};
    bool has_geometry = false;
    org_kde_plasma_window* handle = nullptr;
};

struct PlasmaState {
    org_kde_plasma_window_management* manager = nullptr;
    std::uint32_t manager_version = 0;
    std::vector<std::unique_ptr<WindowEntry>> windows;
    std::vector<std::string> stacking_uuids;
};

void on_title_changed(void* data, org_kde_plasma_window*, const char* title) {
    auto* w = static_cast<WindowEntry*>(data);
    if (title) {
        w->title = title;
    }
}

void on_app_id_changed(void* data, org_kde_plasma_window*, const char* app_id) {
    auto* w = static_cast<WindowEntry*>(data);
    if (app_id) {
        w->app_id = app_id;
    }
}

void on_state_changed(void* data, org_kde_plasma_window*, uint32_t flags) {
    auto* w = static_cast<WindowEntry*>(data);
    w->state = flags;
}

void on_geometry(void* data, org_kde_plasma_window*, int32_t x, int32_t y, uint32_t width, uint32_t height) {
    auto* w = static_cast<WindowEntry*>(data);
    w->geometry = util::RectI{x, y, static_cast<int>(width), static_cast<int>(height)};
    w->has_geometry = (width > 0 && height > 0);
}

void on_noop_u32(void*, org_kde_plasma_window*, uint32_t) {}
void on_noop_i32(void*, org_kde_plasma_window*, int32_t) {}
void on_noop_str(void*, org_kde_plasma_window*, const char*) {}
void on_noop_void(void*, org_kde_plasma_window*) {}
void on_noop_parent(void*, org_kde_plasma_window*, org_kde_plasma_window*) {}
void on_noop_app_menu(void*, org_kde_plasma_window*, const char*, const char*) {}
void on_noop_rect(void*, org_kde_plasma_window*, int32_t, int32_t, uint32_t, uint32_t) {}

const org_kde_plasma_window_listener kWindowListener = {
    .title_changed = on_title_changed,
    .app_id_changed = on_app_id_changed,
    .state_changed = on_state_changed,
    .virtual_desktop_changed = on_noop_i32,
    .themed_icon_name_changed = on_noop_str,
    .unmapped = on_noop_void,
    .initial_state = on_noop_void,
    .parent_window = on_noop_parent,
    .geometry = on_geometry,
    .icon_changed = on_noop_void,
    .pid_changed = on_noop_u32,
    .virtual_desktop_entered = on_noop_str,
    .virtual_desktop_left = on_noop_str,
    .application_menu = on_noop_app_menu,
    .activity_entered = on_noop_str,
    .activity_left = on_noop_str,
    .resource_name_changed = on_noop_str,
    .client_geometry = on_noop_rect,
    .mapped = on_noop_void,
};

void on_show_desktop_changed(void*, org_kde_plasma_window_management*, uint32_t) {}
void on_window_legacy(void*, org_kde_plasma_window_management*, uint32_t) {}
void on_stacking_order_changed(void*, org_kde_plasma_window_management*, wl_array*) {}

void on_stacking_order_uuid_changed(void* data, org_kde_plasma_window_management*, const char* uuids) {
    auto* st = static_cast<PlasmaState*>(data);
    st->stacking_uuids.clear();
    if (!uuids) {
        return;
    }
    std::stringstream ss(uuids);
    std::string item;
    while (std::getline(ss, item, ';')) {
        if (!item.empty()) {
            st->stacking_uuids.push_back(item);
        }
    }
}

void on_window_with_uuid(void* data,
                         org_kde_plasma_window_management* mgr,
                         uint32_t,
                         const char* uuid) {
    auto* st = static_cast<PlasmaState*>(data);
    if (!uuid || !*uuid) {
        return;
    }
    auto entry = std::make_unique<WindowEntry>();
    entry->uuid = uuid;
    entry->handle = org_kde_plasma_window_management_get_window_by_uuid(mgr, uuid);
    if (entry->handle) {
        org_kde_plasma_window_add_listener(entry->handle, &kWindowListener, entry.get());
        st->windows.push_back(std::move(entry));
    }
}

void on_stacking_order_changed_2(void*, org_kde_plasma_window_management*) {}

const org_kde_plasma_window_management_listener kManagerListener = {
    .show_desktop_changed = on_show_desktop_changed,
    .window = on_window_legacy,
    .stacking_order_changed = on_stacking_order_changed,
    .stacking_order_uuid_changed = on_stacking_order_uuid_changed,
    .window_with_uuid = on_window_with_uuid,
    .stacking_order_changed_2 = on_stacking_order_changed_2,
};

void on_registry_global(void* data,
                        wl_registry* registry,
                        uint32_t name,
                        const char* interface,
                        uint32_t version) {
    auto* st = static_cast<PlasmaState*>(data);
    if (std::strcmp(interface, org_kde_plasma_window_management_interface.name) == 0) {
        const std::uint32_t ver = std::min<std::uint32_t>(version, 16);
        st->manager_version = ver;
        st->manager = static_cast<org_kde_plasma_window_management*>(
            wl_registry_bind(registry, name, &org_kde_plasma_window_management_interface, ver));
        if (st->manager) {
            org_kde_plasma_window_management_add_listener(st->manager, &kManagerListener, st);
        }
    }
}

void on_registry_remove(void*, wl_registry*, uint32_t) {}

const wl_registry_listener kRegistryListener = {
    .global = on_registry_global,
    .global_remove = on_registry_remove,
};

}  // namespace

std::vector<SnapTarget> query_kwin_window_targets() {
    wl_display* display = wl_display_connect(nullptr);
    if (!display) {
        return {};
    }

    PlasmaState state;
    wl_registry* registry = wl_display_get_registry(display);
    wl_registry_add_listener(registry, &kRegistryListener, &state);

    // 第一轮：获取全局管理器并绑定所有窗口对象
    wl_display_roundtrip(display);
    if (!state.manager) {
        wl_registry_destroy(registry);
        wl_display_disconnect(display);
        return {};
    }
    // 第二轮：接收所有窗口的 geometry、state、title 等属性事件
    wl_display_roundtrip(display);

    std::unordered_map<std::string, const WindowEntry*> by_uuid;
    by_uuid.reserve(state.windows.size());
    for (const auto& w : state.windows) {
        by_uuid[w->uuid] = w.get();
    }

    auto should_include = [](const WindowEntry* w) -> bool {
        if (!w || !w->has_geometry || w->geometry.is_empty()) {
            return false;
        }
        // 跳过最小化与禁止捕获的窗口
        if ((w->state & ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_MINIMIZED) != 0) {
            return false;
        }
        if ((w->state & ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_EXCLUDE_FROM_CAPTURE) != 0) {
            return false;
        }
        // 跳过自身与 plasmashell 桌面背景（保留普通应用窗口与可见浮窗）
        if (w->app_id == "org.statue.App" || w->app_id == "org.statue.Daemon") {
            return false;
        }
        if (w->app_id == "org.kde.plasmashell" &&
            (w->state & ORG_KDE_PLASMA_WINDOW_MANAGEMENT_STATE_SKIPTASKBAR) != 0) {
            return false;
        }
        return true;
    };

    std::vector<SnapTarget> targets;
    // stacking_uuids 为从底到顶，逆序遍历使最顶层窗口排在最前
    for (auto it = state.stacking_uuids.rbegin(); it != state.stacking_uuids.rend(); ++it) {
        if (auto found = by_uuid.find(*it); found != by_uuid.end()) {
            const WindowEntry* w = found->second;
            if (should_include(w)) {
                targets.push_back(SnapTarget{
                    w->geometry,
                    SnapSource::Window,
                    w->title.empty() ? w->app_id : w->title,
                });
            }
            by_uuid.erase(found);
        }
    }
    // 兜底追加未出现在 stacking_uuids 中的剩余有效窗口
    for (const auto& [uuid, w] : by_uuid) {
        if (should_include(w)) {
            targets.push_back(SnapTarget{
                w->geometry,
                SnapSource::Window,
                w->title.empty() ? w->app_id : w->title,
            });
        }
    }

    for (auto& w : state.windows) {
        if (w->handle) {
            org_kde_plasma_window_destroy(w->handle);
        }
    }
    org_kde_plasma_window_management_destroy(state.manager);
    wl_registry_destroy(registry);
    wl_display_disconnect(display);

    return targets;
}

}  // namespace statue::services
