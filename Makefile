# The lab: the full core, charging/BSS and their datastores on one host with Docker Compose
# (CLAUDE.md "all reproducible from a single `make lab-up`"; REVIEW-5ae0ef1 DEP-04, ADR-0503).
#
#   make lab-up      generate the compose config set and the operator login files, then start
#                    everything (building any image that does not exist yet)
#   make lab-secrets only create the operator login files that are missing (certs/, ADR-0874)
#   make lab-build   rebuild every image from the current tree (slow: each image compiles the
#                    repository in its own builder stage)
#   make lab-build-fast  rebuild every image compiling the repository once, in one shared builder
#                    image that every image's runtime stage copies from (ADR-0505)
#   make lab-status  container states, and which NFs exited
#   make lab-registered  which NFs logged a successful NRF registration (ADR-0505)
#   make lab-logs    follow every service's log (S=<service> for one)
#   make lab-down    stop and remove the containers (volumes kept; lab-clean removes them too)
#   make lab-phone   a simulated phone sends data; its charging record must match (ADR-0874)
#   make lab-operators  the logins of the operator console, and how to use them
#   make lab-upgrade  start this version on the data of the one that runs, after a backup (ADR-0874)
#   make lab-rollback FROM=<folder of the old version> TAG=<TAG>  go back to the images it had
#   make lab-backup  write PostgreSQL, Doris and Valkey to lab-backups/
#   make lab-config  only regenerate deploy/docker/lab/ from config/

# ADR-1021: the operator GUI reads this user's secret
export LAB_UID := $(shell id -u)
COMPOSE := docker compose -f deploy/docker/docker-compose.yml -f deploy/docker/docker-compose.lab.yml
S ?=

# ADR-0663: base URL of a shared, read-only vcpkg binary cache (scripts/ci/vcpkg_cache_server.py),
# e.g. VCPKG_SHARED_CACHE=http://<mastermindAI-tailnet-ip>:8088. Read after this host's own cache, so a
# machine that cannot download a port's source (onnxruntime) can still install the built package.
VCPKG_SHARED_CACHE ?=
comma := ,
VCPKG_BUILD_ARG := --build-arg 'VCPKG_EXTRA_BINARY_SOURCES=$(if $(VCPKG_SHARED_CACHE),;http$(comma)$(VCPKG_SHARED_CACHE)/{sha}.zip$(comma)read)'

.PHONY: lab-up lab-secrets lab-build lab-build-fast lab-status lab-registered lab-logs lab-down lab-clean lab-config lab-config-check lab-phone lab-operators lab-upgrade lab-rollback lab-backup

lab-config:
	python3 tools/lab/gen_compose_config.py
	python3 tools/lab/gen_helm_config.py

lab-config-check:
	python3 tools/lab/gen_compose_config.py --check
	python3 tools/lab/gen_helm_config.py --check
	python3 tools/lab/gen_shared_builder.py --check

# ADR-0874: the operator GUI and Keycloak read files that these scripts create on the host. All of
# them keep what exists.
LAB_SECRETS := certs/oam-operator-ca/ca.crt certs/oam-gui-bff/oidc-client-secret deploy/keycloak/import/realm.json

lab-secrets:
	@if ! ls $(LAB_SECRETS) >/dev/null 2>&1; then \
		scripts/gen-lab-pki.sh nrf >/dev/null && \
		P12_PASSWORD_FILES=1 gui/scripts/gen-operator-pki.sh && deploy/keycloak/render-realm.sh; fi

lab-up: lab-config lab-secrets
	$(COMPOSE) up -d
	@$(MAKE) --no-print-directory lab-status

# ADR-0874: docs/operations/lab-installation.md
lab-phone:
	@COMPOSE="$(COMPOSE)" RANSIM="$(RANSIM)" scripts/lab/phone.sh

lab-operators:
	@COMPOSE="$(COMPOSE)" scripts/lab/operators.sh

lab-upgrade: lab-config lab-secrets
	COMPOSE="$(COMPOSE)" scripts/lab/upgrade.sh upgrade
	@$(MAKE) --no-print-directory lab-status

lab-rollback:
	COMPOSE="$(COMPOSE)" TAG="$(TAG)" scripts/lab/upgrade.sh rollback "$(FROM)"

lab-backup:
	COMPOSE="$(COMPOSE)" scripts/lab/upgrade.sh backup

lab-build: lab-config
	$(COMPOSE) build $(VCPKG_BUILD_ARG)

# ADR-0505: the NF Dockerfiles' builder stages differ only in --target, so one builder compiles
# every target and is passed to each image as its `builder` build context.
LAB_BUILDER_IMAGE ?= 5gc-lab-builder:local
# Compile jobs in the builder; empty = all cores. Lower it while CI runs on the same host.
LAB_BUILD_JOBS ?=

lab-build-fast: lab-config
	python3 tools/lab/gen_shared_builder.py --builder-image $(LAB_BUILDER_IMAGE)
	docker build -f build/lab-images/builder.Dockerfile -t $(LAB_BUILDER_IMAGE) \
		--build-arg CMAKE_BUILD_PARALLEL_LEVEL=$(LAB_BUILD_JOBS) $(VCPKG_BUILD_ARG) .
	$(COMPOSE) -f build/lab-images/docker-compose.shared-builder.yml build

lab-status:
	@$(COMPOSE) ps --all --format 'table {{.Service}}\t{{.State}}\t{{.Status}}'
	@exited=$$($(COMPOSE) ps --all --status exited --format '{{.Service}} {{.ExitCode}}' | awk '$$2 != 0'); \
	if [ -n "$$exited" ]; then echo; echo "Exited with an error (make lab-logs S=<service>):"; echo "$$exited"; fi
	@again=$$($(COMPOSE) ps --all -q | xargs -r docker inspect -f '{{.RestartCount}} {{index .Config.Labels "com.docker.compose.service"}}' | awk '$$1 > 1 {print $$2 ": " $$1 " times"}'); \
	if [ -n "$$again" ]; then echo; echo "Started again after an error (make lab-logs S=<service>):"; echo "$$again"; fi

# ADR-0505 (the ADR-0503 "lab-status reports container state, not registration" gap): every
# service whose lab config names an NRF, and whether its own log shows a successful NFRegister.
# From the NF's log, not an NRF query (that needs an OAuth2 token and a client certificate).
lab-registered:
	@missing=0; for f in $$(grep -l '"nrf_base_url"' deploy/docker/lab/config/*.json); do \
		s=$$(basename $$f .json); \
		if $(COMPOSE) logs --no-log-prefix $$s 2>/dev/null | grep -qE 'registered with NRF \(HTTP 20[01]\)'; then \
			echo "registered      $$s"; else echo "NOT registered  $$s"; missing=$$((missing+1)); fi; \
	done; echo; echo "$$missing service(s) not registered"; [ $$missing -eq 0 ]

lab-logs:
	$(COMPOSE) logs -f $(S)

lab-down:
	$(COMPOSE) down

lab-clean:
	$(COMPOSE) down -v
