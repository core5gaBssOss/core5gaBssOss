# The phones of voice-in-containers.sh: Asterisk 20.7 with sysmocom's IMS client (GPL-2.0). Built from their source, unchanged;
# nothing of it is in this repository or in an image of ours. codec_vevs (AMR, EVS) is on in their own set-up and not needed here.
FROM debian:bookworm
RUN apt-get update && DEBIAN_FRONTEND=noninteractive apt-get install -y --no-install-recommends git ca-certificates \
    build-essential autoconf automake libtool pkg-config python3 bzip2 patch xz-utils wget iproute2 iputils-ping tcpdump procps \
    libedit-dev libnewt-dev libssl-dev libncurses5-dev libsqlite3-dev libjansson-dev libxml2-dev uuid-dev libmnl-dev
WORKDIR /src
ARG PJPROJECT=20537ab1e6beb2baf9ec15599e0217a601cf7ce5
ARG ASTERISK_BRANCH=sysmocom/20.7.0
RUN git clone -q --depth=1 -b sysmocom/2.14 https://gitea.sysmocom.de/sysmocom/pjproject.git && \
    test "$(git -C pjproject rev-parse HEAD)" = $PJPROJECT
RUN git clone -q --depth=1 -b $ASTERISK_BRANCH https://gitea.sysmocom.de/sysmocom/asterisk.git && \
    git -C asterisk log -1 --format=%H | grep '^d231cb2c65' && \
    ln -s ../../../pjproject/ asterisk/third-party/pjproject/source
RUN cd asterisk && ./bootstrap.sh && ./configure && make menuselect.makeopts && \
    make -j12 && make install && make samples && ldconfig
