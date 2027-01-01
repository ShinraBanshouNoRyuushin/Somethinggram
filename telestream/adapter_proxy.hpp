#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "network_interfaces.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <mstcpip.h>
#ifdef small
#undef small
#endif
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#include <ws2tcpip.h>
#ifdef small
#undef small
#endif
#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace tsb {

// ============================================================================
// Local Adapter-Bound SOCKS5 Proxy (Routes TDLib TCP Traffic over Exact OS Adapter)
// ============================================================================
class LocalAdapterSocks5Proxy {
public:
#ifdef _WIN32
    using sock_t = SOCKET;
    static constexpr sock_t kInvalidSock = INVALID_SOCKET;
    static void close_sock(sock_t s) { if (s != INVALID_SOCKET) ::closesocket(s); }
#else
    using sock_t = int;
    static constexpr sock_t kInvalidSock = -1;
    static void close_sock(sock_t s) { if (s >= 0) ::close(s); }
#endif

    using LogFn = std::function<void(const std::string& level, const std::string& msg)>;
    using TraceFn = std::function<void(const std::string& dir, const std::string& target, int64_t bytes,
                                       const std::string& adapter, const std::string& bind_ip,
                                       int64_t tx_bytes, int64_t rx_bytes, const std::string& detail)>;

    LocalAdapterSocks5Proxy() = default;
    ~LocalAdapterSocks5Proxy() { stop(); }

    void set_trace_callback(TraceFn cb) {
        std::lock_guard<std::mutex> lk(mu_);
        trace_cb_ = std::move(cb);
    }

    void set_direction_tag(std::string tag) {
        std::lock_guard<std::mutex> lk(mu_);
        direction_tag_ = std::move(tag);
    }

    bool start(const NetworkInterfaceInfo& iface, LogFn logger = nullptr) {
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (running_.load() && port_.load() > 0 && iface_.id == iface.id && iface_.ipv4 == iface.ipv4) {
                if (logger) logger_ = std::move(logger);
                return true;
            }
        }
        stop();
        {
            std::lock_guard<std::mutex> lk(mu_);
            iface_ = iface;
            logger_ = std::move(logger);
        }
        sock_t lfd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (lfd == kInvalidSock) return false;

        int one = 1;
        int init_buf = 4 * 1024 * 1024; // 4 MB TCP window for 200-400+ Mbps BDP saturation
        setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof(one));
        setsockopt(lfd, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&init_buf), sizeof(init_buf));
        setsockopt(lfd, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&init_buf), sizeof(init_buf));

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = 0; // OS assigns ephemeral port
        inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
        if (::bind(lfd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
            close_sock(lfd);
            return false;
        }
        socklen_t alen = sizeof(addr);
        if (::getsockname(lfd, reinterpret_cast<sockaddr*>(&addr), &alen) != 0) {
            close_sock(lfd);
            return false;
        }
        if (::listen(lfd, 64) != 0) {
            close_sock(lfd);
            return false;
        }
        port_.store(ntohs(addr.sin_port));
        listen_fd_.store(lfd);
        running_.store(true);
        accept_thread_ = std::thread([this]() { accept_loop(); });
        {
            TraceFn tcb;
            NetworkInterfaceInfo ic;
            { std::lock_guard<std::mutex> lk(mu_); tcb = trace_cb_; ic = iface_; }
            if (tcb) tcb("START", "127.0.0.1:" + std::to_string(port_.load()), 0, ic.name, ic.ipv4, 0, 0, "socks5_listen_ok");
        }
        return true;
    }

    void stop() {
        running_.store(false);
        sock_t lfd = listen_fd_.exchange(kInvalidSock);
        if (lfd != kInvalidSock) {
            close_sock(lfd);
        }
        if (accept_thread_.joinable()) {
            accept_thread_.join();
        }
        uint16_t old_port = port_.exchange(0);
        if (old_port > 0) {
            TraceFn tcb;
            NetworkInterfaceInfo ic;
            { std::lock_guard<std::mutex> lk(mu_); tcb = trace_cb_; ic = iface_; }
            if (tcb) tcb("STOP", "127.0.0.1:" + std::to_string(old_port), 0, ic.name, ic.ipv4,
                         static_cast<int64_t>(bytes_tx_.load()), static_cast<int64_t>(bytes_rx_.load()), "socks5_stopped");
        }
    }

    bool is_running() const { return running_.load() && port_.load() > 0; }
    uint16_t port() const { return port_.load(); }
    void update_interface(const NetworkInterfaceInfo& iface) {
        std::lock_guard<std::mutex> lk(mu_);
        iface_ = iface;
    }
    uint64_t routed_connections() const { return routed_conns_.load(); }
    uint64_t active_connections() const { return active_conns_.load(); }
    uint64_t bytes_tx() const { return bytes_tx_.load(); }
    uint64_t bytes_rx() const { return bytes_rx_.load(); }
    std::vector<std::string> recent_targets() const {
        std::lock_guard<std::mutex> lk(mu_);
        return recent_targets_;
    }

    NetworkInterfaceInfo bound_interface() const {
        std::lock_guard<std::mutex> lk(mu_);
        return iface_;
    }

