#!/usr/bin/env python3
"""Build canonical QRXDesktop with local patches, leaving the canonical source and
its hash manifests untouched: a layer-safe RTG wallpaper and icon support for
Windows, AmigaOS and AROS (tools/armithlon/desktop).
A synthetic wallpaper is explicitly used only when the original generated
wallpaper is unavailable.
"""
from pathlib import Path
import os,shutil,subprocess,sys
root=Path(__file__).resolve().parents[2]
source=next((root/'qrx-os-one').glob('*/base-v5.9/tools/qrx_desktop.canonical-6.6.20.c'))
extra=root/'tools/armithlon/desktop'
out=root/'.build/qrx-desktop';out.mkdir(parents=True,exist_ok=True)
# The Pack/Unpack menu is part of the shipped desktop but not of the canonical source.
work=out/'qrx_desktop.base.c'
shutil.copy(source,work)
subprocess.run(['patch','-s','--no-backup-if-mismatch',str(work),str(extra/'archive-actions.patch')],check=True)
s=work.read_text()
def patch(old,new):
 global s
 assert s.count(old)==1,old
 s=s.replace(old,new)
patch('ULONG allmem, chipmem, fastmem;', 'IPTR allmem, chipmem, fastmem;')
patch('rp = &s->RastPort;','/* Keep wallpaper within desktop refresh/layer clipping. */\n    rp = g_desktop ? g_desktop->RPort : &s->RastPort;')
# Game folders hold more than the 64 files the file manager listed.
patch('#define FILE_MAX_ENTRIES 64','#define FILE_MAX_ENTRIES 256')
patch('#include <proto/icon.h>','#include <proto/icon.h>\n#include <graphics/scale.h>')
patch('static void draw_file_icon(struct RastPort *rp, int entry_index, WORD x, WORD y) {','#include "qrx_icons.c"\n\nstatic void draw_file_icon(struct RastPort *rp, int entry_index, WORD x, WORD y) {')
patch('''    struct DiskObject *dobj = NULL;
    struct Image *img = NULL;
    char full[FILE_PATH_LEN + 128];
    int drawn = 0;

    if (entry_index < 0 || entry_index >= g_file_count) return;
    e = &g_file_entries[entry_index];
''','''    char full[FILE_PATH_LEN + 128];
    int drawn = 0;

    if (entry_index < 0 || entry_index >= g_file_count) return;
    e = &g_file_entries[entry_index];
''')
patch('''    if (IconBase) {
        qrx_join_path(full, sizeof(full), g_files_path, e->name);
        dobj = e->has_icon
             ? GetDiskObject((STRPTR)full)
             : GetDiskObjectNew((STRPTR)full);
        if (dobj) {
            img = (struct Image *)dobj->do_Gadget.GadgetRender;
            if (img && img->Width <= FILE_ICON_W && img->Height <= FILE_ICON_H) {
                DrawImage(rp, img, x, y);
                drawn = 1;
            }
            FreeDiskObject(dobj);
        }
    }

    if (drawn) return;
''','''    qrx_join_path(full, sizeof(full), g_files_path, e->name);
    drawn = g_file_icon_view ? qrx_icon_draw(rp, full, x, y, FILE_ICON_W, 46, PEN_PANEL)
                             : qrx_icon_draw(rp, full, x, y, 46, 27, PEN_PANEL);
    if (drawn) return;
''')
patch('''    struct DiskObject *dobj = NULL;
    struct Image *img = NULL;
    int drawn = 0;

    if (index < 0 || index >= g_desktop_count) return;
    e = &g_desktop_entries[index];

    if (IconBase) {
        dobj = e->has_icon
             ? GetDiskObject((STRPTR)e->full_path)
             : GetDiskObjectNew((STRPTR)e->full_path);
        if (dobj) {
            img = (struct Image *)dobj->do_Gadget.GadgetRender;
            if (img && img->Width <= 50 && img->Height <= 34) {
                DrawImage(rp, img, x, y);
                drawn = 1;
            }
            FreeDiskObject(dobj);
        }
    }
''','''    int drawn = 0;

    if (index < 0 || index >= g_desktop_count) return;
    e = &g_desktop_entries[index];
    drawn = qrx_icon_draw(rp, e->full_path, x, y, 50, 34, PEN_PANEL);
''')
# The designs have an icon for everything: no more "auto icon" caption.
patch('''            if (g_file_entries[idx].generated_icon)
                text_at(rp, PEN_MUTED, x + 4, y + 67, "auto icon");
''','')
patch('IconBase = OpenLibrary("icon.library", 37);','IconBase = OpenLibrary("icon.library", 37);\n    CyberGfxBase = OpenLibrary("cybergraphics.library", 41);')
patch('    if (IconBase) CloseLibrary(IconBase);','    if (IconBase) { qrx_icon_cache_free(); CloseLibrary(IconBase); }\n    if (CyberGfxBase) CloseLibrary(CyberGfxBase);')
patch('snprintf(buf, sizeof(buf), "%.12s%s",\n                     g_file_entries[idx].name,','snprintf(buf, sizeof(buf), "%.11s%s",\n                     g_file_entries[idx].name,')
# Windows programs run on QRX86, without waiting: Wine, behind QRXWinRun, is not shipped.
patch('''snprintf(command, sizeof(command), "QRX:C/QRXWinRun \\"%s\\"", full);
        execute_capture(command);
        return 1;''','''snprintf(command, sizeof(command), "C:qrx-win32 --chdir \\"%s\\"", full);
        return launch_native(command);''')
# Dragging: MoveWindow is asynchronous and relative. Another one before the last has
# happened moves too far and queues up, so a drag waits for it and then goes straight
# to the newest position. Refreshes during a move repaint only, without a palette reload.
patch('''        MoveWindow(g_terminal,
                   target_left - g_terminal->LeftEdge,
                   target_top - g_terminal->TopEdge);''','''        qrx_drag_move(g_terminal, &g_term_drag, target_left, target_top);''')
patch('''static int g_files_dragging = 0;''','''struct QRXDragState { LONG sent_left, sent_top; int pending; };
static struct QRXDragState g_term_drag, g_files_drag;
static void qrx_drag_move(struct Window *win, struct QRXDragState *d, LONG left, LONG top) {
    if (d->pending && (win->LeftEdge != d->sent_left || win->TopEdge != d->sent_top)) return;
    if (left == win->LeftEdge && top == win->TopEdge) { d->pending = 0; return; }
    d->sent_left = left;
    d->sent_top = top;
    d->pending = 1;
    MoveWindow(win, left - win->LeftEdge, top - win->TopEdge);
}
static int g_files_dragging = 0;''')
patch('''static void finish_window_gesture(void) {
    if (g_dragging || g_resizing) {''','''static void finish_window_gesture(void) {
    if (g_dragging) {
        /* The last position may have been skipped while a move was on its way. */
        g_term_drag.pending = 0;
        update_window_gesture(0, 0);
        g_term_drag.pending = 0;
    }
    if (g_dragging || g_resizing) {''')
