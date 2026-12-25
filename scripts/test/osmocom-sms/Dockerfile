# The SMS part of a phone, for scripts/test/sms-in-containers.sh: CP, RP and TP of TS 24.011 and TS 23.040 by libosmocore
# (Osmocom, GPL-2.0-or-later), used as the distribution ships it.
FROM ubuntu:26.04
RUN apt-get update && apt-get install -y --no-install-recommends gcc libc6-dev libosmocore-dev pkg-config && rm -rf /var/lib/apt/lists/*
COPY sms_phone.c /src/
RUN gcc -Wall -Wextra -Werror -O2 -o /usr/local/bin/sms_phone /src/sms_phone.c $(pkg-config --cflags --libs libosmogsm libosmocore)
