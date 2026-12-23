#!/bin/bash
# BananaTube launcher (Ports). Sets up the bundled libs and state/log dir, then runs the app and waits.
# Both panels are ours: run-port's one_panel_dark top follow leaves the bottom panel dark and names its
# backlight (and connector, two lines) in /run/banana/panel-off. Light the bottom backlight now and remove
# that marker so bananad does not keep the bottom panel dark after a wake or the lid opening (older BananaOS
# has no DSI-1 follow check to relight it). run-port's one_panel_restore still lights it on exit.
D="$(cd "$(dirname "$0")" && pwd)"
umask 077

if [ -r /run/banana/panel-off ]; then
	BL=$(head -n 1 /run/banana/panel-off 2>/dev/null)
	rm -f /run/banana/panel-off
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
	TMP_PY="$(mktemp /tmp/bananatube-apply-XXXXXX 2>/dev/null)" || {
		echo "launcher: could not create a secure update helper temp file; discarding staged update" >> "$LOG_DIR/update.log"
		rm -f "$UPDATE_DIR/pending.zip" "$UPDATE_DIR/pending.sha256" "$UPDATE_DIR/pending.ver"
		return 1
	}
	if ! cp "$D/tools/apply-update.py" "$TMP_PY" 2>/dev/null; then
		rm -f "$TMP_PY"
		echo "launcher: could not copy update helper; discarding staged update" >> "$LOG_DIR/update.log"
		rm -f "$UPDATE_DIR/pending.zip" "$UPDATE_DIR/pending.sha256" "$UPDATE_DIR/pending.ver"
		return 1
	fi
	chmod 700 "$TMP_PY" 2>/dev/null || true
	exec /usr/bin/python3 "$TMP_PY" "$D" "$UPDATE_DIR" "$LOG_DIR"
}
apply_staged_update || true

# While media is playing the app disables BananaOS's lid sleep (lid_sleep = no in
# /data/banana/bananad.conf) so closing the lid only darkens the panels and sound continues. The app
# writes a note (lid-restore) before changing the file and undoes it on stop/exit. This restores a
# leftover note after a crash/kill by the same rule as the app: only when the file's last lid_sleep
# line is still exactly what the app wrote (a change in BananaOS Settings wins). Then bananad reloads.
lid_restore() {
	local N="$1/lid-restore"
	[ -f "$N" ] || return 0
	local mode conf was wrote nl n endnl tmp
	mode=$(sed -n 's/^mode=//p' "$N"); conf=$(sed -n 's/^conf=//p' "$N")
	case "$conf" in
		/data/banana/bananad.conf) ;;
		*)
			echo "lid: restore skipped, unexpected config path (launcher)" >&2
			rm -f "$N"
			return 0
			;;
	esac
	was=$(sed -n 's/^was=//p' "$N"); wrote=$(sed -n 's/^wrote=//p' "$N"); nl=$(sed -n 's/^nl=//p' "$N")
	local LIDKEY='function lidkey(s,  k) { if (substr(s, 1, 1) == "#" || index(s, "=") == 0) return 0; k = substr(s, 1, index(s, "=") - 1); gsub(/^[[:space:]]+|[[:space:]]+$/, "", k); return k == "lid_sleep" }'
	n=""
	[ -f "$conf" ] && n=$(WROTE="$wrote" awk "$LIDKEY"' lidkey($0) { n = NR; l = $0 } END { if (n && l == ENVIRON["WROTE"]) print n }' "$conf" 2>/dev/null)
	if [ -z "$n" ]; then
		echo "lid: restore skipped, changed in BananaOS Settings (launcher)" >&2
		rm -f "$N"
		return 0
	fi
	endnl=1
	[ -n "$(tail -c 1 "$conf")" ] && endnl=0
	tmp="$conf.bt-tmp"
	cp -p "$conf" "$tmp" || return 1
	WAS="$was" awk -v n="$n" -v mode="$mode" -v nl="$nl" -v endnl="$endnl" '
		NR == n { last = NR; if (mode != "changed") next; $0 = ENVIRON["WAS"] }
		{ if (c++) printf "\n"; printf "%s", $0 }
		END { if (nl == 1 && mode != "changed" && n == NR) endnl = 0; if (c && endnl) printf "\n" }' "$conf" > "$tmp" || { rm -f "$tmp"; return 1; }
	if [ "$mode" = created ] && [ ! -s "$tmp" ]; then
		rm -f "$tmp" "$conf"
	else
		sync
		mv -f "$tmp" "$conf" || { rm -f "$tmp"; return 1; }
	fi
	sync
	rm -f "$N"
	echo "lid: sleep restored (launcher)" >&2
	local p
	for p in /proc/[0-9]*; do
		[ "$(cat "$p/comm" 2>/dev/null)" = bananad ] && kill -HUP "${p#/proc/}" 2>/dev/null
	done
	return 0
}
if [ -n "$BT_LID_RESTORE_ONLY" ]; then
	lid_restore "$BT_LID_RESTORE_ONLY"
	exit $?
fi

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
lid_restore "$LOG_DIR" 2>> "$LOG_DIR/log.txt"
# 42 is the app's "Restart & update" request: install the staged update and restart from its new launch.sh.
if [ "$RC" = "42" ]; then
	echo "launcher: app requested restart to install update" >> "$LOG_DIR/log.txt"
	apply_staged_update || true
fi
echo "launcher: the app ended with $RC" >> "$LOG_DIR/log.txt"
exit $RC
