#pragma once

// Reads an OpenVPN certificate file (.ovpn) into a configuration mhf-vpn can run without root (docs/29-hunterverse.md).
// Only settings that describe the connection are kept: nothing in the file can run a program, write a file or change the
// user OpenVPN runs as.

#include <string>
#include <vector>

namespace mhf::vpn {

struct Remote {
    std::string host;
    std::string port = "1194";
    bool tcp = false;
};

struct Profile {
    std::vector<Remote> remotes;
    std::string config;                // what OpenVPN gets, without the remotes
    std::vector<std::string> left_out; // names of the settings that were not kept
    std::string error;                 // for the player; empty when the file can be used
};

[[nodiscard]] Profile read_profile(const std::string &text);

// The address and the gateway OpenVPN's log says the server gave, for "PUSH_REPLY,...": "" when it says none.
[[nodiscard]] std::string pushed_gateway(const std::string &line);
// What a line of OpenVPN's log means for the player when the connection cannot work; "" for any other line.
[[nodiscard]] std::string fatal_reason(const std::string &line);

} // namespace mhf::vpn
