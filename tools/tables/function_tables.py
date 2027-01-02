#!/usr/bin/env python3
"""ADR-1112: the business tables of the functions, which operators edit on the console.

bss/node-config/src/function_tables/<function>.json says what a table holds. This program writes the
migration of a table that has none, and checks that the migrations, the logins and the declarations
agree.

Usage: function_tables.py write | check
"""
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
DECLARED = ROOT / 'bss/node-config/src/function_tables'
MIGRATIONS = ROOT / 'deploy/db/migrations/functions'
TYPES = {'text': 'text', 'integer': 'bigint', 'number': 'double precision', 'boolean': 'boolean', 'choice': 'text', 'time': 'timestamptz'}
NAME = re.compile(r'^[a-z][a-z0-9_]{0,50}$')
OWN = ('revision', 'changed_by', 'changed_at')  # of every table


def quoted(text):
    return "'" + str(text).replace("'", "''") + "'"


def schema(function):
    return function.replace('-', '_')


def faults(function, table):
    """What is wrong with a declaration."""
    where = f"{function}.{table.get('name')}"
    for field in ('name', 'title', 'help', 'spec', 'writer', 'columns'):
        if not table.get(field):
            yield f'{where}: no {field}'
            return
    if not NAME.match(table['name']):
        yield f'{where}: not a name for a table'
    if table['writer'] not in ('operator', 'function'):
        yield f'{where}: writer is operator or function'
    if not any(c.get('key') for c in table['columns']):
        yield f'{where}: no key column'
    names = [c.get('name') for c in table['columns']]
    if len(set(names)) != len(names):
        yield f'{where}: a column is there twice'
    for c in table['columns']:
        at = f"{where}.{c.get('name')}"
        if not NAME.match(c.get('name') or '') or c['name'] in OWN:
            yield f'{at}: not a name for a column'
        if c.get('type') not in TYPES:
            yield f'{at}: type is one of {", ".join(TYPES)}'
        if not c.get('title') or not c.get('help'):
            yield f'{at}: the screen needs title and help'
        if c.get('type') == 'choice' and not c.get('values'):
            yield f'{at}: a choice needs values'
        if c.get('key') and not c.get('required') and c.get('type') != 'text':
            yield f'{at}: only a text may be an empty key'
        if c.get('type') == 'text' and not c.get('pattern'):
            yield f'{at}: a text needs a pattern, which also limits its length'


def column(c):
    out = f"    {c['name']} {TYPES[c['type']]}"
    if c.get('required'):
        out += ' NOT NULL'
    elif c.get('key'):
        out += " NOT NULL DEFAULT ''"
    rules = []
    if c['type'] == 'choice':
        rules.append(f"{c['name']} IN ({', '.join(quoted(v) for v in c['values'])})")
    if 'minimum' in c:
        rules.append(f"{c['name']} >= {c['minimum']}")
    if 'maximum' in c:
        rules.append(f"{c['name']} <= {c['maximum']}")
    return out + (f" CHECK ({' AND '.join(rules)})" if rules else '')


def sql(function, table):
    own, at = schema(function), f"{schema(function)}.{table['name']}"
    rights = 'SELECT' if table['writer'] == 'operator' else 'SELECT, INSERT, UPDATE, DELETE'
    lines = [column(c) for c in table['columns']]
    lines += ['    revision bigint NOT NULL DEFAULT 1', "    changed_by text NOT NULL DEFAULT ''",
              '    changed_at timestamptz NOT NULL DEFAULT now()',
              f"    PRIMARY KEY ({', '.join(c['name'] for c in table['columns'] if c.get('key'))})"]
    comments = [f"COMMENT ON TABLE {at} IS {quoted(table['title'] + '. ' + table['spec'])};"]
    comments += [f"COMMENT ON COLUMN {at}.{c['name']} IS {quoted(c['help'])};" for c in table['columns']]
    return '\n'.join([f'-- Written by tools/tables/function_tables.py from function_tables/{function}.json (ADR-1112).',
                      f'CREATE SCHEMA IF NOT EXISTS {own};', f'CREATE TABLE {at} (', ',\n'.join(lines), ');', *comments,
                      f"INSERT INTO common.table_version(function, table_name) VALUES ({quoted(function)}, {quoted(table['name'])});",
                      f'GRANT USAGE ON SCHEMA common, {own} TO {own};', f'GRANT SELECT ON common.table_version TO {own};',
                      f'GRANT {rights} ON {at} TO {own};', ''])


def main():
    write = sys.argv[1:] == ['write']
    wrong, functions = [], []
    MIGRATIONS.mkdir(parents=True, exist_ok=True)
    made = '\n'.join(p.read_text() for p in sorted(MIGRATIONS.glob('*.sql')))
    for path in sorted(DECLARED.glob('*.json')):
        one = json.loads(path.read_text())
        function = one['function']
        functions.append(schema(function))
        if function != path.stem:
            wrong.append(f'{path.name}: the function is {function}')
        for table in one['tables']:
            bad = list(faults(function, table))
            wrong += bad
            if bad:
                continue
            at = f"{schema(function)}.{table['name']}"
            if f'CREATE TABLE {at} (' not in made:
                if not write:
                    wrong.append(f'{at}: no migration (function_tables.py write)')
                    continue
                number = 1 + max((int(p.name[:4]) for p in MIGRATIONS.glob('*.sql')), default=0)
                new = MIGRATIONS / f"{number:04d}-{function}-{table['name'].replace('_', '-')}.sql"
                new.write_text(sql(function, table))
                made += new.read_text()
                print('written:', new.relative_to(ROOT))
            for c in table['columns']:
                body = re.search(rf'CREATE TABLE {re.escape(at)} \(\n(.*?)\n\);', made, re.S)[1]
                if not re.search(rf"^    {c['name']} {TYPES[c['type']]}\b", body, re.M) and \
                        f"ALTER TABLE {at} ADD COLUMN {c['name']} {TYPES[c['type']]}" not in made:
                    wrong.append(f"{at}.{c['name']}: in no migration: write one with ALTER TABLE ... ADD COLUMN")
    logins = (ROOT / 'deploy/db/databases.sql').read_text()
    line = re.search(r"ARRAY\[([^\]]*)\]\) AS f\n", logins)
    if line is None or sorted(re.findall(r"'(\w+)'", line[1])) != sorted(functions):
        wrong.append(f'deploy/db/databases.sql: the logins of the database functions are not {functions}')
    rule = re.search(r'hostssl functions ([\w,]+) all cert', (ROOT / 'deploy/docker/postgres-chf/patroni.yml').read_text())
    if rule is None or sorted(rule[1].split(',')) != sorted(['node_config', *functions]):
        wrong.append(f'patroni.yml: who may use the database functions is not node_config and {functions}')
    for text in wrong:
        print('FAULT', text)
    if not wrong:
        print('ok')
    sys.exit(1 if wrong else 0)


if __name__ == '__main__':
    main()
