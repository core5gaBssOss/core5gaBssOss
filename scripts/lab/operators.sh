#!/usr/bin/env bash
# The logins of the operator console in a lab (`make lab-operators`): writes them into the console's
# own database, where Keycloak's users are unknown at first, and prints how to log in. Repeatable.
# Test logins of one lab: never for a network with customers.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
: "${COMPOSE:=docker compose -f deploy/docker/docker-compose.yml -f deploy/docker/docker-compose.lab.yml}"
users=certs/keycloak-lab-users
p12=certs/oam-operator-ca/terminal-lab-1.p12
if [ ! -f "$users/operator.lab.password" ]; then
    echo "This lab was made before these logins. Keycloak reads them only at its first start:"
    echo "make a new lab, or add the users in Keycloak."
    exit 1
fi

done_on=""
for server in postgres-chf postgres-chf-2; do # the one that leads takes it
    if [ "$($COMPOSE exec -T "$server" psql -U postgres -d operator_iam -Atc 'SELECT pg_is_in_recovery()' \
        2>/dev/null)" = f ]; then
        $COMPOSE exec -T "$server" psql -U postgres -d operator_iam -q -v ON_ERROR_STOP=1 \
            < deploy/keycloak/seed-lab-operators.sql
        done_on=$server
        break
    fi
done
[ -n "$done_on" ] || { echo "no PostgreSQL server takes writes: is the lab up?"; exit 1; }
$COMPOSE exec -T oam-gui-bff cat /build/certs/ca/ca.crt > certs/lab-ca.crt 2>/dev/null || rm -f certs/lab-ca.crt

cat <<EOF
The operator console: https://127.0.0.1:8710

 1. Once for each browser: import $p12
    Its password: $(cat "$p12.password" 2>/dev/null || echo 'the one you gave when it was made')
 2. From another computer, first:  ssh -L 8710:127.0.0.1:8710 -L 8443:127.0.0.1:8443 <this machine>
 3. Open the address. The browser warns twice, for 8710 and for 8443: the certificates are of this lab.
    $([ -f certs/lab-ca.crt ] && echo "Without the warnings: import certs/lab-ca.crt as an authority.")
 4. Log in. The code is new every 30 seconds: python3 deploy/keycloak/totp.py <name>, or the key in an
    authenticator application.

EOF
for user in operator.lab approver.lab; do
    printf '    %-13s password %s   code now %s   key %s\n' "$user" "$(cat "$users/$user.password")" \
        "$(python3 deploy/keycloak/totp.py "$user")" "$(base32 -w0 < "$users/$user.otp-secret" | tr -d =)"
done
echo
echo "operator.lab sees all screens and proposes changes. approver.lab, in another browser window, approves them."