private:
    static const char* sock_err_name(int err) {
#ifdef _WIN32
        switch (err) {
            case 0: return "OK";
            case 10004: return "WSAEINTR";
            case 10013: return "WSAEACCES";
            case 10022: return "WSAEINVAL";
            case 10035: return "WSAEWOULDBLOCK";
            case 10048: return "WSAEADDRINUSE";
            case 10049: return "WSAEADDRNOTAVAIL";
            case 10050: return "WSAENETDOWN";
            case 10051: return "WSAENETUNREACH";
            case 10052: return "WSAENETRESET";
            case 10053: return "WSAECONNABORTED";
            case 10054: return "WSAECONNRESET";
            case 10055: return "WSAENOBUFS";
            case 10057: return "WSAENOTCONN";
            case 10058: return "WSAESHUTDOWN";
            case 10060: return "WSAETIMEDOUT";
            case 10061: return "WSAECONNREFUSED";
            case 10064: return "WSAEHOSTDOWN";
            case 10065: return "WSAEHOSTUNREACH";
            default: return "WSA_UNKNOWN";
        }
#else
        return err == 0 ? "OK" : "ERRNO";
#endif
    }

    static bool recv_exact(sock_t s, uint8_t* buf, size_t n) {
        size_t got = 0;
        while (got < n) {
            int r = ::recv(s, reinterpret_cast<char*>(buf + got), static_cast<int>(n - got), 0);
            if (r <= 0) return false;
            got += static_cast<size_t>(r);
        }
        return true;
    }

    static bool send_all(sock_t s, const uint8_t* buf, size_t n) {
        size_t sent = 0;
        while (sent < n) {
            int r = ::send(s, reinterpret_cast<const char*>(buf + sent), static_cast<int>(n - sent), 0);
            if (r <= 0) return false;
            sent += static_cast<size_t>(r);
        }
        return true;
    }

    static void pipe_one_way(sock_t src, sock_t dst, std::atomic<uint64_t>* counter,
                             std::atomic<uint64_t>* conn_counter = nullptr,
                             std::atomic<int>* out_err = nullptr) {
        std::vector<uint8_t> buf(262144); // 256 KB relay buffer for high-BDP throughput
        while (true) {
            int r = ::recv(src, reinterpret_cast<char*>(buf.data()), static_cast<int>(buf.size()), 0);
            if (r == 0) break;
            if (r < 0) {
#ifdef _WIN32
                if (out_err) out_err->store(static_cast<int>(::WSAGetLastError()), std::memory_order_relaxed);
#else
                if (out_err) out_err->store(errno, std::memory_order_relaxed);
#endif
                break;
            }
            if (!send_all(dst, buf.data(), static_cast<size_t>(r))) {
#ifdef _WIN32
                if (out_err) out_err->store(static_cast<int>(::WSAGetLastError()), std::memory_order_relaxed);
#else
                if (out_err) out_err->store(errno, std::memory_order_relaxed);
#endif
                break;
            }
            if (counter) counter->fetch_add(static_cast<uint64_t>(r), std::memory_order_relaxed);
            if (conn_counter) conn_counter->fetch_add(static_cast<uint64_t>(r), std::memory_order_relaxed);
        }
#ifdef _WIN32
        ::shutdown(dst, SD_SEND);
#else
        ::shutdown(dst, SHUT_WR);
#endif
    }

    void accept_loop() {
        while (running_.load()) {
            sock_t lfd = listen_fd_.load();
            if (lfd == kInvalidSock) break;
            sockaddr_in cli{};
            socklen_t clen = sizeof(cli);
            sock_t cfd = ::accept(lfd, reinterpret_cast<sockaddr*>(&cli), &clen);
            if (cfd == kInvalidSock) {
                if (!running_.load()) break;
                continue;
            }
            std::thread([this, cfd]() { handle_client(cfd); }).detach();
        }
    }

    static void enable_tcp_keepalive(sock_t s) {
        int ka = 1;
        ::setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char*>(&ka), sizeof(ka));
