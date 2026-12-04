#!/usr/bin/env python3
"""Cross-check doc/WebSocket.md against the WebSocket code. No device needed.

  python3 tools/ws-stress/doc_check.py          (from the repository, or any folder)

Checks:
  1. every command registered in src/api/*.c has a "### `name`" section under "Server Commands",
     and every section there names a registered command;
  2. info.features in the doc's example equals feature_list in src/api/system.c, in order;
  3. the getState table lists exactly the top-level keys cmd_get_state adds;
  4. the readings tables list exactly the fields api_broadcast_readings adds;
  5. the event table's `name` row lists exactly the event names the firmware sends;
  6. every error code the API code can send appears in the doc (in backticks);
  7. every message the device sends by itself (broadcast.c) has a section under "Server Responses".
Prints each difference and exits 1 if there is any.
"""
import os
import re
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..'))
API = os.path.join(ROOT, 'src', 'api')
DOC = os.path.join(ROOT, 'doc', 'WebSocket.md')
HANDLER = os.path.join(ROOT, 'src', 'system', 'websocket_handler.c')


def read(path):
    with open(path, encoding='utf-8') as f:
        return f.read()


def api_sources():
    return {n: read(os.path.join(API, n)) for n in sorted(os.listdir(API)) if n.endswith('.c')}


def function_body(src, name):
    """The text of C function `name` from its opening brace to the matching closing one."""
    m = re.search(r'\b' + re.escape(name) + r'\s*\([^)]*\)\s*\{', src)
    if not m:
        raise SystemExit(f'doc_check: function {name} not found')
    depth, i = 0, m.end() - 1
    while True:
        if src[i] == '{':
            depth += 1
        elif src[i] == '}':
            depth -= 1
            if depth == 0:
                return src[m.end():i]
        i += 1


def doc_part(doc, start, end=None):
    a = doc.index(start)
    b = doc.index(end, a) if end else len(doc)
    return doc[a:b]


def section(doc, heading):
    """From '### `heading`' to the next '### ' or '## ' heading."""
    m = re.search(r'^### `' + re.escape(heading) + r'`.*$', doc, re.M)
    if not m:
        raise SystemExit(f'doc_check: no section ### `{heading}`')
    n = re.search(r'^##', doc[m.end():], re.M)
    return doc[m.end():m.end() + n.start() if n else len(doc)]


def table_names(text):
    """First-column names of the markdown table rows in text ('a, b' gives both)."""
    out = []
    for line in text.splitlines():
        if not line.startswith('|') or line.startswith('|---'):
            continue
        cell = line.split('|')[1].strip()
        if cell in ('Field', 'Parameter', 'Argument', 'Code', 'Command'):
            continue
        out += [c.strip().strip('`') for c in cell.split(',')]
    return out


def compare(what, code, doc, problems, ordered=False):
    if ordered:
        if list(code) != list(doc):
            problems.append(f'{what}: code {list(code)}\n    doc  {list(doc)}')
        return
    missing, extra = sorted(set(code) - set(doc)), sorted(set(doc) - set(code))
    if missing:
        problems.append(f'{what}: in the code, not in the doc: {missing}')
    if extra:
        problems.append(f'{what}: in the doc, not in the code: {extra}')


def main():
    src = api_sources()
    doc = read(DOC)
    problems = []

    # 1. Commands.
    commands = set()
    for text in src.values():
        commands |= set(re.findall(r'\.command\s*=\s*"(\w+)"', text))
    cmd_part = doc_part(doc, '## Server Commands', '## Server Responses')
    headings = set()
    for line in re.findall(r'^### (.*)$', cmd_part, re.M):
        headings |= set(re.findall(r'`(\w+)`', line))
    compare('commands', commands, headings, problems)

    # 2. Features.
    system = src['system.c']
    m = re.search(r'feature_list\[\]\s*=\s*\{(.*?)\};', system, re.S)
    code_features = re.findall(r'"(\w+)"', m.group(1))
    m = re.search(r'"features":\s*\[(.*?)\]', doc, re.S)
    doc_features = re.findall(r'"(\w+)"', m.group(1)) if m else []
    compare('info.features', code_features, doc_features, problems, ordered=True)

    # 3. getState keys (top level only: the objects inside are described in their row).
    body = function_body(src['state.c'], 'cmd_get_state')
    state_keys = re.findall(r'cJSON_Add\w+ToObject\(\s*response,\s*"(\w+)"', body)
    table = section(doc, 'getState').split('**Example')[0]
    compare('getState', state_keys, table_names(table), problems)

    # 4. readings fields.
    body = function_body(src['broadcast.c'], 'api_broadcast_readings')
    fields = re.findall(r'_add_\w+\(\s*root,\s*"(\w+)"', body)
    table = section(doc, 'readings').split('**Example')[0]
    compare('readings', fields, table_names(table), problems)

    # 5. Event names: EVT_* registered for broadcast, lower case without EVT_, plus the names the
    #    other event senders put in directly.
    bc = src['broadcast.c']
    init = function_body(bc, 'api_broadcast_events_init')
    events = [e.lower() for e in re.findall(r'register_handler\(\s*EVT_(\w+)', init)]
    events += re.findall(r'"name",\s*(?:connected \? )?"(\w+)"(?:\s*:\s*"(\w+)")?', bc)
    flat = set()
    for e in events:
        if isinstance(e, tuple):
            flat |= {x for x in e if x}
        else:
            flat.add(e)
    row = [l for l in section(doc, 'event').splitlines() if l.startswith('|name|')]
    doc_events = re.findall(r'`(\w+)`', row[0]) if row else []
    compare('event names', flat, doc_events, problems)

    # 6. Error codes.
    codes = set()
    for text in list(src.values()) + [read(HANDLER)]:
        codes |= set(re.findall(r'(?:websocket_add_error|_fail)\(\s*\w+,[^;]*?"(\w+)"\s*\)', text, re.S))
        codes |= set(re.findall(r'"code\\?":\s*\\?"(\w+)\\?"', text))
    m = re.search(r'_command_err_code\(.*?\{(.*?)\n\}', read(HANDLER), re.S)
    codes |= set(re.findall(r'return "(\w+)"', m.group(1)))
    codes.discard('error')  # the default of _command_err_code: no command returns such a code
    # A code counts as documented where the doc names it in backticks or quotes.
    in_doc = {c for c in codes if re.search(r'[`"]' + c + r'[`"]', doc)}
    compare('error codes', codes, in_doc, problems)

    # 7. Messages the device sends by itself.
    sent = set(re.findall(r'cJSON_AddObjectToObject\(\s*payload,\s*"(\w+)"', bc))
    resp_part = doc_part(doc, '## Server Responses')
    resp_headings = set(re.findall(r'^### `(\w+)`', resp_part, re.M))
    compare('sent messages', sent, sent & resp_headings, problems)

    for p in problems:
        print('MISMATCH', p)
    print(f'doc_check: {len(commands)} commands, {len(code_features)} features, '
          f'{len(state_keys)} getState keys, {len(fields)} readings fields, {len(flat)} events, '
          f'{len(codes)} error codes, {len(sent)} sent messages: '
          + ('OK' if not problems else f'{len(problems)} problem(s)'))
    return 1 if problems else 0


if __name__ == '__main__':
    sys.exit(main())
