#!/usr/bin/env bash
# Removes what free5gc-up.sh started, and only that.
docker ps -aq --filter "name=^/f5bench-" | xargs -r docker rm -fv >/dev/null
docker network rm f5bench >/dev/null 2>&1 || true
