#!/usr/bin/env bash
# Opens the operator console of the lab that runs on this computer (ADR-1029, `make lab-operators`): one command, no
# certificates to import by hand. It uses a browser profile of its own in ~/lab-console, so that your
# own browser neither gets the lab's certificate nor trusts the lab's authority.
#
#   bash open-console.sh            as your own user, in a terminal on the desktop of the lab's computer
#   bash open-console.sh --remove   deletes that browser profile
#
# It stops, restarts and changes no function of the core. It only enters the two test logins into the
# console's own database. Leave the terminal open: it shows a new login code every 30 seconds.
set -euo pipefail
profile=$HOME/lab-console
address=https://127.0.0.1:8710
fail() { echo "STOP: $1"; exit 1; }

[ "$(id -u)" != 0 ] || fail "run it as your own user, without sudo"
if [ "${1:-}" = --remove ]; then
    [ -f "$profile/made-by-open-console" ] || fail "$profile was not made by this script, or is gone"
    rm -rf "$profile"
    echo "removed $profile"
    exit 0
fi

echo "1/4  looking for the lab"
command -v docker >/dev/null || fail "docker is not installed here"
running=$(docker ps -q --filter label=com.docker.compose.service=oam-gui-bff) ||
    fail "docker does not answer to this user"
[ -n "$running" ] || fail "no operator console (oam-gui-bff) runs on this computer"
[ "$(wc -l <<<"$running")" = 1 ] || fail "more than one lab runs on this computer"
label() { docker inspect -f "{{index .Config.Labels \"com.docker.compose.$1\"}}" "$running"; }
compose="docker compose -p $(label project)"
IFS=, read -ra files <<<"$(label project.config_files)"
for f in "${files[@]}"; do compose+=" -f $f"; done
lab=$(cd "$(dirname "${files[0]}")/../.." && pwd) || fail "the folder of the lab is gone"
echo "     $lab"

echo "2/4  entering the test logins"
cd "$lab"
if ! told=$(COMPOSE="$compose" bash scripts/lab/operators.sh 2>&1); then
    tail -5 <<<"$told"
    fail "the logins could not be made"
fi
p12=certs/oam-operator-ca/terminal-lab-1.p12
[ -r "$p12" ] && [ -r "$p12.password" ] || fail "$lab/$p12 or its password cannot be read"

echo "3/4  preparing a browser profile"
browser=""
for b in google-chrome google-chrome-stable chromium-browser chromium firefox; do
    if command -v "$b" >/dev/null; then browser=$b && break; fi
done
[ -n "$browser" ] || fail "neither Chrome nor Firefox is installed"
if ! command -v pk12util >/dev/null || ! command -v certutil >/dev/null; then
    echo "     the package libnss3-tools is needed once; sudo asks for your password"
    sudo apt-get install -y -q libnss3-tools >/dev/null || fail "libnss3-tools could not be installed"
fi
if [ -e "$profile" ] && [ ! -f "$profile/made-by-open-console" ]; then
    fail "$profile exists already and is not from this script"
fi
case $browser in
    firefox) store=$profile/firefox ;;
    *) store=$profile/.pki/nssdb ;;
esac
mkdir -p "$store"
chmod 700 "$profile"
touch "$profile/made-by-open-console"
[ -f "$store/cert9.db" ] || certutil -N -d "sql:$store" --empty-password
# Again each time: a new lab has new certificates.
certutil -D -d "sql:$store" -n lab-ca 2>/dev/null || true
[ ! -r certs/lab-ca.crt ] || certutil -A -d "sql:$store" -n lab-ca -t C,, -i certs/lab-ca.crt
pk12util -i "$p12" -d "sql:$store" -k /dev/null -w "$p12.password" >/dev/null ||
    fail "the certificate of the terminal could not be imported"

echo "4/4  opening $address"
if [ -z "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]; then
    fail "no desktop in this terminal: run it in a terminal window on the desktop"
fi
if [ "$browser" = firefox ]; then
    echo 'user_pref("security.default_personal_cert", "Select Automatically");' > "$store/user.js"
    firefox --no-remote --profile "$store" "$address" >/dev/null 2>&1 &
else
    HOME=$profile "$browser" --user-data-dir="$profile/browser" --password-store=basic \
        --no-first-run --no-default-browser-check "$address" >/dev/null 2>&1 &
fi

echo
echo "Choose the certificate that the browser offers, then log in:"
echo "    name      operator.lab"
echo "    password  $(cat certs/keycloak-lab-users/operator.lab.password)"
echo
echo "Only look while a test runs: save nothing, approve nothing, restart nothing."
echo "Ctrl+C ends this display of the code; the browser stays open."
trap 'echo; exit 0' INT
while true; do
    printf '\r    code      %s   (%2d s left) ' "$(python3 deploy/keycloak/totp.py operator.lab)" "$((30 - $(date +%s) % 30))"
    sleep 1
done
