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
import subprocess
import sys
import tempfile
import time

BUILD = pathlib.Path(sys.argv[1]).resolve()
SOURCE = pathlib.Path(re.search(r'CMAKE_HOME_DIRECTORY:INTERNAL=(.*)', (BUILD / 'CMakeCache.txt').read_text())[1])
CERTS = SOURCE / 'certs'
IMAGE = 'quay.io/coreos/etcd:v3.6.7@sha256:5e1f10a335d3e0f0274f1062f6ea5def062027ddeb2d5d3d5d6ae5a4383f5bc3'
NAME = f'node-config-test-{os.getpid()}'
MEMBERS = [(23790 + 10 * i, 23791 + 10 * i) for i in range(3)]
SERVICES = [23857, 23858]
NRF_PORT = 23777
passed = failed = 0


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


def main():
    work = pathlib.Path(tempfile.mkdtemp(prefix='node-config-'))
    programs, logs = {}, {}

    def program(name, path, env):
        logs[name] = work / f'{name}.log'
        with open(logs[name], 'a') as log:
            programs[name] = subprocess.Popen([BUILD / path], env=os.environ | env, stdout=log, stderr=log)

    def nrf():
        program('nrf', 'nfs/nrf/nrf', {'NRF_CONFIG_FILE': str(work / 'nrf.json')})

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
        endpoints = [f'https://127.0.0.1:{c}' for c, _ in MEMBERS]
        for i, port in enumerate(SERVICES):
            config = json.loads((SOURCE / 'config/node-config.json').read_text())
            config |= {'port': port, 'metrics_bind_address': f'127.0.0.1:{port + 100}', 'etcd_endpoints': endpoints}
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
            settings = ask(service, 'GET', '/nrf')[1]['settings'] | {'heartbeat_sweep_interval_seconds': seconds}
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

        subprocess.run(['docker', 'kill', f'{NAME}-1'], check=True, stdout=subprocess.DEVNULL)
        print('     two of three etcd members are dead: no majority')
        check('nothing is changed', change_refused(b))
        time.sleep(1)
        check('the NRF goes on running', programs['nrf'].poll() is None)
    finally:
        for p in programs.values():
            if p.poll() is None:
                p.terminate()
        for p in programs.values():
            try:
                p.wait(10)
            except subprocess.TimeoutExpired:
                p.kill()
        for i in range(3):
            subprocess.run(['docker', 'rm', '-f', f'{NAME}-{i}'], capture_output=True)
        print(f'{passed} passed, {failed} failed; logs in {work}')
    return failed != 0


def change_refused(service):
    return ask(service, 'PUT', '/nrf', {'by': 'test', 'version': 2, 'settings': {}})[0] == 503


sys.exit(main())
