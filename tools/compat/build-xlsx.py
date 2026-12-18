#!/usr/bin/env python3
"""Build docs/compat/qrx-kompatibilitaet.xlsx from docs/compat/*.tsv.

apps.tsv            one row per app+version+system (App, Version, Kategorie,
                    Original-System, Runner, Status, Notiz, Quelle[, Session, Stand])
amiganews-*.tsv     amiga-news.de releases and who tests them
Sessions report their tables; merge them into apps.tsv, then run this script.
"""
import csv, glob, io, os, sys, datetime
from PIL import Image as PILImage
from openpyxl.drawing.image import Image as XLImage
from openpyxl import Workbook
from openpyxl.styles import Font, PatternFill, Alignment
from openpyxl.utils import get_column_letter
from openpyxl.worksheet.datavalidation import DataValidation

D = os.path.join(os.path.dirname(__file__), '..', '..', 'docs', 'compat')
STATUS = ['läuft', 'läuft mit Einschränkungen', 'startet, nicht nutzbar', 'läuft nicht', 'ungetestet-geplant']
FILL = {'läuft': 'C6EFCE', 'läuft mit Einschränkungen': 'FFEB9C', 'startet, nicht nutzbar': 'FCD5B4',
        'läuft nicht': 'FFC7CE', 'ungetestet-geplant': 'D9D9D9'}
SYSTEMS = ['AmigaOS 3.x (68k)', 'Vampire 68080 (AmigaOS 3.x)', 'AmigaOS 4 (PPC)', 'MorphOS (PPC)',
           'AROS (i386/x86_64/ARM/m68k)', 'Windows (32/64)', 'Linux (x86/x86_64)', 'Mac OS Classic',
           'Mac OS X (PPC)', 'DOS', 'other']
F = 'Arial'
REPO = 'https://github.com/phoenixkonsole/qrxosone/blob/claude/qrx-22.5.11/'

def is_qrxdesktop(path):
    """Only screenshots taken on the QRXDesktop count: file name says so (…qrxdesktop…/…desktop…),
    or the picture has the QRX taskbar (dark blue strip, about RGB 20,30,48) along its bottom edge."""
    n = os.path.basename(path).lower()
    if 'desktop' in n: return True
    im = PILImage.open(path).convert('RGB'); w, h = im.size
    if w < 1000: return False
    c = im.crop((0, h - 6, w, h)).resize((1, 1)).getpixel((0, 0))
    return all(abs(a - b) <= 4 for a, b in zip(c, (20, 30, 48)))

def session_for(r):
    s, q = r['Original-System'], r['Quelle']
    if 'AMINET' in q: return 'Aminet releases compatibility checklist'
    if s.startswith('Vampire') or 'QRXOS3' in q or s == 'AmigaOS 3.x (68k)': return 'QRX OS AmigaOS 3.x Kompatibilität'
    if s.startswith('AROS'): return 'QRX OS AmigaOS 3.x Kompatibilität (QRXAROS86)'
    if s.startswith('AmigaOS 4'): return 'QRX-OS-One version 22.5.11 (QRXOS4)'
    if s.startswith('MorphOS'): return 'MorphOS PPC Morphos Höhe'
    if s.startswith("Mac") or (s == "other" and r["Runner"] == "QRXDarwin"): return 'QRX OS compatibility checklist (Mac)'
    if s.startswith('Windows') or s == 'DOS': return 'QRX OS Windows (Spiele / Windows und Linux)'
    if s.startswith('Linux'): return 'QRX OS Windows und Linux Kompatibilität' if r['Runner'] != 'nativ (Port)' else 'Port-Sessions'
    return ''

def head(ws, cols, widths):
    ws.append(cols)
    for i, w in enumerate(widths, 1):
        c = ws.cell(1, i); c.font = Font(name=F, bold=True, color='FFFFFF')
        c.fill = PatternFill('solid', fgColor='1F4E78'); c.alignment = Alignment(vertical='center', wrap_text=True)
        ws.column_dimensions[get_column_letter(i)].width = w
    ws.freeze_panes = 'A2'

