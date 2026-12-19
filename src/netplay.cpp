#include "netplay.hpp"

#include "superfx.hpp"
#include "system.hpp"

#include <chrono>
#include <cstring>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
using socklen = int;
namespace {
void closeSocket(intptr_t s) { closesocket((SOCKET)s); }
void nonBlocking(intptr_t s) { u_long on = 1; ioctlsocket((SOCKET)s, FIONBIO, &on); }
bool wouldBlock() { return WSAGetLastError() == WSAEWOULDBLOCK; }
bool startNetwork() {
    static bool started = false;
    if (!started) {
        WSADATA data;
        started = WSAStartup(MAKEWORD(2, 2), &data) == 0;
    }
    return started;
}
}
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
using socklen = socklen_t;
namespace {
void closeSocket(intptr_t s) { ::close((int)s); }
void nonBlocking(intptr_t s) { fcntl((int)s, F_SETFL, fcntl((int)s, F_GETFL, 0) | O_NONBLOCK); }
bool wouldBlock() { return errno == EAGAIN || errno == EWOULDBLOCK; }
bool startNetwork() { return true; }
}
#endif

namespace {

enum : uint8_t { MsgHello = 1, MsgState = 2, MsgInput = 3, MsgCheck = 4 };
constexpr uint32_t kMagic = 0x504E4653;   // "SFNP"
constexpr uint32_t kVersion = 4;
#ifdef MSG_NOSIGNAL
constexpr int kSendFlags = MSG_NOSIGNAL;
#else
constexpr int kSendFlags = 0;
#endif

void put32(std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; ++i) v.push_back((uint8_t)(x >> (i * 8))); }
uint32_t get32(const std::vector<uint8_t>& v, std::size_t at) {
    uint32_t x = 0;
    for (int i = 0; i < 4 && at + i < v.size(); ++i) x |= (uint32_t)v[at + i] << (i * 8);
    return x;
}

void tune(intptr_t s) {
    int on = 1;
    setsockopt((decltype(socket(0, 0, 0)))s, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&on), sizeof on);
    nonBlocking(s);
}

} // namespace

Netplay::~Netplay() { stop(); }

void Netplay::stop() {
    if (peer >= 0) closeSocket(peer);
    if (listener >= 0) closeSocket(listener);
    peer = listener = -1;
    my_role = Role::Off;
    state = Phase::Idle;
    inbox.clear();
    remote_pads.clear();
    local_pads.clear();
    remote_checks.clear();
    local_checks.clear();
    frame = 0;
    sent_hello = false;
    peer_closed = false;
}

void Netplay::fail(const std::string& why) {
    message = why;
    if (peer >= 0) closeSocket(peer);
    if (listener >= 0) closeSocket(listener);
    peer = listener = -1;
    state = Phase::Failed;
}

bool Netplay::host(uint16_t port, std::string& error) {
    stop();
    if (!startNetwork()) { error = "The network isn't available."; return false; }
    const auto s = socket(AF_INET, SOCK_STREAM, 0);
    if ((intptr_t)s < 0) { error = "Couldn't open a network socket."; return false; }
    int on = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&on), sizeof on);
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);
    if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || listen(s, 1) != 0) {
        closeSocket((intptr_t)s);
        error = "Port " + std::to_string(port) + " is already in use.";
        return false;
    }
    nonBlocking((intptr_t)s);
    listener = (intptr_t)s;
    my_role = Role::Host;
    state = Phase::Waiting;
    message = "Waiting for the other player on port " + std::to_string(port) + "...";
    return true;
}

