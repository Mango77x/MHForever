#include "profile.hpp"

#include <algorithm>
#include <array>
#include <sstream>
#include <string_view>

namespace mhf::vpn {

namespace {

// Settings kept as they are. Everything else is left out: what this program sets itself (dev, remote, proto, nobind),
// what runs programs (up, down, plugin, ...), what writes files (log, status, ...) and what needs root (user, group).
constexpr std::array kKept{
    std::string_view{"client"}, std::string_view{"tls-client"}, std::string_view{"pull"}, std::string_view{"cipher"},
    std::string_view{"data-ciphers"}, std::string_view{"data-ciphers-fallback"}, std::string_view{"ncp-ciphers"},
    std::string_view{"auth"}, std::string_view{"comp-lzo"}, std::string_view{"compress"}, std::string_view{"remote-cert-tls"},
    std::string_view{"remote-cert-eku"}, std::string_view{"remote-cert-ku"}, std::string_view{"verify-x509-name"},
    std::string_view{"verify-hash"}, std::string_view{"peer-fingerprint"}, std::string_view{"key-direction"},
    std::string_view{"keepalive"}, std::string_view{"ping"}, std::string_view{"ping-restart"}, std::string_view{"reneg-sec"},
    std::string_view{"reneg-bytes"}, std::string_view{"reneg-pkts"}, std::string_view{"hand-window"}, std::string_view{"tran-window"},
    std::string_view{"tls-timeout"}, std::string_view{"tun-mtu"}, std::string_view{"link-mtu"}, std::string_view{"tun-mtu-extra"},
    std::string_view{"fragment"}, std::string_view{"mssfix"}, std::string_view{"float"}, std::string_view{"explicit-exit-notify"},
    std::string_view{"tls-version-min"}, std::string_view{"tls-version-max"}, std::string_view{"tls-cipher"},
    std::string_view{"tls-ciphersuites"}, std::string_view{"tls-groups"}, std::string_view{"ecdh-curve"},
    std::string_view{"tls-cert-profile"}, std::string_view{"topology"}, std::string_view{"route"}, std::string_view{"route-gateway"},
    std::string_view{"route-metric"}, std::string_view{"route-delay"}, std::string_view{"ifconfig"}, std::string_view{"sndbuf"},
    std::string_view{"rcvbuf"}, std::string_view{"replay-window"}, std::string_view{"auth-retry"}, std::string_view{"providers"},
    std::string_view{"push-peer-info"},
};
// These name a file, or are followed by its text in the certificate file itself (<ca> ... </ca>).
constexpr std::array kFiles{
    std::string_view{"ca"}, std::string_view{"cert"}, std::string_view{"key"}, std::string_view{"extra-certs"},
    std::string_view{"tls-auth"}, std::string_view{"tls-crypt"}, std::string_view{"tls-crypt-v2"}, std::string_view{"pkcs12"},
    std::string_view{"crl-verify"}, std::string_view{"secret"}, std::string_view{"auth-user-pass"},
};

template <typename List>
bool has(const List &list, std::string_view name) { return std::find(list.begin(), list.end(), name) != list.end(); }

std::string trim(const std::string &s) {
    const auto a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

std::vector<std::string> words(const std::string &line) {
    std::istringstream in(line);
    std::vector<std::string> out;
    for (std::string w; in >> w;) {
        if (w[0] == '#' || w[0] == ';') break;
        out.push_back(w);
    }
    return out;
}

bool is_port(const std::string &s) {
    return !s.empty() && s.size() <= 5 && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; }) && std::stoi(s) >= 1 && std::stoi(s) <= 65535;
}

} // namespace

