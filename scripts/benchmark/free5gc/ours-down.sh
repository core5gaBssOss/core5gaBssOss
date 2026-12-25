#!/usr/bin/env bash
# Removes what ours-up.sh started, and only that.
n=ours5bench
[ -z "${DORIS_CONTAINER:-}" ] || docker network disconnect "$n" "$DORIS_CONTAINER" >/dev/null 2>&1
docker ps -aq --filter "name=^/$n-" | xargs -r docker rm -fv >/dev/null
docker network rm "$n" >/dev/null 2>&1 || true
