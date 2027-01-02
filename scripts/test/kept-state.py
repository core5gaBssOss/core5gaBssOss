#!/usr/bin/env python3
"""ADR-1111: does a function still know after a crash what it knew before?

Starts each function with a Valkey, gives it something to keep, kills it (SIGKILL), starts it again
and asks for it. The functions run at the same time. No NRF and no tokens: this is not their test.

Usage: kept-state.py <build folder> [function ...]
  TEST_VALKEY_URL (default tcp://127.0.0.1:6379)
"""
import concurrent.futures
import json
import os
import pathlib
import re
import socket
import subprocess
import sys
import tempfile
import time
import uuid

BUILD = pathlib.Path(sys.argv[1]).resolve()
SOURCE = pathlib.Path(re.search(r'CMAKE_HOME_DIRECTORY:INTERNAL=(.*)', (BUILD / 'CMakeCache.txt').read_text())[1])
CERTS = SOURCE / 'certs'
VALKEY = os.environ.get('TEST_VALKEY_URL', 'tcp://127.0.0.1:6379')
RUN = uuid.uuid4().hex[:8]
NOBODY = 'https://127.0.0.1:1'  # no one listens there
UE = 'imsi-999700000000701'
SLICE = {'sst': 1, 'sd': '000001'}
AMF = '00000000-0000-4000-8000-0000000000aa'


class Function:
    """One program; start() and kill() as often as wanted, always the same kept state."""

    def __init__(self, name, port, **settings):
        self.name, self.port, self.process = name, port, None
        own = {'port': port, 'sbi_bind_address': '127.0.0.1', 'metrics_bind_address': f'127.0.0.1:{port + 100}',
               'nrf_base_url': NOBODY, 'oauth2_required': False, 'redis_url': VALKEY, 'state_name': f'{name}-kept-{RUN}'}
        self.config = tempfile.NamedTemporaryFile('w', prefix=f'kept-{name}-', suffix='.json')
        json.dump(json.loads((SOURCE / f'config/{name}.json').read_text()) | own | settings, self.config)
        self.config.flush()
        self.env = os.environ | {name.upper().replace('-', '_') + '_CONFIG_FILE': self.config.name}
        self.log = tempfile.NamedTemporaryFile('w+', prefix=f'kept-{name}-', suffix='.log')

    def start(self):
        self.process = subprocess.Popen([BUILD / 'nfs' / self.name / self.name], env=self.env, cwd=SOURCE,
                                        stdout=self.log, stderr=self.log)
        end = time.time() + 20
        while time.time() < end and self.process.poll() is None:
            if self.ask('GET', '/')[0]:
                return
            time.sleep(0.1)
        raise AssertionError(f'{self.name} does not start: ' + pathlib.Path(self.log.name).read_text()[-600:])

    def kill(self):
        if self.process is not None:
            self.process.kill()
            self.process.wait()

    def crash(self):
        time.sleep(0.2)
        self.kill()
        self.start()

    def ask(self, method, path, body=None):
        """Status, body, and the Location without its host."""
        cmd = ['curl', '-s', '-m', '8', '--http2', '--tlsv1.3', '--cacert', CERTS / 'ca/ca.crt', '--cert',
               CERTS / 'hello-nf/cert.pem', '--key', CERTS / 'hello-nf/key.pem', '-X', method,
               '-w', '\n%{http_code} %header{location}', f'https://127.0.0.1:{self.port}{path}']
        if body is not None:
            kind = 'application/merge-patch+json' if method == 'PATCH' else 'application/json'
            cmd += ['-H', f'content-type: {kind}', '-d', json.dumps(body)]
        text, _, end = subprocess.run(cmd, capture_output=True, text=True).stdout.rpartition('\n')
        status, _, location = end.partition(' ')
        return int(status or 0), json.loads(text) if text[:1] in ('{', '[') else text, re.sub(r'^https://[^/]+', '', location)

    def must(self, expected, method, path, body=None):
        status, answer, location = self.ask(method, path, body)
        assert status == expected, f'{method} {path}: {status} instead of {expected}: {str(answer)[:300]}'
        return answer, location


