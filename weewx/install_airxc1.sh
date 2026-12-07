#!/usr/bin/env bash
set -euo pipefail

# ============================================================================
# Automated Installer for WeeWX Airx C1 Air Quality Service (PM1.0 / PM2.5 / PM10)
# Supports WeeWX 4.x (/usr/share/weewx/user) and WeeWX 5.x (/etc/weewx/bin/user)
# Completely isolated from VindriktningService (port 8088).
# ============================================================================

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WEEWX_CONF="${WEEWX_CONF:-/etc/weewx/weewx.conf}"
PORT="${PORT:-8089}"

if [[ $EUID -ne 0 ]]; then
  echo "Please run as root (sudo bash install_airxc1.sh)"
  exit 1
fi

if [[ ! -f "$WEEWX_CONF" ]]; then
  echo "[ERROR] WeeWX config not found at $WEEWX_CONF"
  exit 1
fi

if [[ -d "/etc/weewx/bin/user" ]]; then
  USER_DIR="/etc/weewx/bin/user"
elif [[ -d "/usr/share/weewx/user" ]]; then
  USER_DIR="/usr/share/weewx/user"
else
  echo "[ERROR] Could not find WeeWX user directory."
  exit 1
fi

echo "[1/6] Installing airxc1_service.py into $USER_DIR ..."
install -m 644 "$SCRIPT_DIR/airxc1_service.py" "$USER_DIR/airxc1_service.py"
if id -u weewx >/dev/null 2>&1; then
  chown weewx:weewx "$USER_DIR/airxc1_service.py"
fi

echo "[2/6] Ensuring airx_pm1_0, airx_pm2_5, airx_pm10 columns exist in WeeWX database ..."
if command -v weectl >/dev/null 2>&1; then
  for col in airx_pm1_0 airx_pm2_5 airx_pm10; do
    if weectl database add-column "$col" --type=REAL -y 2>&1 | tee /tmp/weectl_add_col.log; then
      echo "  -> Added $col column."
    elif grep -qi "duplicate column\|already exists" /tmp/weectl_add_col.log; then
      echo "  -> $col column already exists."
    else
      echo "  -> [WARN] Could not verify $col automatically; check /tmp/weectl_add_col.log"
    fi
    rm -f /tmp/weectl_add_col.log
  done
fi

API_TOKEN="${API_TOKEN:-$(python3 -c 'import secrets; print(secrets.token_hex(24))')}"

echo "[3/6] Backing up and updating $WEEWX_CONF ..."
cp -a "$WEEWX_CONF" "${WEEWX_CONF}.bak.$(date +%Y%m%d%H%M%S)"

python3 - "$WEEWX_CONF" "$PORT" "$API_TOKEN" <<'PYEOF'
import sys
from configobj import ConfigObj

conf_path, port, api_token = sys.argv[1], sys.argv[2], sys.argv[3]
cfg = ConfigObj(conf_path, file_error=True, encoding="utf-8")

if "AirxC1" not in cfg:
    cfg["AirxC1"] = {}
cfg["AirxC1"]["bind_address"] = "0.0.0.0"
cfg["AirxC1"]["port"] = port
cfg["AirxC1"]["api_path"] = "/api/v1/airxc1"
cfg["AirxC1"]["api_token"] = api_token
cfg["AirxC1"]["stale_timeout"] = "300"

services = cfg["Engine"]["Services"]
data_svcs = services.get("data_services", [])
if isinstance(data_svcs, str):
    data_svcs = [s.strip() for s in data_svcs.split(",") if s.strip()]
target = "user.airxc1_service.AirxC1Service"
if target not in data_svcs:
    data_svcs.append(target)
services["data_services"] = data_svcs

cfg.write()
print("Updated weewx.conf successfully.")
PYEOF

echo "[4/6] Checking firewall (UFW) ..."
if command -v ufw >/dev/null 2>&1 && ufw status | grep -q "Status: active"; then
  ufw allow "${PORT}/tcp" comment "WeeWX Airx C1 PM1.0/PM2.5/PM10 API"
fi

echo "[5/6] Restarting WeeWX service ..."
systemctl restart weewx
sleep 3
systemctl is-active --quiet weewx

echo "[6/6] Verifying HTTP health endpoint ..."
curl -fsS "http://127.0.0.1:${PORT}/health"
HOST_IP="$(hostname -I 2>/dev/null | awk '{print $1}')"
HOST_IP="${HOST_IP:-<WEEWX_SERVER_IP>}"
echo ""
echo "============================================================"
echo " Installation complete!"
echo " WeeWX API Endpoint : http://${HOST_IP}:${PORT}/api/v1/airxc1"
echo " WeeWX Bearer Token : ${API_TOKEN}"
echo " (Enter this token into the ESP32-C3 Web UI -> WeeWX settings)"
echo "============================================================"
