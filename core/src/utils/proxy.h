#pragma once

#include <mutex>
#include <string>

namespace net::proxy {

    // Linux / portable proxy policy shared by HTTP and WebSocket clients.
    // System mode delegates proxy environment variables to libcurl.
    enum class Mode {
        System,
        Manual,
        None
    };

    struct Config {
        Mode mode = Mode::System;
        std::string url;
        std::string username;
        std::string password;
        std::string noProxy;
    };

    struct Effective {
        enum class Kind {
            Direct,
            Proxy,
            Environment
        };

        Kind kind = Kind::Environment;
        std::string url;
        std::string username;
        std::string password;
        std::string noProxy;
        std::string description;
    };

    // Configuration reads/writes are safe from network worker threads.
    Config getConfig();
    Config config();
    const char* modeName(Mode mode);
    Mode modeFromName(const std::string& name);
    void setConfig(const Config& config);
    Effective effective(const std::string& targetUrl = std::string());

    // Accepts an explicit scheme URL or a host:port value (treated as HTTP).
    // Returns empty for malformed or unsupported proxy addresses.
    std::string normalizeUrl(const std::string& url);

}
