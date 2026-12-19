#!/usr/bin/env bash
# From the repository root: bash scripts/test_adhoc_local.sh --preset linux-clang
set -euo pipefail

temp=$(mktemp -d)
relay_pid=
proxy_pid=
cleanup() {
    if [[ -n "$proxy_pid" ]]; then
        kill "$proxy_pid" 2>/dev/null || true
        wait "$proxy_pid" 2>/dev/null || true
    fi
    if [[ -n "$relay_pid" ]]; then
        kill "$relay_pid" 2>/dev/null || true
        wait "$relay_pid" 2>/dev/null || true
    fi
    rm -rf "$temp"
}
trap cleanup EXIT
git init -q "$temp"
git -C "$temp" fetch -q --depth=1 https://github.com/Kethen/aemu_postoffice dc54fe53082e3d136f9eef393d2418e2765086b2
git -C "$temp" checkout -q --detach FETCH_HEAD
(
    cd "$temp/server_cpp"
    bash build_linux.sh
    sed -i 's/::FFFF:0.0.0.0/::FFFF:127.0.0.1/' config.json
    # The server relays no chat by default, and the test checks it.
    sed -i 's/"adhocctl_enable_chat":false/"adhocctl_enable_chat":true/' config.json
    grep -q '"adhocctl_enable_chat":true' config.json
)
(cd "$temp/server_cpp" && exec ./aemu_postoffice) > "$temp/relay.log" 2>&1 &
relay_pid=$!
sleep 1
if ! kill -0 "$relay_pid" 2>/dev/null; then
    cat "$temp/relay.log" >&2
    exit 1
fi
MHF_ADHOC_TEST_STRICT=1 MHF_ADHOC_TEST_JITTER=1 MHF_ADHOC_TEST_SERVER=127.0.0.1:27312 \
    ctest "$@" -V -R '^psp_adhocctl_server$' --timeout 120 --no-tests=error


python3 scripts/adhoc_fault_proxy.py > "$temp/proxy.log" 2>&1 &
proxy_pid=$!
sleep 1
if ! kill -0 "$proxy_pid" 2>/dev/null; then
    cat "$temp/proxy.log" >&2
    exit 1
fi
MHF_ADHOC_TEST_STRICT=1 MHF_ADHOC_TEST_JITTER=1 MHF_ADHOC_TEST_SERVER=127.0.0.1:27322 \
    ctest "$@" -V -R '^psp_adhocctl_server$' --timeout 120 --no-tests=error
