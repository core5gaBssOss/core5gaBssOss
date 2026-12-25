#!/usr/bin/env python3
"""What sms-in-containers.sh checks at the end: each SMS paid once by its sender and once by its receiver (sms_charging of
config/smsf.json charges both), and the records, the balances and the bills agree.

sms_checks.py <core> <postgres> <doris> <certs> <start of the test> <supi a> <sent by a> <supi b> <sent by b>
"""
import sys
import time
from decimal import Decimal

from ledger import Ledger, check, finish

CORE, PG, DORIS, CERTS, SINCE, SUPI_A, SENT_A, SUPI_B, SENT_B = sys.argv[1:]
PRICE, MESSAGES = Decimal("0.05"), int(SENT_A) + int(SENT_B)
ledger = Ledger(CORE, PG, DORIS, CERTS, SINCE)

for _ in range(100):
    ended = [r for r in ledger.records(SUPI_A, SUPI_B) if r[2] == "Release"]
    paid = [r for r in ended if r[3] == "SMSF"]
    if len(paid) >= 2 * MESSAGES and len(ended) >= len(paid) + 2:  # and the data session of each phone
        break
    time.sleep(0.2)
for name, supi in (("a", SUPI_A), ("b", SUPI_B)):
    own = [r for r in paid if r[0] == supi]
    check(f"phone {name}: one record for each SMS sent or received", len(own) == MESSAGES == len({r[1] for r in own}), len(own))
    check(f"phone {name}: each at the price of one SMS", {r[6] for r in own} == {PRICE}, sorted({f"{r[6]:f}" for r in own}))
    ledger.check_money(f"phone {name}", supi, Decimal(10), sum(r[6] for r in ended if r[0] == supi))
finish()
