#pragma once

// 下载请求的代理接入点。设置页的本机语音模型下载经这里按 [network] 配置挑代理：
//
// - system：WinHTTP 用 AUTOMATIC_PROXY（读用户的系统代理与 PAC）。
// - none：WinHTTP 显式直连。
// - custom：用配置里的 HTTP 代理（host:port）。地址为空时按 system 处理。
//
// 每次请求现读配置：设置页改完立刻生效，不需要重启 Server。

#include <Windows.h>
#include <winhttp.h>

#include <string>

namespace NetworkProxy
{

// WinHttpOpen 的替身：按当前代理配置打开会话句柄，失败返回 nullptr。
HINTERNET OpenWinHttpSession(const wchar_t *user_agent);

// 从 Windows 代理字符串（"host:port" 或 "http=a:1;https=b:2;socks=c:3"）里挑出给 HTTPS
// 请求用的 HTTP 代理，返回 host:port；没有可用项时返回空串。暴露出来供测试。
std::string PickHttpsProxyFromWindowsList(const std::wstring &proxy_list);

} // namespace NetworkProxy