patch('''    if(cls==IDCMP_REFRESHWINDOW){BeginRefresh(g_desktop);redraw_desktop();EndRefresh(g_desktop,TRUE);return;}''','''    if(cls==IDCMP_REFRESHWINDOW){BeginRefresh(g_desktop);g_refresh_only=1;redraw_desktop();g_refresh_only=0;EndRefresh(g_desktop,TRUE);return;}''')
patch('''static void redraw_desktop(void) {
    struct RastPort *rp;
    if (!g_screen || !g_desktop) return;

    rp = g_desktop->RPort;
    if (!g_screen_borrowed) {
        draw_wallpaper(g_screen);
        apply_look_palette();
    } else {
        apply_look_palette();''','''static void redraw_desktop(void) {
    struct RastPort *rp;
    if (!g_screen || !g_desktop) return;

    rp = g_desktop->RPort;
    if (!g_screen_borrowed) {
        draw_wallpaper(g_screen);
        if (!g_refresh_only) apply_look_palette();
    } else {
        if (!g_refresh_only) apply_look_palette();''')
patch('''    for (i = 0; i < QRX_COLORS; ++i) {
        SetRGB32(&s->ViewPort, (ULONG)i,''','''    if (!g_refresh_only) for (i = 0; i < QRX_COLORS; ++i) {
        SetRGB32(&s->ViewPort, (ULONG)i,''')
patch('''static void draw_wallpaper(struct Screen *s) {''','''static int g_refresh_only;
static void draw_wallpaper(struct Screen *s) {''')
patch('''        MoveWindow(g_files,
                   left - g_files->LeftEdge,
                   top - g_files->TopEdge);''','''        qrx_drag_move(g_files, &g_files_drag, left, top);''')
patch('''    g_files_dragging = 0;
    g_files_resizing = 0;
    if (g_files) {
        g_files_left = g_files->LeftEdge;''','''    if (g_files_dragging) {
        /* The last position may have been skipped while a move was on its way. */
        g_files_drag.pending = 0;
        update_file_gesture(0, 0);
        g_files_drag.pending = 0;
    }
    g_files_dragging = 0;
    g_files_resizing = 0;
    if (g_files) {
        g_files_left = g_files->LeftEdge;''')
# ---- wallpaper, design icons, drives, pointer
patch('''static void load_preferences(void) {''','''static char g_wallpaper[64] = "Convergence";
static int g_pointer = 1;
static void load_preferences(void) {''')
patch('''        if (!strncmp(buf, "look=", 5)) {''','''        if (!strncmp(buf, "wallpaper=", 10)) {
            strncpy(g_wallpaper, buf + 10, sizeof(g_wallpaper) - 1);
        } else if (!strncmp(buf, "pointer=", 8)) {
            g_pointer = atoi(buf + 8);
        } else if (!strncmp(buf, "look=", 5)) {''')
patch('''    FPuts(fh, buf);
    Close(fh);
}

static void text_at(''','''    FPuts(fh, buf);
    snprintf(buf, sizeof(buf), "wallpaper=%s\\npointer=%d\\n", g_wallpaper, g_pointer);
    FPuts(fh, buf);
    Close(fh);
}

static void text_at(''')
patch('''static int g_refresh_only;
static void draw_wallpaper(struct Screen *s) {''','''static int g_refresh_only;
static int qrx_wallpaper_draw(struct RastPort *rp);
static void draw_wallpaper(struct Screen *s) {''')
patch('''    SetAPen(rp, 0);
    RectFill(rp, 0, 0, g_screen_width - 1, g_screen_height - 1);

    {
        WORD xoff''','''    if (qrx_wallpaper_draw(rp)) return;
    SetAPen(rp, 0);
    RectFill(rp, 0, 0, g_screen_width - 1, g_screen_height - 1);

    {
        WORD xoff''')
patch('''        if (!g_refresh_only) apply_look_palette();
        SetAPen(rp, qrx_pen(PEN_PANEL_2));
        RectFill(rp, 0, 0, g_desktop->Width - 1, g_desktop->Height - 1);''','''        if (!g_refresh_only) apply_look_palette();
        if (!qrx_wallpaper_draw(rp)) {
        SetAPen(rp, qrx_pen(PEN_PANEL_2));
        RectFill(rp, 0, 0, g_desktop->Width - 1, g_desktop->Height - 1);
        }''')
patch('''    qrx_join_path(full, sizeof(full), g_files_path, e->name);
    drawn = g_file_icon_view ? qrx_icon_draw(rp, full, x, y, FILE_ICON_W, 46, PEN_PANEL)
                             : qrx_icon_draw(rp, full, x, y, 46, 27, PEN_PANEL);''','''    qrx_join_path(full, sizeof(full), g_files_path, e->name);
    drawn = g_file_icon_view ? qrx_object_icon_draw(rp, full, e->dir_type > 0, x, y, 48, 48, PEN_PANEL)
                             : qrx_object_icon_draw(rp, full, e->dir_type > 0, x, y, 46, 27, PEN_PANEL);''')
patch('''    drawn = qrx_icon_draw(rp, e->full_path, x, y, 50, 34, PEN_PANEL);''','''    drawn = qrx_object_icon_draw(rp, e->full_path, e->dir_type > 0, x, y, 48, 40, PEN_PANEL);''')
# drives
patch('''static void draw_desktop_disk_icon(struct RastPort *rp, WORD x, WORD y,
                                   const char *label, UBYTE pen) {''','''static void draw_desktop_disk_icon(struct RastPort *rp, WORD x, WORD y,
                                   const char *label, UBYTE pen) {
    int kind = !qrx_ci_cmp(label, "RAM:") ? QK_RAM : !qrx_ci_cmp(label, "APPS:") ? QK_APPS : QK_DISK;
    if (qrx_theme_icon_draw(rp, kind, x - 2, y - 6, 48, 48)) {
        text_at(rp, PEN_TEXT, x - 2, y + 53, label);
        return;
    }''')
