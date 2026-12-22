#!/bin/bash
# BananaTube launcher (Ports). Sets up the bundled libs and state/log dir, then runs the app and waits.
# Both panels are ours: run-port's one_panel_dark top follow leaves the bottom panel dark and names its backlight
# and connector (two lines) in /run/banana/panel-off. Keep that file in place so bananad keeps following DSI-1,
# and light the bottom backlight now so the controls appear immediately (no wait for bananad's race-prone poll).
D="$(cd "$(dirname "$0")" && pwd)"
umask 077

if [ -r /run/banana/panel-off ]; then
	BL=$(head -n 1 /run/banana/panel-off 2>/dev/null)
	case "$BL" in
		/sys/class/backlight/*) [ -w "$BL/bl_power" ] && echo 0 > "$BL/bl_power" ;;
	esac
fi

LOG_DIR="${XDG_CONFIG_HOME:-/data/home/.config}/bananatube"
mkdir -p "$LOG_DIR"
chmod 700 "$LOG_DIR" 2>/dev/null || true

# In-app updates: a verified zip staged by the updater in $LOG_DIR/update is applied by a helper copy in /tmp
# (so overwriting $D mid-run cannot affect the running shell). The helper installs the new folder/files and
# os.execv's the new launch.sh, which starts the updated app. A missing/bad update is discarded and the current
# app starts normally.
UPDATE_DIR="$LOG_DIR/update"
apply_staged_update() {
	[ -f "$UPDATE_DIR/pending.zip" ] && [ -f "$UPDATE_DIR/pending.sha256" ] && [ -f "$D/tools/apply-update.py" ] || return 1
	TMP_PY="/tmp/bananatube-apply-$$.py"
	if ! cp "$D/tools/apply-update.py" "$TMP_PY" 2>/dev/null; then
		echo "launcher: could not copy update helper; discarding staged update" >> "$LOG_DIR/update.log"
		rm -f "$UPDATE_DIR/pending.zip" "$UPDATE_DIR/pending.sha256" "$UPDATE_DIR/pending.ver"
		return 1
	fi
	chmod 700 "$TMP_PY" 2>/dev/null || true
	exec /usr/bin/python3 "$TMP_PY" "$D" "$UPDATE_DIR" "$LOG_DIR"
}
apply_staged_update || true

export LD_LIBRARY_PATH="$D/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export SDL_KMSDRM_FIRST="${BANANA_TOP:-DSI-2}"
export SSL_CERT_FILE=/etc/ssl/certs/ca-certificates.crt

[ -f "$LOG_DIR/log.txt" ] && mv -f "$LOG_DIR/log.txt" "$LOG_DIR/log.prev.txt"

"$D/bin/bananatube" "$@" <&0 > "$LOG_DIR/log.txt" 2>&1 &
PID=$!
trap 'kill -TERM $PID 2>/dev/null' TERM INT HUP
wait $PID
RC=$?
while kill -0 $PID 2>/dev/null; do wait $PID; RC=$?; done
trap - TERM INT HUP
# 42 is the app's "Restart & update" request: install the staged update and restart from its new launch.sh.
if [ "$RC" = "42" ]; then
	echo "launcher: app requested restart to install update" >> "$LOG_DIR/log.txt"
	apply_staged_update || true
fi
echo "launcher: the app ended with $RC" >> "$LOG_DIR/log.txt"
exit $RC