def bsf(f):
    api = '/nbsf-management/v1/'
    binding = {'supi': UE, 'dnn': 'internet', 'snssai': SLICE, 'ipv4Addr': '10.45.7.1', 'pcfFqdn': 'pcf-a.example.com'}
    first = f.must(201, 'POST', api + 'pcfBindings', binding)[1]
    f.must(201, 'POST', api + 'subscriptions', {'events': ['PCF_PDU_SESSION_BINDING_REGISTRATION'], 'supi': UE,
                                               'notifUri': NOBODY, 'notifCorreId': 'a'})
    f.crash()
    assert f.must(200, 'GET', api + 'pcfBindings?ipv4Addr=10.45.7.1')[0]['pcfFqdn'] == 'pcf-a.example.com'
    second = f.must(201, 'POST', api + 'pcfBindings', binding | {'ipv4Addr': '10.45.7.2', 'dnn': 'ims'})[1]
    assert first != second, 'an ID was given twice'
    f.must(204, 'DELETE', first)
    f.crash()
    f.must(204, 'GET', api + 'pcfBindings?ipv4Addr=10.45.7.1')  # what was deleted stays deleted
    f.must(200, 'GET', api + 'pcfBindings?ipv4Addr=10.45.7.2')


def udm(f):
    at = f'/nudm-uecm/v1/{UE}/registrations/'
    amf = {'amfInstanceId': AMF, 'deregCallbackUri': NOBODY, 'ratType': 'NR',
           'guami': {'plmnId': {'mcc': '999', 'mnc': '70'}, 'amfId': 'ABCDEF'}}
    f.must(201, 'PUT', at + 'amf-3gpp-access', amf)
    f.must(201, 'PUT', at + 'smsf-3gpp-access', {'smsfInstanceId': AMF, 'plmnId': {'mcc': '999', 'mnc': '70'}})
    smf = {'smfInstanceId': AMF, 'pduSessionId': 5, 'singleNssai': SLICE, 'dnn': 'internet', 'plmnId': {'mcc': '999', 'mnc': '70'}}
    f.must(201, 'PUT', at + 'smf-registrations/5', smf)
    f.must(201, 'PUT', at + 'smf-registrations/6', smf | {'pduSessionId': 6})
    f.crash()
    assert f.must(200, 'GET', at + 'amf-3gpp-access')[0]['amfInstanceId'] == AMF
    f.must(200, 'GET', at + 'smsf-3gpp-access')
    sessions = f.must(200, 'GET', at + 'smf-registrations')[0]['smfRegistrationList']
    assert sorted(s['pduSessionId'] for s in sessions) == [5, 6], sessions
    f.must(204, 'DELETE', at + 'smf-registrations/5')
    f.crash()
    f.must(404, 'GET', at + 'smf-registrations/5')
    f.must(200, 'GET', at + 'smf-registrations/6')


def nsacf(f):
    def update(ue, flag='INCREASE'):
        return f.ask('POST', '/nnsacf-nsac/v1/slices/ues', {'nfId': AMF, 'ueACRequestInfo': [{
            'supi': f'imsi-99970000000{ue}', 'anType': '3GPP_ACCESS',
            'acuOperationList': [{'updateFlag': flag, 'snssai': {'sst': 2}}]}]})
    for ue in range(1000, 1010):  # all that config/nsacf.json allows in this slice
        status, answer, _ = update(ue)
        assert status == 204, (ue, status, answer)
    f.crash()
    status, answer, _ = update(1010)
    assert status != 204, 'the slice took one more phone than its maximum after the restart'
    assert update(1003)[0] == 204, 'a phone that was counted is refused'
    assert update(1004, 'DECREASE')[0] == 204
    f.crash()
    assert update(1010)[0] == 204, 'the place that became free is lost'
    assert update(1011)[0] != 204


def smsf(f):
    at = f'/nsmsf-sms/v2/ue-contexts/{UE}'
    context = {'supi': UE, 'amfId': AMF, 'accessType': '3GPP_ACCESS'}
    f.must(201, 'PUT', at, context)
    f.crash()
    f.must(204, 'PUT', at, context)  # known: changed, not made
    f.must(204, 'DELETE', at)
    f.crash()
    f.must(201, 'PUT', at, context)


def pcf(f):
    access = f.must(201, 'POST', '/npcf-am-policy-control/v1/policies', {'notificationUri': NOBODY, 'supi': UE, 'suppFeat': ''})[1]
    session = f.must(201, 'POST', '/npcf-smpolicycontrol/v1/sm-policies', {
        'supi': UE, 'pduSessionId': 5, 'pduSessionType': 'IPV4', 'dnn': 'internet', 'notificationUri': NOBODY,
        'sliceInfo': SLICE, 'ipv4Address': '10.45.7.3'})[1]
    f.crash()
    assert f.must(200, 'GET', access)[0]['request']['supi'] == UE
    assert f.must(200, 'GET', session)[0]['context']['ipv4Address'] == '10.45.7.3'
    f.must(204, 'DELETE', access)
    f.crash()
    f.must(404, 'GET', access)
    f.must(200, 'GET', session)