patch('''    draw_desktop_disk_icon(rp, 24, 72, "SYS:", PEN_BLUE);
    draw_desktop_disk_icon(rp, 24, 132, "QRX:", PEN_ACCENT);
    draw_desktop_disk_icon(rp, 24, 192, "RAM:", PEN_GREEN);
''','''    if (!g_refresh_only) qrx_refresh_mounted_volumes();
    draw_desktop_disk_icon(rp, 24, 72, "SYS:", PEN_BLUE);
    draw_desktop_disk_icon(rp, 24, 132, "QRX:", PEN_ACCENT);
    draw_desktop_disk_icon(rp, 24, 192, "RAM:", PEN_GREEN);
    {
        int v;
        for (v = 0; v < g_mounted_volume_count && 252 + v * 60 < g_screen_height - 70; v++)
            draw_desktop_disk_icon(rp, 24, (WORD)(252 + v * 60), g_mounted_volumes[v].path, PEN_ACCENT);
    }
''')
patch('''        if (y >= 186 && y <= 240) { open_filemanager("RAM:"); return 1; }
''','''        if (y >= 186 && y <= 240) { open_filemanager("RAM:"); return 1; }
        if (y >= 246 && (y - 246) % 60 <= 54 && (y - 246) / 60 < g_mounted_volume_count) {
            open_filemanager(g_mounted_volumes[(y - 246) / 60].path);
            return 1;
        }
''')
# a filesystem mounted as a device has no volume in the list, as APPS: on ARMithlon
patch('''static void qrx_refresh_mounted_volumes(void) {''','''static void qrx_add_device_volume(const char *dos, const char *name) {
    if (g_mounted_volume_count >= QRX_MOUNTED_VOLUME_MAX || qrx_volume_name_seen(name)) return;
    {
        struct DosList *d = LockDosList(LDF_READ | LDF_DEVICES);
        int found = d && FindDosEntry(d, dos, LDF_DEVICES) != NULL;
        UnLockDosList(LDF_READ | LDF_DEVICES);
        if (!found) return;
    }
    strncpy(g_mounted_volumes[g_mounted_volume_count].name, name, sizeof(g_mounted_volumes[0].name) - 1);
    snprintf(g_mounted_volumes[g_mounted_volume_count].path, sizeof(g_mounted_volumes[0].path), "%s:", name);
    ++g_mounted_volume_count;
}
static void qrx_refresh_mounted_volumes(void) {''')
# the look port and pointer in the main loop
patch('''        wait_mask = term_sig | desk_sig | files_sig;
        signals = Wait(wait_mask);
''','''        wait_mask = term_sig | desk_sig | files_sig | (g_look_port ? 1UL << g_look_port->mp_SigBit : 0);
        signals = Wait(wait_mask);
        if (qrx_look_port_handle()) {
            redraw_desktop();
            save_preferences();
        }
''')
patch('''    term_sig = 1UL << g_terminal->UserPort->mp_SigBit;
    desk_sig = 1UL << g_desktop->UserPort->mp_SigBit;
''','''    term_sig = 1UL << g_terminal->UserPort->mp_SigBit;
    desk_sig = 1UL << g_desktop->UserPort->mp_SigBit;
    qrx_look_port_open();
    qrx_pointer_apply();
''')
patch('''    save_preferences();

    if (g_files) {
        CloseWindow(g_files);
        g_files = NULL;
    }

    CloseWindow(g_terminal);''','''    save_preferences();
    qrx_look_port_close();
    qrx_wallpaper_forget();
    qrx_theme_icons_free();

    if (g_files) {
        CloseWindow(g_files);
        g_files = NULL;
    }

    CloseWindow(g_terminal);''')
if 'QRX_DRAG_STATS' in os.environ:
 patch('''        qrx_drag_move(g_terminal, &g_term_drag, target_left, target_top);''','''        {extern void qrx_stat_move(WORD,WORD,WORD,WORD);qrx_stat_move(target_left,target_top,g_terminal->LeftEdge,g_terminal->TopEdge);}
        qrx_drag_move(g_terminal, &g_term_drag, target_left, target_top);''')
 patch('''        g_dragging = 0;
        g_resizing = 0;
        sync_terminal_geometry();''','''        g_dragging = 0;
        g_resizing = 0;
        {extern void qrx_stat_end(void);qrx_stat_end();}
        sync_terminal_geometry();''')
 s+='''
#include <sys/time.h>
static long g_sm_n,g_sm_lag,g_sm_lagmax;static struct timeval g_sm_t0;
void qrx_stat_move(WORD tx,WORD ty,WORD lx,WORD ly){long l=(tx>lx?tx-lx:lx-tx)+(ty>ly?ty-ly:ly-ty);if(!g_sm_n)gettimeofday(&g_sm_t0,NULL);g_sm_n++;g_sm_lag+=l;if(l>g_sm_lagmax)g_sm_lagmax=l;}
void qrx_stat_end(void){struct timeval t;long ms;gettimeofday(&t,NULL);ms=(t.tv_sec-g_sm_t0.tv_sec)*1000+(t.tv_usec-g_sm_t0.tv_usec)/1000;printf("DRAG moves=%ld ms=%ld per_s=%ld lag_avg=%ld lag_max=%ld\\n",g_sm_n,ms,ms?g_sm_n*1000/ms:0,g_sm_n?g_sm_lag/g_sm_n:0,g_sm_lagmax);fflush(stdout);g_sm_n=g_sm_lag=g_sm_lagmax=0;}
'''
s=s.replace('''static void qrx_refresh_mounted_volumes(void) {
    const ULONG flags''','''static void qrx_refresh_mounted_volumes_only(void);
static void qrx_refresh_mounted_volumes(void) {
    qrx_refresh_mounted_volumes_only();
    qrx_add_device_volume("APPS", "APPS");
}
static void qrx_refresh_mounted_volumes_only(void) {
    const ULONG flags''',1)
# ---- IPFS: public drive (assign), publishing and encrypted volume images ----
# The IPFS: assign is created by Startup-Sequence; show assigns in the drive list,
# but only IPFS (not LIBS:, FONTS: and the other system assigns).
patch('const ULONG flags = LDF_READ | LDF_VOLUMES;',
      'const ULONG flags = LDF_READ | LDF_VOLUMES | LDF_ASSIGNS;')
patch('''        qrx_bstr_to_name(entry->dol_Name, name, sizeof(name));
        if (qrx_volume_name_is_builtin(name) || qrx_volume_name_seen(name))''','''        qrx_bstr_to_name(entry->dol_Name, name, sizeof(name));
        if ((entry->dol_Type == DLT_DIRECTORY || entry->dol_Type == DLT_LATE ||
             entry->dol_Type == DLT_NONBINDING) && qrx_ci_cmp(name, "IPFS")) continue;
        if (qrx_volume_name_is_builtin(name) || qrx_volume_name_seen(name))''')
patch('#define QRX_MOUNTED_VOLUME_MAX 4', '#define QRX_MOUNTED_VOLUME_MAX 8')
patch('#include "qrx_icons.c"', 'static int qrx_file_visible_count(void);\n#include "qrx_icons.c"\n#include "ipfs-drive.c"')
patch('''struct QRXFileEntry {
    char name[108];
    LONG dir_type;
    LONG size;
    ULONG protection;
    UBYTE has_icon;
    UBYTE generated_icon;
    UBYTE icon_type;
    char default_tool[128];
};''','''struct QRXFileEntry {
    char name[108];
    LONG dir_type;
    LONG size;
    ULONG protection;
    UBYTE has_icon;
    UBYTE generated_icon;
    UBYTE icon_type;
    char default_tool[128];
    char ipfs_cid[96];
    UBYTE ipfs_pinned;
};''')
patch('''    qrx_draw_archive_menu(rp);
}''','''    qrx_draw_archive_menu(rp);
    qrx_ipfs_drive_draw(rp);
}''')
patch('''    if (cls == IDCMP_VANILLAKEY && g_rename_active) {''','''    if (cls == IDCMP_VANILLAKEY && qrx_ipfs_text_active()) {
        qrx_ipfs_text_key((int)code);
        redraw_filemanager();
        return;
    }

    if (cls == IDCMP_VANILLAKEY && g_rename_active) {''')
