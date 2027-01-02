#!/usr/bin/env python3
"""ADR-1022: does a node get its settings when a part of the settings store has failed?

Starts an etcd cluster of three (Docker), two node-config services and an NRF, then: changes a setting
as the console does, lets the NRF restart itself, stops one etcd member and one node-config service, and
does it again; at the end two members are down, and nothing may be changed. Stops what it started.

Usage: node-config-cluster.py <build folder>      (the certificates of the source tree it was built from;
       a certificate for node-config from scripts/gen-lab-pki.sh)
"""
import json
import os
import pathlib
import re
import socket
import subprocess
import sys
import tempfile
import time
import urllib.parse

BUILD = pathlib.Path(sys.argv[1]).resolve()
SOURCE = pathlib.Path(re.search(r'CMAKE_HOME_DIRECTORY:INTERNAL=(.*)', (BUILD / 'CMakeCache.txt').read_text())[1])
CERTS = SOURCE / 'certs'
IMAGE = 'quay.io/coreos/etcd:v3.6.7@sha256:5e1f10a335d3e0f0274f1062f6ea5def062027ddeb2d5d3d5d6ae5a4383f5bc3'
NAME = f'node-config-test-{os.getpid()}'
POSTGRES = 'postgres:16-alpine@sha256:e7642ac3e515e24afb33f63eb6a21f3326e4c0ae6110129f5ef206ee48502c93'
POSTGRES_PORT = 23432
MEMBERS = [(23790 + 10 * i, 23791 + 10 * i) for i in range(3)]
SERVICES = [23857, 23858]
NRF_PORT = 23777
EIR_PORT = 23792
PCF_PORT = 23797
SMF_PORT = 23880
NSSF_PORT = 23882
AMF_PORT = 23884
NSACF_PORT = 23886
ADAES_PORT = 23888
SEAL_PORT = 23890
MBSMF_PORT = 23936
MBSTF_PORT = 23938
MSGIN5G_PORT, MSGGW_PORT, MMTEL_PORT = 23940, 23942, 23944
DDNMF_PORT, ICSCF_PORT, MMSC_PORT, NSWOF_PORT, IMSGWF_PORT = 23920, 23922, 23924, 23926, 23928
# With the libraries of a gateway; scripts/test/phone-in-containers.sh builds it.
GATEWAY_IMAGE = '5gc-idle-phone-test:26.04'
passed = failed = 0


def forget(state_name):
    """Removes what this test itself left in the Valkey of the test machine, by the name that only this test uses."""
    def command(*words):
        link.sendall(b'*%d\r\n' % len(words) + b''.join(b'$%d\r\n%s\r\n' % (len(w.encode()), w.encode()) for w in words))
        return read()

    def read():
        line = lines.readline().strip()
        if line[:1] == b'$':
            return lines.read(int(line[1:]) + 2)[:-2].decode()
        return [read() for _ in range(int(line[1:]))] if line[:1] == b'*' else line.decode()
    with socket.create_connection(('127.0.0.1', 6379), 5) as link, link.makefile('rb') as lines:
        cursor = '0'
        while True:
            cursor, keys = command('SCAN', cursor, 'MATCH', state_name + ':*', 'COUNT', '1000')
            if keys:
                command('DEL', *keys)
            if cursor == '0':
                return


def check(what, ok):
    global passed, failed
    passed, failed = passed + bool(ok), failed + (not ok)
    print('ok  ' if ok else 'FAIL', what, flush=True)


def ask(service, method, path, body=None, who='oam-gui-bff'):
    cmd = ['curl', '-s', '-m', '8', '--http2', '--tlsv1.3', '--cacert', CERTS / 'ca/ca.crt', '--cert',
           CERTS / who / 'cert.pem', '--key', CERTS / who / 'key.pem', '-X', method, '-w', '\n%{http_code}',
           f'https://127.0.0.1:{service}/node-config/v1/nodes{path}']
    if body is not None:
        cmd += ['-H', 'content-type: application/json', '-d', json.dumps(body)]
    text, _, code = subprocess.run(cmd, capture_output=True, text=True).stdout.rpartition('\n')
    return int(code or 0), json.loads(text) if text.startswith(('{', '[')) else None


def until(what, condition, seconds):
    end = time.time() + seconds
    while time.time() < end:
        if condition():
            return check(what, True)
        time.sleep(0.3)
    check(what, False)


def sql(text, database='settings'):
    """In the database with the settings (ADR-1053)."""
    out = subprocess.run(['docker', 'exec', '-i', f'{NAME}-pg', 'psql', '-U', 'postgres', '-h', '127.0.0.1', '-p',
                          str(POSTGRES_PORT), '-v', 'ON_ERROR_STOP=1', '-qAt', database],
                         input=text, capture_output=True, text=True)
    return out.stdout.strip() if out.returncode == 0 else None


