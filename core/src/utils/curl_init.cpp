#include "curl_init.h"

#include <utils/flog.h>
#include <version.h>
#include <utils/proxy.h>

namespace curl {

namespace {
    bool g_initialized = false;

    const char* tls_backend_name() {
        const curl_version_info_data* info = curl_version_info(CURLVERSION_NOW);
        if (info && info->ssl_version) return info->ssl_version;
        return "(no TLS backend)";
    }
}

void init() {
    if (g_initialized) return;
    CURLcode rc = curl_global_init(CURL_GLOBAL_DEFAULT);
    if (rc != CURLE_OK) {
        flog::error("curl_global_init failed: {0}", curl_easy_strerror(rc));
        return;
    }
    g_initialized = true;
    flog::info("libcurl: {0} (TLS: {1})", curl_version(), tls_backend_name());
}

void cleanup() {
    if (!g_initialized) return;
    curl_global_cleanup();
    g_initialized = false;
}

CURL* make_easy(const std::string& url) {
    CURL* h = curl_easy_init();
    if (!h) return nullptr;

    curl_easy_setopt(h, CURLOPT_USERAGENT, "SDRPP-FULL/" VERSION_STR);
    curl_easy_setopt(h, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);

    // One proxy policy for HTTP and WebSocket (including WSS). In System
    // mode libcurl reads the standard proxy environment variables.
    const net::proxy::Effective proxy = net::proxy::effective(url);
    switch (proxy.kind) {
    case net::proxy::Effective::Kind::Direct:
        curl_easy_setopt(h, CURLOPT_PROXY, "");
        break;
    case net::proxy::Effective::Kind::Proxy:
        curl_easy_setopt(h, CURLOPT_PROXY, proxy.url.c_str());
        if (!proxy.noProxy.empty()) {
            curl_easy_setopt(h, CURLOPT_NOPROXY, proxy.noProxy.c_str());
        }
        if (!proxy.username.empty()) {
            curl_easy_setopt(h, CURLOPT_PROXYUSERNAME, proxy.username.c_str());
            curl_easy_setopt(h, CURLOPT_PROXYPASSWORD, proxy.password.c_str());
            curl_easy_setopt(h, CURLOPT_PROXYAUTH, (long)CURLAUTH_ANY);
        }
        break;
    case net::proxy::Effective::Kind::Environment:
    default:
        break;
    }

#ifdef __ANDROID__
    // Android ships PEM-encoded CA certs in this directory; libcurl's MbedTLS
    // backend has no other way to find them.
    curl_easy_setopt(h, CURLOPT_CAPATH, "/system/etc/security/cacerts");
#endif

    return h;
}

} // namespace curl