# The IPFS badge lives in the title bar, before the title-drag hit test.
patch('''    if (filemanager_close_hit(x, y)) { close_filemanager(); return; }
    if (filemanager_resize_hit(x, y)) { begin_file_gesture(x, y, 1); return; }
    if (filemanager_title_hit(x, y)) { begin_file_gesture(x, y, 0); return; }''','''    if (filemanager_close_hit(x, y)) { close_filemanager(); return; }
    if (filemanager_resize_hit(x, y)) { begin_file_gesture(x, y, 1); return; }
    if (qrx_ipfs_drive_click(x, y)) return;
    if (filemanager_title_hit(x, y)) { begin_file_gesture(x, y, 0); return; }''')

# Window frames, title bars and their gadgets use the screen's pens 0-7. The desktop loads its
# wallpaper palette from colour 0 on, so they all came out in the wallpaper's dark blue and the
# close, depth and zoom gadgets of AROS and Windows windows could not be seen. On a truecolor
# screen the wallpaper does not need those colours: give them back the AROS Workbench ones.
patch('''    if (!g_refresh_only) for (i = 0; i < QRX_COLORS; ++i) {
        SetRGB32(&s->ViewPort, (ULONG)i,
                 rgb32(qrx_palette[i][0]),
                 rgb32(qrx_palette[i][1]),
                 rgb32(qrx_palette[i][2]));
    }''','''    if (!g_refresh_only) for (i = 0; i < QRX_COLORS; ++i) {
        SetRGB32(&s->ViewPort, (ULONG)i,
                 rgb32(qrx_palette[i][0]),
                 rgb32(qrx_palette[i][1]),
                 rgb32(qrx_palette[i][2]));
    }
    if (!g_refresh_only && g_screen_depth > 8) {
        static const UBYTE wb[8][3] = { {0xAA,0xAA,0xAA}, {0x00,0x00,0x00}, {0xFF,0xFF,0xFF}, {0x66,0x88,0xBB},
                                        {0xEE,0x44,0x44}, {0x55,0xDD,0x55}, {0x00,0x44,0xDD}, {0xEE,0x99,0x00} };
        for (i = 0; i < 8; ++i) SetRGB32(&s->ViewPort, (ULONG)i, rgb32(wb[i][0]), rgb32(wb[i][1]), rgb32(wb[i][2]));
    }''')
# The terminal's close gadget only sent it behind the other windows, so it stayed on screen.
# Close hides it now (AROS HideWindow); TERM, the top menu and the shortcuts show it again.
patch('''            if (terminal_close_hit(mx, my)) { WindowToBack(g_terminal); return 1; }''','''            if (terminal_close_hit(mx, my)) { HideWindow(g_terminal); return 1; }''')
assert s.count('WindowToFront(g_terminal)')>=1
s=s.replace('WindowToFront(g_terminal)','ShowWindow(g_terminal,WINDOW_FRONTMOST);WindowToFront(g_terminal)')
# The shell (tools/armithlon/desktop/qrx_shell.c): taskbar with window previews, the home menu,
# the overview, wallpapers from pictures. The desktop window stays behind every other window.
patch('static int g_archive_menu = 0;','static int g_archive_menu = 0;\nstatic int qrx_shell_is_picture(const char *name);\nstatic int qrx_shell_set_wallpaper(const char *path);\nstatic void qrx_decor_apply(void);')
patch('''    return qrx_archive_kind(g_file_entries[index].name) != QRX_ARCH_NONE ? 2 : 4;''','''    if (qrx_shell_is_picture(g_file_entries[index].name)) return 2;
    return qrx_archive_kind(g_file_entries[index].name) != QRX_ARCH_NONE ? 2 : 4;''')
patch('''    if (index < 0 || index >= g_file_count) return "";
    if (qrx_archive_kind(g_file_entries[index].name) == QRX_ARCH_IMAGE)''','''    if (index < 0 || index >= g_file_count) return "";
    if (qrx_shell_is_picture(g_file_entries[index].name)) return row == 0 ? "Set as wallpaper" : "Cancel";
    if (qrx_archive_kind(g_file_entries[index].name) == QRX_ARCH_IMAGE)''')
patch('''    i = g_archive_index;
    g_archive_menu = 0; g_archive_index = -1;
''','''    i = g_archive_index;
    g_archive_menu = 0; g_archive_index = -1;
    if (qrx_shell_is_picture(g_file_entries[i].name)) {
        if (row == 0) {
            char full[FILE_PATH_LEN + 128];
            qrx_join_path(full, sizeof(full), g_files_path, g_file_entries[i].name);
            qrx_set_status(qrx_shell_set_wallpaper(full) ? "Wallpaper set." : "This picture cannot be read.");
        }
        redraw_filemanager();
        return;
    }
''')
patch('static int run_desktop(void) {','#include "qrx_shell.c"\n\nstatic int run_desktop(void) {')
patch('''        WA_Flags, (g_screen_borrowed ? 0 : WFLG_BACKDROP) |''','''        WA_Flags, WFLG_BACKDROP |''')
patch('''    if (!g_desktop) return 0;
    if (g_screen_borrowed) WindowToFront(g_desktop);''','''    if (!g_desktop) return 0;''')
patch('''    qrx_pointer_apply();

    while (running) {''','''    qrx_pointer_apply();
    qrx_shell_open();

    while (running) {''')
# One look for everything: Intuition's window decorator follows the desktop's look (qrx_decor_apply)
patch('''static void set_look(enum LookFeel look) {
    g_look = look;
    apply_look_palette();''','''static void set_look(enum LookFeel look) {
    g_look = look;
    qrx_decor_apply();
    apply_look_palette();''')
patch('''            g_look = look;
            snprintf(buf, sizeof(buf), "Look & Feel -> %s", look_name(g_look));''','''            g_look = look;
            qrx_decor_apply();
            snprintf(buf, sizeof(buf), "Look & Feel -> %s", look_name(g_look));''')
patch('''    qrx_pointer_apply();
    qrx_shell_open();
''','''    qrx_pointer_apply();
    qrx_shell_open();
    qrx_decor_apply();
''')
patch('''        wait_mask = term_sig | desk_sig | files_sig | (g_look_port ? 1UL << g_look_port->mp_SigBit : 0);
        signals = Wait(wait_mask);''','''        wait_mask = term_sig | desk_sig | files_sig | (g_look_port ? 1UL << g_look_port->mp_SigBit : 0) | qrx_shell_sigmask();
        signals = Wait(wait_mask);
        qrx_shell_handle(signals);''')
patch('''    save_preferences();
    qrx_look_port_close();''','''    qrx_shell_close();
    save_preferences();
    qrx_look_port_close();''')