#ifdef _WIN32
        tcp_keepalive vals{};
        vals.onoff = 1;
        vals.keepalivetime = 15000;
        vals.keepaliveinterval = 3000;
        DWORD bytes_ret = 0;
        ::WSAIoctl(s, SIO_KEEPALIVE_VALS, &vals, sizeof(vals), nullptr, 0, &bytes_ret, nullptr, nullptr);
#endif
    }

    static bool connect_with_timeout(sock_t s, const sockaddr_in& dest, int timeout_ms, int& out_err) {
        out_err = 0;
#ifdef _WIN32
        u_long nb = 1;
        if (::ioctlsocket(s, FIONBIO, &nb) != 0) {
            if (::connect(s, reinterpret_cast<const sockaddr*>(&dest), sizeof(dest)) == 0) return true;
            out_err = static_cast<int>(::WSAGetLastError());
            return false;
        }
        int rc = ::connect(s, reinterpret_cast<const sockaddr*>(&dest), sizeof(dest));
        if (rc == 0) {
            nb = 0; ::ioctlsocket(s, FIONBIO, &nb);
            return true;
        }
        int werr = static_cast<int>(::WSAGetLastError());
        if (werr != WSAEWOULDBLOCK && werr != WSAEINPROGRESS) {
            nb = 0; ::ioctlsocket(s, FIONBIO, &nb);
            out_err = werr;
            return false;
        }
        fd_set wfds, efds;
        FD_ZERO(&wfds); FD_ZERO(&efds);
        FD_SET(s, &wfds); FD_SET(s, &efds);
        timeval tv{};
        tv.tv_sec = timeout_ms / 1000;
        tv.tv_usec = (timeout_ms % 1000) * 1000;
        int sret = ::select(0, nullptr, &wfds, &efds, &tv);
        nb = 0;
        ::ioctlsocket(s, FIONBIO, &nb);
        if (sret == 0) {
            out_err = WSAETIMEDOUT;
            return false;
        }
        if (sret < 0) {
            out_err = static_cast<int>(::WSAGetLastError());
            return false;
        }
        int so_err = 0;
        int slen = sizeof(so_err);
        ::getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&so_err), &slen);
        if (so_err != 0) {
            out_err = so_err;
            return false;
        }
        return true;
#else
        if (::connect(s, reinterpret_cast<const sockaddr*>(&dest), sizeof(dest)) == 0) return true;
        out_err = errno;
        return false;
