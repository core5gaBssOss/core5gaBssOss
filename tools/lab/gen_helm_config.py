#!/usr/bin/env python3
"""Generate each NF Helm chart's config file (REVIEW-5ae0ef1 DEP-01, ADR-0513).

No chart could start its NF: the images hold only the binary, and the binaries read
/build/config/<nf>.json and /build/certs/... (ADR-0453's failure class, in Helm). Each chart now
renders a ConfigMap from deploy/helm/<nf>/files/<nf>.json, written here, never by hand, from the
compose lab config (deploy/docker/lab/config/<nf>.json, itself generated from config/ by
gen_compose_config.py). That file already names every peer and datastore by its compose service,
and each chart's Service carries the same name (`nrf`, `amf`, ...), which is also the DNS name in
the NF's lab certificate (scripts/gen-lab-pki.sh). Only `advertised_ipv4` differs: the compose lab
pins a container IP, while a pod's IP is known only at runtime.

  - upf: "auto" (resolved at startup to the address the pod reaches the NRF from, ADR-0466);
  - amf: removed; the chart sets AMF_ADVERTISED_IPV4 from the pod IP (downward API), which
    nf_config::require reads before the file, so a missing variable fails fast instead of
    registering a stale address.

`--check` fails if the generated files are not what the compose lab config produces now.
"""
import argparse
import json
import pathlib
import sys

import yaml

ROOT = pathlib.Path(__file__).resolve().parents[2]
HELM = ROOT / 'deploy/helm'
LAB = ROOT / 'deploy/docker/lab/config'
COMPOSE = ROOT / 'deploy/docker/docker-compose.yml'
# Charts that are not NFs reading a config/<nf>.json of their own.
NOT_NF = {'keycloak', 'oam-gui-bff', 'databases', 'doris', 'kafka', 'valkey-cluster', 'postgres-li'}
# ADR-1030: a chart cannot read files outside itself.
COPIES = {HELM / 'databases/files' / name: ROOT / 'deploy/docker/valkey' / name
          for name in ('server.sh', 'watcher.sh', 'watcher-check.sh')}
COPIES |= {HELM / 'doris/files' / name: ROOT / source for name, source in {
    'schema.doris.sql': 'nfs/chf/schema.doris.sql', 'features-schema.doris.sql': 'nfs/chf/schema.features.doris.sql',
    'adrf-schema.doris.sql': 'nfs/adrf/schema.doris.sql', 'migrate-cdr-key.sh': 'deploy/db/doris/migrate-cdr-key.sh',
    'tables.sh': 'deploy/db/doris/tables.sh', 'server.sh': 'deploy/db/doris/server.sh'}.items()}
COPIES[HELM / 'postgres-li/files/schema.sql'] = ROOT / 'nfs/li-admf/schema.sql'
# NFs whose compose config is hand-written rather than generated (ADR-0503).
SOURCE = {'li-admf': ROOT / 'deploy/docker/li-admf.compose.json'}
# A chart running another NF's binary: it reads that NF's variables (ADR-0517; gen_compose_config's
# CONFIG_OF).
BINARY_OF = {'nwdaf-mtlf': 'nwdaf'}
# "auto" resolves to the local address toward the NRF, the pod IP here. ADR-0466 for the UPF; ADR-0518
# for the 17 NFs that use the address only for their NFProfile.
ADVERTISED_AUTO = {'upf', 'aanf', 'ausf', 'bsf', 'chf', 'eir', 'gmlc', 'lmf', 'nef', 'nssf', 'pcf',
                   'scp', 'sepp', 'smf', 'smsf', 'tsctsf', 'akma-af', 'udm', 'udr', 'hss', 'scscf',
                   'icscf', 'pcscf', 'imsgwf', 'imsas', 'dcsf', 'mf', 'smsrouter', 'ipsmgw', 'smsc', 'nssaaf', 'easdf', 'ucmf',
                   'cbcf', 'gba-bsf', 'nswof', 'mmsc', 'ees', 'ecs', 'adaes', 'seal', 'mbsmf', 'mbstf', 'mbsf', 'msgin5g', 'msggw', 'mmtel', 'ddnmf',
                   'uae', 'vae', 'adm', 'aiotf'}
# Each reads <NF>_ADVERTISED_IPV4 before the file; its chart sets it from the pod IP (ADR-0515 for
# all but the AMF; ADR-0516 for the product catalog, which builds its resource hrefs from it).
ADVERTISED_FROM_ENV = {nf: nf.upper().replace('-', '_') + '_ADVERTISED_IPV4'
                       for nf in ('amf', 'adrf', 'dccf', 'mfaf', 'nsacf', 'nwdaf', 'udsf',
                                  'product-catalog')}
