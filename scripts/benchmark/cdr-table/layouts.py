#!/usr/bin/env python3
"""ADR-0892: how fast the CDR table of nfs/chf/schema.doris.sql takes and gives records, in several
layouts. Each layout gets the same made-up records in a scratch database, which is dropped at the end.

  python3 scripts/benchmark/cdr-table/layouts.py <Doris container> [million rows] [layout ...]

Writes: batches of 500 rows from 1 and from 8 connections, as INSERT and as bulk loading
(Stream Load), each also with the partition named; with the word "all-ways" also those that were slower. Reads: one customer's month
for a bill, one day of one customer, the check of 50 sessions for missing numbers, all customers' day.
Medians. Run it on a machine that does nothing else."""
import concurrent.futures as cf
import datetime
import http.client
import json
import pathlib
import re
import statistics
import subprocess
import sys
import time

DORIS, ROWS = sys.argv[1], int(float(sys.argv[2] if len(sys.argv) > 2 else 3) * 1e6)
TODAY = datetime.date.today().isoformat()
ADDRESS = subprocess.run(["docker", "inspect", "-f", "{{range .NetworkSettings.Networks}}{{.IPAddress}} {{end}}", DORIS],
                         capture_output=True, text=True, check=True).stdout.split()[0]
DB, DAYS, CUSTOMERS = "cdr_layouts", 30, 100_000
schema = (pathlib.Path(__file__).parents[3] / "nfs/chf/schema.doris.sql").read_text()
schema = re.sub(r"--.*", "", schema)
OLD_KEY = "recorded_date, subscriber_identifier, charging_data_ref, invocation_sequence_number, service_type"


def layout(key, by, buckets, extra=""):
    columns = schema[: schema.index("UNIQUE KEY")]
    columns = re.sub(r"\n\s*rating_group\s+BIGINT[^,]*,", "", columns)
    columns = columns.replace("operation  ", "rating_group BIGINT NULL,\n    operation  ", 1)
    return (f"{columns} UNIQUE KEY({key}) PARTITION BY RANGE(recorded_date) () DISTRIBUTED BY HASH({by}) BUCKETS {buckets} "
            f"PROPERTIES ('replication_num'='1','dynamic_partition.enable'='true','dynamic_partition.time_unit'='DAY',"
            f"'dynamic_partition.start'='-400','dynamic_partition.end'='3','dynamic_partition.prefix'='p',"
            f"'dynamic_partition.create_history_partition'='true','dynamic_partition.buckets'='{buckets}'{extra})")


NEW_KEY = OLD_KEY + ", rating_group"
BLOOM = ",'bloom_filter_columns'='charging_data_ref'"
LAYOUTS = {
    "before": layout(OLD_KEY, "subscriber_identifier", 32),
    "key": layout(NEW_KEY, "subscriber_identifier", 32),
    "key+bloom": layout(NEW_KEY, "subscriber_identifier", 32, BLOOM),
    "key+bloom,16": layout(NEW_KEY, "subscriber_identifier", 16, BLOOM),
    "key+bloom,64": layout(NEW_KEY, "subscriber_identifier", 64, BLOOM),
    "by session+bloom": layout(NEW_KEY, "charging_data_ref", 32, BLOOM),
}


def sql(text, db=DB):
    r = subprocess.run(["docker", "exec", "-i", DORIS, "mysql", "-h127.0.0.1", "-P9030", "-uroot", "-N", db],
                       input=text, capture_output=True, text=True)
    if r.returncode:
        sys.exit(r.stderr.strip()[-500:])
    return r.stdout


def timed(statements):
    """Median milliseconds; one client for all, so that its start is not measured."""
    out = sql("SET enable_sql_cache=false; SET enable_profile=false;" + "".join(
        f"SELECT 'T', microseconds_diff(NOW(6), '1970-01-01'); {s};" for s in statements)
        + "SELECT 'T', microseconds_diff(NOW(6), '1970-01-01');")
    stamps = [int(line.split("\t")[1]) for line in out.splitlines() if line.startswith("T\t")]
    return statistics.median(b - a for a, b in zip(stamps, stamps[1:])) / 1000