bool Netplay::join(const std::string& address, uint16_t port, std::string& error) {
    stop();
    if (!startNetwork()) { error = "The network isn't available."; return false; }
    addrinfo hints{}, *found = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(address.c_str(), std::to_string(port).c_str(), &hints, &found) != 0 || !found) {
        error = "Couldn't find " + address + ".";
        return false;
    }
    const auto s = socket(found->ai_family, found->ai_socktype, found->ai_protocol);
    const bool ok = (intptr_t)s >= 0 && connect(s, found->ai_addr, (socklen)found->ai_addrlen) == 0;
    freeaddrinfo(found);
    if (!ok) {
        if ((intptr_t)s >= 0) closeSocket((intptr_t)s);
        error = "Couldn't connect to " + address + ":" + std::to_string(port) + ".";
        return false;
    }
    tune((intptr_t)s);
    peer = (intptr_t)s;
    my_role = Role::Client;
    state = Phase::Syncing;
    message = "Connected, getting the game from the host...";
    return true;
}

bool Netplay::sendMessage(uint8_t type, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> bytes;
    bytes.reserve(payload.size() + 5);
    bytes.push_back(type);
    put32(bytes, (uint32_t)payload.size());
    bytes.insert(bytes.end(), payload.begin(), payload.end());
    std::size_t sent = 0;
    const auto started = std::chrono::steady_clock::now();
    while (sent < bytes.size()) {
        const auto n = send((decltype(socket(0, 0, 0)))peer, reinterpret_cast<const char*>(bytes.data() + sent), (int)(bytes.size() - sent), kSendFlags);
        if (n > 0) { sent += (std::size_t)n; continue; }
        if (n < 0 && wouldBlock() && std::chrono::steady_clock::now() - started < std::chrono::seconds(10)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            continue;
        }
        peer_closed = true;
        return false;
    }
    return true;
}

uint32_t Netplay::crcOf(const System& sys) {
    uint32_t h = 2166136261u;
    const uint8_t* w = sys.bus.wramData();
    for (std::size_t i = 0; i < 0x20000; i += 7) h = (h ^ w[i]) * 16777619u;
    return h;
}

void Netplay::receive(System& sys) {
    if (peer < 0 || peer_closed) return;
    uint8_t buffer[16384];
    constexpr uint32_t kMaxMsg = 16 * 1024 * 1024;
    for (;;) {
        const auto n = recv((decltype(socket(0, 0, 0)))peer, reinterpret_cast<char*>(buffer), sizeof buffer, 0);
        if (n > 0) {
            if (inbox.size() + (std::size_t)n > kMaxMsg + 16) { fail("Connection sent too much data."); return; }
            inbox.insert(inbox.end(), buffer, buffer + n);
            continue;
        }
        if (n < 0 && wouldBlock()) break;
        peer_closed = true;
        break;
    }
    std::size_t at = 0;
    while (inbox.size() - at >= 5) {
        const uint32_t len = get32(inbox, at + 1);
        if (len > kMaxMsg) { fail("Invalid netplay packet."); return; }
        if (inbox.size() - at - 5 < len) break;
        const std::vector<uint8_t> payload(inbox.begin() + (std::ptrdiff_t)at + 5, inbox.begin() + (std::ptrdiff_t)(at + 5 + len));
        const uint8_t type = inbox[at];
        at += 5 + len;
        handle(sys, type, payload);
        if (state == Phase::Failed) return;
    }
    inbox.erase(inbox.begin(), inbox.begin() + (std::ptrdiff_t)at);
}

