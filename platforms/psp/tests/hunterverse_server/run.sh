#!/bin/bash
# test_hunterverse against the stand-in, over UDP and TCP and both ways OpenVPN hands out addresses. Needs Docker; the
# players run here, as a normal user. usage: run.sh <folder with test_hunterverse> <mhf-vpn> [mhf-openvpn]
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd) test=$1/test_hunterverse
export MHF_VPN_HELPER=$2
[ $# -ge 3 ] && export MHF_OPENVPN=$3
docker build -q -t mhf-hunterverse-test "$here" > /dev/null
name=mhf-hunterverse-test-$$ out=$(mktemp -d)
trap 'docker rm -f "$name" > /dev/null 2>&1 || true; rm -r "${out:?}"' EXIT
for proto in udp tcp; do for topology in subnet net30; do
    keys=$out/$proto-$topology
    mkdir "$keys"
    docker run -d --init --name "$name" --cap-add NET_ADMIN --device /dev/net/tun --memory 512m -e "PROTO=$proto" -e "TOPOLOGY=$topology" \
        -p "127.0.0.1:21194:1194/$proto" -v "$keys:/out" mhf-hunterverse-test > /dev/null
    for _ in $(seq 100); do [ -e "$keys/ready" ] && break; sleep 0.2; done
    sleep 1
    echo "== $proto, $topology"
    # net30 has no gateway the players could take for the server: they are told the address, as by HunterVerse's !ip.
    MHF_HUNTERVERSE_TEST="$keys/alice.ovpn:$keys/bob.ovpn" MHF_HUNTERVERSE_TEST_HOST=$([ "$topology" = subnet ] || echo 10.66.0.1) "$test" ||
        { docker logs "$name" | tail -20; docker exec "$name" tail -20 /var/log/openvpn.log; exit 1; }
    if docker logs "$name" 2>&1 | grep "THROWN OUT"; then exit 1; fi
    docker rm -f "$name" > /dev/null
done; done