def fill(first, count):
    # Each session: Create, Update, Release; two services in each Update and Release.
    sql(f"""INSERT INTO cdr (recorded_date, subscriber_identifier, charging_data_ref, invocation_sequence_number,
        service_type, rating_group, operation, nf_consumer_node_functionality, used_total_volume, reserved_cost,
        invocation_time_stamp, charging_information_type, asn1_cdr)
      SELECT DATE_SUB(CURDATE(), INTERVAL (s % {DAYS}) DAY), CONCAT('imsi-99970', LPAD(s * 7919 % {CUSTOMERS}, 10, '0')),
        CONCAT('chg-1798', LPAD(s, 12, '0')), IF(n = 0, 1, IF(n < 3, 2, 3)), 'ConvergedCharging', IF(n IN (2, 4), 2, 1),
        IF(n = 0, 'Create', IF(n < 3, 'Update', 'Release')), 'SMF', n * 1000, 0.1,
        DATE_ADD(DATE_SUB(CURDATE(), INTERVAL (s % {DAYS}) DAY), INTERVAL (s % 86400) SECOND), 'pDUSessionChargingInformation',
        CONCAT(HEX(MD5(number)), HEX(MD5(number + 1)), HEX(MD5(number + 2)), HEX(MD5(number + 3)))
      FROM (SELECT number, FLOOR((number + {first}) / 5) s, number % 5 n FROM numbers('number'='{count}')) x""")


def batches(worker, end):
    """500 records at a time, as column names to values, until `end`."""
    batch = 0
    while time.time() < end:
        yield [{"recorded_date": TODAY, "subscriber_identifier": f"imsi-99970{(worker * 7 + batch * 500 + i) * 7919 % CUSTOMERS:010d}",
                "charging_data_ref": f"chg-w{worker}-{batch}-{i // 5}", "invocation_sequence_number": i % 5 // 2 + 1,
                "service_type": "ConvergedCharging", "rating_group": i % 2 + 1, "operation": "Update",
                "nf_consumer_node_functionality": "SMF", "used_total_volume": 1000, "reserved_cost": 0.1,
                "invocation_time_stamp": f"{TODAY} 12:00:00", "asn1_cdr": "AB" * 128} for i in range(500)]
        batch += 1


