# A VPN server to test against: an OpenVPN server and an ad hoc server that is only on the VPN and has no relay.
FROM debian:trixie-slim
RUN apt-get update && apt-get install -y --no-install-recommends python3 openssl openvpn iproute2
COPY adhoc_server.py start.sh /
CMD ["bash", "/start.sh"]
