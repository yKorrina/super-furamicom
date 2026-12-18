#pragma once

#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <vector>

class System;

// Two-player play over TCP. Both machines run the same emulation in lock
// step: the host sends its machine state once, then each side sends its pad
// a few frames ahead of time and a frame only runs when both pads are known.
class Netplay {
public:
    enum class Role { Off, Host, Client };
    enum class Phase { Idle, Waiting, Syncing, Playing, Failed };

    static constexpr uint16_t kDefaultPort = 7845;
    static constexpr int kDelay = 3;

    ~Netplay();
    bool host(uint16_t port, std::string& error);
    bool join(const std::string& address, uint16_t port, std::string& error);
    void stop();

    // Call every frame. Returns true when the next frame may run, with both pads filled in.
    bool pump(System& sys, uint16_t local_pad, uint16_t& pad1, uint16_t& pad2);
    void frameDone(System& sys);

    // the host's emulation options, which the other side copies
    int superfx_speed = 100;
    bool sprite_limit = true;
    bool echo = true;

    Role role() const { return my_role; }
    Phase phase() const { return state; }
    bool active() const { return my_role != Role::Off; }
    const std::string& status() const { return message; }

private:
    Role my_role = Role::Off;
    Phase state = Phase::Idle;
    std::string message;
    intptr_t listener = -1;
    intptr_t peer = -1;
    std::vector<uint8_t> inbox;
    uint32_t frame = 0;
    std::map<uint32_t, uint16_t> remote_pads;
    std::map<uint32_t, uint16_t> local_pads;
    std::map<uint32_t, uint32_t> remote_checks, local_checks;
    bool sent_hello = false;
    bool peer_closed = false;

    void fail(const std::string& why);
    bool sendMessage(uint8_t type, const std::vector<uint8_t>& payload);
    void receive(System& sys);
    void handle(System& sys, uint8_t type, const std::vector<uint8_t>& payload);
    static uint32_t crcOf(const System& sys);
};