def main():
    rows = list(csv.DictReader(open(os.path.join(D, 'apps.tsv'), encoding='utf-8'), delimiter='\t'))
    for r in rows:
        if 'Vampire 68080' in r['Quelle'] and r['Original-System'].startswith('AmigaOS 3'):
            r['Original-System'] = 'Vampire 68080 (AmigaOS 3.x)'
    rows.sort(key=lambda r: (SYSTEMS.index(r['Original-System']) if r['Original-System'] in SYSTEMS else 99, r['App'].lower()))
    wb = Workbook()
    ws = wb.active; ws.title = 'Kompatibilität'
    head(ws, ['App Name', 'Kategorie', 'Betriebssystem', 'Status der Kompatibilität', 'Version', 'Runner',
              'Notiz', 'Quelle', 'Zuständige Session', 'Stand', 'Screenshot (QRXDesktop)', 'Screenshot-Datei'], [34, 22, 28, 24, 12, 18, 70, 40, 34, 12, 46, 40])
    today = datetime.date.today().isoformat()
    for r in rows:
        ws.append([r['App'], r['Kategorie'], r['Original-System'], r['Status'], r['Version'], r['Runner'],
                   r['Notiz'], r['Quelle'], r.get('Session') or session_for(r), r.get('Stand') or today, '', r.get('Screenshot', '')])
    n = ws.max_row
    for row in ws.iter_rows(min_row=2):
        for c in row:
            if isinstance(c.value, str) and c.value.startswith('='): c.data_type = 's'   # text, not a formula
        for c in row: c.font = Font(name=F, size=10); c.alignment = Alignment(vertical='top', wrap_text=c.column in (7,))
        st = row[3].value
        if st in FILL: row[3].fill = PatternFill('solid', fgColor=FILL[st])
    root = os.path.join(D, '..', '..'); nshot = [0]
    for i, r in enumerate(rows, 2):
        p = r.get('Screenshot')
        if not p or not os.path.exists(os.path.join(root, p)):
            ws.cell(i, 11, 'fehlt – Session liefert QRXDesktop-Aufnahme nach'); continue
        if not is_qrxdesktop(os.path.join(root, p)):
            ws.cell(i, 11, 'kein QRXDesktop-Bild (Host/Fenster) – neu im QRXDesktop aufnehmen'); continue
        nshot[0] += 1
        im = PILImage.open(os.path.join(root, p)).convert('RGB'); im.thumbnail((320, 200))
        buf = io.BytesIO(); im.save(buf, 'JPEG', quality=80); buf.seek(0)
        xi = XLImage(buf); xi.width, xi.height = im.size
        ws.add_image(xi, f'K{i}')
        ws.row_dimensions[i].height = im.size[1] * 0.75 + 6
        ws.cell(i, 11).value = None
        c = ws.cell(i, 12); c.hyperlink = REPO + p; c.style = 'Hyperlink'; c.font = Font(name=F, size=10, color='0563C1', underline='single'); c.alignment = Alignment(vertical='top')
    ws.auto_filter.ref = f'A1:L{n}'
    dv = DataValidation(type='list', formula1='"' + ','.join(STATUS) + '"', allow_blank=True)
    ws.add_data_validation(dv); dv.add(f'D2:D{max(n, 2000)}')

    ov = wb.create_sheet('Übersicht')
    head(ov, ['Betriebssystem'] + STATUS + ['Gesamt', 'Anteil läuft (inkl. Einschr.)'],
         [30, 10, 14, 14, 12, 14, 10, 16])
    for i, s in enumerate(SYSTEMS, 2):
        ov.cell(i, 1, s)
        for j, st in enumerate(STATUS, 2):
            ov.cell(i, j, f"=COUNTIFS(Kompatibilität!$C:$C,$A{i},Kompatibilität!$D:$D,{get_column_letter(j)}$1)")
        ov.cell(i, 7, f'=SUM(B{i}:F{i})')
        ov.cell(i, 8, f'=IF(G{i}-F{i}=0,0,(B{i}+C{i})/(G{i}-F{i}))').number_format = '0%'
    t = len(SYSTEMS) + 2
    ov.cell(t, 1, 'Gesamt')
    for j in range(2, 8):
        L = get_column_letter(j); ov.cell(t, j, f'=SUM({L}2:{L}{t-1})')
    ov.cell(t, 8, f'=IF(G{t}-F{t}=0,0,(B{t}+C{t})/(G{t}-F{t}))').number_format = '0%'
    for row in ov.iter_rows(min_row=2):
        for c in row: c.font = Font(name=F, size=10, bold=(c.row == t))
    ov.cell(t + 2, 1, 'Anteil läuft = (läuft + läuft mit Einschränkungen) / getestete Apps (ohne „ungetestet-geplant“).').font = Font(name=F, size=9, italic=True)

    for p in sorted(glob.glob(os.path.join(D, 'amiganews-*.tsv'))):
        nr = list(csv.DictReader(open(p, encoding='utf-8'), delimiter='\t'))
        name = 'amiga-news ' + os.path.basename(p)[10:-4].replace('_', '–')
        ns = wb.create_sheet(name[:31])
        cols = list(nr[0].keys())
        head(ns, cols, [30, 14, 20, 26, 12, 11, 30, 50][:len(cols)])
        for r in nr: ns.append([r[c] for c in cols])
        for row in ns.iter_rows(min_row=2):
            for c in row: c.font = Font(name=F, size=10)
        ns.auto_filter.ref = f'A1:{get_column_letter(len(cols))}{ns.max_row}'

    lg = wb.create_sheet('Legende')
    lg.column_dimensions['A'].width = 28; lg.column_dimensions['B'].width = 90
    for r in [('Status', 'Bedeutung'), ('läuft', 'Programm ist nutzbar wie auf dem Originalsystem'),
              ('läuft mit Einschränkungen', 'nutzbar, einzelne Funktionen fehlen (siehe Notiz)'),
              ('startet, nicht nutzbar', 'startet, kommt aber nicht bis zur eigentlichen Funktion'),
              ('läuft nicht', 'startet nicht oder bricht ab (Grund in Notiz)'),
              ('ungetestet-geplant', 'zugeteilt, noch nicht getestet'), ('', ''),
              ('Pflege', 'Sessions melden Tabellen (App, Kategorie, Originalsystem, Version, Status, Notiz); '
               'sie werden in docs/compat/apps.tsv eingetragen, dann tools/compat/build-xlsx.py ausführen.'),
              ('Neueste Version zählt', 'Pro App+System gilt die zuletzt getestete Version; ältere Zeilen werden ersetzt.')]:
        lg.append(list(r))
    for row in lg.iter_rows():
        for c in row: c.font = Font(name=F, size=10, bold=(c.row == 1 or c.column == 1))
        if row[0].value in FILL: row[0].fill = PatternFill('solid', fgColor=FILL[row[0].value])
    out = os.path.join(D, 'qrx-kompatibilitaet.xlsx'); wb.save(out); print(out, len(rows), 'apps,', nshot[0], 'QRXDesktop-Screenshots')

main()
