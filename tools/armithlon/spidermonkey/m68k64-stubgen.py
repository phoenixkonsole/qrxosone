#!/usr/bin/env python3
"""Lists the MacroAssembler:: definitions of a backend file (loong64's is the reference set that
DEFINED_ON(loong64) asks for) and writes them as MOZ_CRASH stubs.

  stubgen.py list FILE...          the signatures, one per line
  stubgen.py stubs FILE [HAVE...]  stubs for those not defined in the HAVE files

The m68k64 backend starts from these stubs (docs/armithlon/m68k64-jit.md, "Progress") and replaces
them group by group; `stubs` against the m68k64 files shows what is left."""
import re
import sys


def strip_comments(s):
    s = re.sub(r'/\*.*?\*/', lambda m: ' ' * len(m.group(0)), s, flags=re.S)
    s = re.sub(r'//[^\n]*', lambda m: ' ' * len(m.group(0)), s)
    return s


def definitions(path):
    """(signature, name, key) of each MacroAssembler:: function defined at namespace level."""
    src = open(path, encoding='utf8').read()
    code = strip_comments(src)
    out = []
    depth = 0          # brace depth
    ns_depth = 0       # braces that are namespaces
    i = 0
    stmt_start = 0
    n = len(code)
    stack = []         # kinds of open braces: 'ns' or 'other'
    while i < n:
        c = code[i]
        if c == '#':   # preprocessor line
            j = code.find('\n', i)
            j = n if j < 0 else j
            while code[j - 1] == '\\':
                k = code.find('\n', j + 1)
                j = n if k < 0 else k
            if all(k == 'ns' for k in stack):
                stmt_start = j + 1
            i = j + 1
            continue
        if c in '"\'':
            q = c
            i += 1
            while i < n and code[i] != q:
                i += 2 if code[i] == '\\' else 1
            i += 1
            continue
        if c == '{':
            head = code[stmt_start:i]
            if all(k == 'ns' for k in stack):
                h = ' '.join(head.split())
                if re.match(r'^(namespace\b|extern "C")', h) or h.startswith('namespace'):
                    stack.append('ns')
                    stmt_start = i + 1
                    i += 1
                    continue
                m = re.search(r'\bMacroAssembler::(~?\w+|operator\S+)\s*\(', h)
                if m and '(' in h:
                    sig = ' '.join(src[stmt_start:i].split())
                    sig = re.sub(r'^(//.*?$)', '', sig)
                    name = m.group(1)
                    key = re.sub(r'\b\w+\s*(?=[,)])', '', h)  # drop parameter names
                    key = re.sub(r'\s+', ' ', key)
                    out.append((sig_clean(src[stmt_start:i]), name, normalize(h)))
            stack.append('other')
            i += 1
            continue
        if c == '}':
            if stack:
                stack.pop()
            i += 1
            if all(k == 'ns' for k in stack):
                stmt_start = i
            continue
        if c == ';' and all(k == 'ns' for k in stack):
            stmt_start = i + 1
        i += 1
    return out


def sig_clean(text):
    lines = []
    for l in strip_comments(text).splitlines():
        if l.strip():
            lines.append(l.rstrip())
    return '\n'.join(lines).strip()


def normalize(h):
    """A key that ignores parameter names, default arguments and spacing."""
    h = re.sub(r'\s+', ' ', h).strip()
    m = re.search(r'MacroAssembler::(~?\w+)\s*\((.*)\)\s*(const)?\s*(->.*)?$', h)
    if not m:
        return h
    name, params, const = m.group(1), m.group(2), m.group(3) or ''
    ps = []
    depth = 0
    cur = ''
    for ch in params:
        if ch in '<(':
            depth += 1
        elif ch in '>)':
            depth -= 1
        if ch == ',' and depth == 0:
            ps.append(cur)
            cur = ''
        else:
            cur += ch
    if cur.strip():
        ps.append(cur)
    norm = []
    for p in ps:
        p = p.split('=')[0].strip()
        p = re.sub(r'\s*([&*])\s*', r'\1 ', p).strip()
        toks = p.split()
        if len(toks) > 1 and re.match(r'^\w+$', toks[-1]) and toks[-1] not in ('const',):
            toks = toks[:-1]
        norm.append(' '.join(toks).replace(' &', '&').replace(' *', '*'))
    tmpl = 'T:' if re.match(r'^template', h) else ''
    return f'{tmpl}{name}({", ".join(norm)}){const}'


def main():
    mode = sys.argv[1]
    if mode == 'list':
        for f in sys.argv[2:]:
            for sig, name, key in definitions(f):
                print(key)
        return
    ref = definitions(sys.argv[2])
    have = set()
    for f in sys.argv[3:]:
        have |= {k for _, _, k in definitions(f)}
    for sig, name, key in ref:
        if key in have:
            continue
        body = '  MOZ_CRASH("m68k64: %s");' % name
        print(f'{sig} {{\n{body}\n}}\n')


if __name__ == '__main__':
    main()
