#!/usr/bin/env python3
"""Generates aros86_layout.h: offsets and sizes of the AROS structures QRXAROS86 builds or reads in
guest memory, for i386-aros and x86_64-aros, taken from the AROS headers by the compiler itself.

  gen_layout.py AROS_GEN_INCLUDE OUT.h

AROS_GEN_INCLUDE is the generated include tree of an AROS build (bin/native-*/gen/include); its
aros/cpu.h selects the i386 or x86_64 definitions from the target. Needs clang. The output only
holds numbers derived from the AROS headers (AROS Public License) and is kept in the repository.
"""
import re, subprocess, sys, tempfile, os

# (C name, member or None for sizeof)
FIELDS = [
    ('Node', 'ln_Succ'), ('Node', 'ln_Pred'), ('Node', 'ln_Type'), ('Node', 'ln_Pri'), ('Node', 'ln_Name'), ('Node', None),
    ('MinNode', None),
    ('List', 'lh_Head'), ('List', 'lh_Tail'), ('List', 'lh_TailPred'), ('List', 'lh_Type'), ('List', None),
    ('Library', 'lib_Node'), ('Library', 'lib_Flags'), ('Library', 'lib_NegSize'), ('Library', 'lib_PosSize'),
    ('Library', 'lib_Version'), ('Library', 'lib_Revision'), ('Library', 'lib_IdString'), ('Library', 'lib_Sum'),
    ('Library', 'lib_OpenCnt'), ('Library', None),
    ('MsgPort', 'mp_Node'), ('MsgPort', 'mp_Flags'), ('MsgPort', 'mp_SigBit'), ('MsgPort', 'mp_SigTask'),
    ('MsgPort', 'mp_MsgList'), ('MsgPort', None),
    ('Message', 'mn_Node'), ('Message', 'mn_ReplyPort'), ('Message', 'mn_Length'), ('Message', None),
    ('Task', 'tc_Node'), ('Task', 'tc_Flags'), ('Task', 'tc_State'), ('Task', 'tc_SigAlloc'), ('Task', 'tc_SigWait'),
    ('Task', 'tc_SigRecvd'), ('Task', 'tc_SPReg'), ('Task', 'tc_SPLower'), ('Task', 'tc_SPUpper'),
    ('Task', 'tc_MemEntry'), ('Task', 'tc_UserData'), ('Task', None),
    ('Process', 'pr_Task'), ('Process', 'pr_MsgPort'), ('Process', 'pr_SegList'), ('Process', 'pr_StackSize'),
    ('Process', 'pr_Result2'), ('Process', 'pr_CurrentDir'), ('Process', 'pr_CIS'), ('Process', 'pr_COS'),
    ('Process', 'pr_ConsoleTask'), ('Process', 'pr_WindowPtr'), ('Process', 'pr_HomeDir'), ('Process', 'pr_Flags'),
    ('Process', 'pr_CLI'), ('Process', 'pr_Arguments'), ('Process', 'pr_CES'), ('Process', None),
    ('CommandLineInterface', 'cli_Result2'), ('CommandLineInterface', 'cli_SetName'),
    ('CommandLineInterface', 'cli_CommandDir'), ('CommandLineInterface', 'cli_CommandName'),
    ('CommandLineInterface', 'cli_StandardInput'), ('CommandLineInterface', 'cli_CurrentInput'),
    ('CommandLineInterface', 'cli_StandardOutput'), ('CommandLineInterface', 'cli_CurrentOutput'),
    ('CommandLineInterface', 'cli_DefaultStack'), ('CommandLineInterface', None),
    ('DateStamp', 'ds_Days'), ('DateStamp', 'ds_Minute'), ('DateStamp', 'ds_Tick'), ('DateStamp', None),
    ('FileInfoBlock', 'fib_DiskKey'), ('FileInfoBlock', 'fib_DirEntryType'), ('FileInfoBlock', 'fib_FileName'),
    ('FileInfoBlock', 'fib_Protection'), ('FileInfoBlock', 'fib_EntryType'), ('FileInfoBlock', 'fib_Size'),
    ('FileInfoBlock', 'fib_NumBlocks'), ('FileInfoBlock', 'fib_Date'), ('FileInfoBlock', 'fib_Comment'),
    ('FileInfoBlock', None),
    ('RDArgs', 'RDA_Source'), ('RDArgs', 'RDA_DAList'), ('RDArgs', 'RDA_Buffer'), ('RDArgs', 'RDA_BufSiz'),
    ('RDArgs', 'RDA_ExtHelp'), ('RDArgs', 'RDA_Flags'), ('RDArgs', None),
    ('CSource', 'CS_Buffer'), ('CSource', 'CS_Length'), ('CSource', 'CS_CurChr'), ('CSource', None),
    ('TagItem', 'ti_Tag'), ('TagItem', 'ti_Data'), ('TagItem', None),
    ('SignalSemaphore', None),
    ('ExecBase', 'LibNode'), ('ExecBase', 'AttnFlags'), ('ExecBase', 'MaxLocMem'), ('ExecBase', None),
    ('WBStartup', 'sm_Message'), ('WBStartup', 'sm_Process'), ('WBStartup', 'sm_Segment'), ('WBStartup', 'sm_NumArgs'),
    ('WBStartup', 'sm_ToolWindow'), ('WBStartup', 'sm_ArgList'), ('WBStartup', None),
    ('WBArg', 'wa_Lock'), ('WBArg', 'wa_Name'), ('WBArg', None),
]
HEADERS = ['exec/types.h', 'exec/execbase.h', 'exec/tasks.h', 'exec/ports.h', 'exec/semaphores.h',
           'dos/dos.h', 'dos/dosextens.h', 'dos/rdargs.h', 'utility/tagitem.h', 'workbench/startup.h', 'stddef.h']
