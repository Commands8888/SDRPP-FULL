#include <gui/menus/network.h>

#include <algorithm>
#include <cstring>
#include <string>

#include <core.h>
#include <imgui.h>
#include <utils/proxy.h>

namespace networkmenu {
    namespace {
        constexpr const char* kModes[] = { "System", "Manual", "None" };
        int modeId = 0;
        char url[512] = "";
        char username[256] = "";
        char password[256] = "";
        char noProxy[1024] = "";
        std::string inEffect;

        void copyTo(char* dst, size_t size, const std::string& src) {
            std::strncpy(dst, src.c_str(), size - 1);
            dst[size - 1] = 0;
        }

        net::proxy::Mode selectedMode() {
            switch (modeId) {
            case 1: return net::proxy::Mode::Manual;
            case 2: return net::proxy::Mode::None;
            default: return net::proxy::Mode::System;
            }
        }

        void apply() {
            net::proxy::Config cfg;
            cfg.mode = selectedMode();
            cfg.url = url;
            cfg.username = username;
            cfg.password = password;
            cfg.noProxy = noProxy;
            net::proxy::setConfig(cfg);

            // Persist the normalized configuration, not the unvalidated edit.
            cfg = net::proxy::config();
            core::configManager.acquire();
            core::configManager.conf["network"]["proxyMode"] = net::proxy::modeName(cfg.mode);
            core::configManager.conf["network"]["proxyUrl"] = cfg.url;
            core::configManager.conf["network"]["proxyUser"] = cfg.username;
            core::configManager.conf["network"]["proxyPassword"] = cfg.password;
            core::configManager.conf["network"]["noProxy"] = cfg.noProxy;
            core::configManager.release(true);

            copyTo(url, sizeof(url), cfg.url);
            copyTo(username, sizeof(username), cfg.username);
            copyTo(password, sizeof(password), cfg.password);
            copyTo(noProxy, sizeof(noProxy), cfg.noProxy);
            inEffect = net::proxy::effective().description;
        }

        void textField(const char* label, const char* hint, char* value, size_t size, ImGuiInputTextFlags flags = 0) {
            ImGui::TextUnformatted(label);
            ImGui::SetNextItemWidth(-1.0f);
            ImGui::InputTextWithHint(label, hint, value, size, flags);
            if (ImGui::IsItemDeactivatedAfterEdit()) { apply(); }
        }
    }

    void init() {
        const net::proxy::Config cfg = net::proxy::config();
        switch (cfg.mode) {
        case net::proxy::Mode::Manual: modeId = 1; break;
        case net::proxy::Mode::None: modeId = 2; break;
        case net::proxy::Mode::System:
        default: modeId = 0; break;
        }
        copyTo(url, sizeof(url), cfg.url);
        copyTo(username, sizeof(username), cfg.username);
        copyTo(password, sizeof(password), cfg.password);
        copyTo(noProxy, sizeof(noProxy), cfg.noProxy);
        inEffect = net::proxy::effective().description;
    }

    void draw(void*) {
        ImGui::TextUnformatted("Connection proxy");
        ImGui::SetNextItemWidth(-1.0f);
        if (ImGui::Combo("Mode##network_proxy_mode", &modeId, kModes, 3)) { apply(); }

        if (selectedMode() == net::proxy::Mode::Manual) {
            textField("Proxy URL", "http://host:port", url, sizeof(url));
            textField("Username", "Optional", username, sizeof(username));
            textField("Password", "Optional", password, sizeof(password), ImGuiInputTextFlags_Password);
            textField("Bypass proxy for", "localhost,.local,192.168.0.0/16", noProxy, sizeof(noProxy));
            if (password[0]) { ImGui::TextDisabled("Proxy password is stored in config.json."); }
        }

        ImGui::Separator();
        ImGui::TextWrapped("Effective setting: %s", inEffect.c_str());
    }
}
