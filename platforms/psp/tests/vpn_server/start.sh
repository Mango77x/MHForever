#!/bin/bash
# Makes the keys (new every time, for nobody else), two certificate files in /out as a player gets them by e-mail, and
# starts both servers. TOPOLOGY: subnet or net30. PUBLIC_PORT: where the players reach the VPN, on 127.0.0.1.
set -euo pipefail
topology=${TOPOLOGY:-subnet} port=${PUBLIC_PORT:-21194} proto=${PROTO:-udp}
mkdir -p /keys && cd /keys
openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj "/CN=Test CA" -keyout ca.key -out ca.crt 2>/dev/null
issue() { # name, extended key usage
    openssl req -newkey rsa:2048 -nodes -subj "/CN=$1" -keyout "$1.key" -out "$1.csr" 2>/dev/null
    openssl x509 -req -in "$1.csr" -CA ca.crt -CAkey ca.key -CAcreateserial -days 2 -out "$1.crt" \
        -extfile <(printf 'extendedKeyUsage=%s\nkeyUsage=digitalSignature,keyEncipherment\n' "$2") 2>/dev/null
}
issue server serverAuth
openvpn --genkey secret ta.key
for who in alice bob; do
    issue "$who" clientAuth
    { # the kind of file such networks hand out, with the settings that need root
        printf 'client\ndev tun\nproto %s\nremote 127.0.0.1 %s\nresolv-retry infinite\nnobind\nuser nobody\ngroup nogroup\npersist-key\npersist-tun\n' "$proto" "$port"
        printf 'remote-cert-tls server\ndata-ciphers AES-256-GCM:AES-256-CBC\ncipher AES-256-CBC\ncomp-lzo\nverb 3\nkey-direction 1\n'
        for part in ca:ca.crt "cert:$who.crt" "key:$who.key" tls-auth:ta.key; do
            printf '<%s>\n' "${part%%:*}"; cat "${part#*:}"; printf '</%s>\n' "${part%%:*}"
        done
    } > "$who.ovpn"
done
openvpn --daemon --cd /keys --log /var/log/openvpn.log --dev tun --proto "${proto/tcp/tcp-server}" --port 1194 --topology "$topology" \
    --server 10.66.0.0 255.255.255.0 --client-to-client --keepalive 5 15 --comp-lzo \
    --data-ciphers AES-256-GCM:AES-256-CBC --dh none --ca ca.crt --cert server.crt --key server.key --tls-auth ta.key 0 \
    --push "redirect-gateway def1" --push "dhcp-option DNS 10.66.0.1"
until ip -4 addr show dev tun0 2>/dev/null | grep -q 'inet '; do sleep 0.2; done
install -m 644 alice.ovpn bob.ovpn /out/
touch /out/ready
exec python3 /adhoc_server.py 10.66.0.1 # only on the VPN
