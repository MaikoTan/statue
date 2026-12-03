#pragma once

#include <clocale>
#include <filesystem>
#include <libintl.h>

#ifndef STATUE_GETTEXT_DOMAIN
#define STATUE_GETTEXT_DOMAIN "statue"
#endif

#define _(msg) ::dgettext(STATUE_GETTEXT_DOMAIN, (msg))

namespace statue::util {

// 初始化 GNU gettext 国际化环境，优先查找本地构建目录以便开发期直接生效
inline void init_i18n() {
    std::setlocale(LC_ALL, "");

    const char* locale_dir = nullptr;
#ifdef STATUE_BUILD_LOCALE_DIR
    std::error_code ec;
    if (std::filesystem::exists(
            std::filesystem::path(STATUE_BUILD_LOCALE_DIR) / "zh_CN" / "LC_MESSAGES" /
                (std::string(STATUE_GETTEXT_DOMAIN) + ".mo"),
            ec)) {
        locale_dir = STATUE_BUILD_LOCALE_DIR;
    }
#endif
#ifdef STATUE_LOCALE_DIR
    if (!locale_dir) {
        locale_dir = STATUE_LOCALE_DIR;
    }
#endif
    if (locale_dir) {
        ::bindtextdomain(STATUE_GETTEXT_DOMAIN, locale_dir);
    }
    ::bind_textdomain_codeset(STATUE_GETTEXT_DOMAIN, "UTF-8");
    ::textdomain(STATUE_GETTEXT_DOMAIN);
}

}  // namespace statue::util
