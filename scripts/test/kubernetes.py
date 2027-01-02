#!/usr/bin/env python3
"""ADR-1030: what the installation of scripts/helm/install.sh does when parts of it fail.

    KUBECONFIG=... scripts/test/kubernetes.py [namespace]

For a test cluster: it deletes pods. The UDR runs with its test data (configOverrides: {test_data: true}). The lab certificates are those of certs/."""
import json
import pathlib
import re
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]
CERTS = ROOT / 'certs'
NAMESPACE = sys.argv[1] if len(sys.argv) > 1 else '5gc'
results = []


def kubectl(*args, timeout=120):
    return subprocess.run(['kubectl', '-n', NAMESPACE, *args], capture_output=True, text=True, timeout=timeout).stdout


# The nodes that are installed, of those that every installation can have.
TYPES = [t for t in ('AMF', 'SMF', 'UPF', 'UDM', 'UDR', 'AUSF', 'NSSF', 'BSF', 'PCF', 'NEF', 'CHF', 'NWDAF', 'UDSF')
         if kubectl('get', 'deployment', f'{t.lower()}-{t.lower()}', '--ignore-not-found')]


def check(what, good):
    results.append(bool(good))
    print(('ok   ' if good else 'FAIL ') + what, flush=True)


def until(what, test, seconds):
    begin = time.monotonic()
    good = False
    while not good and time.monotonic() - begin < seconds:
        try:
            good = test()
        except (ValueError, KeyError, IndexError, TypeError):
            good = False
        if not good:
            time.sleep(0.5)
    check(f'{what} ({time.monotonic() - begin:.0f} s)', good)


def curl(service, port, node, path, *args):
    """A request to a node as another one. A new way in each time: the pod behind it may be another."""
    way = subprocess.Popen(['kubectl', '-n', NAMESPACE, 'port-forward', f'service/{service}', f':{port}'],
                           stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True)
    try:
        local = re.search(r':(\d+) ->', way.stdout.readline() or '')
        if not local:
            return ''
        return subprocess.run(['curl', '-s', '-m', '5', '--http2', '--cacert', CERTS / 'ca/ca.crt',
                               '--cert', CERTS / node / 'cert.pem', '--key', CERTS / node / 'key.pem',
                               *args, f'https://127.0.0.1:{local[1]}{path}'], capture_output=True, text=True).stdout
    finally:
        way.kill()
        way.wait()


def instance(node):
    return re.search(r'nfInstanceId=([0-9a-f-]{36})', kubectl('logs', f'deployment/{node}-{node}'))[1]


def token(scope, to):
    return json.loads(curl('nrf', 7777, 'amf', '/oauth2/token', '-d',
                           f'grant_type=client_credentials&nfInstanceId={instance("amf")}&nfType=AMF'
                           f'&targetNfType={to}&scope={scope}'))['access_token']


def found(nf_type):
    answer = curl('nrf', 7777, 'amf', f'/nnrf-disc/v1/nf-instances?target-nf-type={nf_type}&requester-nf-type=AMF',
                  '-H', f'authorization: Bearer {token("nnrf-disc", "NRF")}')
    return [i['nfInstanceId'] for i in json.loads(answer)['nfInstances']]


def subscriber():
    """The AMF asks the UDM, which asks the UDR, which reads PostgreSQL."""
    return 'nssai' in curl('udm', 7780, 'amf', '/nudm-sdm/v2/imsi-999700000000001/am-data',
                           '-H', f'authorization: Bearer {token("nudm-sdm", "UDM")}').lower()


def postgres_primary():
    out = kubectl('exec', 'postgres-chf-0', '--', 'patronictl', '-c', '/etc/patroni.yml', 'list', '-f', 'json') or \
        kubectl('exec', 'postgres-chf-2-0', '--', 'patronictl', '-c', '/etc/patroni.yml', 'list', '-f', 'json')
    members = {m['Member']: m for m in json.loads(out)}
    leader = [n for n, m in members.items() if m['Role'] == 'Leader' and m['State'] == 'running']
    standby = [n for n, m in members.items() if m['Role'] == 'Sync Standby' and m['State'] == 'streaming']
    return leader[0], bool(standby)


def valkey_role(server):
    return kubectl('exec', f'{server}-0', '--', 'sh', '-c',
                   'REDISCLI_AUTH="$(cat /etc/valkey/watcher.password)" valkey-cli --user watcher role').splitlines()


def valkey_masters():
    return [s for s in ('valkey', 'valkey-2') if valkey_role(s)[:1] == ['master']]


def valkey_primary():
    """The primary that the watchers send the programs to, and whether it has its replica."""
    if len(valkey_masters()) != 1:
        raise ValueError('none, or two')
    said = kubectl('exec', 'deployment/valkey-watch-1', '--', 'sh', '-c', 'REDISCLI_AUTH="$(cat /etc/valkey/watcher.password)" '
                   'valkey-cli -p 26379 --user watcher sentinel get-primary-addr-by-name core').splitlines()[0]
    for server in ('valkey', 'valkey-2'):
        lines = valkey_role(server)
        if lines and lines[0] == 'master' and \
                kubectl('get', 'pod', f'{server}-0', '-o', 'jsonpath={.status.podIP}') == said:
            return server, len(lines) > 2
    raise ValueError('none')


def everything():
    return all(found(t) for t in TYPES)


until('the NRF knows every node', everything, 60)
until('a subscriber is read through UDM and UDR', subscriber, 30)

leader, _ = postgres_primary()
until('PostgreSQL has its standby', lambda: postgres_primary()[1], 60)
kubectl('delete', 'pod', f'{leader}-0', '--grace-period=0', '--force')
until(f'{leader} is killed: the other one takes over', lambda: postgres_primary()[0] != leader, 60)
until('a subscriber is read again', subscriber, 30)
until('the killed one is the standby', lambda: postgres_primary()[1], 120)

