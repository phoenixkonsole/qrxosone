#!/usr/bin/env python3
"""Rebuild shipped QRX applications with their shared, matching theme."""
from pathlib import Path
import os
import shutil
import subprocess
root=Path(__file__).resolve().parents[2]
orig=next((root/'qrx-os-one').glob('*/diagnostics-v6.6/tools/qrx_unified_apps.c'))
out=root/'.build/qrx-apps';out.mkdir(parents=True,exist_ok=True)
sdk=root/'.build/qrx-sdk/bin'
# The settings panel opens the desktop's own look settings, IPFS, and Wi-Fi and Bluetooth of the
# Raspberry Pi appliance (C:QRXWireless; elsewhere it says that the host has them).
text=orig.read_text()
old='''btn(r,242,168,205,"SYSTEM / BOOT");wrap(r,3,20,225,'''
new='''btn(r,242,168,205,"SYSTEM / BOOT");btn(r,20,204,427,"DESKTOP LOOK: WALLPAPER AND POINTER");btn(r,20,240,205,"IPFS: NETZ UND PINS");btn(r,242,240,205,"WI-FI & BLUETOOTH");wrap(r,3,20,278,'''
assert text.count(old)==1
text=text.replace(old,new)
old='''else if(y>=168&&y<=189)c=x<230?"SYS:Prefs/Locale":"SYS:Prefs/Boot";if(c)'''
new='''else if(y>=168&&y<=189)c=x<230?"SYS:Prefs/Locale":"SYS:Prefs/Boot";else if(y>=204&&y<=225)c="SYS:QRX/C/QRXDesktopPrefs";else if(y>=240&&y<=261)c=x<230?"SYS:QRX/C/QRXIPFSPrefs":"C:QRXWireless";if(c)'''
assert text.count(old)==1
text=text.replace(old,new)
# The apps are real Intuition windows like every other: title bar, close, depth, zoom and size
# gadgets come from the window decorator and follow the desktop's look (QRX, WIN, MAC, AMI = bare
# Intuition). The drawing code keeps its coordinates: it paints the whole old window (its own
# 30 pixel chrome included) into an off-screen bitmap, and the part below the chrome goes into
# the window's inner (GIMMEZEROZERO) layer. Each app gets a GadTools menu (Project: Open, Save,
# Quit), which QRXDesktop shows in its top bar while the app is active.
def rep(old,new,count=1):
 global text
 assert text.count(old)==count,(old,text.count(old))
 text=text.replace(old,new)
rep('#include "qrx_theme.h"\n','#include "qrx_theme.h"\n#include <libraries/gadtools.h>\n#include <proto/gadtools.h>\n#include <graphics/gfx.h>\n')
rep('static void draw(struct Window*w){','static void draw_v(struct Window*w){',7)
rep('int main(void){',r"""#define QRX_VTOP 30
static struct BitMap*qv_bm;static WORD qv_w,qv_h;static struct RastPort qv_rp;static struct Window qv;
/* the app draws its old whole window; the window shows the part below the old chrome */
static void draw(struct Window*w){WORD vw=w->GZZWidth,vh=w->GZZHeight+QRX_VTOP;
 if(qv_bm&&(qv_w!=vw||qv_h!=vh)){WaitBlit();FreeBitMap(qv_bm);qv_bm=0;}
 if(!qv_bm){qv_bm=AllocBitMap(vw,vh,GetBitMapAttr(w->RPort->BitMap,BMA_DEPTH),BMF_CLEAR,w->RPort->BitMap);if(!qv_bm)return;qv_w=vw;qv_h=vh;InitRastPort(&qv_rp);qv_rp.BitMap=qv_bm;}
 SetFont(&qv_rp,w->RPort->Font);qv=*w;qv.RPort=&qv_rp;qv.Width=vw;qv.Height=vh;draw_v(&qv);
 BltBitMapRastPort(qv_bm,0,QRX_VTOP,w->RPort,0,0,vw,vh-QRX_VTOP,0xC0);}
static void qv_free(void){if(qv_bm){WaitBlit();FreeBitMap(qv_bm);qv_bm=0;}}
struct Library*GadToolsBase=0;static struct Menu*qm;static APTR qvi;
static struct NewMenu qnm[]={{NM_TITLE,(STRPTR)"Project",0,0,0,0},
#if defined(APP_WRITER)||defined(APP_SHEET)||defined(APP_PRESENTER)
{NM_ITEM,(STRPTR)"Open...",(STRPTR)"O",0,0,0},{NM_ITEM,(STRPTR)"Save...",(STRPTR)"S",0,0,0},{NM_ITEM,NM_BARLABEL,0,0,0,0},
#endif
{NM_ITEM,(STRPTR)"Quit",(STRPTR)"Q",0,0,0},{NM_END,0,0,0,0,0}};
static void qrx_menus(struct Window*w){GadToolsBase=OpenLibrary((STRPTR)"gadtools.library",39);if(!GadToolsBase)return;qvi=GetVisualInfoA(w->WScreen,0);qm=CreateMenusA(qnm,0);if(qm&&qvi&&LayoutMenus(qm,qvi,GTMN_NewLookMenus,TRUE,TAG_DONE))SetMenuStrip(w,qm);}
static void qrx_menus_free(struct Window*w){if(w&&qm)ClearMenuStrip(w);if(qm)FreeMenus(qm);if(qvi)FreeVisualInfo(qvi);if(GadToolsBase)CloseLibrary(GadToolsBase);qm=0;qvi=0;GadToolsBase=0;}
static void qrx_menu_pick(struct Window*w,UWORD code,int*run){while(code!=MENUNULL&&qm){struct MenuItem*it=ItemAddress(qm,code);int i=ITEMNUM(code);
#if defined(APP_WRITER)||defined(APP_SHEET)||defined(APP_PRESENTER)
if(i==0)click(w,20,40);else if(i==1)click(w,70,40);else if(i==3)*run=0;
#else
if(i==0)*run=0;
#endif
code=it?it->NextSelect:MENUNULL;}}
int main(void){""")
rep('WA_PubScreen,(ULONG)s','WA_PubScreen,(IPTR)s')
rep('WA_Flags,WFLG_ACTIVATE|WFLG_BORDERLESS|WFLG_SMART_REFRESH|WFLG_RMBTRAP|WFLG_REPORTMOUSE,WA_IDCMP,IDCMP_REFRESHWINDOW|IDCMP_MOUSEBUTTONS|IDCMP_MOUSEMOVE|IDCMP_VANILLAKEY|IDCMP_NEWSIZE|IDCMP_INTUITICKS,',
    'WA_Title,(IPTR)TITLE,WA_Flags,WFLG_ACTIVATE|WFLG_DRAGBAR|WFLG_DEPTHGADGET|WFLG_CLOSEGADGET|WFLG_SIZEGADGET|WFLG_GIMMEZEROZERO|WFLG_SMART_REFRESH|WFLG_REPORTMOUSE|WFLG_NEWLOOKMENUS,WA_IDCMP,IDCMP_REFRESHWINDOW|IDCMP_MOUSEBUTTONS|IDCMP_MOUSEMOVE|IDCMP_VANILLAKEY|IDCMP_NEWSIZE|IDCMP_CLOSEWINDOW|IDCMP_MENUPICK,')
