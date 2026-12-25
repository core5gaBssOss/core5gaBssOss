#!/usr/bin/env bash
# N8 (ADR-0896) with UERANSIM's phone: the AMF registers at the UDM. The operator tells the UDM to end the
# registration: the phone is told, with "re-registration required" registers again, else stays away. After
# each end the UPF has no session of it.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf
#   scripts/test/deregistration-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"

supi=$(grep -oE '^supi: .*imsi-[0-9]+' "$out/ue.yaml" | grep -oE 'imsi-[0-9]+')
http() { # method, URL, curl arguments; sets $status, the answer is in $out/answer.txt
    status=$(docker exec "$id-core" curl -s -o /out/answer.txt -w '%{http_code}' --http2 -X "$1" \
        --cacert "$home/certs/ca/ca.crt" --cert "$home/certs/smf/cert.pem" --key "$home/certs/smf/key.pem" "$2" "${@:3}")
}
consumer=$(python3 -c 'import uuid; print(uuid.uuid4())')
http PUT "https://127.0.0.1:7777/nnrf-nfm/v1/nf-instances/$consumer" -H 'content-type: application/json' \
    -d "{\"nfInstanceId\": \"$consumer\", \"nfType\": \"SMF\", \"nfStatus\": \"REGISTERED\", \"ipv4Addresses\": [\"127.0.0.1\"]}"
http POST https://127.0.0.1:7777/oauth2/token -d "grant_type=client_credentials&nfInstanceId=$consumer&nfType=SMF&targetNfType=UDM&scope=nudm-uecm"
[ "$status" = 200 ] || fail "no token: $status"
token=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["access_token"])' "$out/answer.txt")
at_udm=https://127.0.0.1:7780/nudm-uecm/v1/$supi/registrations/amf-3gpp-access
registered() { # prints the registration ID the AMF gave the UDM, "purged" after it
    http GET "$at_udm" -H "authorization: Bearer $token"
    [ "$status" = 200 ] || fail "the UDM knows no AMF of the phone: $status"
    python3 -c 'import json, sys; r = json.load(open(sys.argv[1]))
print(r["deregCallbackUri"].rsplit("/", 1)[1], *["purged"] * r.get("purgeFlag", False))' "$out/answer.txt"
}
end_it() { # reason
    http POST "$at_udm/dereg-amf" -H "authorization: Bearer $token" -H 'content-type: application/json' \
        -d "{\"deregReason\": \"$1\"}"
    [ "$status" = 204 ] || fail "the UDM answers $status to $1"
}
times() { # number, file, pattern
    for _ in $(seq 100); do [ "$(count "$2" "$3")" -ge "$1" ] && break; sleep 0.2; done
    [ "$(count "$2" "$3")" = "$1" ] || fail "'$3' is $(count "$2" "$3") times in $(basename "$2"), not $1"
}

sessions=$(grep -c '^  - type:' "$out/ue.yaml") # each of them has an N4 session
first=$(registered)
[[ "$first" != *purged ]] || fail "purged while registered"
end_it REREGISTRATION_REQUIRED
times 2 "$out/amf.log" 'RegistrationComplete verified OK'
times 1 "$out/amf.log" 'has accepted its deregistration'
times "$sessions" "$out/smf.log" 'UPF released N4 session'
second=$(registered)
[ "${second% purged}" != "$first" ] && [[ "$second" != *purged ]] || fail "not registered again: $second"
data=
for _ in $(seq 100); do
    data=$(data_if) && [ -n "$data" ] && docker exec "$id-ran" ping -c 2 -W 2 -I "$data" "$dn" > "$out/ping.txt" && break
    sleep 0.2
done
grep -q ' 0% packet loss' "$out/ping.txt" || fail "no traffic after the second registration"

end_it SUBSCRIPTION_WITHDRAWN
times 2 "$out/amf.log" 'has accepted its deregistration'
times $((2 * sessions)) "$out/smf.log" 'UPF released N4 session'
sleep 3 # it would be back by now
[ "$(count "$out/amf.log" 'RegistrationComplete verified OK')" = 2 ] || fail "the phone came back"
[[ "$(registered)" = *purged ]] || fail "the UDM still has the AMF"
echo "PASS: told by the UDM, registered again, ended for good"
