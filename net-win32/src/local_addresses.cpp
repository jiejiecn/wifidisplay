// SPDX-License-Identifier: GPL-3.0-only
#include "ed/net/local_addresses.h"

#include <winsock2.h>
#include <ws2tcpip.h>
// winsock2.h must come first.
#include <iphlpapi.h>

#include <algorithm>
#include <cwctype>

#include "ed/net/endpoint.h"
#include "winsock.h"

namespace ed::net {
namespace {

bool looksVirtual(const IP_ADAPTER_ADDRESSES& a) {
    if (a.IfType != IF_TYPE_ETHERNET_CSMACD && a.IfType != IF_TYPE_IEEE80211) return true;
    std::wstring text;
    if (a.Description) text += a.Description;
    text += L'\n';
    if (a.FriendlyName) text += a.FriendlyName;
    std::transform(text.begin(), text.end(), text.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    for (const wchar_t* key : {L"hyper-v", L"vethernet", L"virtual", L"vmware", L"vmnet", L"tap-",
                               L"wintun", L"wireguard", L"tailscale", L"vpn", L"bluetooth"})
        if (text.find(key) != std::wstring::npos) return true;
    return false;
}

std::uint32_t ipv4Of(const SOCKET_ADDRESS& a) {
    if (!a.lpSockaddr || a.lpSockaddr->sa_family != AF_INET) return 0;
    return ntohl(reinterpret_cast<const sockaddr_in*>(a.lpSockaddr)->sin_addr.s_addr);
}

}  // namespace

namespace detail {

std::vector<std::string> rankAddresses(std::vector<AdapterAddress> addresses) {
    const auto unusable = [](const AdapterAddress& a) {
        const bool loopback = a.loopback || (a.ip >> 24) == 127;
        const bool linkLocal = (a.ip >> 16) == 0xA9FE;  // 169.254/16
        return !a.up || loopback || linkLocal || a.ip == 0;
    };
    std::erase_if(addresses, unusable);
    const bool anyGateway = std::any_of(addresses.begin(), addresses.end(),
                                        [](const AdapterAddress& a) { return a.gateway; });
    if (anyGateway)
        std::erase_if(addresses, [](const AdapterAddress& a) {
            return a.virtualAdapter && !a.gateway;
        });
    // Gateway before none, then physical before virtual, then the system's interface metric.
    std::stable_sort(addresses.begin(), addresses.end(),
                     [](const AdapterAddress& x, const AdapterAddress& y) {
                         if (x.gateway != y.gateway) return x.gateway;
                         if (x.virtualAdapter != y.virtualAdapter) return y.virtualAdapter;
                         return x.metric < y.metric;
                     });
    std::vector<std::string> out;
    for (const auto& a : addresses) {
        std::string text = Endpoint{a.ip, 0}.toString();
        if (std::find(out.begin(), out.end(), text) == out.end()) out.push_back(std::move(text));
    }
    return out;
}

}  // namespace detail

std::vector<std::string> localIpv4Addresses() {
    if (!detail::ensureWinsock()) return {};
    constexpr ULONG flags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST |
                            GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    std::vector<std::uint64_t> buffer;  // 8 byte aligned storage
    ULONG size = 16 * 1024;
    ULONG result = ERROR_BUFFER_OVERFLOW;
    for (int i = 0; i < 4 && result == ERROR_BUFFER_OVERFLOW; ++i) {
        buffer.resize((size + 7) / 8);
        result = GetAdaptersAddresses(AF_INET, flags, nullptr,
                                      reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
    }
    if (result != NO_ERROR) return {};

    std::vector<detail::AdapterAddress> found;
    for (auto* a = reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(buffer.data()); a; a = a->Next) {
        bool gateway = false;
        for (auto* g = a->FirstGatewayAddress; g; g = g->Next)
            gateway = gateway || ipv4Of(g->Address) != 0;
        for (auto* u = a->FirstUnicastAddress; u; u = u->Next) {
            detail::AdapterAddress e;
            e.ip = ipv4Of(u->Address);
            e.up = a->OperStatus == IfOperStatusUp;
            e.loopback = a->IfType == IF_TYPE_SOFTWARE_LOOPBACK;
            e.gateway = gateway;
            e.virtualAdapter = looksVirtual(*a);
            e.metric = a->Ipv4Metric;
            found.push_back(e);
        }
    }
    return detail::rankAddresses(std::move(found));
}

}  // namespace ed::net
