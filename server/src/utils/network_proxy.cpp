#include "utils/network_proxy.h"

#include "config/ime_config.h"

#include <cwctype>


#pragma comment(lib, "winhttp.lib")

namespace NetworkProxy
{
namespace
{

std::string Narrow(const std::wstring &wide)
{
    if (wide.empty())
        return {};
    const int bytes =
        WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    std::string narrow(bytes > 0 ? static_cast<size_t>(bytes) : 0, '\0');
    if (bytes > 0)
        WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), narrow.data(), bytes, nullptr,
                            nullptr);
    return narrow;
}

std::wstring Widen(const std::string &narrow)
{
    if (narrow.empty())
        return {};
    const int chars = MultiByteToWideChar(CP_UTF8, 0, narrow.data(), static_cast<int>(narrow.size()), nullptr, 0);
    std::wstring wide(chars > 0 ? static_cast<size_t>(chars) : 0, L'\0');
    if (chars > 0)
        MultiByteToWideChar(CP_UTF8, 0, narrow.data(), static_cast<int>(narrow.size()), wide.data(), chars);
    return wide;
}

// custom 模式且地址有效时返回 host:port，否则空串（空串 = 走 system 或 none 的逻辑）。
std::string CustomServer(const NetworkProxyConfig &config)
{
    return config.mode == "custom" ? config.server : std::string();
}

} // namespace

std::string PickHttpsProxyFromWindowsList(const std::wstring &proxy_list)
{
    std::string plain;
    std::string https;
    std::string http;
    size_t pos = 0;
    while (pos < proxy_list.size())
    {
        size_t end = pos;
        while (end < proxy_list.size() && proxy_list[end] != L';' && !std::iswspace(proxy_list[end]))
            ++end;
        const std::wstring entry = proxy_list.substr(pos, end - pos);
        pos = end + 1;
        if (entry.empty())
            continue;
        const size_t equals = entry.find(L'=');
        if (equals == std::wstring::npos)
        {
            if (plain.empty())
                plain = NormalizeNetworkProxyServer(Narrow(entry));
            continue;
        }
        std::wstring scheme = entry.substr(0, equals);
        for (wchar_t &ch : scheme)
            ch = static_cast<wchar_t>(std::towlower(ch));
        const std::string server = NormalizeNetworkProxyServer(Narrow(entry.substr(equals + 1)));
        if (scheme == L"https" && https.empty())
            https = server;
        else if (scheme == L"http" && http.empty())
            http = server;
    }
    if (!plain.empty())
        return plain;
    return https.empty() ? http : https;
}

HINTERNET OpenWinHttpSession(const wchar_t *user_agent)
{
    const NetworkProxyConfig config = GetConfiguredNetworkProxy();
    const std::string custom = CustomServer(config);
    if (!custom.empty())
    {
        const std::wstring server = Widen(custom);
        return WinHttpOpen(user_agent, WINHTTP_ACCESS_TYPE_NAMED_PROXY, server.c_str(), L"<local>", 0);
    }
    if (config.mode == "none")
        return WinHttpOpen(user_agent, WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    return WinHttpOpen(user_agent, WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS,
                       0);
}


} // namespace NetworkProxy
