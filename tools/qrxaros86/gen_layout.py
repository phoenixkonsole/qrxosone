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
    ('ExecBase', 'LibNode'), ('ExecBase', 'AttnFlags'), ('ExecBase', 'MaxLocMem'), ('ExecBase', 'TaskReady'), ('ExecBase', 'TaskWait'), ('ExecBase', None),
    ('WBStartup', 'sm_Message'), ('WBStartup', 'sm_Process'), ('WBStartup', 'sm_Segment'), ('WBStartup', 'sm_NumArgs'),
    ('WBStartup', 'sm_ToolWindow'), ('WBStartup', 'sm_ArgList'), ('WBStartup', None),
    ('WBArg', 'wa_Lock'), ('WBArg', 'wa_Name'), ('WBArg', None),
    ('Window', 'NextWindow'), ('Window', 'LeftEdge'), ('Window', 'TopEdge'), ('Window', 'Width'), ('Window', 'Height'), ('Window', 'MouseY'), ('Window', 'MouseX'), ('Window', 'MinWidth'), ('Window', 'MinHeight'), ('Window', 'MaxWidth'), ('Window', 'MaxHeight'), ('Window', 'Flags'), ('Window', 'MenuStrip'), ('Window', 'Title'), ('Window', 'FirstRequest'), ('Window', 'ReqCount'), ('Window', 'WScreen'), ('Window', 'RPort'), ('Window', 'BorderLeft'), ('Window', 'BorderTop'), ('Window', 'BorderRight'), ('Window', 'BorderBottom'), ('Window', 'BorderRPort'), ('Window', 'FirstGadget'), ('Window', 'Parent'), ('Window', 'Descendant'), ('Window', 'IDCMPFlags'), ('Window', 'UserPort'), ('Window', 'WindowPort'), ('Window', 'MessageKey'), ('Window', 'DetailPen'), ('Window', 'BlockPen'), ('Window', 'CheckMark'), ('Window', 'ScreenTitle'), ('Window', 'GZZMouseX'), ('Window', 'GZZMouseY'), ('Window', 'GZZWidth'), ('Window', 'GZZHeight'), ('Window', 'UserData'), ('Window', 'WLayer'), ('Window', 'IFont'), ('Window', 'MoreFlags'), ('Window', None),
    ('Screen', 'NextScreen'), ('Screen', 'FirstWindow'), ('Screen', 'LeftEdge'), ('Screen', 'TopEdge'), ('Screen', 'Width'), ('Screen', 'Height'), ('Screen', 'MouseY'), ('Screen', 'MouseX'), ('Screen', 'Flags'), ('Screen', 'Title'), ('Screen', 'DefaultTitle'), ('Screen', 'BarHeight'), ('Screen', 'BarVBorder'), ('Screen', 'BarHBorder'), ('Screen', 'MenuVBorder'), ('Screen', 'MenuHBorder'), ('Screen', 'WBorTop'), ('Screen', 'WBorLeft'), ('Screen', 'WBorRight'), ('Screen', 'WBorBottom'), ('Screen', 'Font'), ('Screen', 'ViewPort'), ('Screen', 'RastPort'), ('Screen', 'BitMap_OBSOLETE'), ('Screen', 'LayerInfo'), ('Screen', 'FirstGadget'), ('Screen', 'DetailPen'), ('Screen', 'BlockPen'), ('Screen', 'UserData'), ('Screen', None),
    ('RastPort', 'Layer'), ('RastPort', 'BitMap'), ('RastPort', 'AreaPtrn'), ('RastPort', 'TmpRas'), ('RastPort', 'AreaInfo'), ('RastPort', 'GelsInfo'), ('RastPort', 'Mask'), ('RastPort', 'FgPen'), ('RastPort', 'BgPen'), ('RastPort', 'AOlPen'), ('RastPort', 'DrawMode'), ('RastPort', 'AreaPtSz'), ('RastPort', 'Flags'), ('RastPort', 'LinePtrn'), ('RastPort', 'cp_x'), ('RastPort', 'cp_y'), ('RastPort', 'Font'), ('RastPort', 'AlgoStyle'), ('RastPort', 'TxFlags'), ('RastPort', 'TxHeight'), ('RastPort', 'TxWidth'), ('RastPort', 'TxBaseline'), ('RastPort', 'TxSpacing'), ('RastPort', 'RP_User'), ('RastPort', None),
    ('IntuiMessage', 'ExecMessage'), ('IntuiMessage', 'Class'), ('IntuiMessage', 'Code'), ('IntuiMessage', 'Qualifier'), ('IntuiMessage', 'IAddress'), ('IntuiMessage', 'MouseX'), ('IntuiMessage', 'MouseY'), ('IntuiMessage', 'Seconds'), ('IntuiMessage', 'Micros'), ('IntuiMessage', 'IDCMPWindow'), ('IntuiMessage', 'SpecialLink'), ('IntuiMessage', None),
    ('TextFont', 'tf_Message'), ('TextFont', 'tf_YSize'), ('TextFont', 'tf_Style'), ('TextFont', 'tf_Flags'), ('TextFont', 'tf_XSize'), ('TextFont', 'tf_Baseline'), ('TextFont', 'tf_BoldSmear'), ('TextFont', 'tf_Accessors'), ('TextFont', 'tf_LoChar'), ('TextFont', 'tf_HiChar'), ('TextFont', 'tf_CharData'), ('TextFont', 'tf_Modulo'), ('TextFont', 'tf_CharLoc'), ('TextFont', 'tf_CharSpace'), ('TextFont', 'tf_CharKern'), ('TextFont', None),
    ('TextAttr', 'ta_Name'), ('TextAttr', 'ta_YSize'), ('TextAttr', 'ta_Style'), ('TextAttr', 'ta_Flags'), ('TextAttr', None),
    ('TextExtent', 'te_Width'), ('TextExtent', 'te_Height'), ('TextExtent', 'te_Extent'), ('TextExtent', None),
    ('BitMap', 'BytesPerRow'), ('BitMap', 'Rows'), ('BitMap', 'Flags'), ('BitMap', 'Depth'), ('BitMap', 'Planes'), ('BitMap', None),
    ('Layer', 'front'), ('Layer', 'back'), ('Layer', 'ClipRect'), ('Layer', 'rp'), ('Layer', 'bounds'), ('Layer', 'Flags'), ('Layer', 'SuperBitMap'), ('Layer', 'Width'), ('Layer', 'Height'), ('Layer', 'Window'), ('Layer', 'Scroll_X'), ('Layer', 'Scroll_Y'), ('Layer', None),
    ('Rectangle', 'MinX'), ('Rectangle', 'MinY'), ('Rectangle', 'MaxX'), ('Rectangle', 'MaxY'), ('Rectangle', None),
    ('DrawInfo', 'dri_Version'), ('DrawInfo', 'dri_NumPens'), ('DrawInfo', 'dri_Pens'), ('DrawInfo', 'dri_Font'), ('DrawInfo', 'dri_Depth'), ('DrawInfo', 'dri_Resolution'), ('DrawInfo', 'dri_Flags'), ('DrawInfo', 'dri_CheckMark'), ('DrawInfo', 'dri_AmigaKey'), ('DrawInfo', None),
    ('IntuitionBase', 'ActiveWindow'), ('IntuitionBase', 'ActiveScreen'), ('IntuitionBase', 'FirstScreen'), ('IntuitionBase', None),
    ('NewWindow', 'LeftEdge'), ('NewWindow', 'TopEdge'), ('NewWindow', 'Width'), ('NewWindow', 'Height'), ('NewWindow', 'DetailPen'), ('NewWindow', 'BlockPen'), ('NewWindow', 'IDCMPFlags'), ('NewWindow', 'Flags'), ('NewWindow', 'FirstGadget'), ('NewWindow', 'CheckMark'), ('NewWindow', 'Title'), ('NewWindow', 'Screen'), ('NewWindow', 'BitMap'), ('NewWindow', 'MinWidth'), ('NewWindow', 'MinHeight'), ('NewWindow', 'MaxWidth'), ('NewWindow', 'MaxHeight'), ('NewWindow', 'Type'), ('NewWindow', None),
    ('Gadget', 'NextGadget'), ('Gadget', 'LeftEdge'), ('Gadget', 'TopEdge'), ('Gadget', 'Width'), ('Gadget', 'Height'), ('Gadget', 'Flags'), ('Gadget', 'Activation'), ('Gadget', 'GadgetType'), ('Gadget', 'GadgetRender'), ('Gadget', 'SelectRender'), ('Gadget', 'GadgetText'), ('Gadget', 'MutualExclude'), ('Gadget', 'SpecialInfo'), ('Gadget', 'GadgetID'), ('Gadget', 'UserData'), ('Gadget', None),
    ('IntuiText', 'FrontPen'), ('IntuiText', 'BackPen'), ('IntuiText', 'DrawMode'), ('IntuiText', 'LeftEdge'), ('IntuiText', 'TopEdge'), ('IntuiText', 'ITextFont'), ('IntuiText', 'IText'), ('IntuiText', 'NextText'), ('IntuiText', None),
    ('Image', 'LeftEdge'), ('Image', 'TopEdge'), ('Image', 'Width'), ('Image', 'Height'), ('Image', 'Depth'), ('Image', 'ImageData'), ('Image', 'PlanePick'), ('Image', 'PlaneOnOff'), ('Image', 'NextImage'), ('Image', None),
    ('ViewPort', 'ColorMap'), ('ViewPort', 'DWidth'), ('ViewPort', 'DHeight'), ('ViewPort', 'DxOffset'), ('ViewPort', 'DyOffset'), ('ViewPort', 'Modes'), ('ViewPort', None),
    ('EasyStruct', 'es_StructSize'), ('EasyStruct', 'es_Flags'), ('EasyStruct', 'es_Title'), ('EasyStruct', 'es_TextFormat'), ('EasyStruct', 'es_GadgetFormat'), ('EasyStruct', None),
    ('Menu', 'NextMenu'), ('Menu', 'LeftEdge'), ('Menu', 'TopEdge'), ('Menu', 'Width'), ('Menu', 'Height'), ('Menu', 'Flags'), ('Menu', 'MenuName'), ('Menu', 'FirstItem'), ('Menu', None),
    ('MenuItem', 'NextItem'), ('MenuItem', 'LeftEdge'), ('MenuItem', 'TopEdge'), ('MenuItem', 'Width'), ('MenuItem', 'Height'), ('MenuItem', 'Flags'), ('MenuItem', 'MutualExclude'), ('MenuItem', 'ItemFill'), ('MenuItem', 'SelectFill'), ('MenuItem', 'Command'), ('MenuItem', 'SubItem'), ('MenuItem', 'NextSelect'), ('MenuItem', None),
    ('NewGadget', 'ng_LeftEdge'), ('NewGadget', 'ng_TopEdge'), ('NewGadget', 'ng_Width'), ('NewGadget', 'ng_Height'), ('NewGadget', 'ng_GadgetText'), ('NewGadget', 'ng_TextAttr'), ('NewGadget', 'ng_GadgetID'), ('NewGadget', 'ng_Flags'), ('NewGadget', 'ng_VisualInfo'), ('NewGadget', 'ng_UserData'), ('NewGadget', None),
    ('NewMenu', 'nm_Type'), ('NewMenu', 'nm_Label'), ('NewMenu', 'nm_CommKey'), ('NewMenu', 'nm_Flags'), ('NewMenu', 'nm_MutualExclude'), ('NewMenu', 'nm_UserData'), ('NewMenu', None),
    ('IORequest', 'io_Message'), ('IORequest', 'io_Device'), ('IORequest', 'io_Unit'), ('IORequest', 'io_Command'), ('IORequest', 'io_Flags'), ('IORequest', 'io_Error'), ('IORequest', None),
    ('IOStdReq', 'io_Actual'), ('IOStdReq', 'io_Length'), ('IOStdReq', 'io_Data'), ('IOStdReq', 'io_Offset'), ('IOStdReq', None),
    ('timerequest', 'tr_time'), ('timerequest', None), ('timeval', 'tv_secs'), ('timeval', 'tv_micro'), ('timeval', None),
    ('DiskObject', 'do_Magic'), ('DiskObject', 'do_Version'), ('DiskObject', 'do_Gadget'), ('DiskObject', 'do_Type'),
    ('DiskObject', 'do_DefaultTool'), ('DiskObject', 'do_ToolTypes'), ('DiskObject', 'do_CurrentX'), ('DiskObject', 'do_CurrentY'),
    ('DiskObject', 'do_DrawerData'), ('DiskObject', 'do_ToolWindow'), ('DiskObject', 'do_StackSize'), ('DiskObject', None),
]
HEADERS = ['exec/types.h', 'exec/execbase.h', 'exec/tasks.h', 'exec/ports.h', 'exec/semaphores.h',
           'dos/dos.h', 'dos/dosextens.h', 'dos/rdargs.h', 'utility/tagitem.h', 'workbench/startup.h', 'intuition/intuition.h',
           'intuition/screens.h', 'intuition/intuitionbase.h', 'graphics/rastport.h', 'graphics/text.h', 'graphics/gfx.h', 'graphics/clip.h',
           'graphics/view.h', 'libraries/gadtools.h', 'exec/io.h', 'devices/timer.h', 'workbench/workbench.h', 'stddef.h']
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
                             capture_output=True, text=True)
        if asm.returncode: sys.exit(asm.stderr[:3000])
        asm = asm.stdout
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
    # AROS i386 programs (the i386-aros ABI) keep ln_Name before ln_Type and ln_Pri: EdgeSnap writes a
    # port's name at offset 8 and its priority at 13. The headers of the build here have the Amiga
    # order, so the i386 Node is set here; x86_64 programs use the Amiga order (name at 24).
    res['I386'].update({sym('Node', 'ln_Name'): 8, sym('Node', 'ln_Type'): 12, sym('Node', 'ln_Pri'): 13})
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
