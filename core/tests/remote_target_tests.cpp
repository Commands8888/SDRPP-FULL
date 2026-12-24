#include <gui/remote/remote_entry.h>
#include <utils/web_link.h>

#include <iostream>
#include <string>

namespace {
    int failures = 0;

    void check(bool condition, const char* label) {
        if (!condition) {
            std::cerr << "FAIL: " << label << '\n';
            failures++;
        }
    }
}

int main() {
    const auto ipv6 = remote::parseTarget("https://[2001:db8::1]:8443/rx");
    check(ipv6.has_value(), "parse bracketed IPv6 receiver");
    if (ipv6) {
        check(ipv6->host == "2001:db8::1", "store IPv6 host without brackets");
        check(ipv6->port == 8443, "parse IPv6 explicit port");
        check(ipv6->hostPort() == "[2001:db8::1]:8443", "format IPv6 host:port");
        check(ipv6->url() == "https://[2001:db8::1]:8443/rx", "format IPv6 URL with path");
    }

    const auto defaultPort = remote::parseTarget("https://[2001:db8::1]");
    check(defaultPort && defaultPort->port == 443, "apply HTTPS default port to IPv6");

    check(!remote::parseTarget("http://2001:db8::1:8073"), "reject ambiguous unbracketed IPv6");
    check(!remote::parseTarget("http://[2001:db8::1]:"), "reject empty IPv6 port");
    check(!remote::parseTarget("http://[2001:db8::1]:70000"), "reject out-of-range IPv6 port");

    check(weblink::pageUrl("https", "2001:db8::1", 8443) == "https://[2001:db8::1]:8443/",
          "format IPv6 browser URL");
    check(weblink::isSafeUrl("https://[2001:db8::1]:8443/"), "accept bracketed IPv6 browser URL");

    if (failures != 0) {
        std::cerr << failures << " remote-target test(s) failed\n";
        return 1;
    }
    std::cout << "remote-target tests passed\n";
    return 0;
}