# Guest tools: a new screen mode for the host window's size; the desktop leaves, the mode changes,
# the desktop comes back on the new Workbench screen.
patch('''            g_session_action == SESSION_WHDLOAD ||''','''            g_session_action == SESSION_WHDLOAD ||
            g_session_action == SESSION_RESCREEN ||''')
patch('''        action = g_session_action;
        qrx_close_runtime_screen();
''','''        action = g_session_action;
        qrx_close_runtime_screen();

        if (action == SESSION_RESCREEN) {
            qrx_shell_rescreen();
            continue;
        }
''')
# The floating AI button sat at the bottom right where the shell's taskbar (40 pixels) now covers
# half of it: it goes above the taskbar, drawing and click area alike.
patch('''static void qrx_draw_ai_float(struct RastPort *rp){WORD x=g_screen_width-54,y=g_screen_height-64;''','''static void qrx_draw_ai_float(struct RastPort *rp){WORD x=g_screen_width-54,y=g_screen_height-40-50;''')
patch('''static int qrx_ai_float_hit(WORD x,WORD y){WORD ax=g_screen_width-54,ay=g_screen_height-64;''','''static int qrx_ai_float_hit(WORD x,WORD y){WORD ax=g_screen_width-54,ay=g_screen_height-40-50;''')
# The AI assistant: Aura (llama.cpp, tools/llama) on QRX OS One 64 where it is installed in SYS:Aura,
# else QRXAI. Every place that started QRXAI (floating button, start menus, taskbar) asks qrx_ai_cmd().
patch('''static void qrx_draw_win_start_menu(struct RastPort *rp){''','''static const char *qrx_ai_cmd(void){BPTR l=Lock((STRPTR)"SYS:Aura/Aura",ACCESS_READ);if(l){UnLock(l);return "SYS:Aura/Aura";}return "QRX:C/QRXAI";}
static const char *qrx_ai_name(void){return qrx_ai_cmd()[0]=='S'?"Aura":"QRXAI";}
struct qrx_aura_msg{struct Message m;LONG cmd;};
static int qrx_aura_toggle(void){struct MsgPort*p,*r=CreateMsgPort();struct qrx_aura_msg am;if(!r)return 0;memset(&am,0,sizeof am);am.m.mn_ReplyPort=r;am.m.mn_Length=sizeof am;am.cmd=1;Forbid();p=FindPort((STRPTR)"AURA");if(p)PutMsg(p,&am.m);Permit();if(p){WaitPort(r);GetMsg(r);}DeleteMsgPort(r);return p!=NULL;}
static void qrx_draw_win_start_menu(struct RastPort *rp){''')
assert s.count('launch_native("QRX:C/QRXAI")')>=1
# A running Aura is only asked to come forward (or go back) through its public port "AURA"; started anew
# only when there is none (the program is large: loading it for every click would be slow).
s=s.replace('launch_native("QRX:C/QRXAI")','(qrx_aura_toggle()?0:launch_native(qrx_ai_cmd()))')
patch('''text_at(rp,PEN_TEXT,x-59,y+24,"QRXAI");}}''','''text_at(rp,PEN_TEXT,x-59,y+24,qrx_ai_name());}}''')
# The antivirus: ARES AV (ClamAV, tools/aresav) on QRX OS One 64 where it is installed in SYS:ARES, else the
# 32-bit ARESAntivirus. A running ARES AV (window or DAEMON with the engine loaded) is only asked through its
# public port "ARES" to show its window (struct ares_msg of tools/aresav/src/ares_port.h, ARES_CMD_SHOW);
# started anew only when there is none. Start menu ("ARES AV"), terminal ("ares", "antivirus").
patch('''static void qrx_draw_win_start_menu(struct RastPort *rp){''','''static const char *qrx_ares_cmd(void){BPTR l=Lock((STRPTR)"SYS:ARES/ARESAV",ACCESS_READ);if(l){UnLock(l);return "SYS:ARES/ARESAV";}return "QRX:C/ARESAntivirus";}
struct qrx_ares_msg{struct Message m;LONG cmd;LONG result;char path[512];char virus[128];};
static int qrx_ares_show(void){struct MsgPort*p,*r;struct qrx_ares_msg am;if(qrx_ares_cmd()[0]!='S')return 0;r=CreateMsgPort();if(!r)return 0;memset(&am,0,sizeof am);am.m.mn_ReplyPort=r;am.m.mn_Length=sizeof am;am.cmd=5;Forbid();p=FindPort((STRPTR)"ARES");if(p)PutMsg(p,&am.m);Permit();if(p){WaitPort(r);GetMsg(r);}DeleteMsgPort(r);return p!=NULL;}
static void qrx_draw_win_start_menu(struct RastPort *rp){''')
assert s.count('launch_native("QRX:C/ARESAntivirus")')==2
s=s.replace('launch_native("QRX:C/ARESAntivirus")','(qrx_ares_show()?0:launch_native(qrx_ares_cmd()))')
# The corner button is Aura's: the round badge of the AURA logo (tools/llama/aura/art), 48 px, drawn with
# cybergraphics; on screens of 8 bits or less the red button as before.
patch('''static void qrx_draw_ai_float(struct RastPort *rp){WORD x=g_screen_width-54,y=g_screen_height-40-50;''',
      '''#include "aura_badge.h"
static void qrx_draw_ai_float(struct RastPort *rp){WORD x=g_screen_width-54,y=g_screen_height-40-50;
if(qrx_icon_draw_argb(rp,(const uint32_t *)aura_badge_48,48,48,g_screen_width-60,g_screen_height-40-58,48,48)){if(g_ai_hover){fill(rp,PEN_PANEL,g_screen_width-130,y+8,g_screen_width-66,y+31);outline(rp,PEN_EDGE,g_screen_width-130,y+8,g_screen_width-66,y+31);text_at(rp,PEN_TEXT,g_screen_width-121,y+24,qrx_ai_name());}return;}''')
patch('''static int qrx_ai_float_hit(WORD x,WORD y){WORD ax=g_screen_width-54,ay=g_screen_height-40-50;return x>=ax&&x<=ax+38&&y>=ay&&y<=ay+38;''',
      '''static int qrx_ai_float_hit(WORD x,WORD y){WORD ax=g_screen_width-60,ay=g_screen_height-40-58;return x>=ax&&x<=ax+48&&y>=ay&&y<=ay+48;''')
# The top bar's date and time were drawn only when the desktop was redrawn, so they kept the time
# of the last redraw while the taskbar clock went on: the taskbar's clock is the one.
patch('''    qrx_draw_datetime(rp);
''','''''')
# Amiga disk images: .adf and .hdf mount through C:QRXMount (QRX OS One 64: fdsk.device, every
# partition of an RDB hardfile; tools/armithlon/aros-qrx/qrxmount) on double-click and from the context
# menu, as .iso/.dmg do through QRXMountImage
patch('''    if (qrx_ci_ends(name, ".iso") || qrx_ci_ends(name, ".dmg") ||
        qrx_ci_ends(name, ".img") || qrx_ci_ends(name, ".dsk"))
        return QRX_ARCH_IMAGE;''','''    if (qrx_ci_ends(name, ".iso") || qrx_ci_ends(name, ".dmg") ||
        qrx_ci_ends(name, ".img") || qrx_ci_ends(name, ".dsk") ||
        qrx_ci_ends(name, ".adf") || qrx_ci_ends(name, ".hdf"))
        return QRX_ARCH_IMAGE;''')