def main():
    work = pathlib.Path(tempfile.mkdtemp(prefix='node-config-'))
    programs, logs = {}, {}

    def program(name, path, env):
        logs[name] = work / f'{name}.log'
        with open(logs[name], 'a') as log:
            programs[name] = subprocess.Popen([BUILD / path], env=os.environ | env, stdout=log, stderr=log)

    def nrf():
        program('nrf', 'nfs/nrf/nrf', {'NRF_CONFIG_FILE': str(work / 'nrf.json')})

    def nrf_answer():
        return subprocess.run(['curl', '-s', '-m', '5', '--http2', '--cacert', CERTS / 'ca/ca.crt', '--cert',
                               CERTS / 'udr/cert.pem', '--key', CERTS / 'udr/key.pem', '-o', '/dev/null', '-w',
                               '%{http_code}', f'https://127.0.0.1:{NRF_PORT}/none'],
                              capture_output=True, text=True).stdout

    def instances(service):
        code, body = ask(service, 'GET', '/nrf')
        return [i for i in body['instances'] if i['running']] if code == 200 else []

    def restarted(service, version):
        """The NRF stops when it is asked to; its supervisor (here: we) starts it."""
        code, _ = ask(service, 'POST', '/nrf/restart', {'by': 'test'})
        check('a restart is taken', code == 204)
        try:
            code = programs['nrf'].wait(25)
        except subprocess.TimeoutExpired:
            code = None
        check(f'the NRF stopped in order (exit code {code})', code == 0)
        nrf()
        until(f'and runs with version {version}',
              lambda: [i['version'] for i in instances(service)] == [version], 20)

    try:
        cluster = ','.join(f'm{i}=https://127.0.0.1:{peer}' for i, (_, peer) in enumerate(MEMBERS))
        for i, (client, peer) in enumerate(MEMBERS):
            tls = [f'/certs/node-config/etcd/{f}' for f in ('cert.pem', 'key.pem', 'ca.crt')]
            subprocess.run(['docker', 'run', '-d', '--rm', '--name', f'{NAME}-{i}', '--network', 'host',
                            '-v', f'{CERTS}:/certs:ro', IMAGE, '/usr/local/bin/etcd', f'--name=m{i}',
                            '--data-dir=/tmp/data', f'--listen-client-urls=https://127.0.0.1:{client}',
                            f'--advertise-client-urls=https://127.0.0.1:{client}',
                            f'--listen-peer-urls=https://127.0.0.1:{peer}',
                            f'--initial-advertise-peer-urls=https://127.0.0.1:{peer}',
                            f'--initial-cluster={cluster}', f'--initial-cluster-token={NAME}',
                            f'--cert-file={tls[0]}', f'--key-file={tls[1]}', f'--trusted-ca-file={tls[2]}',
                            '--client-cert-auth',
                            f'--peer-cert-file={tls[0]}', f'--peer-key-file={tls[1]}',
                            f'--peer-trusted-ca-file={tls[2]}', '--peer-client-cert-auth',
                            '--tls-min-version=TLS1.3'],
                           check=True, stdout=subprocess.DEVNULL)
        subprocess.run(['docker', 'run', '-d', '--name', f'{NAME}-pg', '--network', 'host',
                        '-e', 'POSTGRES_HOST_AUTH_METHOD=trust', '-e', 'POSTGRES_DB=settings', POSTGRES,
                        '-c', f'port={POSTGRES_PORT}', '-c', 'listen_addresses=127.0.0.1'],
                       check=True, stdout=subprocess.DEVNULL)
        until('PostgreSQL answers', lambda: sql('SELECT 1') == '1', 30)
        check('it has the tables of the settings',
              all(sql(p.read_text()) is not None
                  for p in sorted((SOURCE / 'deploy/db/migrations/settings').glob('*.sql'))))
        tables = [json.loads(p.read_text()) for p in sorted((SOURCE / 'bss/node-config/src/function_tables').glob('*.json'))]
        check('and a database with the business tables (ADR-1112)', all(
            sql(text, database) is not None for database, text in (
                ('settings', 'CREATE DATABASE functions'),
                *(('settings', f"CREATE ROLE {t['function'].replace('-', '_')} LOGIN") for t in tables),
                *(('functions', p.read_text()) for p in sorted((SOURCE / 'deploy/db/migrations/functions').glob('*.sql'))))))
        endpoints = [f'https://127.0.0.1:{c}' for c, _ in MEMBERS]
        for i, port in enumerate(SERVICES):
            config = json.loads((SOURCE / 'config/node-config.json').read_text())
            config |= {'port': port, 'metrics_bind_address': f'127.0.0.1:{port + 100}', 'etcd_endpoints': endpoints,
                       'settings_database_url': f'postgresql://postgres@127.0.0.1:{POSTGRES_PORT}/settings',
                       'function_tables_database_url': f'postgresql://postgres@127.0.0.1:{POSTGRES_PORT}/functions'}
            (work / f'node-config-{i}.json').write_text(json.dumps(config))
            program(f'node-config-{i}', 'bss/node-config/node-config',
                    {'NODE-CONFIG_CONFIG_FILE': str(work / f'node-config-{i}.json')})
        config = json.loads((SOURCE / 'config/nrf.json').read_text())
        config |= {'port': NRF_PORT, 'metrics_bind_address': '127.0.0.1:23877',
                   'node_config_base_url': ','.join(f'https://127.0.0.1:{p}' for p in SERVICES),
                   'node_config_certs_dir': str(CERTS)}
        (work / 'nrf.json').write_text(json.dumps(config))
        a, b = SERVICES
        until('both services answer', lambda: all(ask(p, 'GET', '')[0] == 200 for p in SERVICES), 15)
        nrf()
        until('the NRF runs with its initial settings', lambda: len(instances(a)) == 1, 20)
        until('and reports itself and its databases', lambda: 'answers' in (instances(b) or [{}])[0], 15)

        check('a node may not list the nodes', ask(a, 'GET', '', who='udr')[0] == 403)
        check('a node may not have the settings of another',
              ask(a, 'POST', '/nrf/start', {'component': 'nrf', 'instance': 'x', 'host': 'x', 'initial': {}},
                  who='udr')[0] == 403)
        refused = subprocess.run(['curl', '-s', '-m', '5', '--cacert', CERTS / 'node-config/etcd/ca.crt', '--cert',
                                  CERTS / 'udr/cert.pem', '--key', CERTS / 'udr/key.pem', '-d', '{"key":"AA=="}',
                                  endpoints[0] + '/v3/kv/range'], capture_output=True)
        check('a node may not read etcd', refused.returncode != 0 and not refused.stdout)

        def change(service, version, seconds):
            code, now = ask(service, 'GET', '/nrf')
            if code != 200: # no majority yet: `until` asks again
                return code
            settings = now['settings'] | {'heartbeat_sweep_interval_seconds': seconds}
            return ask(service, 'PUT', '/nrf', {'by': 'test', 'version': version, 'settings': settings})[0]
        check('a setting is changed', change(a, 0, 41) == 200)
        check('the second change of the same version is refused', change(b, 0, 42) == 409)
        restarted(b, 1)

        subprocess.run(['docker', 'kill', f'{NAME}-0'], check=True, stdout=subprocess.DEVNULL)
        programs['node-config-0'].kill()
        programs['node-config-0'].wait()
        print('     one etcd member and one node-config service are dead')
        began = time.time()
        until('a setting is changed', lambda: change(b, 1, 43) == 200, 15)
        print(f'     after {time.time() - began:.1f} s')
        check('it is the new one', ask(b, 'GET', '/nrf')[1]['settings']['heartbeat_sweep_interval_seconds'] == 43)
        restarted(b, 2)

        # ADR-1029: without a restart
        def limit(version, tps, more=None):
            settings = ask(b, 'GET', '/nrf')[1]['settings'] | {'max_tps': tps, 'tps_burst': tps} | (more or {})
            return ask(b, 'PUT', '/nrf', {'by': 'test', 'version': version, 'settings': settings})[0]

        def refuses():
            return '503' in [nrf_answer() for _ in range(6)]
        process = programs['nrf'].pid
        check('six requests at once are answered', not refuses())
        check('a limit of one request in a second is set', limit(2, 1) == 200)
        until('the running NRF refuses more', refuses, 15)
        until('and reports version 3', lambda: [i['version'] for i in instances(b)] == [3], 15)
        check('the limit goes, and a setting is changed that needs a restart',
              limit(3, 0, {'heartbeat_sweep_interval_seconds': 44}) == 200)
        until('the limit is gone', lambda: not refuses(), 15)
        until('the NRF names what waits for the restart',
              lambda: [(i['version'], i['waiting']) for i in instances(b)]
              == [(3, ['heartbeat_sweep_interval_seconds'])], 15)
        # A phone is blocked while the EIR runs.
        config = json.loads((SOURCE / 'config/eir.json').read_text())
        config |= {'port': EIR_PORT, 'metrics_bind_address': '127.0.0.1:23892', 'oauth2_required': False,
                   'nrf_base_url': f'https://127.0.0.1:{NRF_PORT}',
                   'node_config_base_url': f'https://127.0.0.1:{b}', 'node_config_certs_dir': str(CERTS)}
        config['database_url'] = f'postgresql://eir@127.0.0.1:{POSTGRES_PORT}/functions'  # its own login
        (work / 'eir.json').write_text(json.dumps(config))
        program('eir', 'nfs/eir/eir', {'EIR_CONFIG_FILE': str(work / 'eir.json')})

        def phone():
            return subprocess.run(['curl', '-s', '-m', '5', '--http2', '--cacert', CERTS / 'ca/ca.crt', '--cert',
                                   CERTS / 'amf/cert.pem', '--key', CERTS / 'amf/key.pem',
                                   f'https://127.0.0.1:{EIR_PORT}/n5g-eir-eic/v1/equipment-status'
                                   '?pei=imei-437081610000019'], capture_output=True, text=True).stdout

        def lists(version, prohibited):
            settings = ask(b, 'GET', '/eir')[1]['settings']
            settings['equipment_lists']['prohibited'] = prohibited
            return ask(b, 'PUT', '/eir', {'by': 'test', 'version': version, 'settings': settings})[0]
        until('a phone is permitted', lambda: 'WHITELISTED' in phone(), 20)
        check('it is put on the list of stolen phones', lists(0, ['43708161000001']) == 200)
        until('and is prohibited without a restart', lambda: 'BLACKLISTED' in phone(), 15)
        check('a wrong list is stored', lists(1, ['no number']) == 200)
        until('and refused by the EIR', lambda: any(
            'equipment_lists' in i.get('refused', {}) for i in ask(b, 'GET', '/eir')[1]['instances']), 15)
        check('which keeps the one before', 'BLACKLISTED' in phone())
        check('no restart with it, the EIR would not start', ask(b, 'POST', '/eir/restart', {'by': 'test'})[0] == 409)
        # ADR-1112: the table of devices is stronger than that setting.
        def devices(row=None, remove=None):
            return ask(a, 'POST', '/eir/tables/equipment', {'by': 'test', 'reason': 'test', 'rows': [row] if row else [],
                                                            'remove': [remove] if remove else []})[0]
        device = {'digits': '43708161000001'}
        check('an operator permits the phone in the table of devices', devices(device | {'status': 'GREYLISTED'}) == 200)
        until('and the EIR knows it after a moment', lambda: 'GREYLISTED' in phone(), 10)
        check('a wrong row is refused', devices(device | {'status': 'maybe'}) == 400)
        check('the other functions may not look', ask(a, 'GET', '/eir/tables', who='udr')[0] == 403)
        subprocess.run(['docker', 'pause', f'{NAME}-pg'], check=True, stdout=subprocess.DEVNULL)
        check('without PostgreSQL the EIR goes on with its devices', 'GREYLISTED' in phone())
        subprocess.run(['docker', 'unpause', f'{NAME}-pg'], check=True, stdout=subprocess.DEVNULL)
        check('the row is deleted', devices(remove=device) == 200)
        until('and the setting counts again', lambda: 'BLACKLISTED' in phone(), 15)
        # The services of a partner network, while the SEPP runs.
        config = json.loads((SOURCE / 'config/sepp.json').read_text())
        config |= {'metrics_bind_address': '127.0.0.1:23893', 'nrf_base_url': f'https://127.0.0.1:{NRF_PORT}',
                   'node_config_base_url': f'https://127.0.0.1:{b}', 'node_config_certs_dir': str(CERTS)}
        for i, key in enumerate(sorted(k for k in config if k.endswith('port'))):
            config[key] = 23793 + i
        (work / 'sepp.json').write_text(json.dumps(config))
        program('sepp', 'nfs/sepp/sepp', {'SEPP_CONFIG_FILE': str(work / 'sepp.json')})

        def sepp(field):
            code, body = ask(b, 'GET', '/sepp')
            return [i.get(field) for i in body['instances'] if i['running']] if code == 200 else None

        def partner(version, **changed):
            settings = ask(b, 'GET', '/sepp')[1]['settings']
            settings['peers'][0] |= changed
            return ask(b, 'PUT', '/sepp', {'by': 'test', 'version': version, 'settings': settings})[0]
        until('the SEPP runs', lambda: 'peers' in ((sepp('live') or [[]])[0] or []), 20)
        check('a partner may call one service only', partner(0, allowed_services=['nausf-auth']) == 200)
        until('the SEPP has taken it', lambda: sepp('version') == [1] and sepp('waiting') == [[]], 15)
        check('the address of the partner is changed', partner(1, mnc='099') == 200)
        until('which waits for a restart', lambda: sepp('waiting') == [['peers']] and sepp('refused') == [{}], 15)
        # The policy of a new session, while the PCF runs.
        config = json.loads((SOURCE / 'config/pcf.json').read_text())
        config |= {k: '' for k in config if k.endswith('_base_url')}
        config |= {'port': PCF_PORT, 'metrics_bind_address': '127.0.0.1:23894', 'oauth2_required': False,
                   'nrf_base_url': f'https://127.0.0.1:{NRF_PORT}', 'udr_base_url': f'https://127.0.0.1:{NRF_PORT}',
                   'chf_base_url': f'https://127.0.0.1:{NRF_PORT}', 'self_base_url': f'https://127.0.0.1:{PCF_PORT}',
                   'node_config_base_url': f'https://127.0.0.1:{b}', 'node_config_certs_dir': str(CERTS)}
        (work / 'pcf.json').write_text(json.dumps(config))
        program('pcf', 'nfs/pcf/pcf', {'PCF_CONFIG_FILE': str(work / 'pcf.json')})
        session = {'supi': 'imsi-999700000000009', 'pduSessionId': 5, 'pduSessionType': 'IPV4', 'dnn': 'internet',
                   'notificationUri': f'https://127.0.0.1:{NRF_PORT}/none', 'sliceInfo': {'sst': 1}}

        def speed():
            out = subprocess.run(['curl', '-s', '-m', '8', '--http2', '--cacert', CERTS / 'ca/ca.crt', '--cert',
                                  CERTS / 'smf/cert.pem', '--key', CERTS / 'smf/key.pem', '-H',
                                  'content-type: application/json', '-d', json.dumps(session),
                                  f'https://127.0.0.1:{PCF_PORT}/npcf-smpolicycontrol/v1/sm-policies'],
                                 capture_output=True, text=True).stdout
            rules = json.loads(out or '{}').get('sessRules', {})
            return [r['authSessAmbr']['downlink'] for r in rules.values()]

        def ambr(version, downlink):
            settings = ask(b, 'GET', '/pcf')[1]['settings']
            settings['default_session_ambr'] = {'uplink': '1 Gbps', 'downlink': downlink}
            return ask(b, 'PUT', '/pcf', {'by': 'test', 'version': version, 'settings': settings})[0]
        until('a session gets the speed of the settings', lambda: speed() == ['1 Gbps'], 20)
        check('another speed is set', ambr(0, '20 Mbps') == 200)
        until('and the next session gets it', lambda: speed() == ['20 Mbps'], 15)
        check('a speed that is none is stored', ambr(1, 'fast') == 200)
        until('and refused by the PCF', lambda: any(
            'default_session_ambr' in i.get('refused', {}) for i in ask(b, 'GET', '/pcf')[1]['instances']), 15)
        check('which keeps the one before', speed() == ['20 Mbps'])
        # ADR-1035: the rules of the PCF, and what needs a restart beside them.
        settings = ask(b, 'GET', '/pcf')[1]['settings']
        settings |= {'default_session_ambr': {'uplink': '1 Gbps', 'downlink': '20 Mbps'}, 'traffic_influence_policies': [
            {'dnn': 'internet', 'dnais': ['site-1'], 'qosData': {'5qi': 8}}], 'analytics_resync_seconds': 61}
        check('a rule for traffic influence is set',
              ask(b, 'PUT', '/pcf', {'by': 'test', 'version': 2, 'settings': settings})[0] == 200)
        until('the PCF has taken it, and names what waits', lambda: any(
            i['waiting'] == ['analytics_resync_seconds'] and not i['refused']
            for i in ask(b, 'GET', '/pcf')[1]['instances'] if i['running']), 15)
        # ADR-1036, ADR-1037: what the SMF tells new sessions, while it runs.
        config = json.loads((SOURCE / 'config/smf.json').read_text())
        config |= {'metrics_bind_address': '127.0.0.1:23895', 'require_upf': False, 'port': SMF_PORT,
                   'pfcp_bind_address': '127.0.0.9', 'pfcp_advertised_ipv4': '127.0.0.9',
                   'sbi_bind_address': '127.0.0.1', 'self_base_url': f'https://127.0.0.1:{SMF_PORT}',
                   'nrf_base_url': f'https://127.0.0.1:{NRF_PORT}',
                   'node_config_base_url': f'https://127.0.0.1:{b}', 'node_config_certs_dir': str(CERTS)}
        config['n4u'] |= {'bind_address': '127.0.0.9', 'advertised_ipv4': '127.0.0.9'}
        (work / 'smf.json').write_text(json.dumps(config))
        program('smf', 'nfs/smf/smf', {'SMF_CONFIG_FILE': str(work / 'smf.json')})

        def smf():
            code, body = ask(b, 'GET', '/smf')
            return [i for i in body['instances'] if i['running']] if code == 200 else []

        def session_settings(version, dns, address):
            settings = ask(b, 'GET', '/smf')[1]['settings']
            settings |= {'dns': {'internet': [dns]}, 'pcscf': {'dnn': 'ims', 'ipv4_addresses': [address]},
                         'quota_threshold_percent': 70}
            settings['edge_discovery']['sites'] = [{'dnai': 'site-1', 'domains': ['shop.example'],
                                                    'servers': ['10.70.0.0/24'], 'rating_group': 70}]
            return ask(b, 'PUT', '/smf', {'by': 'test', 'version': version, 'settings': settings})[0]
        until('the SMF runs', lambda: len(smf()) == 1, 30)
        check('a DNS server, a P-CSCF, a site and a threshold are set',
              session_settings(0, '10.1.1.1', '10.1.1.2') == 200)
        until('the SMF has taken all four', lambda: [(i['version'], i['waiting'], i['refused']) for i in smf()]
              == [(1, [], {})], 15)
        check('addresses that are none are stored', session_settings(1, 'none', 'none') == 200)
        until('and refused by the SMF', lambda: any({'dns', 'pcscf'} <= set(i['refused']) for i in smf()), 15)
        # ADR-1038: a slice opens, while the NSSF and the AMF run.
        for name, own, more in (('nssf', NSSF_PORT, {}),
                                ('amf', AMF_PORT, {'ngap_bind_address': '127.0.0.9', 'state_name': 'config-test'})):
            config = json.loads((SOURCE / f'config/{name}.json').read_text())
            config |= {'port': own, 'metrics_bind_address': f'127.0.0.1:{own + 1}', 'sbi_bind_address': '127.0.0.1',
                       'nrf_base_url': f'https://127.0.0.1:{NRF_PORT}', 'oauth2_required': False,
                       'node_config_base_url': f'https://127.0.0.1:{b}', 'node_config_certs_dir': str(CERTS)} | more
            (work / f'{name}.json').write_text(json.dumps(config))
            program(name, f'nfs/{name}/{name}', {f'{name.upper()}_CONFIG_FILE': str(work / f'{name}.json')})

        def running(name):
            code, body = ask(b, 'GET', f'/{name}')
            return [(i['version'], i['waiting'], sorted(i['refused'])) for i in body['instances']
                    if i['running'] and 'waiting' in i] if code == 200 else []

        def slices(name, version, key, value):
            settings = ask(b, 'GET', f'/{name}')[1]['settings'] | {key: value}
            return ask(b, 'PUT', f'/{name}', {'by': 'test', 'version': version, 'settings': settings})[0]

        def selected(sst):
            query = urllib.parse.urlencode({
                'nf-type': 'AMF', 'nf-id': '00000000-0000-4000-8000-000000000001',
                'slice-info-request-for-pdu-session': json.dumps(
                    {'sNssai': {'sst': sst}, 'roamingIndication': 'NON_ROAMING'})})
            return subprocess.run(['curl', '-s', '-m', '5', '--http2', '--cacert', CERTS / 'ca/ca.crt', '--cert',
                                   CERTS / 'amf/cert.pem', '--key', CERTS / 'amf/key.pem', '-o', '/dev/null', '-w',
                                   '%{http_code}', f'https://127.0.0.1:{NSSF_PORT}/nnssf-nsselection/v2/'
                                   f'network-slice-information?{query}'], capture_output=True, text=True).stdout
        until('the NSSF runs and does not have slice 7', lambda: running('nssf') and selected(7) == '403', 30)
        check('it is opened', slices('nssf', 0, 'network_slices', [{'sNssai': {'sst': 1}}, {'sNssai': {'sst': 7}}]) == 200)
        until('and selected without a restart', lambda: selected(7) == '200', 15)
        check('slice 2 is closed', selected(2) == '403')
        until('the AMF runs', lambda: running('amf') != [], 30)
        check('it gets the slice', slices('amf', 0, 'supported_slices', [{'sst': 1}, {'sst': 7}]) == 200)
        until('and has taken it', lambda: running('amf') == [(1, [], [])], 15)
        check('a slice that is none is stored', slices('amf', 1, 'supported_slices', [{'sst': 7000}]) == 200)
        until('and refused by the AMF', lambda: [i[2] for i in running('amf')] == [['supported_slices']], 15)
        # ADR-1087: the limits of slices, and the lists of who may do what.
        for name, own in (('nsacf', NSACF_PORT), ('adaes', ADAES_PORT), ('seal', SEAL_PORT), ('mbsmf', MBSMF_PORT)):
            config = json.loads((SOURCE / f'config/{name}.json').read_text())
            config |= {'port': own, 'metrics_bind_address': f'127.0.0.1:{own + 1}', 'sbi_bind_address': '127.0.0.1',
                       'nrf_base_url': f'https://127.0.0.1:{NRF_PORT}',
                       'oauth2_required': False, 'node_config_base_url': f'https://127.0.0.1:{b}',
                       'node_config_certs_dir': str(CERTS)}
            if name == 'adaes':
                config |= {'self_base_url': f'https://127.0.0.1:{own}', 'state_name': 'config-test', 'consumers': []}
            if name == 'seal':
                config |= {'self_base_url': f'https://127.0.0.1:{own}', 'state_name': 'seal-config-test', 'nef_base_url': ''}
            if name == 'mbsmf':
                forget('mbsmf-config-test')  # sessions of an earlier run are in the way
                config |= {'state_name': 'mbsmf-config-test', 'policy_control': 'own'}
            (work / f'{name}.json').write_text(json.dumps(config))
            program(name, f'nfs/{name}/{name}', {f'{name.upper()}_CONFIG_FILE': str(work / f'{name}.json')})

        def answer(url, body):
            out = subprocess.run(['curl', '-s', '-m', '5', '--http2', '--cacert', CERTS / 'ca/ca.crt', '--cert',
                                  CERTS / 'amf/cert.pem', '--key', CERTS / 'amf/key.pem', '-w', '\n%{http_code}', '-H',
                                  'content-type: application/json', '-d', json.dumps(body), url],
                                 capture_output=True, text=True).stdout.rpartition('\n')
            return out[2], out[0]

        def phones_of(sst):
            code, text = answer(f'https://127.0.0.1:{NSACF_PORT}/nnsacf-nsac/v1/slices/roaming-quotas/query',
                                {'snssai': {'sst': sst}, 'plmnId': {'mcc': '999', 'mnc': '70'}, 'quotaType': 'MAX_UE_NUM'})
            return json.loads(text)['maxUesNumber'] if code == '200' else code
        until('the NSACF runs', lambda: running('nsacf') and phones_of(2) == 10, 30)
        check('slice 2 is for 11 phones, slice 9 is new', slices('nsacf', 0, 'slices', [
            {'sst': 2, 'max_ues': 11, 'max_pdus': 20}, {'sst': 9, 'max_ues': 3, 'max_pdus': 4}]) == 200)
        until('both count without a restart', lambda: (phones_of(2), phones_of(9)) == (11, 3), 15)
        check('a limit that is none is stored', slices('nsacf', 1, 'slices', [{'sst': 2, 'max_ues': -1, 'max_pdus': 1}]) == 200)
        until('and refused by the NSACF', lambda: [i[2] for i in running('nsacf')] == [['slices']], 15)
        check('which keeps the one before', (phones_of(2), phones_of(9)) == (11, 3))

        def may_ask():
            return answer(f'https://127.0.0.1:{ADAES_PORT}/ss-adae-el/v1/edge-load', {})[0] != '403'
        until('the ADAES runs and answers everybody', lambda: running('adaes') and may_ask(), 30)
        check('only one may ask now', slices('adaes', 0, 'consumers', ['somebody-else']) == 200)
        until('and the others are refused without a restart', lambda: not may_ask(), 15)

        # ADR-1088. Without tokens no caller has a name, so none gets a service: the SEAL server says what it took.
        until('the SEAL server runs', lambda: running('seal'), 30)
        check('a service and its users are new', slices('seal', 0, 'val_services', [
            {'id': 'buses', 'servers': ['company'], 'users': [{'val_user_id': 'ann'}]}]) == 200)
        until('the SEAL server has them without a restart', lambda: running('seal') == [(1, [], [])], 15)
        check('two users with one ID are stored', slices('seal', 1, 'val_services', [
            {'id': 'buses', 'servers': [], 'users': [{'val_user_id': 'ann'}, {'val_user_id': 'ann'}]}]) == 200)
        until('and refused by the SEAL server', lambda: [i[2] for i in running('seal')] == [['val_services']], 15)

        # ADR-1094.
        def groups(number):
            return answer(f'https://127.0.0.1:{MBSMF_PORT}/nmbsmf-tmgi/v1/tmgi', {'tmgiNumber': number})[0]
        until('the MB-SMF runs and gives out group identities', lambda: running('mbsmf') and groups(2) == '200', 30)
        check('one function may have only one now', slices('mbsmf', 0, 'max_tmgis_per_consumer', 1) == 200)
        until('and the next request is refused without a restart', lambda: groups(1) == '403', 15)
        # ADR-1095: the qualities of sessions, here without a PCF.
        def session(quality):
            return answer(f'https://127.0.0.1:{MBSMF_PORT}/nmbsmf-mbssession/v1/mbs-sessions', {'mbsSession': {
                'serviceType': 'BROADCAST', 'mbsSessionId': {'ssm': {'sourceIpAddr': {'ipv4Addr': '10.1.1.1'}, 'destIpAddr': {
                    'ipv4Addr': '232.0.0.1'}}}, 'mbsServInfo': {'mbsMediaComps': {'1': {'mbsMedCompNum': 1, 'qosRef': quality}}}}})[0]
        cinema = {'name': 'cinema', 'media_types': [], 'five_qi': 4, 'priority': 7, 'guaranteed_mbit_per_s': 10, 'max_mbit_per_s': 20}
        check('no session has a quality that the operator does not offer', session('cinema') == '400')
        check('the operator offers it', slices('mbsmf', 1, 'mbs_qualities', [cinema]) == 200)
        until('and a session has it without a restart', lambda: session('cinema') == '201', 15)
        check('two qualities with one name are stored', slices('mbsmf', 2, 'mbs_qualities', [cinema, cinema]) == 200)
        until('and refused by the MB-SMF', lambda: ['mbs_qualities'] in [i[2] for i in running('mbsmf')], 15)
        check('the good one is stored again', slices('mbsmf', 3, 'mbs_qualities', [cinema]) == 200)
        # ADR-1096: a broadcast without a quality can have no guaranteed rate.
        check('a default quality with a guaranteed rate is stored', slices('mbsmf', 4, 'default_five_qi', 1) == 200)
        until('and refused by the MB-SMF', lambda: ['default_five_qi'] in [i[2] for i in running('mbsmf')], 15)
        check('another one is stored', slices('mbsmf', 5, 'default_five_qi', 7) == 200)
        until('and taken', lambda: [i[2] for i in running('mbsmf')] == [[]], 15)
        check('a lifetime that is none is stored', slices('mbsmf', 6, 'tmgi_lifetime_seconds', -5) == 200)
        until('and refused by the MB-SMF', lambda: [i[2] for i in running('mbsmf')] != [[]], 15)

        # ADR-1093: functions that phones and other networks talk to. Each takes a good change, and refuses a bad one.
        plmn = {'mcc': '999', 'mnc': '70'}
        shop = {'server_id': 'shop', 'caller': 'shop.test', 'calls': True, 'applications': False, 'identity': '', 'event_uri': '',
                'data_channel_end': {'address': '', 'port': 0, 'sctp_port': 0, 'fingerprint': ''}}
        for name, own, ports, changes in (
                ('ddnmf', DDNMF_PORT, {'pc3a_bind_address': '127.0.0.1', 'pc3a_port': DDNMF_PORT, 'state_name': 'ddnmf-config-test'},
                 (('announce_minutes', 30), ('match_minutes', 0))),
                ('icscf', ICSCF_PORT, {'sip_bind_address': '127.0.0.1', 'sip_port': ICSCF_PORT},
                 (('scscfs', [{'server_name': 'sip:b.test', 'sip_uri': 'sip:127.0.0.2:6060', 'capabilities': [1]}]),
                  ('sip_trusted_networks', ['no network']))),
                ('imsgwf', IMSGWF_PORT, {'sip_bind_address': '127.0.0.1', 'sip_port': IMSGWF_PORT, 'charging_interface': 'nchf'},
                 (('rating_group', 13), ('sip_trusted_networks', ['no network']))),
                ('mmsc', MMSC_PORT, {'mm1_bind_address': '127.0.0.1', 'mm1_port': MMSC_PORT, 'database_url':
                                     f'postgresql://postgres@127.0.0.1:{POSTGRES_PORT}/postgres'},
                 (('max_recipients', 5), ('acknowledge_seconds', 0))),
                ('mbstf', MBSTF_PORT, {'port': MBSTF_PORT, 'sbi_bind_address': '127.0.0.1', 'state_name': 'mbstf-config-test'},
                 (('content_hosts', ['files.test']), ('max_object_mbytes', 0))),
                ('msgin5g', MSGIN5G_PORT, {'port': MSGIN5G_PORT, 'sbi_bind_address': '127.0.0.1', 'state_name': 'msgin5g-config-test'},
                 (('applications', [{'as_svc_id': 'water', 'caller': 'water.test', 'may_send_to': ['UE', 'TOPIC']}]),
                  ('broadcast_gateway', {'base_url': 'https://gateway.test/', 'caller': 'msggw'}))),
                ('msggw', MSGGW_PORT, {'port': MSGGW_PORT, 'sbi_bind_address': '127.0.0.1', 'state_name': 'msggw-config-test'},
                 (('application_numbers', [{'as_svc_id': 'water', 'number': '800100'}]),
                  ('device_platforms', [{'domain': 'meters.test', 'url': 'http://meters.test/in', 'caller': 'meters.test', 'reports': False}]))),
                ('mmtel', MMTEL_PORT, {'port': MMTEL_PORT, 'sbi_bind_address': '127.0.0.1', 'state_name': 'mmtel-config-test'},
                 (('application_servers', [shop]),
                  ('application_servers', [shop, shop]))),
                ('nswof', NSWOF_PORT, {'swa_bind_address': '127.0.0.1', 'swa_port': NSWOF_PORT},
                 (('wlan_peers', ['wlan.test']), ('home_plmns', [plmn, {'mcc': '9', 'mnc': '70'}])))):
            config = json.loads((SOURCE / f'config/{name}.json').read_text()) | ports | {
                'metrics_bind_address': f'127.0.0.1:{own + 1}', 'nrf_base_url': f'https://127.0.0.1:{NRF_PORT}',
                'node_config_base_url': f'https://127.0.0.1:{b}', 'node_config_certs_dir': str(CERTS)}
            (work / f'{name}.json').write_text(json.dumps(config))
            program(name, f'nfs/{name}/{name}', {f'{name.upper()}_CONFIG_FILE': str(work / f'{name}.json')})
            until(f'the {name} runs', lambda: running(name), 30)
            (good, value), (bad, wrong) = changes
            check(f'{good} of the {name} is changed', slices(name, 0, good, value) == 200)
            until('and taken without a restart', lambda: running(name) == [(1, [], [])], 15)
            check(f'a wrong {bad} is stored', slices(name, 1, bad, wrong) == 200)
            until(f'and refused by the {name}', lambda: [i[2] for i in running(name)] == [[bad]], 15)
        check('the wrong one is corrected', slices('mmsc', 2, 'acknowledge_seconds', 30) == 200)
        until('and taken', lambda: running('mmsc') == [(3, [], [])], 15)
        check('larger messages than MM1 was opened for are stored', slices('mmsc', 3, 'max_content_octets', 400000) == 200)
        until('and wait for a restart', lambda: [i[1] for i in running('mmsc')] == [['max_content_octets']], 15)

        # The Wi-Fi gateways make a network interface, so one runs in a network of its own.
        gateway = subprocess.run(['docker', 'image', 'inspect', GATEWAY_IMAGE], capture_output=True).returncode == 0 \
            and (CERTS / 'tngf/cert.pem').exists()
        if gateway:
            config = json.loads((SOURCE / 'config/tngf.json').read_text()) | {
                'metrics_bind_address': '127.0.0.1:9551', 'ike_address': '127.0.0.1', 'n3_address': '127.0.0.1',
                'node_config_base_url': f'https://node-config:{b}', 'node_config_certs_dir': str(CERTS)}
            (work / 'tngf.json').write_text(json.dumps(config))
            subprocess.run(['docker', 'run', '-d', '--name', f'{NAME}-tngf', '--cap-add', 'NET_ADMIN',
                            '--cap-add', 'NET_RAW', '--device', '/dev/net/tun', '--add-host',
                            'node-config:host-gateway', '-v', f'{CERTS}:{CERTS}:ro', '-v', f'{BUILD}/nfs/tngf:/tngf:ro',
                            '-v', f'{work}:/work:ro', '-w', str(SOURCE), '-e', 'TNGF_CONFIG_FILE=/work/tngf.json',
                            GATEWAY_IMAGE, '/tngf/tngf'], check=True, stdout=subprocess.DEVNULL)
            until('the TNGF runs', lambda: running('tngf'), 30)
            check('it is for fewer phones', slices('tngf', 0, 'max_phones', 7) == 200)
            until('and follows without a restart', lambda: running('tngf') == [(1, [], [])], 15)
            until('in the thread of the gateway', lambda: 'the limits are new' in subprocess.run(
                ['docker', 'logs', f'{NAME}-tngf'], capture_output=True, text=True).stdout, 5)
            check('more phones than addresses are stored', slices('tngf', 1, 'max_phones', 10 ** 6) == 200)
            until('and refused by the TNGF', lambda: [i[2] for i in running('tngf')] == [['max_phones']], 15)
        else:
            print(f'     no {GATEWAY_IMAGE} or no certificate of the tngf: it is not tried')

        # ADR-1053: the AMF's settings in PostgreSQL.
        until('PostgreSQL has all functions', lambda: sql(
            "SELECT string_agg(node, ',' ORDER BY node) FROM common.node") == 'adaes,amf,ddnmf,eir,icscf,imsgwf,mbsmf,mbstf,mmsc,mmtel,msggw,msgin5g,nrf,nsacf,nssf,nswof,pcf,seal,sepp,smf' + ',tngf' * gateway, 15)
        check('each slice is a row', sql('SELECT sst FROM amf.supported_slices ORDER BY position') == '7000')
        check('the slices are corrected', slices('amf', 2, 'supported_slices', [{'sst': 1}, {'sst': 9}]) == 200)
        check('and are in the table at once', sql('SELECT sst FROM amf.supported_slices ORDER BY position') == '1\n9')
        until('the AMF has them', lambda: running('amf') == [(3, [], [])], 15)
        code, body = ask(b, 'GET', '/amf/history')
        check('the history says who changed what', code == 200 and body['history'][0]['by'] == 'test'
              and body['history'][0]['changes'][0]['path'] == ['supported_slices'])
        check('a node may not read it', ask(b, 'GET', '/amf/history', who='udr')[0] == 403)
        check('a setting that no table has is refused', slices('amf', 3, 'no_such_setting', 1) == 400)
        subprocess.run(['docker', 'stop', '-t', '5', f'{NAME}-pg'], check=True, stdout=subprocess.DEVNULL)
        print('     PostgreSQL is down')
        check('a change of the AMF is refused', slices('amf', 3, 'supported_slices', [{'sst': 1}]) == 503)
        check('and one of the NRF', limit(4, 0) == 503)
        programs['amf'].terminate()
        programs['amf'].wait(15)
        program('amf', 'nfs/amf/amf', {'AMF_CONFIG_FILE': str(work / 'amf.json')})
        until('the AMF starts again with its settings', lambda: running('amf') == [(3, [], [])], 30)
        subprocess.run(['docker', 'start', f'{NAME}-pg'], check=True, stdout=subprocess.DEVNULL)
        until('PostgreSQL is back, and a change is taken',
              lambda: slices('amf', 3, 'supported_slices', [{'sst': 1}, {'sst': 8}]) == 200, 30)
        until('the AMF has it', lambda: running('amf') == [(4, [], [])], 15)
        check('it is the same process', programs['nrf'].pid == process and programs['nrf'].poll() is None)

        subprocess.run(['docker', 'kill', f'{NAME}-1'], check=True, stdout=subprocess.DEVNULL)
        print('     two of three etcd members are dead: no majority')
        check('nothing is changed', change_refused(b))
        time.sleep(1)
        check('the NRF goes on running', programs['nrf'].poll() is None)
    finally:
        (work / 'tngf.log').write_text(subprocess.run(['docker', 'logs', f'{NAME}-tngf'], stdout=subprocess.PIPE,
                                                      stderr=subprocess.STDOUT, text=True).stdout)
        for p in programs.values():
            if p.poll() is None:
                p.terminate()
        for p in programs.values():
            try:
                p.wait(10)
            except subprocess.TimeoutExpired:
                p.kill()
        for i in (0, 1, 2, 'pg', 'tngf'):
            subprocess.run(['docker', 'rm', '-f', '-v', f'{NAME}-{i}'], capture_output=True)
        print(f'{passed} passed, {failed} failed; logs in {work}')
    return failed != 0


def change_refused(service):
    return ask(service, 'PUT', '/nrf', {'by': 'test', 'version': 2, 'settings': {}})[0] == 503


sys.exit(main())