def insert_batches(worker, end, before="", partition=""):
    """What nfs/chf/src/cdr.cpp did before: one INSERT for 500 records. Returns the rows written."""
    p = subprocess.Popen(["docker", "exec", "-i", DORIS, "mysql", "-h127.0.0.1", "-P9030", "-uroot", "-nN", DB],
                         stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
    p.stdin.write(before)
    rows = 0
    for batch in batches(worker, end):
        values = ",".join("(" + ",".join(repr(v) for v in r.values()) + ")" for r in batch)
        p.stdin.write(f"INSERT INTO cdr {partition} ({','.join(batch[0])}) VALUES {values}; SELECT 'done';\n")
        p.stdin.flush()
        if not p.stdout.readline():
            sys.exit("an INSERT failed")
        rows += len(batch)
    p.stdin.close()
    p.wait()
    return rows


def group_commit(worker, end):
    """The same INSERT, but Doris puts those of several connections into one transaction."""
    return insert_batches(worker, end, "SET group_commit = sync_mode;\n")


def insert_day(worker, end):
    """INSERT that names the partition of its records."""
    return insert_batches(worker, end, partition=f"PARTITION (p{TODAY.replace('-', '')})")


def stream_load_day(worker, end):
    return stream_load(worker, end, {"partitions": f"p{TODAY.replace('-', '')}"})


def stream_load(worker, end, more=()):
    """Doris' bulk loading over HTTP, to a backend directly."""
    c, rows = http.client.HTTPConnection(ADDRESS, 8040, timeout=60), 0
    for batch in batches(worker, end):
        body = "\n".join(json.dumps(r) for r in batch).encode()
        c.request("PUT", f"/api/{DB}/cdr/_stream_load", body, {
            "Authorization": "Basic cm9vdDo=", "Expect": "100-continue", "format": "json", "read_json_by_line": "true",
            "label": f"w{worker}-{rows}-{time.time_ns()}", **dict(more)})
        answer = json.loads(c.getresponse().read())
        if answer["Status"] != "Success" or answer["NumberLoadedRows"] != len(batch):
            sys.exit(f"a stream load failed: {answer}")
        rows += len(batch)
    return rows


def write_rate(way, connections, seconds=4):
    with cf.ThreadPoolExecutor(connections) as pool:
        t = time.time()
        rows = sum(pool.map(lambda w: way(connections * 100 + w, t + seconds), range(connections)))
        return rows / (time.time() - t)


WAYS = {insert_batches: "insert", stream_load_day: "bulk day"}
if "all-ways" in sys.argv:
    sys.argv.remove("all-ways")
    WAYS = {insert_batches: "insert", insert_day: "ins.day", group_commit: "group", stream_load: "bulk", stream_load_day: "bulk day"}
COLUMNS = "charging_data_ref, invocation_sequence_number, operation, rating_group, used_total_volume, reserved_cost"
print(f"{ROWS} records, {DAYS} days, {CUSTOMERS} customers; writes in records/s, reads in ms", flush=True)
print(f"{'layout':18}{'rows kept':>10}{''.join(f'{n + str(c):>10}' for n in WAYS.values() for c in (1, 8))}{'bill':>7}{'bill+d':>8}{'day':>7}{'gaps':>8}{'gaps+d':>8}{'gaps+s':>8}{'all day':>9}")
sql(f"DROP DATABASE IF EXISTS {DB} FORCE; CREATE DATABASE {DB}", "")
try:
    for name in sys.argv[3:] or LAYOUTS:
        sql(LAYOUTS[name])
        step = 250_000
        for first in range(0, ROWS, step):
            fill(first, min(step, ROWS - first))
        kept = int(sql("SELECT COUNT(*) FROM cdr"))
        who = [f"'imsi-99970{c * 7919 % CUSTOMERS:010d}'" for c in range(20)]
        month = f"invocation_time_stamp >= DATE_SUB(CURDATE(), INTERVAL {DAYS} DAY) AND operation IN ('Release','Event')"
        month_d = f"recorded_date >= DATE_SUB(CURDATE(), INTERVAL {DAYS} DAY) AND recorded_date <= CURDATE() AND {month}"
        refs = [",".join(f"'chg-1798{(k * 50 + i) * 97:012d}'" for i in range(50)) for k in range(10)]
        owners = [",".join(f"'imsi-99970{(k * 50 + i) * 97 * 7919 % CUSTOMERS:010d}'" for i in range(50)) for k in range(10)]
        gaps = "SELECT COUNT(*) FROM (SELECT DISTINCT charging_data_ref, invocation_sequence_number FROM cdr WHERE charging_data_ref IN ({}){}) x"
        near = " AND recorded_date >= DATE_SUB(CURDATE(), INTERVAL 2 DAY)"
        reads = [
            timed([f"SELECT {COLUMNS} FROM cdr WHERE {month} AND subscriber_identifier = {w} ORDER BY invocation_time_stamp" for w in who]),
            timed([f"SELECT {COLUMNS} FROM cdr WHERE {month_d} AND subscriber_identifier = {w} ORDER BY invocation_time_stamp" for w in who]),
            timed([f"SELECT {COLUMNS} FROM cdr WHERE recorded_date = DATE_SUB(CURDATE(), INTERVAL 3 DAY) AND subscriber_identifier = {w}" for w in who]),
            timed([gaps.format(r, "") for r in refs]),
            timed([gaps.format(r, near) for r in refs]),
            timed([gaps.format(r, f" AND subscriber_identifier IN ({w})") for r, w in zip(refs, owners)]),
            timed(["SELECT subscriber_identifier, rating_group, SUM(used_total_volume) s FROM cdr WHERE recorded_date = "
                   "DATE_SUB(CURDATE(), INTERVAL 3 DAY) GROUP BY 1, 2 ORDER BY s DESC LIMIT 10"] * 5)]
        rates = [write_rate(way, n) for way in WAYS for n in (1, 8)]
        print(f"{name:18}{kept:>10}{''.join(f'{r:>10.0f}' for r in rates)}{reads[0]:>7.0f}{reads[1]:>8.0f}{reads[2]:>7.0f}{reads[3]:>8.0f}"
              f"{reads[4]:>8.0f}{reads[5]:>8.0f}{reads[6]:>9.0f}", flush=True)
        sql("DROP TABLE cdr FORCE")
finally:
    sql(f"DROP DATABASE IF EXISTS {DB} FORCE", "")