patch('''enum { QRX_IMAGE_NONE = 0, QRX_IMAGE_ISO, QRX_IMAGE_HFS };''',
      '''enum { QRX_IMAGE_NONE = 0, QRX_IMAGE_ISO, QRX_IMAGE_HFS, QRX_IMAGE_AMIGA };
static void redraw_desktop(void);   /* (the desktop shows the new volumes) */''')
patch('''    if (qrx_ci_ends(name, ".iso")) return QRX_IMAGE_ISO;''','''    if (qrx_ci_ends(name, ".iso")) return QRX_IMAGE_ISO;
    if (qrx_ci_ends(name, ".adf") || qrx_ci_ends(name, ".hdf")) return QRX_IMAGE_AMIGA;''')
patch('''    qrx_join_path(full, sizeof(full), g_files_path, e->name);
    device = qrx_image_device(e->name);
    snprintf(command, sizeof(command), "Mount %s >NIL:", device);''','''    qrx_join_path(full, sizeof(full), g_files_path, e->name);
    if (qrx_image_kind(e->name) == QRX_IMAGE_AMIGA) {
        /* QRXMount prints the new devices (DF8:, DH8:, the RDB's partitions) */
        snprintf(command, sizeof(command), "C:QRXMount \\"%s\\"", full);
        if (execute_capture(command)) {
            qrx_set_status("Amiga image mounted: its volumes are on the desktop and in QRX Drive.");
            redraw_desktop();
        }
        else
            qrx_set_status("Amiga image: QRXMount failed (see the terminal).");
        return;
    }
    device = qrx_image_device(e->name);
    snprintf(command, sizeof(command), "Mount %s >NIL:", device);''')
patch('''    device = qrx_image_device(e->name);
    snprintf(command, sizeof(command), "C:QRXMountImage %d --eject", qrx_image_unit(e->name));''','''    if (qrx_image_kind(e->name) == QRX_IMAGE_AMIGA) {
        char full[FILE_PATH_LEN + 128];
        qrx_join_path(full, sizeof(full), g_files_path, e->name);
        snprintf(command, sizeof(command), "C:QRXMount \\"%s\\" EJECT", full);
        qrx_set_status(execute_capture(command) ? "Amiga image ejected." : "Amiga image: not mounted.");
        redraw_desktop();
        return;
    }
    device = qrx_image_device(e->name);
    snprintf(command, sizeof(command), "C:QRXMountImage %d --eject", qrx_image_unit(e->name));''')
# QRX Terminal and QRX Drive are real Intuition windows: title bar, close, depth and size gadgets
# come from the window decorator and follow the look like every other window (themes/,
# aros-qrx/aros-5b5fd4c-qrx-intuition-decor-switch.patch). The drawing code keeps its coordinates:
# it paints a whole "virtual" window (its own 31 pixel title and 5 pixel frame included) into an
# off-screen bitmap, and only the content part goes into the window's inner (GZZ) layer. Mouse
# positions are turned into the same virtual coordinates; Intuition moves, sizes and closes.
def frame_windows(t):
 # layout sizes become the virtual window's (inner size plus the old frame); the saved
 # geometry, the gestures and SizeWindow() keep the real window's
 import re
 keep=('g_term_width','g_term_height','g_files_width','g_files_height','gesture','SizeWindow','target_w','target_h','width - g_files','height - g_files')
 out=[]
 for line in t.split('\n'):
  if not any(k in line for k in keep):
   line=re.sub(r'g_(terminal|files)->Width',lambda m:'QRX_VW(g_%s)'%m.group(1),line)
   line=re.sub(r'g_(terminal|files)->Height',lambda m:'QRX_VH(g_%s)'%m.group(1),line)
  out.append(line)
 return '\n'.join(out)
s=frame_windows(s)
patch('static struct Window *g_files = NULL;','''static struct Window *g_files = NULL;
/* the virtual window the drawing code sees: inner size plus the old 5/31/5/6 pixel frame */
#define QRX_VW(w) ((w)->GZZWidth + 10)
#define QRX_VH(w) ((w)->GZZHeight + 37)
#define QRX_VX(w, x) ((x) - (w)->BorderLeft + 5)
#define QRX_VY(w, y) ((y) - (w)->BorderTop + 31)
static struct QRXVirt { struct Window *win; struct BitMap *bm; WORD w, h; struct RastPort rp; } g_qrx_virt[2];
static struct RastPort *qrx_virt_begin(struct Window *win)
{
    struct QRXVirt *v = &g_qrx_virt[win == g_files ? 1 : 0];
    WORD w = QRX_VW(win), h = QRX_VH(win);
    if (v->bm && (v->win != win || v->w != w || v->h != h)) {
        WaitBlit(); FreeBitMap(v->bm); v->bm = NULL;
    }
    if (!v->bm) {
        v->bm = AllocBitMap(w, h, GetBitMapAttr(win->RPort->BitMap, BMA_DEPTH), BMF_CLEAR, win->RPort->BitMap);
        if (!v->bm) return win->RPort;
        v->win = win; v->w = w; v->h = h;
        InitRastPort(&v->rp);
        v->rp.BitMap = v->bm;
    }
    SetFont(&v->rp, win->RPort->Font);
    return &v->rp;
}
static void qrx_virt_end(struct Window *win, struct RastPort *rp, WORD top)
{
    if (!win || rp == win->RPort) return;
    if (top < 31) top = 31;
    if (QRX_VH(win) - 6 > top)
        BltBitMapRastPort(rp->BitMap, 5, top, win->RPort, 0, top - 31, QRX_VW(win) - 10, QRX_VH(win) - 6 - top, 0xc0);
}
static void qrx_virt_free(void)
{
    int i;
    for (i = 0; i < 2; i++) if (g_qrx_virt[i].bm) { WaitBlit(); FreeBitMap(g_qrx_virt[i].bm); g_qrx_virt[i].bm = NULL; }
}''')
# window flags: the decorator's frame instead of the self-drawn one
old_flags='''        WA_Flags, WFLG_ACTIVATE | WFLG_BORDERLESS | WFLG_SMART_REFRESH |
                  WFLG_RMBTRAP | WFLG_REPORTMOUSE,'''
assert s.count(old_flags)==2
def framed(title): return '''        WA_Title, (ULONG)"%s",
        WA_Flags, WFLG_ACTIVATE | WFLG_DRAGBAR | WFLG_DEPTHGADGET | WFLG_CLOSEGADGET |
                  WFLG_SIZEGADGET | WFLG_GIMMEZEROZERO | WFLG_SMART_REFRESH |
                  WFLG_RMBTRAP | WFLG_REPORTMOUSE,''' % title