TARGETS = [('I386', 'i386-linux-gnu'), ('X64', 'x86_64-linux-gnu')]


def sym(s, f):
    return 'QA_%s_%s' % (s, f if f else 'SIZE')


def probe(gi, triple):
    src = ''.join('#include <%s>\n' % h for h in HEADERS)
    for s, f in FIELDS:
        expr = 'offsetof(struct %s, %s)' % (s, f) if f else 'sizeof(struct %s)' % s
        src += 'const unsigned int %s = %s;\n' % (sym(s, f), expr)
    with tempfile.TemporaryDirectory() as d:
        c = os.path.join(d, 'p.c')
        open(c, 'w').write(src)
        asm = subprocess.run(['clang', '--target=' + triple, '-w', '-nostdinc', '-isystem',
                              subprocess.run(['clang', '-print-resource-dir'], capture_output=True, text=True).stdout.strip() + '/include',
                              '-I', gi, '-D__AROS__', '-S', '-O0', '-o', '-', c],
                             capture_output=True, text=True, check=True).stdout
    vals = {}
    cur = None
    for line in asm.splitlines():
        m = re.match(r'^(QA_\w+):', line)
        if m:
            cur = m.group(1)
            continue
        m = re.match(r'\s+\.(long|quad|int)\s+(\d+)', line)
        if m and cur:
            vals[cur] = int(m.group(2))
            cur = None
    return vals


def main():
    gi, out = sys.argv[1:3]
    res = {name: probe(gi, triple) for name, triple in TARGETS}
    lines = ['/* Generated by gen_layout.py from the AROS headers (i386 and x86_64): do not edit. */',
             '#ifndef AROS86_LAYOUT_H', '#define AROS86_LAYOUT_H', '',
             'typedef struct aros86_layout {']
    for s, f in FIELDS:
        lines.append('    unsigned short %s;' % sym(s, f)[3:])
    lines.append('} aros86_layout;')
    for name, _ in TARGETS:
        vals = res[name]
        missing = [sym(s, f) for s, f in FIELDS if sym(s, f) not in vals]
        if missing:
            sys.exit('%s: no value for %s' % (name, missing))
        lines.append('static const aros86_layout aros86_layout_%s = {' % name.lower())
        for s, f in FIELDS:
            lines.append('    %d,   /* %s */' % (vals[sym(s, f)], sym(s, f)[3:]))
        lines.append('};')
    lines += ['', '#endif', '']
    open(out, 'w').write('\n'.join(lines))
    print('%d fields for %s -> %s' % (len(FIELDS), ', '.join(n for n, _ in TARGETS), out))


main()
