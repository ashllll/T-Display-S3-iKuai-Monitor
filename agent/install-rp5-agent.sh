#!/usr/bin/env bash
# install-rp5-agent.sh — install the read-only status agent on rp5 (idempotent).
#
#   sudo bash install-rp5-agent.sh /tmp/rp5-agent.py
#
# Does three things, each safe to repeat:
#   1. installs /usr/local/bin/rp5-agent.py + rp5-agent.service
#   2. adds one nft input rule (192.168.0.0/24 -> tcp/8799) to /etc/nftables.conf
#   3. reloads nftables, enables and (re)starts the service
set -euo pipefail

SRC="${1:-/tmp/rp5-agent.py}"
AGENT=/usr/local/bin/rp5-agent.py
UNIT=/etc/systemd/system/rp5-agent.service
NFT=/etc/nftables.conf
PORT=8799

[ "$(id -u)" -eq 0 ] || { echo "run with sudo" >&2; exit 1; }
[ -f "$SRC" ] || { echo "missing source: $SRC" >&2; exit 1; }

install -m 0755 "$SRC" "$AGENT"

cat > "$UNIT" <<'UNIT_EOF'
[Unit]
Description=rp5-agent (read-only metrics for the T-Display-S3 monitor)
After=network-online.target
Wants=network-online.target

[Service]
Type=simple
ExecStart=/usr/bin/python3 -u /usr/local/bin/rp5-agent.py
Restart=always
RestartSec=2
User=root
ProtectSystem=strict
ProtectHome=read-only
PrivateTmp=yes
NoNewPrivileges=yes
StandardOutput=journal
StandardError=journal

[Install]
WantedBy=multi-user.target
UNIT_EOF

if grep -q "tcp dport $PORT" "$NFT"; then
    echo "nft: rule for $PORT already present"
else
    cp -a "$NFT" "$NFT.bak-$(date +%Y%m%d-%H%M%S)"
    python3 - "$NFT" "$PORT" <<'PY_EOF'
import sys
path, port = sys.argv[1], sys.argv[2]
text = open(path, encoding="utf-8").read()
anchor = '\t\tiifname { "wan0", "wlan0" } ip saddr 192.168.0.0/24 tcp dport 22 accept\n'
assert text.count(anchor) == 1, "SSH anchor line not found exactly once"
block = anchor + (
    "\n\t\t# Read-only status endpoint for the T-Display-S3 monitor.\n"
    '\t\tiifname { "wan0", "wlan0" } ip saddr 192.168.0.0/24 tcp dport %s accept\n' % port
)
open(path, "w", encoding="utf-8").write(text.replace(anchor, block))
print("nft: rule for", port, "inserted")
PY_EOF
fi

nft -c -f "$NFT"
nft -f "$NFT"

systemctl daemon-reload
systemctl enable rp5-agent.service >/dev/null 2>&1 || true
systemctl restart rp5-agent.service
sleep 1
systemctl is-active rp5-agent.service
curl -fsS "http://127.0.0.1:$PORT/health" && echo
echo "install complete"