void Netplay::handle(System& sys, uint8_t type, const std::vector<uint8_t>& p) {
    switch (type) {
    case MsgHello: {
        if (p.size() < 12 || get32(p, 0) != kMagic || get32(p, 4) != kVersion) { fail("The other side runs a different version."); return; }
        if (get32(p, 8) != sys.romCRC()) { fail("The other player has a different ROM loaded."); return; }
        if (my_role == Role::Client && p.size() >= 24) {
            superfx_speed = (int)get32(p, 12);
            sprite_limit = get32(p, 16) != 0;
            echo = get32(p, 20) != 0;
            if (sys.cart && sys.cart->superfx()) sys.cart->superfx()->setSpeedPercent(superfx_speed);
            sys.ppu.setSpriteLimit(sprite_limit);
            sys.apu.setEchoEnabled(echo);
        }
        if (my_role == Role::Host) {
            std::vector<uint8_t> hello;
            put32(hello, kMagic);
            put32(hello, kVersion);
            put32(hello, sys.romCRC());
            put32(hello, (uint32_t)superfx_speed);
            put32(hello, sprite_limit ? 1 : 0);
            put32(hello, echo ? 1 : 0);
            if (!sendMessage(MsgHello, hello) || !sendMessage(MsgState, sys.saveState())) {
                fail("The connection was lost.");
                return;
            }
            frame = 0;
            state = Phase::Playing;
            message = "Playing online as player 1";
        }
        break;
    }
    case MsgState: {
        std::string error;
        if (my_role != Role::Client || !sys.loadState(p, error)) { fail("Couldn't load the host's game: " + error); return; }
        frame = 0;
        state = Phase::Playing;
        message = "Playing online as player 2";
        break;
    }
    case MsgInput:
        if (p.size() >= 6) remote_pads[get32(p, 0)] = (uint16_t)(p[4] | p[5] << 8);
        break;
    case MsgCheck:
        if (p.size() >= 8) remote_checks[get32(p, 0)] = get32(p, 4);
        break;
    default:
        break;
    }
}

bool Netplay::pump(System& sys, uint16_t local_pad, uint16_t& pad1, uint16_t& pad2) {
    if (my_role == Role::Off || state == Phase::Failed) return false;
    if (state == Phase::Waiting) {
        sockaddr_in from{};
        socklen size = sizeof from;
        const auto s = accept((decltype(socket(0, 0, 0)))listener, reinterpret_cast<sockaddr*>(&from), &size);
        if ((intptr_t)s < 0) return false;
        tune((intptr_t)s);
        peer = (intptr_t)s;
        closeSocket(listener);
        listener = -1;
        state = Phase::Syncing;
        message = "Player 2 connected, sending the game...";
    }
    if (my_role == Role::Client && state == Phase::Syncing && !sent_hello) {
        std::vector<uint8_t> hello;
        put32(hello, kMagic);
        put32(hello, kVersion);
        put32(hello, sys.romCRC());
        if (!sendMessage(MsgHello, hello)) {
            fail("The connection was lost.");
            return false;
        }
        sent_hello = true;
    }
    receive(sys);
    if (state != Phase::Playing) {
        if (peer_closed) fail("The other player left.");
        return false;
    }

    const uint32_t ahead = frame + kDelay;
    if (!local_pads.count(ahead)) {
        local_pads[ahead] = local_pad;
        std::vector<uint8_t> msg;
        put32(msg, ahead);
        msg.push_back((uint8_t)local_pad);
        msg.push_back((uint8_t)(local_pad >> 8));
        if (!peer_closed) sendMessage(MsgInput, msg);
    }
    const auto lp = local_pads.find(frame);
    const auto rp = remote_pads.find(frame);
    const uint16_t mine = lp != local_pads.end() ? lp->second : 0;
    uint16_t theirs = 0;
    if (frame >= (uint32_t)kDelay) {
        if (rp == remote_pads.end()) {
            if (peer_closed) fail("The other player left.");
            return false;
        }
        theirs = rp->second;
    }
    pad1 = my_role == Role::Host ? mine : theirs;
    pad2 = my_role == Role::Host ? theirs : mine;
    return true;
}

void Netplay::frameDone(System& sys) {
    if (state != Phase::Playing) return;
    if (frame % 120 == 0) {
        const uint32_t crc = crcOf(sys);
        local_checks[frame] = crc;
        std::vector<uint8_t> msg;
        put32(msg, frame);
        put32(msg, crc);
        if (!peer_closed) sendMessage(MsgCheck, msg);
    }
    for (auto it = remote_checks.begin(); it != remote_checks.end();) {
        const auto mine = local_checks.find(it->first);
        if (mine == local_checks.end()) { ++it; continue; }
        if (mine->second != it->second) {
            fail("The two games went out of sync at frame " + std::to_string(it->first) + ".");
            return;
        }
        local_checks.erase(mine);
        it = remote_checks.erase(it);
    }
    local_pads.erase(frame);
    remote_pads.erase(frame);
    ++frame;
}
