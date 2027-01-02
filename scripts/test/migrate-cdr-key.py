#!/usr/bin/env python3
"""ADR-1085: what does deploy/db/doris/migrate-cdr-key.sh do when Doris fails to answer one question?

A small client stands for Doris. It knows an old table of charging records, or a new one, and fails at the
n-th question, for each n. Whatever fails, the old and the new table may not be exchanged unless the new one has all
records, and a table that has the key is left alone.

Usage: migrate-cdr-key.py      (bash only, no Doris)
"""
import json
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]
CLIENT = '''#!/usr/bin/env python3
import json, pathlib, re, sys
here = pathlib.Path(__file__).parent
s = json.loads((here / 'state').read_text())
q = sys.argv[sys.argv.index('-e') + 1] if '-e' in sys.argv else sys.stdin.read()
s['asked'] += 1
fails = s['asked'] == s['fail_at']
t = s['tables']
def end(text=''):
    (here / 'state').write_text(json.dumps(s))
    if text != '': print(text)
    sys.exit(0)
if fails:
    (here / 'state').write_text(json.dumps(s))
    sys.exit('ERROR 1105 (HY000): MEM_LIMIT_EXCEEDED')
name = lambda: re.search("table_name = '(\\\\w+)'", q)[1]
if 'CREATE TABLE' in q: t.setdefault('cdr_with_rating_group_key', {'key': True, 'days': {}}); end()
if 'GROUP_CONCAT' in q: end('a, b')
if 'information_schema.columns' in q: end(int(name() in t and t[name()]['key']))
if 'information_schema.tables' in q: end(int(name() in t))
if 'ROUTINE LOAD' in q: end()
if 'GROUP BY 1' in q: end('\\n'.join(f'{d}\\t{n}' for d, n in sorted(t[re.search('FROM (\\\\w+)', q)[1]]['days'].items())))
if q.startswith('INSERT'):
    to, of, day = re.search('INTO (\\\\w+)', q)[1], re.search('FROM (\\\\w+)', q)[1], re.search("'([^']+)'", q)[1]
    t[to]['days'][day] = max(t[to]['days'].get(day, 0), t[of]['days'][day]); end()
if 'REPLACE WITH' in q:
    t['cdr'], t['cdr_with_rating_group_key'] = t['cdr_with_rating_group_key'], t['cdr']; end()
if 'RENAME' in q: t['cdr_before_adr0892'] = t.pop('cdr_with_rating_group_key'); end()
if (m := re.search("FROM (\\\\w+) WHERE recorded_date = '([^']+)'", q)): end(t[m[1]]['days'].get(m[2], 0))
if (m := re.search('COUNT\\\\(\\\\*\\\\) FROM (\\\\w+)$', q.strip())): end(sum(t[m[1]]['days'].values()))
sys.exit('not understood: ' + q)
'''
DAYS = {'2027-01-01': 5, '2027-01-02': 7}


def run(key, fail_at, again=False):
    """The tables afterwards, how many questions were asked, and how the script ended."""
    with tempfile.TemporaryDirectory() as folder:
        folder = pathlib.Path(folder)
        (folder / 'client').write_text(CLIENT)
        (folder / 'client').chmod(0o755)
        (folder / 'state').write_text(json.dumps({'asked': 0, 'fail_at': fail_at,
                                                  'tables': {'cdr': {'key': key, 'days': DAYS}}}))
        command = ['bash', ROOT / 'deploy/db/doris/migrate-cdr-key.sh', ROOT / 'nfs/chf/schema.doris.sql',
                   folder / 'client']
        codes = [subprocess.run(command, capture_output=True, text=True).returncode]
        between = json.loads((folder / 'state').read_text())
        if again:
            codes.append(subprocess.run(command, capture_output=True, text=True).returncode)
        state = json.loads((folder / 'state').read_text())
        return between['tables'], state['tables'], between['asked'], codes


def main():
    wrong = 0
    for key in (False, True):
        asked = run(key, 0)[2]
        for fail_at in range(asked + 1):
            between, after, _, codes = run(key, fail_at, again=True)
            good = (between['cdr']['days'] == DAYS and after['cdr'] == {'key': True, 'days': DAYS} and codes[1] == 0
                    and (not key or list(after) == ['cdr']))
            wrong += not good
            if not good:
                print(f'FAIL key={key}, question {fail_at} of {asked} fails: {codes} {between} {after}')
        print(f'table {"with" if key else "without"} the key: {asked} questions, each failed once')
    print('FAIL' if wrong else 'PASS')
    return wrong > 0


sys.exit(main())