# The file has the key but no source line reads it (ADR-0516): dropped, not given a pod IP.
ADVERTISED_UNREAD = {'provisioning'}


COMPOSE_NAME = {'node-config': 'node-config-1'}


def charts():
    return sorted(p.parent.name for p in HELM.glob('*/Chart.yaml') if p.parent.name not in NOT_NF)


def compose_env(nf):
    """The compose service's <NF>_<KEY> settings (ADR-0515): compose sets some only in
    `environment:` (the UDSF's Valkey Cluster, the MFAF's Kafka brokers, the MTLF's role and
    training paths), and nf_config reads the variable before the file, so the lab config file
    alone misses them. Compose interpolations and the advertised address (a pod IP here) are left
    out."""
    env = (yaml.safe_load(COMPOSE.read_text())['services'].get(COMPOSE_NAME.get(nf, nf)) or {}).get('environment') or {}
    prefix = BINARY_OF.get(nf, nf).upper().replace('-', '_') + '_'
    return {k[len(prefix):].lower(): str(v) for k, v in env.items()
            if k.startswith(prefix) and '${' not in str(v) and not k.endswith('_ADVERTISED_IPV4')}


def render(nf):
    # ADR-1022: compose runs two instances of node-config, a chart runs replicas behind one name.
    src = SOURCE.get(nf, LAB / ('node-config-1.json' if nf == 'node-config' else f'{nf}.json'))
    cfg = json.loads(src.read_text())
    if 'node_config_base_url' in cfg:
        cfg['node_config_base_url'] = 'https://node-config:7857'
    if 'sip_trusted_networks' in cfg:
        # ADR-0824: the pod network is the cluster's; until configOverrides names it, SIP is refused.
        cfg['sip_trusted_networks'] = []
    if 'test_data' in cfg:
        # ADR-0952: a cluster has customers of its own.
        cfg['test_data'] = False
    for key, value in compose_env(nf).items():
        # A top-level key, or <SECTION>_<KEY> for a key of a config section, as the NWDAF reads
        # training.python from NWDAF_TRAINING_PYTHON (ADR-0517).
        owner, name = (cfg, key) if key in cfg else next(
            ((cfg[s], key[len(s) + 1:]) for s in cfg if isinstance(cfg[s], dict)
             and key.startswith(s + '_') and key[len(s) + 1:] in cfg[s]), (None, None))
        if owner is not None and not isinstance(owner[name], (dict, list)):
            # Typed as the file types it: "9030" stays a number where the file has one.
            old = owner[name]
            owner[name] = type(old)(value) if not isinstance(old, bool) else value == 'true'
    # ADR-1085: one name for the servers that are ready; the records are sent to each in turn.
    for owner, key in ((cfg, 'doris_host'), (cfg, 'feature_store_host'), (cfg.get('data_store', {}), 'host')):
        if key in owner:
            owner[key] = 'doris'
    if 'doris_load_urls' in cfg:
        cfg['doris_load_urls'] = [f'http://doris-{i}.doris-servers:8040' for i in range(3)]
    if 'advertised_ipv4' in cfg:
        if nf in ADVERTISED_AUTO:
            cfg['advertised_ipv4'] = 'auto'
        elif BINARY_OF.get(nf, nf) in ADVERTISED_FROM_ENV or nf in ADVERTISED_UNREAD:
            del cfg['advertised_ipv4']
        else:
            sys.exit(f'{nf}: advertised_ipv4 needs a Kubernetes rule in gen_helm_config.py (a pod IP is not fixed)')
    text = json.dumps(cfg, indent=2) + '\n'
    if '172.30.' in text:
        sys.exit(f'{nf}: a compose lab container IP is left in the chart config')
    return text


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--check', action='store_true')
    a = ap.parse_args()
    stale = []
    files = {HELM / nf / 'files' / f'{nf}.json': render(nf) for nf in charts()}
    files |= {out: source.read_text() for out, source in COPIES.items()}
    for out, text in files.items():
        if a.check:
            if not out.exists() or out.read_text() != text:
                stale.append(str(out.relative_to(ROOT)))
            continue
        out.parent.mkdir(exist_ok=True)
        out.write_text(text)
        print(f'wrote {out.relative_to(ROOT)}')
    if stale:
        sys.exit('stale Helm chart configs (run `make lab-config`): ' + ', '.join(stale))
    if a.check:
        print(f'OK: {len(files)} files of the Helm charts current')


if __name__ == '__main__':
    main()
