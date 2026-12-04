#!/bin/sh
set -eu

: "${SQLITE_WEB_PASSWORD:?SQLITE_WEB_PASSWORD must be set}"

/opt/sqlite-web/bin/sqlite_web --host 0.0.0.0 --port 8083 --password /app/data/bank-client.sqlite3 &
sqlite_web_pid=$!

cleanup() {
  kill "$sqlite_web_pid" 2>/dev/null || true
}

trap cleanup EXIT INT TERM

exec /usr/local/bin/ttyd --port 8080 --writable --check-origin \
  --client-option fontFamily=monospace \
  --client-option fontSize=16 \
  /bin/sh -c 'stty iutf8 || exit 1; exec /usr/local/bin/terminal-menu.sh'