i=s.index(old_flags); s=s[:i]+framed('QRX Drive')+s[i+len(old_flags):]
i=s.index(old_flags); s=s[:i]+framed('QRX Terminal')+s[i+len(old_flags):]
patch('''                  IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE | IDCMP_NEWSIZE | IDCMP_RAWKEY,''','''                  IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE | IDCMP_NEWSIZE | IDCMP_RAWKEY | IDCMP_CLOSEWINDOW,''')
patch('''                  IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE | IDCMP_NEWSIZE,
        TAG_DONE);
    if (!g_terminal) {''','''                  IDCMP_MOUSEBUTTONS | IDCMP_MOUSEMOVE | IDCMP_NEWSIZE | IDCMP_CLOSEWINDOW,
        TAG_DONE);
    if (!g_terminal) {''')
# the drawing goes through the virtual window
patch('''    rp = g_files->RPort;
    draw_filemanager_chrome(''','''    rp = qrx_virt_begin(g_files);
    draw_filemanager_chrome(''')
patch('''static void redraw_filemanager(void) {''','''static void redraw_filemanager_virtual(void);
static void redraw_filemanager(void) {
    redraw_filemanager_virtual();
    if (g_files) qrx_virt_end(g_files, &g_qrx_virt[1].rp, 31);
}
static void redraw_filemanager_virtual(void) {''')
patch('''if(!g_terminal)return;rp=g_terminal->RPort;''','''if(!g_terminal)return;rp=qrx_virt_begin(g_terminal);''')
patch('''static void redraw_terminal(void) {''','''static void redraw_terminal_virtual(void);
static void redraw_terminal(void) {
    redraw_terminal_virtual();
    if (g_terminal) qrx_virt_end(g_terminal, &g_qrx_virt[0].rp, 31);
}
static void redraw_terminal_virtual(void) {''')
patch('''    rp = g_terminal->RPort;
    y = QRX_VH(g_terminal) - 26;''','''    rp = qrx_virt_begin(g_terminal);
    y = QRX_VH(g_terminal) - 26;''')
patch('''    text_at(rp, PEN_ACCENT, 14, QRX_VH(g_terminal) - 15, prompt);
}''','''    text_at(rp, PEN_ACCENT, 14, QRX_VH(g_terminal) - 15, prompt);
    qrx_virt_end(g_terminal, rp, y);
}''')
# mouse positions in virtual coordinates; Intuition's gadgets close, move and size
patch('''    x = msg->MouseX;
    y = msg->MouseY;
    ReplyMsg((struct Message *)msg);

    if (cls == IDCMP_REFRESHWINDOW) {
        BeginRefresh(g_files);''','''    x = QRX_VX(g_files, msg->MouseX);
    y = QRX_VY(g_files, msg->MouseY);
    ReplyMsg((struct Message *)msg);

    if (cls == IDCMP_CLOSEWINDOW) { close_filemanager(); return; }
    if (cls == IDCMP_REFRESHWINDOW) {
        BeginRefresh(g_files);''')
patch('''    if (cls == IDCMP_NEWSIZE) {
        finish_file_gesture();
        return;
    }''','''    if (cls == IDCMP_NEWSIZE) {
        finish_file_gesture();
        redraw_filemanager();
        return;
    }''')
patch('''    mx = msg->MouseX;
    my = msg->MouseY;
    ReplyMsg((struct Message *)msg);

    if (cls == IDCMP_REFRESHWINDOW) {
        BeginRefresh(g_terminal);''','''    mx = QRX_VX(g_terminal, msg->MouseX);
    my = QRX_VY(g_terminal, msg->MouseY);
    ReplyMsg((struct Message *)msg);

    if (cls == IDCMP_CLOSEWINDOW) { HideWindow(g_terminal); return 1; }
    if (cls == IDCMP_REFRESHWINDOW) {
        BeginRefresh(g_terminal);''')
for fn in ('filemanager_close_hit','filemanager_resize_hit','filemanager_title_hit','terminal_close_hit','terminal_resize_hit','terminal_title_hit'):
 patch('static int %s(WORD x, WORD y) {'%fn,'static int %s(WORD x, WORD y) {\n    return 0; /* the window\'s own gadgets do this now */'%fn)
patch('''    qrx_shell_close();
    save_preferences();''','''    qrx_shell_close();
    qrx_virt_free();
    save_preferences();''')
# The old dock (TERM / FILES / AI / SETTINGS) of the QRX look is gone: the shell's taskbar replaces it and
# covers its place after the login; before it, during the account window and the login, it was all that
# showed of it and did nothing (the dialog is modal).
patch('''    fill(rp, PEN_PANEL, dock_x, dock_y, dock_x + 287, dock_y + 32);
    qrx_flat_frame(rp, dock_x, dock_y, dock_x + 287, dock_y + 32);
    qrx_flat_button(rp, dock_x + 16, dock_y + 8, dock_x + 62, dock_y + 24, PEN_ACCENT, 1);
    text_at(rp, PEN_BLACK, dock_x + 23, dock_y + 20, "TERM");
    qrx_flat_button(rp, dock_x + 72, dock_y + 8, dock_x + 118, dock_y + 24, PEN_BUTTON, 0);
    text_at(rp, PEN_TEXT, dock_x + 80, dock_y + 20, "FILES");
    qrx_flat_button(rp, dock_x + 128, dock_y + 8, dock_x + 174, dock_y + 24, PEN_BUTTON, 0);
    text_at(rp, PEN_TEXT, dock_x + 142, dock_y + 20, "AI");
    qrx_flat_button(rp, dock_x + 184, dock_y + 8, dock_x + 270, dock_y + 24, PEN_BUTTON, 0);
    text_at(rp, PEN_TEXT, dock_x + 194, dock_y + 20, "SETTINGS");
}''', '''    (void)dock_x; (void)dock_y;
}''')
# One top bar for every look (desktop/qrx_topbar.c): the brand opens the system menu, then the
# menus of the program window that was active last (or the desktop's own), a gear on the right opens
# the settings. The look buttons left the bar: the look is chosen in the settings (QRXDesktopPrefs).
patch('''static void draw_look_switcher(struct RastPort *rp) {
    static const char *labels[4] = {"QRX", "WIN", "MAC", "AMI"};
    int i;
    WORD x = 392;

    for (i = 0; i < 4; ++i) {
        enum LookFeel item = (enum LookFeel)i;
        UBYTE bg = (item == g_look) ? PEN_ACCENT : PEN_BUTTON;
        UBYTE fg = (item == g_look && g_look != LOOK_MACOS) ? PEN_BLACK : PEN_BAR_TEXT;
        qrx_flat_button(rp, x, 4, x + 54, 18, bg, item == g_look);
        text_at(rp, fg, x + 13, 15, labels[i]);
        x += 58;
    }
}''','''static void qrx_topbar_draw(struct RastPort *rp);
static int qrx_topbar_click(WORD x, WORD y);
static void draw_look_switcher(struct RastPort *rp) {
    qrx_topbar_draw(rp);
}''')
patch('''    draw_look_switcher(rp);
    text_at(rp, PEN_WHITE, 10, 17, "QRX OS One");''','''    draw_look_switcher(rp);''')
