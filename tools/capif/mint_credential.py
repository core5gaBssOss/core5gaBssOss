#!/usr/bin/env python3
"""Mint a lab CAPIF credential (ADR-0794): an ES256 JWT the CAPIF core function accepts as an API
invoker's onboarding credential (TS 33.122 6.1 step 3, sent as "Authorization: Bearer <token>")
or as an API provider domain's "regSec" (TS 29.222 table 8.9.4.2.2-1).

The CCF checks the signature against a configured issuer's public key, "iss", "exp" (present and
not passed) and that "aud" names its configured ccf_id (config/capif.json). This tool is the lab
stand-in for the deployment's own credential issuer, which TS 33.122 leaves to the deployment; it
signs with certs/capif-issuer/private.pem from scripts/gen-lab-pki.sh. Standard library and the
openssl CLI only.

  tools/capif/mint_credential.py [--sub invoker-1] [--ttl 600]
"""
import argparse
import base64
import json
import pathlib
import subprocess
import sys
import time

ROOT = pathlib.Path(__file__).resolve().parents[2]


def b64url(data: bytes) -> str:
    return base64.urlsafe_b64encode(data).rstrip(b'=').decode()


def der_to_raw(der: bytes) -> bytes:
    """An ECDSA-Sig-Value (DER SEQUENCE of two INTEGERs) to the JWS r || s form (RFC 7518 3.4)."""
    if der[0] != 0x30:
        raise ValueError('not a DER SEQUENCE')
    i = 2 if der[1] < 0x80 else 2 + (der[1] & 0x7F)
    out = b''
    for _ in range(2):
        if der[i] != 0x02:
            raise ValueError('not a DER INTEGER')
        n = der[i + 1]
        value = der[i + 2:i + 2 + n].lstrip(b'\x00')
        out += value.rjust(32, b'\x00')
        i += 2 + n
    return out


def mint(key: pathlib.Path, iss: str, aud: str, sub: str, ttl: int) -> str:
    now = int(time.time())
    header = b64url(json.dumps({'alg': 'ES256', 'typ': 'JWT'}, separators=(',', ':')).encode())
    claims = {'iss': iss, 'aud': aud, 'sub': sub, 'iat': now, 'exp': now + ttl}
    payload = b64url(json.dumps(claims, separators=(',', ':')).encode())
    signing_input = f'{header}.{payload}'.encode()
    der = subprocess.run(['openssl', 'dgst', '-sha256', '-sign', str(key)],
                         input=signing_input, capture_output=True, check=True).stdout
    return f'{header}.{payload}.{b64url(der_to_raw(der))}'


def main() -> int:
    cfg = json.loads((ROOT / 'config/capif.json').read_text())
    ap = argparse.ArgumentParser(description=__doc__.split('\n\n')[0])
    ap.add_argument('--key', type=pathlib.Path, default=ROOT / 'certs/capif-issuer/private.pem')
    ap.add_argument('--iss', default=cfg['credential_issuers'][0]['iss'])
    ap.add_argument('--aud', default=cfg['ccf_id'])
    ap.add_argument('--sub', default='lab-api-invoker')
    ap.add_argument('--ttl', type=int, default=600, help='seconds until exp')
    args = ap.parse_args()
    print(mint(args.key, args.iss, args.aud, args.sub, args.ttl))
    return 0


if __name__ == '__main__':
    sys.exit(main())
