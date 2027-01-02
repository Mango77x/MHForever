// What mhf-vpn keeps of an OpenVPN certificate file: the connection, and nothing that could run or write something.

#include "profile.hpp"

#include "check.hpp"

#include <string>

namespace {

bool has(const std::string &text, const std::string &part) { return text.find(part) != std::string::npos; }

void keeps_the_connection() {
    const auto p = mhf::vpn::read_profile("client\r\ndev tun\r\nproto udp\r\nremote vpn.example 1195\r\nremote vpn.example 443 tcp\r\n"
                                          "cipher AES-256-CBC\r\ncomp-lzo\r\nuser nobody\r\ngroup nogroup\r\n"
                                          "<ca>\r\n-----BEGIN-----\r\nup /bin/sh\r\n-----END-----\r\n</ca>\r\nkey-direction 1\r\n");
    MHF_CHECK(p.error.empty());
    MHF_CHECK(p.remotes.size() == 2);
    MHF_CHECK(p.remotes[0].host == "vpn.example" && p.remotes[0].port == "1195" && !p.remotes[0].tcp);
    MHF_CHECK(p.remotes[1].port == "443" && p.remotes[1].tcp);
    MHF_CHECK(has(p.config, "cipher AES-256-CBC\n") && has(p.config, "comp-lzo\n") && has(p.config, "key-direction 1\n"));
    MHF_CHECK(has(p.config, "<ca>\n-----BEGIN-----\nup /bin/sh\n-----END-----\n</ca>\n")); // text of a file, not a setting
    MHF_CHECK(has(p.config, "dev-type tun"));
    MHF_CHECK(!has(p.config, "nobody") && !has(p.config, "nogroup") && !has(p.config, "remote "));
}

void leaves_out_what_acts() {
    const auto p = mhf::vpn::read_profile("client\nremote a 1\nup /tmp/x\n--down /tmp/x\nplugin /tmp/x.so\nscript-security 2\nlog /tmp/log\n"
                                          "status /tmp/s\nmanagement 127.0.0.1 1\ntls-verify /tmp/x\nsetenv X y\nroute-up /tmp/x\nconfig /tmp/other\n"
                                          "daemon\nwritepid /tmp/p\niproute /tmp/x\n<up>\n/tmp/x\n</up>\n");
    MHF_CHECK(p.error.empty());
    MHF_CHECK(!has(p.config, "/tmp/"));
    MHF_CHECK(!has(p.config, "script-security") && !has(p.config, "setenv") && !has(p.config, "daemon"));
    MHF_CHECK(p.left_out.size() == 15);
}

void connection_blocks() {
    const auto p = mhf::vpn::read_profile("client\nproto tcp\nport 7\ndev tap0\n<connection>\nremote a\nproto udp\nport 9\n</connection>\nremote b\n");
    MHF_CHECK(p.remotes.size() == 2);
    MHF_CHECK(p.remotes[0].port == "9" && !p.remotes[0].tcp);
    MHF_CHECK(p.remotes[1].port == "7" && p.remotes[1].tcp);
    MHF_CHECK(has(p.config, "dev-type tap"));
}

void refuses() {
    MHF_CHECK(!mhf::vpn::read_profile("").error.empty());
    MHF_CHECK(!mhf::vpn::read_profile("<html>\nno\n</html>\n").error.empty());
    MHF_CHECK(!mhf::vpn::read_profile("client\nremote a 1\n<ca>\ncut").error.empty());
    MHF_CHECK(!mhf::vpn::read_profile("client\nremote a 99999\n").error.empty());
    MHF_CHECK(!mhf::vpn::read_profile("client\nremote a 1\nauth-user-pass\n").error.empty());
}

void reads_the_log() {
    MHF_CHECK(mhf::vpn::pushed_gateway("PUSH: Received control message: 'PUSH_REPLY,route-gateway 10.8.0.1,topology subnet'") == "10.8.0.1");
    MHF_CHECK(mhf::vpn::pushed_gateway("PUSH: Received control message: 'PUSH_REPLY,topology net30'").empty());
    MHF_CHECK(!mhf::vpn::fatal_reason("AUTH: Received control message: AUTH_FAILED").empty());
    MHF_CHECK(!mhf::vpn::fatal_reason("VERIFY ERROR: depth=0, error=certificate has expired").empty());
    MHF_CHECK(mhf::vpn::fatal_reason("TLS Error: TLS handshake failed").empty()); // may work the next time
}

} // namespace

int main() {
    keeps_the_connection();
    leaves_out_what_acts();
    connection_blocks();
    refuses();
    reads_the_log();
    return mhf::test::finish("vpn profile");
}