#endif
    }

    void maybe_refresh_interface_on_failure(int conn_err, const LogFn& log_cb, const std::string& dir_tag) {
        const int fails = ++consecutive_connect_fails_;
        bool force_refresh = false;
#ifdef _WIN32
        if (conn_err == WSAEADDRNOTAVAIL || conn_err == WSAENETUNREACH || conn_err == WSAEHOSTUNREACH || conn_err == WSAENETDOWN) {
            force_refresh = true;
        }
#endif
        if (!force_refresh && fails < 3) return;
        const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        int64_t prev_ms = last_iface_refresh_ms_.load(std::memory_order_relaxed);
        if (now_ms - prev_ms < 5000) return;
        if (!last_iface_refresh_ms_.compare_exchange_strong(prev_ms, now_ms)) return;
        std::string cur_name, old_ip;
        uint32_t old_idx = 0;
        {
            std::lock_guard<std::mutex> lk(mu_);
            cur_name = iface_.name;
            old_ip = iface_.ipv4;
            old_idx = iface_.if_index;
        }
        if (cur_name.empty()) return;
        const auto all = scan_network_interfaces();
        for (const auto& cand : all) {
            if (cand.name == cur_name && !cand.ipv4.empty() && cand.is_up) {
                if (cand.ipv4 != old_ip || cand.if_index != old_idx) {
                    {
                        std::lock_guard<std::mutex> lk(mu_);
                        iface_ = cand;
                    }
                    consecutive_connect_fails_.store(0, std::memory_order_relaxed);
                    if (log_cb) {
                        log_cb("INFO", "NIC_REFRESH [" + dir_tag + "] adapter='" + cur_name
                               + "' updated bind_ip=" + old_ip + "->" + cand.ipv4
                               + " if_index=" + std::to_string(old_idx) + "->" + std::to_string(cand.if_index));
                    }
                }
                return;
            }
        }
        if (log_cb) {
            log_cb("WARN", "NIC_REFRESH [" + dir_tag + "] adapter='" + cur_name
                   + "' currently offline or no IPv4 (fails=" + std::to_string(fails)
                   + ", last_err=" + std::to_string(conn_err) + "(" + sock_err_name(conn_err) + "))");
        }
    }

    std::atomic<int> consecutive_connect_fails_{0};
    std::atomic<int64_t> last_iface_refresh_ms_{0};

    void handle_client(sock_t cfd) {
        // 1. SOCKS5 Greeting
        uint8_t hdr[2];
        if (!recv_exact(cfd, hdr, 2) || hdr[0] != 0x05) { close_sock(cfd); return; }
        uint8_t nmethods = hdr[1];
        std::vector<uint8_t> methods(nmethods);
        if (nmethods > 0 && !recv_exact(cfd, methods.data(), nmethods)) { close_sock(cfd); return; }
        uint8_t auth_reply[2] = {0x05, 0x00}; // No auth
        if (!send_all(cfd, auth_reply, 2)) { close_sock(cfd); return; }

        // 2. SOCKS5 CONNECT Request
        uint8_t req[4];
        if (!recv_exact(cfd, req, 4) || req[0] != 0x05 || req[1] != 0x01) {
            uint8_t fail[10] = {0x05, 0x07, 0x00, 0x01, 0,0,0,0, 0,0};
            send_all(cfd, fail, 10);
            close_sock(cfd);
            return;
        }
        uint8_t atyp = req[3];
        std::string target_host;
        sockaddr_in dest4{};
        bool have_v4 = false;

        if (atyp == 0x01) { // IPv4
            uint8_t ip4[4];
            if (!recv_exact(cfd, ip4, 4)) { close_sock(cfd); return; }
            dest4.sin_family = AF_INET;
            std::memcpy(&dest4.sin_addr, ip4, 4);
            char buf[INET_ADDRSTRLEN] = {};
            inet_ntop(AF_INET, &dest4.sin_addr, buf, sizeof(buf));
            target_host = buf;
            have_v4 = true;
        } else if (atyp == 0x03) { // Domain
            uint8_t dlen = 0;
            if (!recv_exact(cfd, &dlen, 1)) { close_sock(cfd); return; }
            target_host.resize(dlen);
            if (dlen > 0 && !recv_exact(cfd, reinterpret_cast<uint8_t*>(target_host.data()), dlen)) {
                close_sock(cfd); return;
            }
        } else if (atyp == 0x04) { // IPv6 (consume 16 bytes)
            uint8_t ip6[16];
            if (!recv_exact(cfd, ip6, 16)) { close_sock(cfd); return; }
            char buf[INET6_ADDRSTRLEN] = {};
            inet_ntop(AF_INET6, ip6, buf, sizeof(buf));
            target_host = buf;
        } else {
            close_sock(cfd);
            return;
        }

        uint8_t pbuf[2];
        if (!recv_exact(cfd, pbuf, 2)) { close_sock(cfd); return; }
        uint16_t target_port = static_cast<uint16_t>((pbuf[0] << 8) | pbuf[1]);

        if (!have_v4) {
            addrinfo hints{}, *res = nullptr;
            hints.ai_family = AF_INET;
            hints.ai_socktype = SOCK_STREAM;
            std::string port_str = std::to_string(target_port);
            if (::getaddrinfo(target_host.c_str(), port_str.c_str(), &hints, &res) == 0 && res) {
                std::memcpy(&dest4, res->ai_addr, sizeof(sockaddr_in));
                have_v4 = true;
                ::freeaddrinfo(res);
            }
        } else {
            dest4.sin_port = htons(target_port);
        }

        if (!have_v4) {
            uint8_t fail[10] = {0x05, 0x04, 0x00, 0x01, 0,0,0,0, 0,0};
            send_all(cfd, fail, 10);
            close_sock(cfd);
            return;
        }

        sock_t rfd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (rfd == kInvalidSock) { close_sock(cfd); return; }

        NetworkInterfaceInfo iface_copy;
        LogFn log_cb;
        TraceFn trace_cb;
        std::string dir_tag;
        {
            std::lock_guard<std::mutex> lk(mu_);
            iface_copy = iface_;
            log_cb = logger_;
            trace_cb = trace_cb_;
            dir_tag = direction_tag_;
        }

        const std::string target_ep = target_host + ":" + std::to_string(target_port);
        // v4.37.0 Bandwidth Saturation Fix: Configure 4 MB TCP send & receive buffers BEFORE ::connect()
        // so RFC 7323 TCP Window Scaling negotiates a multi-megabyte window on both 200 Mbps upload & 400 Mbps download!
        {
            int nodelay_pre = 1;
            int big_buf = 4 * 1024 * 1024; // 4 MB
            setsockopt(rfd, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay_pre), sizeof(nodelay_pre));
            setsockopt(rfd, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&big_buf), sizeof(big_buf));
            setsockopt(rfd, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&big_buf), sizeof(big_buf));
            setsockopt(cfd, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay_pre), sizeof(nodelay_pre));
            setsockopt(cfd, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&big_buf), sizeof(big_buf));
            setsockopt(cfd, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&big_buf), sizeof(big_buf));
        }

        // Explicitly bind outbound TCP socket to the chosen OS Network Adapter!
        // v5.7.11 (#171): If bind fails (e.g. WSAEADDRNOTAVAIL 10049 after Phone USB Tethering DHCP/index flap),
        // immediately re-enumerate OS adapters and retry binding on a fresh socket so traffic NEVER silently leaks to Wi-Fi!
        SocketBindDiagnostics bdiag{};
        bool bound = bind_outbound_socket_to_interface(rfd, &iface_copy, &bdiag);
        if (!bound && !iface_copy.name.empty()) {
            const int first_err = bdiag.os_err;
            const auto all_ifaces = scan_network_interfaces();
            NetworkInterfaceInfo refreshed;
            bool found_fresh = false;
            for (const auto& cand : all_ifaces) {
                if (!cand.is_up || cand.ipv4.empty() || cand.is_loopback) continue;
                if (cand.name == iface_copy.name || (!iface_copy.id.empty() && cand.id == iface_copy.id)) {
                    refreshed = cand;
                    found_fresh = true;
                    break;
                }
            }
            if (!found_fresh) {
                std::string low_want = iface_copy.name;
                std::transform(low_want.begin(), low_want.end(), low_want.begin(), ::tolower);
                const bool want_usb = (low_want.find("usb") != std::string::npos || low_want.find("phone") != std::string::npos || low_want.find("rndis") != std::string::npos || low_want.find("tether") != std::string::npos);
                if (want_usb) {
                    for (const auto& cand : all_ifaces) {
                        if (!cand.is_up || cand.ipv4.empty() || cand.is_loopback) continue;
                        std::string ln = cand.name + " " + cand.description;
                        std::transform(ln.begin(), ln.end(), ln.begin(), ::tolower);
                        if (ln.find("usb") != std::string::npos || ln.find("rndis") != std::string::npos || ln.find("phone") != std::string::npos || ln.find("tether") != std::string::npos || ln.find("android") != std::string::npos) {
                            refreshed = cand;
                            found_fresh = true;
                            break;
                        }
                    }
                }
            }
            if (found_fresh) {
                {
                    std::lock_guard<std::mutex> lk(mu_);
                    iface_ = refreshed;
                }
                iface_copy = refreshed;
                close_sock(rfd);
                rfd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
                if (rfd != kInvalidSock) {
                    int nodelay_re = 1;
                    int big_buf_re = 4 * 1024 * 1024;
                    setsockopt(rfd, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay_re), sizeof(nodelay_re));
                    setsockopt(rfd, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&big_buf_re), sizeof(big_buf_re));
                    setsockopt(rfd, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&big_buf_re), sizeof(big_buf_re));
                    bdiag = SocketBindDiagnostics{};
                    bound = bind_outbound_socket_to_interface(rfd, &iface_copy, &bdiag);
                }
                if (log_cb) {
                    log_cb(bound ? "INFO" : "WARN", "SOCKS5 ADAPTER_BIND_RETRY [" + dir_tag + "] adapter='" + iface_copy.name
                           + "' first_err=" + std::to_string(first_err) + " refreshed_ip=" + iface_copy.ipv4
                           + " refreshed_idx=" + std::to_string(iface_copy.if_index) + " retry_bound=" + (bound ? "true" : "false"));
                }
            } else if (log_cb) {
                log_cb("WARN", "SOCKS5 ADAPTER_UNAVAILABLE [" + dir_tag + "] adapter='" + iface_copy.name
                       + "' bind_os_err=" + std::to_string(first_err) + " — adapter offline during OS scan");
            }
        }
        const auto t_connect_start = std::chrono::steady_clock::now();
        const std::string bind_meta_pre = "dir=" + dir_tag
            + " if_index=" + std::to_string(bdiag.if_index)
            + " unicast_if_rc=" + std::to_string(bdiag.unicast_if_rc)
            + " bind_rc=" + std::to_string(bdiag.bind_rc)
            + " bind_os_err=" + std::to_string(bdiag.os_err) + "(" + sock_err_name(bdiag.os_err) + ")"
            + " local=" + (bdiag.local_ip.empty() ? iface_copy.ipv4 : bdiag.local_ip) + ":" + std::to_string(bdiag.local_port);

        int keepalive = 1;
        setsockopt(rfd, SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char*>(&keepalive), sizeof(keepalive));
        int conn_err = 0;
        bool connected = connect_with_timeout(rfd, dest4, 5000, conn_err);
        if (!connected) {
            // v5.7.12: Fast 1-time retry on transient mobile/USB tethering blip with fresh socket + interface check
            maybe_refresh_interface_on_failure(conn_err, log_cb, dir_tag);
            close_sock(rfd);
            rfd = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (rfd != kInvalidSock) {
                int nodelay_r = 1;
                int big_buf_r = 4 * 1024 * 1024;
                int ka_r = 1;
                setsockopt(rfd, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay_r), sizeof(nodelay_r));
                setsockopt(rfd, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<const char*>(&big_buf_r), sizeof(big_buf_r));
                setsockopt(rfd, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&big_buf_r), sizeof(big_buf_r));
                setsockopt(rfd, SOL_SOCKET, SO_KEEPALIVE, reinterpret_cast<const char*>(&ka_r), sizeof(ka_r));
                { std::lock_guard<std::mutex> lk(mu_); iface_copy = iface_; }
                bdiag = SocketBindDiagnostics{};
                bound = bind_outbound_socket_to_interface(rfd, &iface_copy, &bdiag);
                conn_err = 0;
                connected = connect_with_timeout(rfd, dest4, 5000, conn_err);
            }
        }
        if (!connected) {
            maybe_refresh_interface_on_failure(conn_err, log_cb, dir_tag);
            const auto connect_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t_connect_start).count();
            if (log_cb) {
                log_cb("WARN", "SOCKS5 CONNECT_ERR [" + dir_tag + "] target=" + target_ep
                               + " adapter='" + iface_copy.name + "' " + bind_meta_pre
                               + " conn_err=" + std::to_string(conn_err) + "(" + sock_err_name(conn_err) + ")"
                               + " connect_ms=" + std::to_string(connect_ms));
            }
            if (trace_cb) trace_cb("CONNECT_ERR", target_ep, 0, iface_copy.name, iface_copy.ipv4, 0, 0,
                                   (bound ? "connect_failed_bound " : "connect_failed_unbound ") + bind_meta_pre
                                   + " conn_err=" + std::to_string(conn_err) + "(" + sock_err_name(conn_err) + ")"
                                   + " connect_ms=" + std::to_string(connect_ms));
            uint8_t fail[10] = {0x05, 0x05, 0x00, 0x01, 0,0,0,0, 0,0};
            send_all(cfd, fail, 10);
            close_sock(rfd);
            close_sock(cfd);
            return;
        }

        const auto t_relay_start = std::chrono::steady_clock::now();
        const auto connect_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t_relay_start - t_connect_start).count();
        std::string actual_local = (bdiag.local_ip.empty() ? iface_copy.ipv4 : bdiag.local_ip) + ":" + std::to_string(bdiag.local_port);
        {
            sockaddr_in lsa{};
            socklen_t lsalen = sizeof(lsa);
            if (::getsockname(rfd, reinterpret_cast<sockaddr*>(&lsa), &lsalen) == 0) {
                char lbuf[INET_ADDRSTRLEN] = {};
                if (::inet_ntop(AF_INET, &lsa.sin_addr, lbuf, sizeof(lbuf))) {
                    actual_local = std::string(lbuf) + ":" + std::to_string(ntohs(lsa.sin_port));
                }
            }
        }
        const std::string bind_meta = "dir=" + dir_tag
            + " if_index=" + std::to_string(bdiag.if_index)
            + " unicast_if_rc=" + std::to_string(bdiag.unicast_if_rc)
            + " bind_rc=" + std::to_string(bdiag.bind_rc)
            + " bind_os_err=" + std::to_string(bdiag.os_err)
            + " local=" + actual_local
            + " connect_ms=" + std::to_string(connect_ms);

        consecutive_connect_fails_.store(0, std::memory_order_relaxed);
        enable_tcp_keepalive(rfd);
        ++routed_conns_;
        ++active_conns_;
        {
            std::lock_guard<std::mutex> lk(mu_);
            recent_targets_.push_back(target_ep);
            if (recent_targets_.size() > 12) recent_targets_.erase(recent_targets_.begin());
        }
        if (log_cb) {
            log_cb(bound ? "INFO" : "WARN", std::string(bound ? "SOCKS5 CONNECT_OK [" : "SOCKS5 ADAPTER_BIND_FALLBACK [") + dir_tag + "] target=" + target_ep
                           + " adapter='" + iface_copy.name + "' bound=" + (bound ? "true" : "false")
                           + " " + bind_meta);
        }
        if (trace_cb) {
            trace_cb("CONNECT_OK", target_ep, 0, iface_copy.name, iface_copy.ipv4, 0, 0,
                     (bound ? "bound_ok " : "unbound_fallback ") + bind_meta);
        }

        // Buffers (4 MB SO_SNDBUF & SO_RCVBUF) and TCP_NODELAY already configured pre-connect above.

        uint8_t ok[10] = {0x05, 0x00, 0x00, 0x01, 127, 0, 0, 1, 0, 0};
        if (!send_all(cfd, ok, 10)) {
            --active_conns_;
            close_sock(rfd);
            close_sock(cfd);
            return;
        }

        std::atomic<uint64_t> conn_tx{0};
        std::atomic<uint64_t> conn_rx{0};
        std::atomic<int> c2r_err{0};
        std::atomic<int> r2c_err{0};
        std::thread t1(pipe_one_way, cfd, rfd, &bytes_tx_, &conn_tx, &c2r_err);
        pipe_one_way(rfd, cfd, &bytes_rx_, &conn_rx, &r2c_err);
        if (t1.joinable()) t1.join();
        --active_conns_;
        const int r2c = r2c_err.load(std::memory_order_relaxed);
        const int c2r = c2r_err.load(std::memory_order_relaxed);
        if (r2c == 10053 || r2c == 10054 || r2c == 10060 || c2r == 10053 || c2r == 10054) {
            maybe_refresh_interface_on_failure(r2c ? r2c : c2r, log_cb, dir_tag);
        }
        if (trace_cb) {
            const auto dur_ms = std::max<int64_t>(1, std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t_relay_start).count());
            const int64_t txv = static_cast<int64_t>(conn_tx.load());
            const int64_t rxv = static_cast<int64_t>(conn_rx.load());
            const int64_t tx_kbps = (txv * 8) / dur_ms;
            const int64_t rx_kbps = (rxv * 8) / dur_ms;
            const int e1 = c2r_err.load();
            const int e2 = r2c_err.load();
            const bool is_happy_eyeballs = (txv == 0 && rxv == 0 && dur_ms < 500 && e1 == 10053 && e2 == 0);
            const std::string detail = std::string(is_happy_eyeballs ? "happy_eyeballs_cancel dur_ms=" : "relay_done dur_ms=") + std::to_string(dur_ms)
                + " tx_kbps=" + std::to_string(tx_kbps)
                + " rx_kbps=" + std::to_string(rx_kbps)
                + " c2r_err=" + std::to_string(e1) + "(" + sock_err_name(e1) + ")"
                + " r2c_err=" + std::to_string(e2) + "(" + sock_err_name(e2) + ")"
                + " active=" + std::to_string(active_conns_.load())
                + " routed=" + std::to_string(routed_conns_.load());
            trace_cb("RELAY_CLOSE", target_ep, txv + rxv, iface_copy.name, iface_copy.ipv4, txv, rxv, detail);
        }
        close_sock(rfd);
        close_sock(cfd);
    }

    mutable std::mutex mu_;
    NetworkInterfaceInfo iface_;
    LogFn logger_;
    TraceFn trace_cb_;
    std::string direction_tag_ = "AUTO";
    std::atomic<sock_t> listen_fd_{kInvalidSock};
    std::atomic<uint16_t> port_{0};
    std::atomic<bool> running_{false};
    std::atomic<uint64_t> routed_conns_{0};
    std::atomic<uint64_t> active_conns_{0};
    std::atomic<uint64_t> bytes_tx_{0};
    std::atomic<uint64_t> bytes_rx_{0};
    std::vector<std::string> recent_targets_;
    std::thread accept_thread_;
};

} // namespace tsb