rep('if(!w)goto out;draw(w);','if(!w)goto out;qrx_menus(w);draw(w);')
rep('WORD x=m->MouseX,y=m->MouseY;','WORD x=m->MouseX-w->BorderLeft,y=m->MouseY-w->BorderTop+QRX_VTOP;')
rep('else if(c==IDCMP_INTUITICKS){WORD mx=w->MouseX,my=w->MouseY;if(my>=34&&my<=56)qrx_theme_tooltip(w,mx+10,my+12,"Toolbar action - click to activate");}',
    'else if(c==IDCMP_CLOSEWINDOW)run=0;else if(c==IDCMP_MENUPICK){qrx_menu_pick(w,k,&run);if(run)draw(w);}')
rep('out:if(w)CloseWindow(w);','out:qrx_menus_free(w);if(w)CloseWindow(w);qv_free();')
src=out/'qrx_unified_apps.c'
src.write_text(text)
for h in orig.parent.glob('*.h'):
 (out/h.name).write_bytes(h.read_bytes())
# QRX OS One 64 (QRX_CC64: the m68k64 clang with the AROS 64 sysroot): <App>64, for C: of the
# 64-bit system (build-qrxos64.sh QRX64_EXTRA_C, installed as <App>)
if os.environ.get('QRX_CC64'):
 for app,flag in [('QRXWelcome','WELCOME'),('QRXWriter','WRITER'),('QRXSpreadsheet','SHEET'),('QRXPresenter','PRESENTER'),('QRXHardware','HARDWARE'),('QRXSettings','SETTINGS')]:
  subprocess.run([os.environ['QRX_CC64'],'-O2','-w','-DAPP_'+flag,'-I'+str(out),str(src),'-o',str(out/(app+'64'))],check=True)
for app,flag in [('QRXWelcome','WELCOME'),('QRXWriter','WRITER'),('QRXSpreadsheet','SHEET'),('QRXPresenter','PRESENTER'),('QRXHardware','HARDWARE'),('QRXSettings','SETTINGS')]:
 subprocess.run([str(sdk/'aros-gcc'),'-O2','-m68040','-fno-pic','-fno-PIC','-DAPP_'+flag,str(src),'-o',str(out/(app+'.elf'))],check=True)
 subprocess.run([str(sdk/'elf2hunk'),str(out/(app+'.elf')),str(out/app)],check=True)
# IPFS settings is a separate native panel; it reads the P2P status file and
# writes the auto-fetch switch consumed by QRXIPFSD at its next start.
subprocess.run([str(sdk/'aros-gcc'),'-O2','-m68040','-fno-pic','-fno-PIC',str(root/'tools/armithlon/desktop/QRXIPFSPrefs.c'),'-o',str(out/'QRXIPFSPrefs.elf')],check=True)
subprocess.run([str(sdk/'elf2hunk'),str(out/'QRXIPFSPrefs.elf'),str(out/'QRXIPFSPrefs')],check=True)
system=root/'.build/bundle/SystemFull/QRX/C'
if system.is_dir():
 shutil.copy(out/'QRXSettings',system/'QRXSettings')
 shutil.copy(out/'QRXIPFSPrefs',system/'QRXIPFSPrefs')
