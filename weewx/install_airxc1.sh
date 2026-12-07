#!/usr/bin/env bash
set -euo pipefail

# ============================================================================
# Automated Installer for WeeWX Airx C1 Air Quality Service (PM1.0 / PM2.5 / PM10)
# Supports WeeWX 4.x (/usr/share/weewx/user) and WeeWX 5.x (/etc/weewx/bin/user)
# Supports both local run (`sudo bash install_airxc1.sh`) and one-liner curl pipe:
#   curl -fsSL https://raw.githubusercontent.com/lyuxingliu/airx-c1-esp32c3-weewx/main/weewx/install_airxc1.sh | sudo bash
# Completely isolated from VindriktningService (port 8088).
# ============================================================================

RAW_BASE="https://raw.githubusercontent.com/lyuxingliu/airx-c1-esp32c3-weewx/main/weewx"
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]:-$0}")" 2>/dev/null && pwd || echo "/tmp")"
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

echo "[1/7] Installing airxc1_service.py into $USER_DIR ..."
TMP_SVC=""
if [[ -f "$SCRIPT_DIR/airxc1_service.py" ]]; then
  SVC_SRC="$SCRIPT_DIR/airxc1_service.py"
else
  TMP_SVC="$(mktemp /tmp/airxc1_service.XXXXXX.py)"
  echo "  -> Downloading airxc1_service.py from GitHub ..."
  curl -fsSL "${RAW_BASE}/airxc1_service.py" -o "$TMP_SVC"
  SVC_SRC="$TMP_SVC"
fi
install -m 644 "$SVC_SRC" "$USER_DIR/airxc1_service.py"
[[ -n "$TMP_SVC" ]] && rm -f "$TMP_SVC"
if id -u weewx >/dev/null 2>&1; then
  chown weewx:weewx "$USER_DIR/airxc1_service.py"
fi

echo "[2/7] Registering ug/m^3 unit groups in $USER_DIR/extensions.py ..."
EXT_FILE="$USER_DIR/extensions.py"
touch "$EXT_FILE"
if ! grep -q "airx_pm2_5" "$EXT_FILE"; then
  cat >> "$EXT_FILE" <<'EXTEOF'

# --- Airx C1 PM1.0 / PM2.5 / PM10 unit group registration ---
import weewx.units
weewx.units.obs_group_dict['airx_pm1_0'] = 'group_concentration'
weewx.units.obs_group_dict['airx_pm2_5'] = 'group_concentration'
weewx.units.obs_group_dict['airx_pm10']  = 'group_concentration'
EXTEOF
  echo "  -> Added group_concentration mappings to extensions.py."
else
  echo "  -> Unit group mappings already present in extensions.py."
fi
if id -u weewx >/dev/null 2>&1; then
  chown weewx:weewx "$EXT_FILE"
fi

echo "[3/7] Ensuring airx_pm1_0, airx_pm2_5, airx_pm10 columns exist in WeeWX database ..."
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
else
  echo "  -> [WARN] weectl not found; if running WeeWX 4.x, add columns via wee_database --add-column."
fi

API_TOKEN="${API_TOKEN:-$(python3 -c 'import secrets; print(secrets.token_hex(24))')}"

echo "[4/7] Backing up and updating $WEEWX_CONF ..."
cp -a "$WEEWX_CONF" "${WEEWX_CONF}.bak.$(date +%Y%m%d%H%M%S)"

python3 - "$WEEWX_CONF" "$PORT" "$API_TOKEN" <<'PYEOF'
import os, sys
from configobj import ConfigObj

conf_path, port, api_token = sys.argv[1], sys.argv[2], sys.argv[3]
cfg = ConfigObj(conf_path, file_error=True, encoding="utf-8")

# Preserve existing api_token if user already installed once and didn't pass API_TOKEN
existing_token = ""
if "AirxC1" in cfg:
    existing_token = str(cfg["AirxC1"].get("api_token", "")).strip()
else:
    cfg["AirxC1"] = {}

final_token = os.environ.get("API_TOKEN", "").strip() or existing_token or api_token
cfg["AirxC1"]["bind_address"] = "0.0.0.0"
cfg["AirxC1"]["port"] = port
cfg["AirxC1"]["api_path"] = "/api/v1/airxc1"
cfg["AirxC1"]["api_token"] = final_token
cfg["AirxC1"]["stale_timeout"] = "300"

services = cfg["Engine"]["Services"]
data_svcs = services.get("data_services", [])
if isinstance(data_svcs, str):
    data_svcs = [s.strip() for s in data_svcs.split(",") if s.strip()]
target = "user.airxc1_service.AirxC1Service"
if target not in data_svcs:
    data_svcs.append(target)
services["data_services"] = data_svcs