until('Valkey has its replica', lambda: valkey_primary()[1], 60)
first, _ = valkey_primary()
kubectl('delete', 'pod', f'{first}-0', '--grace-period=0', '--force')
until(f'{first} is killed: there is a primary', lambda: valkey_primary()[1], 60)
until('the NRF still knows every node', everything, 60)

kubectl('delete', 'pod', 'valkey-0', 'valkey-2-0', '--grace-period=0', '--force')
until('both are killed and get new addresses: there is a primary', lambda: valkey_primary()[1], 240)
until('Valkey has one primary and its replica again', lambda: valkey_primary()[1], 60)
until('the NRF still knows every node', everything, 120)

before = found('AMF')
kubectl('delete', 'pod', '-l', 'app.kubernetes.io/name=nrf', '--grace-period=0', '--force')
until('the NRF is killed: it knows every node again', everything, 90)
check('and the AMF is the same instance', found('AMF') == before)

kubectl('delete', 'pod', 'node-config-etcd-1-0', '--grace-period=0', '--force')
until('one etcd is killed: a subscriber is read', subscriber, 30)
until('PostgreSQL has its standby', lambda: postgres_primary()[1], 60)

# ADR-1031: these only where they are installed.
if kubectl('get', 'statefulset', 'doris', '--ignore-not-found'):
    def doris(sql):
        return kubectl('exec', 'doris-0', '--', 'curl', '-s', '-m', '20', '-u', 'root:', '-H', 'Content-Type: application/json',
                       '-d', json.dumps({'stmt': sql}), 'http://127.0.0.1:8030/api/query/internal/chf_cdr')

    def rows():
        return json.loads(doris('SELECT COUNT(*) FROM kubernetes_test'))['data']['data'][0][0]

    doris('DROP TABLE IF EXISTS kubernetes_test') # of a run that was stopped
    # A table of the test: an empty table of records would look the same after a loss.
    until('Doris makes a table', lambda: json.loads(doris(
        "CREATE TABLE IF NOT EXISTS kubernetes_test (id INT) DISTRIBUTED BY HASH(id) BUCKETS 1 PROPERTIES ('replication_num' = '3')"
    ))['code'] == 0, 60)
    doris('INSERT INTO kubernetes_test VALUES (1), (2), (3)')
    until('and has its rows', lambda: rows() == 3, 30)
    def pod():
        return kubectl('get', 'pod', 'doris-0', '-o', 'jsonpath={.metadata.uid} {.status.conditions[?(@.type=="Ready")].status}',
                       '--ignore-not-found').split()

    old = pod()[0]
    kubectl('delete', 'pod', 'doris-0', '--grace-period=0', '--force')
    # ADR-1085: the two others go on meanwhile.
    def through_service():
        return json.loads(kubectl('exec', 'doris-1', '--', 'curl', '-s', '-m', '20', '-u', 'root:', '-H',
            'Content-Type: application/json', '-d', json.dumps({'stmt': 'SELECT COUNT(*) FROM kubernetes_test'}),
            'http://doris:8030/api/query/internal/chf_cdr'))['data']['data'][0][0] == 3

    until('Doris is killed: the others give the rows', through_service, 40)
    # Ready too: until the old container is gone, a command to the pod can still reach that one.
    until('Doris is killed: the rows are there in the new pod', lambda: pod()[0] != old and pod()[1] == 'True' and rows() == 3, 300)
    doris('DROP TABLE kubernetes_test')
if kubectl('get', 'statefulset', 'valkey-cluster-1', '--ignore-not-found'):
    def cluster(*args):
        return kubectl('exec', 'valkey-cluster-2-0', '--', 'valkey-cli', '-c', *args).strip()

    cluster('set', 'kubernetes-test', 'kept')
    kubectl('delete', 'pod', '-l', 'app.kubernetes.io/name=valkey-cluster', '--grace-period=0', '--force')
    until('all six servers of the Valkey Cluster are killed and get new addresses: it is whole, with its data', lambda:
          'cluster_state:ok' in cluster('cluster', 'info') and cluster('get', 'kubernetes-test') == 'kept', 120)
    cluster('del', 'kubernetes-test')
if kubectl('get', 'statefulset', 'kafka-1', '--ignore-not-found'):
    def kafka(broker, script, *args, stdin=None):
        return subprocess.run(['kubectl', '-n', NAMESPACE, 'exec', '-i', f'kafka-{broker}-0', '--', f'/opt/kafka/bin/{script}',
                               '--bootstrap-server', 'kafka-1:29092,kafka-2:29092,kafka-3:29092', *args],
                              input=stdin, capture_output=True, text=True, timeout=120).stdout

    kubectl('delete', 'pod', 'kafka-1-0', '--grace-period=0', '--force')
    word = f'kubernetes-test-{time.time_ns()}'
    kafka(2, 'kafka-console-producer.sh', '--topic', 'mfaf.notifications', '--producer-property', 'acks=all', stdin=word + '\n')
    check('one Kafka broker is killed: a message goes through the others', word in kafka(
        2, 'kafka-console-consumer.sh', '--topic', 'mfaf.notifications', '--from-beginning', '--timeout-ms', '15000'))

until('every pod is ready at the end', lambda: all(
    ' 1/1 ' in line for line in kubectl('get', 'pods', '--field-selector=status.phase!=Succeeded',
                                        '--no-headers').replace('   ', ' ').replace('  ', ' ').splitlines()), 120)
print(f'{sum(results)} passed, {len(results) - sum(results)} failed')
sys.exit(not all(results))
