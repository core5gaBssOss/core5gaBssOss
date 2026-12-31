# syntax=docker/dockerfile:1
# Multi-stage build for nfs/upf. Derived from deploy/docker/smf.Dockerfile, which mirrors deploy/docker/amf.Dockerfile -- see that file's header
# comment for why this image does NOT generate its own lab PKI at start (must share the same root
# CA as nrf/amf; see deploy/docker/docker-compose.yml's pki-init service).

FROM ubuntu:26.04 AS builder

# bison/flex: vcpkg builds libpq from source (libpqxx, ADR-0054 -- bss/product-catalog's real
# PostgreSQL persistence) -- and since vcpkg.json is one shared manifest, `vcpkg install` pulls in
# every dependency for ANY target's configure step, not just the one being built here. Real
# regression this project hit and fixed: every Dockerfile broke on this the moment libpqxx was
# added, not just product-catalog's own.
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential cmake ninja-build git curl zip unzip tar pkg-config \
    python3 python3-pip python3-venv ca-certificates bison flex patch autoconf automake libtool \
    # libsctp-dev/libbpf-dev/libcap-dev/clang-18: libs/ngap-core (SCTP) and nfs/upf
    # (eBPF/XDP datapath) require these at CMake configure time -- same real,
    # pre-existing deferred item as the asn1c one above, matching the fix
    # .github/workflows/ci.yml already needed for the identical reason.
    libsctp-dev libbpf-dev libcap-dev clang-18 \
    && rm -rf /var/lib/apt/lists/*

RUN python3 -m venv /opt/codegen-venv && /opt/codegen-venv/bin/pip install jinja2 pyyaml
ENV PATH="/opt/codegen-venv/bin:${PATH}"

# ADR-0452: Ubuntu 24.04's apt-packaged cmake (3.28.3) has different $<LINK_LIBRARY:...>
# generator-expression validation than the 4.4.0 this project's host dev environment and
# .github/workflows/ci.yml already standardize on -- confirmed, by elimination, as the real
# cause of a real "Impossible to link target 'chf'... ONNX::onnx... WHOLE_ARCHIVE" CMake
# configure error this version mismatch produced (nfs/chf/CMakeLists.txt and nfs/nwdaf/
# CMakeLists.txt both use that feature for ONNX::onnx, for a real, documented reason -- a
# dropped-operator-schema bug, see their own comments -- not something to work around by
# changing the project's own CMakeLists.txt). Same official Kitware release tarball vcpkg
# itself already downloads internally when the system cmake doesn't meet ITS OWN minimum
# (confirmed via a real build log), just installed where the top-level configure's own cmake
# invocation picks it up too -- PATH-prepended so it takes precedence over apt's /usr/bin/
# cmake for the rest of this build, without uninstalling the apt package (nothing else here
# depends on which cmake wins once this is in effect).
RUN curl -fsSL https://github.com/Kitware/CMake/releases/download/v4.4.0/cmake-4.4.0-linux-x86_64.tar.gz \
    | tar -xz -C /opt
ENV PATH="/opt/cmake-4.4.0-linux-x86_64/bin:${PATH}"

RUN git clone https://github.com/microsoft/vcpkg.git /opt/vcpkg \
    && git -C /opt/vcpkg checkout f1d4bbc72f183441403ba5107cb19d75a5abc2a2 \
    && /opt/vcpkg/bootstrap-vcpkg.sh -disableMetrics

WORKDIR /build
COPY . .

# asn1c: libs/ngap-generated needs this real toolchain at configure time (ADR-0030/
# ADR-0031) -- pre-existing deferred item, independent of the libpqxx/bison fix above: this repo's
# Dockerfiles never ran this step, so a from-scratch image build was already broken
# before product-catalog/libpqxx existed. Found by actually running a real docker build,
# not assumed.
RUN ./scripts/setup-asn1c.sh
# ADR-0659: libs/ngap-generated is generated with mouse07410/asn1c (standard Aligned PER).
RUN ./scripts/setup-asn1c-aper.sh

# ADR-0452: ccache, installed as its own step rather than folded into the apt-get block
# above (which has scattered inline comments per-Dockerfile) -- a separate RUN here is the
# same one line in every one of the 28 Dockerfiles in this directory, safe to apply
# mechanically without parsing each file's own package list.
RUN apt-get update && apt-get install -y --no-install-recommends ccache && rm -rf /var/lib/apt/lists/*

# ADR-0452: BuildKit cache mounts, shared across EVERY NF's Dockerfile via the same id=
# (not scoped per-image) -- real, confirmed problem: vcpkg.json is one shared manifest (see
# this project's own Dockerfiles' bison/flex comments), so every NF's image build cold-
# compiled the ENTIRE dependency set including onnxruntime from scratch, with the manifest's
# shared majority (boost, openssl, curl, protobuf, ...) never reused across the 28 separate
# Dockerfiles here. vcpkg-bincache holds vcpkg's own binary cache (skips recompiling a
# package whose exact ABI hash was already built by ANY other NF's image build on this
# host, same VCPKG_BINARY_SOURCES mechanism .github/workflows/ci.yml already uses for its
# own native build); ccache holds this project's OWN compiled object files, keyed by content
# hash, so an unchanged .cpp recompiling for a different NF target still hits cache.
# sharing=locked: vcpkg's binary-cache directory is documented not safe for concurrent
# writers, and `docker compose up --build` can build several NF images in parallel.
# ADR-0663: an optional extra vcpkg binary source, e.g. the shared read-only cache
# (";http,http://<host>:8088/{sha}.zip,read"); empty = this host's cache mount only.
ARG VCPKG_EXTRA_BINARY_SOURCES=
RUN --mount=type=cache,id=vcpkg-bincache,target=/root/.cache/vcpkg-bincache,sharing=locked \
    --mount=type=cache,id=ccache,target=/root/.cache/ccache,sharing=locked \
    VCPKG_BINARY_SOURCES="clear;files,/root/.cache/vcpkg-bincache,readwrite${VCPKG_EXTRA_BINARY_SOURCES}" \
    CCACHE_DIR=/root/.cache/ccache \
    cmake -S . -B build -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE=/opt/vcpkg/scripts/buildsystems/vcpkg.cmake \
    -DCMAKE_BUILD_TYPE=Release -D5GC_BUILD_TESTS=OFF \
    -DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache \
    && cmake --build build --target upf

FROM ubuntu:26.04 AS runtime

# libbpf1/libelf1t64/libcap2: the three shared libraries `ldd nfs/upf/upf` shows beyond libc (eBPF/XDP
# datapath, capability handling). iproute2: the datapath shells out to `ip link/addr/netns`
# (nfs/upf/src/datapath.cpp run_ip_command) -- without it the datapath fails at start and the UPF
# falls back to "PFCP control-plane signalling still works, but no uplink packet will actually be
# decapsulated/forwarded". Running the datapath also needs capabilities this image cannot grant
# itself: see the `upf` service in docker-compose.yml (cap_add) and deploy/helm/upf.
# libxml2-16 (26.04 package name for libxml2): the UPF links li_core (its LI POI, config/upf.json li_poi), which validates X1 documents
# with libxml2 at runtime -- same as the AMF image.
RUN apt-get update && apt-get upgrade -y && rm -f /usr/bin/pebble \
    && apt-get install -y --no-install-recommends \
    openssl ca-certificates libbpf1 libelf1t64 libcap2 iproute2 libxml2-16 iptables \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /build
COPY --from=builder /build/build/nfs/upf/upf /build/upf
# li_core: found through the binary's build-tree RPATH, so it must sit at the same absolute path, and
# it carries LI_ETSI_SCHEMA_DIR=/build/specs/etsi as a compile-time path (same two additions as
# amf.Dockerfile and li-mdf.Dockerfile). The first container run of this image failed with
# "libli_core.so: cannot open shared object file" (exit 127) without them.
COPY --from=builder /build/build/libs/li-core/libli_core.so /build/build/libs/li-core/
COPY --from=builder /build/specs/etsi /build/specs/etsi
# x1-validation.xsd imports the 3GPP X1 extension schema from ../../3gpp/33128-attachments (ADR-0440).
COPY --from=builder /build/specs/3gpp/33128-attachments/urn_3GPP_ns_li_3GPPX1Extensions.xsd \
     /build/specs/3gpp/33128-attachments/
# GTPU_BPF_OBJ_PATH is an absolute compile-time path (nfs/upf/CMakeLists.txt: the object's location
# in the BUILD tree), so the object must sit at the same absolute path in this image.
COPY --from=builder /build/build/nfs/upf/gtpu_decap.bpf.o /build/build/nfs/upf/gtpu_decap.bpf.o

# 7796 Nupf SBI (TLS 1.3 + mTLS), 8805/udp PFCP (N4), 9471 Prometheus /metrics. config/upf.json's
# li_poi X1 listener (7810) is off by default and is not exposed here.
EXPOSE 7796/tcp 8805/udp 9471/tcp

# ADR-0650: the entrypoint adds the N6 route and source NAT for UPF_N6_UE_POOL once upf-tun0
# exists (iptables above is for that); without the variable it execs /build/upf unchanged.
COPY deploy/docker/upf-entrypoint.sh /build/upf-entrypoint.sh
ENTRYPOINT ["/build/upf-entrypoint.sh"]
