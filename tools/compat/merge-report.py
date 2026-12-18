#!/usr/bin/env python3
"""Merge a session's status table (pipe-separated, as sent to the organizer) into docs/compat/apps.tsv.

usage: merge-report.py REPORT.txt [--session NAME] [--date YYYY-MM-DD]
Lines: App | Version | Kategorie | Original-System | Runner | Status | Notiz | Quelle [| Screenshot]
A row replaces the existing row with the same App and Original-System (newest version wins;
the replaced version is noted in Notiz when it differs).
"""
import csv, os, sys, datetime, argparse
D = os.path.join(os.path.dirname(__file__), '..', '..', 'docs', 'compat', 'apps.tsv')
COLS = ['App', 'Version', 'Kategorie', 'Original-System', 'Runner', 'Status', 'Notiz', 'Quelle', 'Screenshot', 'Session', 'Stand']
ap = argparse.ArgumentParser(); ap.add_argument('report'); ap.add_argument('--session', default=''); ap.add_argument('--date', default=datetime.date.today().isoformat())
a = ap.parse_args()
rows = list(csv.DictReader(open(D, encoding='utf-8'), delimiter='\t'))
for r in rows:
    for c in COLS: r.setdefault(c, '')
idx = {(r['App'].lower(), r['Original-System']): r for r in rows}
new = upd = 0
for line in open(a.report, encoding='utf-8'):
    p = [x.strip() for x in line.strip().strip('|').split('|')]
    if len(p) < 8 or p[0] in ('App', '') or set(p[0]) <= set('-: '): continue
    r = dict(zip(COLS, p + [''] * (9 - len(p))))
    r['Session'], r['Stand'] = a.session, a.date
    k = (r['App'].lower(), r['Original-System']); old = idx.get(k)
    if old:
        if old['Version'] not in ('', '-', r['Version']): r['Notiz'] = (r['Notiz'] + f"; vorher getestet: {old['Version']} ({old['Status']})").strip('; ')
        if not r['Screenshot']: r['Screenshot'] = old['Screenshot']
        old.update(r); upd += 1
    else:
        rows.append(r); idx[k] = r; new += 1
w = csv.DictWriter(open(D, 'w', encoding='utf-8', newline=''), fieldnames=COLS, delimiter='\t', lineterminator='\n', extrasaction='ignore')
w.writeheader(); w.writerows(rows)
print(f'{new} neu, {upd} aktualisiert, {len(rows)} gesamt')