Profile read_profile(const std::string &text) {
    Profile p;
    // A server, and whether its own line said the protocol and the port: else its <connection> block's apply, else the
    // file's.
    struct Found {
        Remote remote;
        bool own_proto = false, own_port = false;
    };
    std::vector<Found> found;
    bool tcp = false, in_connection = false, client = false, tap = false;
    std::string port = "1194", connection_port;
    std::size_t connection_first = 0; // the first server of the <connection> block being read
    int connection_tcp = -1;          // its protocol: -1 not said, 0 UDP, 1 TCP
    std::istringstream in(text.rfind("\xEF\xBB\xBF", 0) == 0 ? text.substr(3) : text);
    for (std::string raw; std::getline(in, raw);) {
        const std::string line = trim(raw);
        if (line.empty() || line[0] == '#' || line[0] == ';') continue;
        if (line == "<connection>") {
            in_connection = true;
            connection_first = found.size();
            connection_tcp = -1;
            connection_port.clear();
            continue;
        }
        if (line == "</connection>") {
            for (std::size_t i = connection_first; i < found.size(); ++i) {
                if (connection_tcp >= 0 && !found[i].own_proto) { found[i].remote.tcp = connection_tcp == 1; found[i].own_proto = true; }
                if (!connection_port.empty() && !found[i].own_port) { found[i].remote.port = connection_port; found[i].own_port = true; }
            }
            in_connection = false;
            continue;
        }
        if (line[0] == '<' && line.back() == '>') { // a file's text
            const std::string name = line.substr(1, line.size() - 2), end = "</" + name + ">";
            std::string body;
            bool closed = false;
            while (std::getline(in, raw)) {
                if (trim(raw) == end) {
                    closed = true;
                    break;
                }
                while (!raw.empty() && raw.back() == '\r') raw.pop_back();
                body += raw + "\n";
            }
            if (!closed) {
                p.error = "The VPN certificate file is cut short. Download it again.";
                return p;
            }
            if (has(kFiles, name)) p.config += line + "\n" + body + end + "\n";
            else p.left_out.push_back(name);
            continue;
        }
        std::vector<std::string> w = words(line);
        if (w.empty()) continue;
        if (w[0].rfind("--", 0) == 0) w[0].erase(0, 2);
        const std::string &name = w[0];
        if (name == "remote" && w.size() >= 2) {
            Found f;
            f.remote.host = w[1];
            if (w.size() >= 3) {
                if (!is_port(w[2])) {
                    p.error = "The VPN certificate file names a port that is none: " + w[2].substr(0, 16);
                    return p;
                }
                f.remote.port = w[2];
                f.own_port = true;
            }
            if (w.size() >= 4) {
                f.remote.tcp = w[3].rfind("tcp", 0) == 0;
                f.own_proto = true;
            }
            found.push_back(f);
        } else if (name == "proto" && w.size() >= 2) {
            const bool is_tcp = w[1].rfind("tcp", 0) == 0;
            if (in_connection) connection_tcp = is_tcp ? 1 : 0;
            else tcp = is_tcp;
        } else if ((name == "port" || name == "rport") && w.size() >= 2 && is_port(w[1])) {
            (in_connection ? connection_port : port) = w[1];
        } else if (name == "dev" && w.size() >= 2) {
            tap = tap || w[1].rfind("tap", 0) == 0;
        } else if (name == "dev-type" && w.size() >= 2) {
            tap = w[1] == "tap";
        } else if (has(kFiles, name)) {
            if (name == "auth-user-pass" && w.size() < 2) {
                p.error = "This VPN certificate asks for a name and a password, which the game cannot give.";
                return p;
            }
            if (w.size() >= 2 && w[1] != "[inline]") p.config += line + "\n"; // "[inline]": the text follows in <name>
        } else if (has(kKept, name)) {
            client = client || name == "client" || name == "tls-client";
            p.config += line + "\n";
        } else if (name != "nobind" && name != "persist-key" && name != "persist-tun" && name != "resolv-retry" && name != "verb" && name != "mute") {
            p.left_out.push_back(name); // those six are in every such file, and mhf-vpn sets its own: not worth a line in the log
        }
    }
    for (Found &f : found) {
        if (!f.own_proto) f.remote.tcp = tcp;
        if (!f.own_port) f.remote.port = port;
        p.remotes.push_back(f.remote);
    }
    if (p.remotes.empty() || !client) {
        p.error = "This is not an OpenVPN certificate file (.ovpn).";
        return p;
    }
    p.config += tap ? "dev mhfvpn\ndev-type tap\n" : "dev mhfvpn\ndev-type tun\n";
    return p;
}

std::string pushed_gateway(const std::string &line) {
    const auto reply = line.find("PUSH_REPLY");
    if (reply == std::string::npos) return {};
    const auto at = line.find("route-gateway ", reply);
    if (at == std::string::npos) return {};
    const auto start = at + 14, end = line.find_first_not_of("0123456789.", start);
    return line.substr(start, end == std::string::npos ? std::string::npos : end - start);
}

std::string fatal_reason(const std::string &line) {
    const auto says = [&line](const char *text) { return line.find(text) != std::string::npos; };
    if (says("AUTH_FAILED")) return "The VPN server refused this certificate. Ask the people who gave it to you.";
    if (says("certificate has expired") || says("certificate expired")) return "The VPN certificate has expired. Ask for a new one.";
    if (says("certificate revoked")) return "The VPN certificate was revoked. Ask the people who gave it to you.";
    if (says("certificate is not yet valid")) return "The VPN certificate is not valid yet: check this computer's date and time.";
    if (says("private key password") || says("Private Key Password")) return "The VPN certificate's key has a password, which the game cannot give.";
    if (says("Cannot open TUN/TAP dev") || says("Cannot ioctl TUNSETIFF")) return "This system does not let the game make a VPN connection (/dev/net/tun). Run the VPN yourself and take the certificate out of the settings.";
    return {};
}

} // namespace mhf::vpn