def lmf(f):
    api = '/nlmf-loc/v1/'
    wish = {'upNotifyCallBackUri': NOBODY, 'notifCorrelationId': 'a', 'supi': UE}
    first = f.must(201, 'POST', api + 'up-subscriptions', wish)[1]
    f.crash()
    second = f.must(201, 'POST', api + 'up-subscriptions', wish)[1]
    assert first != second, 'an ID was given twice'
    f.must(204, 'DELETE', first)
    f.crash()
    f.must(404, 'DELETE', first)
    f.must(204, 'DELETE', second)


def gmlc(f):  # its interface has no way to read these again
    wish = {'nfInstanceId': AMF, 'notifURI': NOBODY}
    f.must(204, 'POST', '/ngmlc-loc/v1/loc-update-subs', wish)
    f.crash()
    f.must(204, 'POST', '/ngmlc-loc/v1/loc-update-subs', wish)
    assert kept(f'gmlc-kept-{RUN}') == 2, kept(f'gmlc-kept-{RUN}')


def nssf(f):
    at = f'/nnssf-nssaiavailability/v1/nssai-availability/{AMF}'
    area = {'tai': {'plmnId': {'mcc': '999', 'mnc': '70'}, 'tac': '000001'}, 'supportedSnssaiList': [SLICE]}
    f.must(200, 'PUT', at, {'supportedNssaiAvailabilityData': [area]})
    f.crash()
    f.must(204, 'DELETE', at)
    f.crash()
    f.must(404, 'DELETE', at)


def scp(f):
    first = f.must(201, 'POST', '/nscp-ee/v1/subscriptions', {'eventList': [{'eventType': 'SERVICE_SIGNALLING_CHARACTERISTICS'}],
                                                              'eventNotifyUri': NOBODY, 'notifyCorrelationId': 'a'})[1]
    f.crash()
    f.must(204, 'DELETE', first)
    f.crash()
    f.must(404, 'DELETE', first)


CASES = {
    'bsf': (bsf, {}),
    'udm': (udm, {'udr_base_url': NOBODY}),
    'nsacf': (nsacf, {}),
    'smsf': (smsf, {'udm_registration_enabled': False, 'udm_base_url': NOBODY}),
    'lmf': (lmf, {}),
    'gmlc': (gmlc, {}),
    'nssf': (nssf, {}),
    'scp': (scp, {}),
    'pcf': (pcf, {'udr_base_url': NOBODY, 'chf_base_url': NOBODY, 'bsf_base_url': ''}),
}


def entries(state, work):
    """work(ask, key) for each key of a kept state in the Valkey."""
    host, _, port = VALKEY.rpartition('//')[2].partition(':')
    with socket.create_connection((host, int(port or 6379)), 5) as s, s.makefile('rb') as answers:
        def ask(*words):
            s.sendall(b'*%d\r\n' % len(words) + b''.join(b'$%d\r\n%s\r\n' % (len(w), w) for w in words))
            return read()

        def read():
            line = answers.readline()[:-2]
            if line[:1] == b'$':
                return answers.read(int(line[1:]) + 2)[:-2]
            return [read() for _ in range(int(line[1:]))] if line[:1] == b'*' else line
        at = b'0'
        while True:
            at, keys = ask(b'SCAN', at, b'MATCH', b'*' + state.encode() + b'*', b'COUNT', b'1000')
            for key in keys:
                work(ask, key)
            if at == b'0':
                return


def kept(state):
    """How many entries this state has."""
    counts = []
    entries(state, lambda ask, key: counts.append(int(ask(b'HLEN', key)[1:])) if ask(b'TYPE', key) == b'+hash' else None)
    return sum(counts)


def forget(state):
    """What this run has put into the Valkey."""
    entries(state, lambda ask, key: ask(b'DEL', key))


def run(number, name):
    case, settings = CASES[name]
    f = Function(name, 24000 + number, **settings)
    try:
        f.start()
        case(f)
        return name, None
    except Exception as e:  # noqa: BLE001: each function gets its own result
        return name, f'{type(e).__name__}: {e}\n' + pathlib.Path(f.log.name).read_text()[-500:]
    finally:
        f.kill()
        forget(f'{name}-kept-{RUN}')


def main():
    wanted = sys.argv[2:] or list(CASES)
    with concurrent.futures.ThreadPoolExecutor(6) as pool:
        results = list(pool.map(lambda one: run(*one), enumerate(wanted)))
    for name, fault in results:
        print(('FAILED ' if fault else 'passed ') + name + (f'\n{fault}' if fault else ''))
    failed = sum(1 for _, fault in results if fault)
    print(f'{len(results) - failed} passed, {failed} failed')
    sys.exit(1 if failed else 0)


if __name__ == '__main__':
    main()