patch('''static int qrx_top_menu_click(WORD x,WORD y){if(y>22)return 0;''','''static int qrx_top_menu_click(WORD x,WORD y){return qrx_topbar_click(x,y);if(y>22)return 0;''')
# QRXDesktop is the Workbench (desktop/qrx_wbhandler.c); programs with an icon start through
# workbench.library, with their WBStartup message, ToolTypes and stack size
patch('struct Library *IconBase = NULL;','''struct Library *IconBase = NULL;
struct Library *WorkbenchBase = NULL;''')
patch('#include <proto/icon.h>\n','#include <proto/icon.h>\n#include <proto/wb.h>\n')
patch('''    if (profile.mode == RUNMODE_TAKEOVER)
        return qrx_schedule_takeover(command);

    return launch_native(command);''','''    if (profile.mode == RUNMODE_TAKEOVER)
        return qrx_schedule_takeover(command);

    if (WorkbenchBase && has_icon && !profile.args[0] &&
        (icon_type == WBTOOL || (icon_type == WBPROJECT && default_tool && *default_tool)) &&
        OpenWorkbenchObject((STRPTR)full, TAG_DONE))
        return 1;
    return launch_native(command);''')
# QRXDesktopPrefs chooses the look too: the message grew by the look (-1: unchanged)
patch('''        if (qrx_look_port_handle()) {
            redraw_desktop();
            save_preferences();
        }''','''        struct Message *look_msg;
        while ((look_msg = qrx_look_port_handle()) != NULL) {
            if (g_look_request >= 0 && g_look_request <= 3 && g_look_request != (int)g_look) {
                set_look((enum LookFeel)g_look_request);
            } else {
                qrx_decor_apply();
                redraw_desktop();
                save_preferences();
            }
            g_look_request = -1;
            ReplyMsg(look_msg);
        }''')
# The window theme chosen in QRX Settings (theme= in desktop.cfg; empty: the look's own), an
# imported AROS theme too (QRXDesktopPrefs.c, qrx_shell.c qrx_decor_apply)
patch('static int g_pointer = 1;','static int g_pointer = 1;\nstatic char g_theme[32];')
patch('''        } else if (!strncmp(buf, "pointer=", 8)) {
            g_pointer = atoi(buf + 8);''','''        } else if (!strncmp(buf, "pointer=", 8)) {
            g_pointer = atoi(buf + 8);
        } else if (!strncmp(buf, "theme=", 6)) {
            strncpy(g_theme, buf + 6, sizeof(g_theme) - 1);
            g_theme[sizeof(g_theme) - 1] = 0;''')
patch('''    snprintf(buf, sizeof(buf), "wallpaper=%s\\npointer=%d\\n", g_wallpaper, g_pointer);''',
      '''    snprintf(buf, sizeof(buf), "wallpaper=%s\\npointer=%d\\ntheme=%s\\n", g_wallpaper, g_pointer, g_theme);''')
# AMI look: its muted pen is the panel's grey, so the panel's heading did not show
patch('''text_at(rp,PEN_MUTED,x+10,y+17,"QRX APPS");''','''text_at(rp,g_look==LOOK_AMIGAOS?PEN_TEXT:PEN_MUTED,x+10,y+17,"QRX APPS");''')
(out/'qrx_desktop.armithlon.c').write_text(s)
shutil.copy(root/'tools/llama/aura/aura_badge.h',out/'aura_badge.h')
for f in ('qrx_icons.c','qrx_wicon.h','ipfs-drive.c','qrx_shell.c','qrx_topbar.c','qrx_wbhandler.c'):shutil.copy(extra/f,out/f)
(out/'ipfs-drive.c').write_text(frame_windows((out/'ipfs-drive.c').read_text()))
shutil.copy(root/'tools/qrxlocale/qrx_syslocale.h',out/'qrx_syslocale.h')   # ipfs-drive.c: English or German
# the wallpaper header first: both builds include it (on a fresh checkout the 64-bit one came first)
if not (out/'qrx_wallpaper.h').exists():
 generator=next((root/'qrx-os-one').glob('*/amiga-runtime-22.5.11/tests/desktop/gen-test-wallpaper.py'))
 subprocess.run([sys.executable,str(generator),str(out/'qrx_wallpaper.h')],check=True)
# QRX OS One 64: QRX_CC64 is the m68k64 compiler with the AROS 64 sysroot (cc64 of build-ec64.sh)
if os.environ.get('QRX_CC64'):
 subprocess.run([os.environ['QRX_CC64'],'-O2','-w','-Wno-incompatible-pointer-types','-Wno-int-conversion','-I'+str(out),str(out/'qrx_desktop.armithlon.c'),'-o',str(out/'QRXDesktop64')],check=True)
 # the settings the gear in the top bar opens (look, wallpaper, pointer)
 subprocess.run([os.environ['QRX_CC64'],'-O2','-w',str(extra/'QRXDesktopPrefs.c'),'-o',str(out/'QRXDesktopPrefs64')],check=True)
sdk=root/'.build/qrx-sdk/bin'
subprocess.run([str(sdk/'aros-gcc'),'-O2','-m68040','-fno-pic','-fno-PIC','-Wno-error=incompatible-pointer-types','-I'+str(out),str(out/'qrx_desktop.armithlon.c'),'-o',str(out/'QRXDesktop')],check=True)
subprocess.run([str(sdk/'elf2hunk'),str(out/'QRXDesktop'),str(out/'QRXDesktop.hunk')],check=True)
subprocess.run([str(sdk/'aros-gcc'),'-O2','-m68040','-fno-pic','-fno-PIC',str(extra/'QRXDesktopPrefs.c'),'-o',str(out/'QRXDesktopPrefs')],check=True)
subprocess.run([str(sdk/'elf2hunk'),str(out/'QRXDesktopPrefs'),str(out/'QRXDesktopPrefs.hunk')],check=True)
# Wallpapers and design icons, into the system tree when there is one
system=root/'.build/bundle/SystemFull/QRX'
if system.is_dir() and sys.platform=='darwin':
 subprocess.run(['swiftc','-O',str(extra/'gen-assets.swift'),'-o',str(out/'gen-assets')],check=True)
 subprocess.run([str(out/'gen-assets'),str(system)],check=True)
elif system.is_dir():
 # Linux: the Python port draws the same designs (Inter instead of Avenir Next)
 subprocess.run([sys.executable,str(extra/'gen-assets.py'),str(system)],check=True)
 # Install both into the tree ARMithlon.app actually launches.
 shutil.copy(out/'QRXDesktop.hunk',system/'C/QRXDesktop')
 shutil.copy(out/'QRXDesktopPrefs.hunk',system/'C/QRXDesktopPrefs')