# Add airx_pm1_0 / airx_pm2_5 / airx_pm10 to Seasons skin if present
try:
    seasons = cfg["StdReport"]["SeasonsReport"]
    if "DisplayOptions" not in seasons:
        seasons["DisplayOptions"] = {}
    obs = seasons["DisplayOptions"].get("observations_current", [])
    if isinstance(obs, str):
        obs = [obs]
    if obs:
        for col in ("airx_pm1_0", "airx_pm2_5", "airx_pm10"):
            if col not in obs:
                obs.append(col)
        seasons["DisplayOptions"]["observations_current"] = obs
except KeyError:
    pass

# Add clean display labels in weewx.conf [StdReport] -> [[Defaults]] -> [[[Labels]]] -> [[[[Generic]]]]
try:
    std_rep = cfg.setdefault("StdReport", {})
    defaults = std_rep.setdefault("Defaults", {})
    labels = defaults.setdefault("Labels", {})
    generic = labels.setdefault("Generic", {})
    generic.setdefault("airx_pm1_0", "Airx C1 PM1.0")
    generic.setdefault("airx_pm2_5", "Airx C1 PM2.5")
    generic.setdefault("airx_pm10",  "Airx C1 PM10")
except Exception:
    pass

cfg.write()
print(f"FINAL_TOKEN={final_token}")

# Also add to Belchertown skin station_observations and graphs.conf if installed
bt_dir = "/etc/weewx/skins/Belchertown"
bt_skin = os.path.join(bt_dir, "skin.conf")
if os.path.isfile(bt_skin):
    bt = ConfigObj(bt_skin, encoding="utf-8")
    extras = bt.get("Extras", {})
    obs = extras.get("station_observations")
    if isinstance(obs, list):
        changed = False
        for col in ("airx_pm1_0", "airx_pm2_5", "airx_pm10"):
            if not any(col in x for x in obs):
                obs.append(f"{col}(data_binding=wx_binding)")
                changed = True
        if changed:
            extras["station_observations"] = obs
            bt.write()
            print("Updated Belchertown station_observations.")

bt_graphs = os.path.join(bt_dir, "graphs.conf")
bt_graphs_ex = os.path.join(bt_dir, "graphs.conf.example")
if not os.path.isfile(bt_graphs) and os.path.isfile(bt_graphs_ex):
    import shutil
    shutil.copy2(bt_graphs_ex, bt_graphs)

if os.path.isfile(bt_graphs):
    gc = ConfigObj(bt_graphs, encoding="utf-8")
    g_changed = False
    for sec_name in ("homepage", "day", "week", "month", "year"):
        if sec_name in gc and isinstance(gc[sec_name], dict):
            if "chart_airxc1_pm" not in gc[sec_name]:
                gc[sec_name]["chart_airxc1_pm"] = {
                    "title": "Airx C1 空氣品質 (PM1.0 / PM2.5 / PM10)",
                    "airx_pm1_0": {"name": "PM1.0", "color": "#38bdf8"},
                    "airx_pm2_5": {"name": "PM2.5", "color": "#f59e0b"},
                    "airx_pm10":  {"name": "PM10",  "color": "#a855f7"},
                }
                g_changed = True
    if g_changed:
        gc.write()
        print("Added combined Airx C1 PM1.0/PM2.5/PM10 chart to Belchertown graphs.conf.")
PYEOF

ACTUAL_TOKEN="$(python3 - "$WEEWX_CONF" <<'PYEOF'
import sys
from configobj import ConfigObj
print(ConfigObj(sys.argv[1], encoding="utf-8")["AirxC1"]["api_token"])
PYEOF
)"

echo "[5/7] Checking firewall (UFW) ..."
if command -v ufw >/dev/null 2>&1 && ufw status | grep -q "Status: active"; then
  ufw allow "${PORT}/tcp" comment "WeeWX Airx C1 PM1.0/PM2.5/PM10 API"
fi

echo "[6/7] Restarting WeeWX service ..."
systemctl restart weewx
sleep 3
systemctl is-active --quiet weewx

echo "[7/7] Verifying HTTP health endpoint ..."
curl -fsS "http://127.0.0.1:${PORT}/health"
HOST_IP="$(hostname -I 2>/dev/null | awk '{print $1}')"
HOST_IP="${HOST_IP:-<WEEWX_SERVER_IP>}"
echo ""
echo "============================================================"
echo " Installation complete!"
echo " WeeWX API Endpoint : http://${HOST_IP}:${PORT}/api/v1/airxc1"
echo " WeeWX Bearer Token : ${ACTUAL_TOKEN}"
echo " (Enter this token into the ESP32-C3 Web UI -> WeeWX settings)"
echo "============================================================"
