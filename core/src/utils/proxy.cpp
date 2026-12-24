#include "proxy.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace net::proxy {
    namespace {
        std::mutex g_configMutex;
        Config g_config;

        std::string trim(std::string value) {
            const auto first = value.find_first_not_of(" \t\r\n");
            if (first == std::string::npos) { return {}; }
            const auto last = value.find_last_not_of(" \t\r\n");
            return value.substr(first, last - first + 1);
        }

        std::string lower(std::string value) {
            std::transform(value.begin(), value.end(), value.begin(),
                           [](unsigned char c) { return (char)std::tolower(c); });
            return value;
        }
    }

    std::string normalizeUrl(const std::string& input) {
        std::string url = trim(input);
        if (url.empty()) { return {}; }

        if (url.find("://") == std::string::npos) {
            url = "http://" + url;
        }

        const auto schemeEnd = url.find("://");
        const std::string scheme = lower(url.substr(0, schemeEnd));
        if (scheme != "http" && scheme != "https"
            && scheme != "socks4" && scheme != "socks4a"
            && scheme != "socks5" && scheme != "socks5h") {
            return {};
        }

        const size_t authorityStart = schemeEnd + 3;
        const size_t authorityEnd = url.find_first_of("/?#", authorityStart);
        const std::string authority = url.substr(authorityStart,
            authorityEnd == std::string::npos ? std::string::npos : authorityEnd - authorityStart);
        if (authority.empty()) { return {}; }
        if (authority.find_first_of(" \t\r\n") != std::string::npos) { return {}; }
        return url;
    }

    Config getConfig() {
        std::lock_guard<std::mutex> lock(g_configMutex);
        return g_config;
    }

    Config config() {
        return getConfig();
    }

    const char* modeName(Mode mode) {
        switch (mode) {
        case Mode::None: return "none";
        case Mode::Manual: return "manual";
        case Mode::System:
        default: return "system";
        }
    }

    Mode modeFromName(const std::string& name) {
        if (name == "none") { return Mode::None; }
        if (name == "manual") { return Mode::Manual; }
        return Mode::System;
    }

    void setConfig(const Config& config) {
        Config clean = config;
        if (clean.mode == Mode::Manual) {
            clean.url = normalizeUrl(clean.url);
            if (clean.url.empty()) {
                clean.mode = Mode::System;
                clean.username.clear();
                clean.password.clear();
                clean.noProxy.clear();
            }
        }
        std::lock_guard<std::mutex> lock(g_configMutex);
        g_config = std::move(clean);
    }

    Effective effective(const std::string&) {
        const Config config = getConfig();
        Effective out;
        switch (config.mode) {
        case Mode::None:
            out.kind = Effective::Kind::Direct;
            out.description = "direct (no proxy)";
            break;
        case Mode::Manual:
            out.kind = Effective::Kind::Proxy;
            out.url = config.url;
            out.username = config.username;
            out.password = config.password;
            out.noProxy = config.noProxy;
            out.description = config.url + (config.username.empty() ? "" : " as " + config.username) +
                              (config.noProxy.empty() ? "" : ", bypass " + config.noProxy);
            break;
        case Mode::System:
        default:
            out.kind = Effective::Kind::Environment;
            out.description = "system proxy environment";
            break;
        }
        return out;
    }
}
