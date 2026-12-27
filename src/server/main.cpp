// 独立服务器入口：监听端口（默认 9000），打印本机可用的局域网 IPv4 地址。
// 用法：qgame_server.exe [端口]
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include "server/game_server.hpp"

namespace {

std::vector<std::string> local_ipv4() {
  std::vector<std::string> out;
#ifdef _WIN32
  ULONG size = 16 * 1024;
  std::vector<unsigned char> buf(size);
  PIP_ADAPTER_ADDRESSES addrs = nullptr;
  ULONG rc = ERROR_BUFFER_OVERFLOW;
  for (int tries = 0; tries < 4; ++tries) {
    addrs = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buf.data());
    rc = GetAdaptersAddresses(AF_INET,
                              GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                  GAA_FLAG_SKIP_DNS_SERVER,
                              nullptr, addrs, &size);
    if (rc != ERROR_BUFFER_OVERFLOW)
      break;
    buf.resize(size);
  }
  if (rc == NO_ERROR && addrs) {
    for (PIP_ADAPTER_ADDRESSES a = addrs; a; a = a->Next) {
      if (a->OperStatus != IfOperStatusUp)
        continue;
      if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
        continue;
      for (PIP_ADAPTER_UNICAST_ADDRESS u = a->FirstUnicastAddress; u;
           u = u->Next) {
        if (!u->Address.lpSockaddr ||
            u->Address.lpSockaddr->sa_family != AF_INET)
          continue;
        const auto *sin =
            reinterpret_cast<const sockaddr_in *>(u->Address.lpSockaddr);
        char ip[INET_ADDRSTRLEN] = {};
        if (inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip)))
          out.emplace_back(ip);
      }
    }
  }
#else
  ifaddrs *ifs = nullptr;
  if (getifaddrs(&ifs) == 0) {
    for (ifaddrs *p = ifs; p; p = p->ifa_next) {
      if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET)
        continue;
      if ((p->ifa_flags & IFF_UP) == 0 || (p->ifa_flags & IFF_LOOPBACK) != 0)
        continue;
      const auto *sin = reinterpret_cast<const sockaddr_in *>(p->ifa_addr);
      char ip[INET_ADDRSTRLEN] = {};
      if (inet_ntop(AF_INET, &sin->sin_addr, ip, sizeof(ip)))
        out.emplace_back(ip);
    }
    freeifaddrs(ifs);
  }
#endif
  return out;
}

} // namespace

int main(int argc, char *argv[]) {
#ifdef _WIN32
  // 源码与协议都是 UTF-8：把控制台输入/输出代码页切到 UTF-8，
  // 否则 Windows 控制台默认按 GBK 解释，中文提示会乱码。
  SetConsoleOutputCP(CP_UTF8);
  SetConsoleCP(CP_UTF8);
#endif
  unsigned long port_arg = 9000;
  if (argc > 1) {
    char *end = nullptr;
    port_arg = std::strtoul(argv[1], &end, 10);
    if (!end || *end != '\0' || port_arg == 0 || port_arg > 65535) {
      std::fprintf(stderr, "用法: %s [端口 1-65535]（默认 9000）\n", argv[0]);
      return 2;
    }
  }
  const unsigned short port = static_cast<unsigned short>(port_arg);

  // 活动日志：在服务端控制台按事件顺序打印「[YYYY-MM-DD HH:MM:SS] 信息」，
  // 只显示不写文件。stdout 已切到 UTF-8 代码页，中文正常显示。
  std::mutex out_mutex;
  server::GameServer srv;
  srv.on_activity = [&out_mutex](const std::string &text) {
    const std::time_t now = std::time(nullptr);
    const std::tm *tm = std::localtime(&now);
    char stamp[32] = {};
    if (tm)
      std::strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", tm);
    std::lock_guard<std::mutex> lock(out_mutex);
    std::printf("[%s] %s\n", stamp, text.c_str());
    std::fflush(stdout);
  };

  std::string err;
  if (!srv.start(port, &err)) {
    std::fprintf(stderr, "服务器启动失败（端口 %u）：%s\n", port, err.c_str());
    return 1;
  }

  {
    std::lock_guard<std::mutex> lock(out_mutex);
    std::printf("墙棋服务器已启动，监听 0.0.0.0:%u\n", port);
    const std::vector<std::string> ips = local_ipv4();
    if (ips.empty()) {
      std::printf(
          "  未枚举到局域网地址，请在客户端设置里填写 <本机局域网 IP>:%u\n",
          port);
    } else {
      std::printf("  客户端「设置 → 服务器地址」可填：\n");
      for (const std::string &ip : ips)
        std::printf("    %s:%u\n", ip.c_str(), port);
      std::printf("  本机自测也可填 127.0.0.1:%u\n", port);
    }
    std::printf("按 Ctrl+C 停止服务器。\n");
    std::printf("=======================\n");
    std::fflush(stdout);
  }

  for (;;) {
#ifdef _WIN32
    Sleep(60 * 60 * 1000);
#else
    sleep(3600);
#endif
  }
  return 0;
}
