/* qd_menu.c: the Carbon Menu Manager, enough for programs that build their menus in code
 * (CreateNewMenu, InsertMenuItemTextWithCFString, SetMenuItemData ...): menus keep their items with
 * command IDs, key equivalents and state, so that Cmd-key equivalents reach the program as
 * kEventCommandProcess and the menu bar can be drawn and used (qd_gl.c).
 * Free reimplementation from the public Carbon API documentation. */
#include "qd.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define A(i) qd_arg(q, i)
#define RET(v) qd_ret(q, (uint32_t)(v))
#define noErr 0
#define paramErr (-50)
static inline uint8_t qd_r8(qd_t *q, uint32_t a) { return q->mem[a]; }
static inline void qd_w8(qd_t *q, uint32_t a, uint8_t v) { q->mem[a] = v; }
#define menuItemNotFoundErr (-5620)
#define menuNotFoundErr (-5623)
#define MENU_MAGIC 0x514D4E55u        /* 'QMNU' at the start of a MenuRef */

#define MAX_MENUS 256
#define MAX_ITEMS 96
typedef struct {
    char text[96];                    /* UTF-8; "-" is a separator */
    uint32_t cmd, attr, refcon, submenu;
    uint16_t key;                     /* the key equivalent (character), 0 = none */
    uint8_t mods;                     /* kMenuShiftModifier 1, Option 2, Control 4, NoCommand 8 */
    uint8_t enabled, mark;
} item_t;
typedef struct {
    uint32_t ref;
    int16_t id;
    uint8_t in_bar, enabled;
    char title[64];
    int n;
    item_t it[MAX_ITEMS];
} menu_t;
static menu_t *menus[MAX_MENUS];
static int nmenus;
static uint32_t bar[32];              /* the menu bar, left to right */
static int nbar;

static int trace(void) { static int t = -1; if (t < 0) t = getenv("QRX_DARWIN_TRACE_MENU") != NULL; return t; }

static menu_t *find(qd_t *q, uint32_t ref)
{
    if (ref < 0x1000 || ref > 0xFFFFFFF0u || qd_r32(q, ref) != MENU_MAGIC) return NULL;
    uint32_t k = qd_r32(q, ref + 4);
    return k < (uint32_t)nmenus && menus[k] && menus[k]->ref == ref ? menus[k] : NULL;
}
static menu_t *find_id(int16_t id)
{
    for (int i = 0; i < nmenus; i++)
        if (menus[i] && menus[i]->id == id) return menus[i];
    return NULL;
}
static menu_t *create(qd_t *q, int16_t id)
{
    if (nmenus >= MAX_MENUS) return NULL;
    menu_t *m = calloc(1, sizeof *m);
    m->ref = qd_malloc(q, 16);
    memset(qd_ptr(q, m->ref), 0, 16);
    qd_w32(q, m->ref, MENU_MAGIC);
    qd_w32(q, m->ref + 4, (uint32_t)nmenus);
    qd_w16(q, m->ref + 8, (uint16_t)id);
    m->id = id;
    m->enabled = 1;
    menus[nmenus++] = m;
    return m;
}
static item_t *item(menu_t *m, uint32_t idx) { return m && idx >= 1 && (int)idx <= m->n ? &m->it[idx - 1] : NULL; }
static void cfcopy(qd_t *q, char *dst, size_t n, uint32_t s)
{
    const char *c = s ? qd_cf_cstr(q, s) : NULL;
    snprintf(dst, n, "%s", c ? c : "");
}
static void pcopy(qd_t *q, char *dst, size_t n, uint32_t p)
{
    if (!p) { dst[0] = 0; return; }
    size_t l = qd_r8(q, p);
    if (l >= n) l = n - 1;
    memcpy(dst, qd_ptr(q, p + 1), l);
    dst[l] = 0;
}
static item_t *insert(menu_t *m, int after)
{
    if (!m || m->n >= MAX_ITEMS) return NULL;
    if (after < 0 || after > m->n) after = m->n;
    memmove(&m->it[after + 1], &m->it[after], sizeof(item_t) * (size_t)(m->n - after));
    m->n++;
    item_t *it = &m->it[after];
    memset(it, 0, sizeof *it);
    it->enabled = 1;
    return it;
}

/* CreateNewMenu(MenuID, MenuAttributes, MenuRef *) */
static void f_CreateNewMenu(qd_t *q)
{
    menu_t *m = create(q, (int16_t)A(0));
    if (A(2)) qd_w32(q, A(2), m ? m->ref : 0);
    RET(m ? noErr : -108);
}
/* NewMenu(MenuID, ConstStr255Param title) */
static void f_NewMenu(qd_t *q)
{
    menu_t *m = create(q, (int16_t)A(0));
    if (m) pcopy(q, m->title, sizeof m->title, A(1));
    RET(m ? m->ref : 0);
}
static void f_DisposeMenu(qd_t *q)
{
    menu_t *m = find(q, A(0));
    if (!m) return;
    for (int i = 0; i < nbar; i++)
        if (bar[i] == m->ref) { memmove(bar + i, bar + i + 1, sizeof *bar * (size_t)(--nbar - i)); break; }
    qd_w32(q, m->ref, 0);
    menus[qd_r32(q, m->ref + 4)] = NULL;
    free(m);
}
static void f_GetMenuID(qd_t *q) { menu_t *m = find(q, A(0)); RET(m ? (uint32_t)(int32_t)m->id : 0); }
static void f_SetMenuID(qd_t *q) { menu_t *m = find(q, A(0)); if (m) m->id = (int16_t)A(1); }
static void f_SetMenuTitleWithCFString(qd_t *q)
{
    menu_t *m = find(q, A(0));
    if (m) cfcopy(q, m->title, sizeof m->title, A(1));
    if (m && trace()) fprintf(stderr, "qrx-darwin: menu %d title \"%s\"\n", m->id, m->title);
    RET(m ? noErr : paramErr);
}
static void f_SetMenuTitle(qd_t *q) { menu_t *m = find(q, A(0)); if (m) pcopy(q, m->title, sizeof m->title, A(1)); }
static void f_CopyMenuTitleAsCFString(qd_t *q)
{
    menu_t *m = find(q, A(0));
    if (A(1)) qd_w32(q, A(1), qd_cf_string(q, m ? m->title : ""));
    RET(m ? noErr : paramErr);
}
/* InsertMenu(MenuRef, MenuID beforeID): 0 appends to the bar, -1 (hierarchical) keeps it out of it */
static void f_InsertMenu(qd_t *q)
{
    menu_t *m = find(q, A(0));
    int16_t before = (int16_t)A(1);
    if (!m || before == -1 || m->in_bar || nbar >= 32) return;
    int at = nbar;
    for (int i = 0; i < nbar; i++)
        if (before && find(q, bar[i]) && find(q, bar[i])->id == before) { at = i; break; }
    memmove(bar + at + 1, bar + at, sizeof *bar * (size_t)(nbar - at));
    bar[at] = m->ref;
    nbar++;
    m->in_bar = 1;
    if (trace()) fprintf(stderr, "qrx-darwin: menu %d \"%s\" into the menu bar at %d\n", m->id, m->title, at);
}
static void f_DeleteMenu(qd_t *q)
{
    for (int i = 0; i < nbar; i++) {
        menu_t *m = find(q, bar[i]);
        if (m && m->id == (int16_t)A(0)) {
            m->in_bar = 0;
            memmove(bar + i, bar + i + 1, sizeof *bar * (size_t)(--nbar - i));
            return;
        }
    }
}
static void f_ClearMenuBar(qd_t *q)
{
    for (int i = 0; i < nbar; i++) { menu_t *m = find(q, bar[i]); if (m) m->in_bar = 0; }
    nbar = 0;
}
static void f_GetMenuHandle(qd_t *q) { menu_t *m = find_id((int16_t)A(0)); RET(m ? m->ref : 0); }
static void f_GetMenuRef(qd_t *q) { f_GetMenuHandle(q); }
static void f_CountMenuItems(qd_t *q) { menu_t *m = find(q, A(0)); RET(m ? (uint32_t)m->n : 0); }

/* AppendMenuItemTextWithCFString(menu, text, attributes, commandID, MenuItemIndex *out) */
static void f_AppendMenuItemTextWithCFString(qd_t *q)
{
    menu_t *m = find(q, A(0));
    item_t *it = insert(m, -1);
    if (!it) { RET(paramErr); return; }
    cfcopy(q, it->text, sizeof it->text, A(1));
    it->attr = A(2);
    it->cmd = A(3);
    if (it->attr & 0x40) snprintf(it->text, sizeof it->text, "-");   /* kMenuItemAttrSeparator */
    if (A(4)) qd_w16(q, A(4), (uint16_t)m->n);
    RET(noErr);
}
/* InsertMenuItemTextWithCFString(menu, text, MenuItemIndex after, attributes, commandID) */
static void f_InsertMenuItemTextWithCFString(qd_t *q)
{
    menu_t *m = find(q, A(0));
    item_t *it = insert(m, (int)(uint16_t)A(2));
    if (!it) { RET(paramErr); return; }
    cfcopy(q, it->text, sizeof it->text, A(1));
    it->attr = A(3);
    it->cmd = A(4);
    if (it->attr & 0x40) snprintf(it->text, sizeof it->text, "-");
    if (trace()) fprintf(stderr, "qrx-darwin: menu %d item %d \"%s\" cmd '%.4s'\n", m->id, (int)(uint16_t)A(2) + 1, it->text,
                         (char *)&(uint32_t){ __builtin_bswap32(it->cmd) });
    RET(noErr);
}
/* AppendMenu / InsertMenuItem(menu, Str255 with metacharacters [, after]) */
static void append_classic(qd_t *q, menu_t *m, uint32_t p, int after)
{
    char s[256];
    pcopy(q, s, sizeof s, p);
    for (char *tok = strtok(s, ";\r"); tok; tok = strtok(NULL, ";\r")) {
        item_t *it = insert(m, after < 0 ? -1 : after++);
        if (!it) return;
        char *o = it->text;
        for (char *c = tok; *c && o < it->text + sizeof it->text - 1; c++) {
            if (*c == '/' && c[1]) it->key = (uint16_t)toupper((unsigned char)*++c);
            else if (*c == '(' && c == tok) it->enabled = 0;
            else if ((*c == '!' || *c == '^' || *c == '<') && c[1]) c++;
            else *o++ = *c;
        }
        *o = 0;
        if (it->text[0] == '-' || !strcmp(it->text, "(-")) snprintf(it->text, sizeof it->text, "-");
    }
}
static void f_AppendMenu(qd_t *q) { menu_t *m = find(q, A(0)); if (m) append_classic(q, m, A(1), -1); }
static void f_InsertMenuItem(qd_t *q) { menu_t *m = find(q, A(0)); if (m) append_classic(q, m, A(1), (int)(int16_t)A(2)); }
static void f_DeleteMenuItem(qd_t *q)
{
    menu_t *m = find(q, A(0));
    uint32_t i = (uint16_t)A(1);
    if (!item(m, i)) return;
    memmove(&m->it[i - 1], &m->it[i], sizeof(item_t) * (size_t)(m->n - (int)i));
    m->n--;
}
static void f_DeleteMenuItems(qd_t *q)
{
    menu_t *m = find(q, A(0));
    uint32_t first = (uint16_t)A(1), n = A(2);
    if (!item(m, first)) { RET(menuItemNotFoundErr); return; }
    if (first - 1 + n > (uint32_t)m->n) n = (uint32_t)m->n - (first - 1);
    memmove(&m->it[first - 1], &m->it[first - 1 + n], sizeof(item_t) * (size_t)(m->n - (int)(first - 1 + n)));
    m->n -= (int)n;
    RET(noErr);
}

/* an item by index, or by command ID (the first such item in the menu or its submenus) */
static item_t *by_cmd(qd_t *q, menu_t *m, uint32_t cmd, int nth, menu_t **om, int *oi, int depth)
{
    if (!m || depth > 8) return NULL;
    for (int i = 0; i < m->n; i++) {
        if (m->it[i].cmd == cmd && --nth <= 0) { if (om) *om = m; if (oi) *oi = i + 1; return &m->it[i]; }
        if (m->it[i].submenu) {
            item_t *r = by_cmd(q, find(q, m->it[i].submenu), cmd, nth, om, oi, depth + 1);
            if (r) return r;
        }
    }
    return NULL;
}
static item_t *by_cmd_any(qd_t *q, uint32_t menu, uint32_t cmd, int nth, menu_t **om, int *oi)
{
    if (menu) return by_cmd(q, find(q, menu), cmd, nth, om, oi, 0);
    for (int b = 0; b < nbar; b++) {
        item_t *r = by_cmd(q, find(q, bar[b]), cmd, nth, om, oi, 0);
        if (r) return r;
    }
    return NULL;
}

/* MenuItemDataRec (mac68k alignment, packed to 2): whichData (UInt64) 0, text 8, mark 12, cmdKey 14,
 * cmdKeyGlyph 16, cmdKeyModifiers 20, style 24, enabled 25, iconEnabled 26, iconID 28, iconType 32,
 * iconHandle 36, cmdID 40, encoding 44, submenuID 48, submenuHandle 50, fontID 54, refcon 58, attr 62,
 * cfText 66, properties 70, indent 74, cmdVirtualKey 78 */
enum { MD_TEXT = 1, MD_MARK = 2, MD_KEY = 4, MD_MODS = 0x10, MD_ENABLED = 0x40, MD_CMD = 0x400, MD_SUBID = 0x1000,
       MD_SUB = 0x2000, MD_REFCON = 0x8000, MD_ATTR = 0x10000, MD_CFTEXT = 0x20000 };
static item_t *lookup_item(qd_t *q, uint32_t menu, uint32_t idx, int is_cmd, menu_t **om)
{
    if (is_cmd) { int oi; return by_cmd_any(q, menu, idx, 1, om, &oi); }
    menu_t *m = find(q, menu);
    if (om) *om = m;
    return item(m, (uint16_t)idx);
}
/* SetMenuItemData(menu, MenuItemID, Boolean isCommandID, const MenuItemDataRec *) */
static void f_SetMenuItemData(qd_t *q)
{
    menu_t *m;
    item_t *it = lookup_item(q, A(0), A(1), (uint8_t)A(2), &m);
    uint32_t d = A(3);
    if (!it || !d) { RET(menuItemNotFoundErr); return; }
    uint32_t w = qd_r32(q, d + 4);
    if (w & MD_TEXT) pcopy(q, it->text, sizeof it->text, qd_r32(q, d + 8));
    if (w & MD_CFTEXT) cfcopy(q, it->text, sizeof it->text, qd_r32(q, d + 66));
    if (w & MD_MARK) it->mark = (uint8_t)qd_r16(q, d + 12);
    if (w & MD_KEY) it->key = (uint16_t)toupper(qd_r16(q, d + 14) & 0xFF);
    if (w & MD_MODS) it->mods = (uint8_t)qd_r32(q, d + 20);
    if (w & MD_ENABLED) it->enabled = qd_r8(q, d + 25) != 0;
    if (w & MD_CMD) it->cmd = qd_r32(q, d + 40);
    if (w & MD_SUB) it->submenu = qd_r32(q, d + 50);
    if (w & MD_SUBID) { menu_t *s = find_id((int16_t)qd_r16(q, d + 48)); if (s) it->submenu = s->ref; }
    if (w & MD_REFCON) it->refcon = qd_r32(q, d + 58);
    if (w & MD_ATTR) it->attr = qd_r32(q, d + 62);
    if (trace())
        fprintf(stderr, "qrx-darwin: menu %d item data %08x: \"%s\" cmd '%.4s' key %c mods %x enabled %d sub %08x\n",
                m ? m->id : 0, w, it->text, (char *)&(uint32_t){ __builtin_bswap32(it->cmd) }, it->key ? it->key : '-', it->mods,
                it->enabled, it->submenu);
    RET(noErr);
}
static void f_CopyMenuItemData(qd_t *q)
{
    menu_t *m;
    item_t *it = lookup_item(q, A(0), A(1), (uint8_t)A(2), &m);
    uint32_t d = A(3);
    if (!it || !d) { RET(menuItemNotFoundErr); return; }
    uint32_t w = qd_r32(q, d + 4);
    if (w & MD_CFTEXT) qd_w32(q, d + 66, qd_cf_string(q, it->text));
    if (w & MD_MARK) qd_w16(q, d + 12, it->mark);
    if (w & MD_KEY) qd_w16(q, d + 14, it->key);
    if (w & MD_MODS) qd_w32(q, d + 20, it->mods);
    if (w & MD_ENABLED) qd_w8(q, d + 25, it->enabled);
    if (w & MD_CMD) qd_w32(q, d + 40, it->cmd);
    if (w & MD_SUB) qd_w32(q, d + 50, it->submenu);
    if (w & MD_REFCON) qd_w32(q, d + 58, it->refcon);
    if (w & MD_ATTR) qd_w32(q, d + 62, it->attr);
    RET(noErr);
}
static void f_GetMenuItemCommandID(qd_t *q)
{
    item_t *it = item(find(q, A(0)), (uint16_t)A(1));
    if (A(2)) qd_w32(q, A(2), it ? it->cmd : 0);
    RET(it ? noErr : menuItemNotFoundErr);
}
static void f_SetMenuItemCommandID(qd_t *q) { item_t *it = item(find(q, A(0)), (uint16_t)A(1)); if (it) it->cmd = A(2); RET(it ? noErr : menuItemNotFoundErr); }
/* SetMenuItemCommandKey(menu, item, Boolean virtualKey, UInt16 key) */
static void f_SetMenuItemCommandKey(qd_t *q)
{
    item_t *it = item(find(q, A(0)), (uint16_t)A(1));
    if (it && !(uint8_t)A(2)) it->key = (uint16_t)toupper((uint16_t)A(3) & 0xFF);
    RET(it ? noErr : menuItemNotFoundErr);
}
static void f_GetMenuItemCommandKey(qd_t *q)
{
    item_t *it = item(find(q, A(0)), (uint16_t)A(1));
    if (A(3)) qd_w16(q, A(3), it ? it->key : 0);
    RET(it ? noErr : menuItemNotFoundErr);
}
static void f_SetItemCmd(qd_t *q) { item_t *it = item(find(q, A(0)), (uint16_t)A(1)); if (it) it->key = (uint16_t)toupper((uint8_t)A(2)); }
static void f_SetMenuItemModifiers(qd_t *q) { item_t *it = item(find(q, A(0)), (uint16_t)A(1)); if (it) it->mods = (uint8_t)A(2); RET(it ? noErr : menuItemNotFoundErr); }
static void f_GetMenuItemModifiers(qd_t *q)
{
    item_t *it = item(find(q, A(0)), (uint16_t)A(1));
    if (A(2)) qd_w8(q, A(2), it ? it->mods : 0);
    RET(it ? noErr : menuItemNotFoundErr);
}
static void f_SetMenuItemHierarchicalMenu(qd_t *q) { item_t *it = item(find(q, A(0)), (uint16_t)A(1)); if (it) it->submenu = A(2); RET(it ? noErr : menuItemNotFoundErr); }
static void f_GetMenuItemHierarchicalMenu(qd_t *q)
{
    item_t *it = item(find(q, A(0)), (uint16_t)A(1));
    if (A(2)) qd_w32(q, A(2), it ? it->submenu : 0);
    RET(it ? noErr : menuItemNotFoundErr);
}
static void f_SetMenuItemTextWithCFString(qd_t *q) { item_t *it = item(find(q, A(0)), (uint16_t)A(1)); if (it) cfcopy(q, it->text, sizeof it->text, A(2)); RET(it ? noErr : menuItemNotFoundErr); }
static void f_SetMenuItemText(qd_t *q) { item_t *it = item(find(q, A(0)), (uint16_t)A(1)); if (it) pcopy(q, it->text, sizeof it->text, A(2)); }
static void f_CopyMenuItemTextAsCFString(qd_t *q)
{
    item_t *it = item(find(q, A(0)), (uint16_t)A(1));
    if (A(2)) qd_w32(q, A(2), qd_cf_string(q, it ? it->text : ""));
    RET(it ? noErr : menuItemNotFoundErr);
}
static void f_GetMenuItemText(qd_t *q)
{
    item_t *it = item(find(q, A(0)), (uint16_t)A(1));
    if (!A(2)) return;
    size_t l = it ? strlen(it->text) : 0;
    if (l > 255) l = 255;
    qd_w8(q, A(2), (uint8_t)l);
    if (l) memcpy(qd_ptr(q, A(2) + 1), it->text, l);
}
static void set_enabled(qd_t *q, uint32_t menu, uint32_t idx, int on)
{
    menu_t *m = find(q, menu);
    if (!m) return;
    if (!(uint16_t)idx) m->enabled = (uint8_t)on;
    else if (item(m, (uint16_t)idx)) item(m, (uint16_t)idx)->enabled = (uint8_t)on;
}
static void f_EnableMenuItem(qd_t *q) { set_enabled(q, A(0), A(1), 1); }
static void f_DisableMenuItem(qd_t *q) { set_enabled(q, A(0), A(1), 0); }
static void f_IsMenuItemEnabled(qd_t *q)
{
    menu_t *m = find(q, A(0));
    item_t *it = item(m, (uint16_t)A(1));
    RET(m && m->enabled && (!(uint16_t)A(1) || (it && it->enabled)));
}
static void cmd_enable(qd_t *q, uint32_t menu, uint32_t cmd, int on)
{
    for (int n = 1;; n++) {
        item_t *it = by_cmd_any(q, menu, cmd, n, NULL, NULL);
        if (!it) break;
        it->enabled = (uint8_t)on;
    }
}
static void f_EnableMenuCommand(qd_t *q) { cmd_enable(q, A(0), A(1), 1); }
static void f_DisableMenuCommand(qd_t *q) { cmd_enable(q, A(0), A(1), 0); }
static void f_IsMenuCommandEnabled(qd_t *q) { item_t *it = by_cmd_any(q, A(0), A(1), 1, NULL, NULL); RET(it && it->enabled); }
static void f_GetMenuItemAttributes(qd_t *q)
{
    item_t *it = item(find(q, A(0)), (uint16_t)A(1));
    if (A(2)) qd_w32(q, A(2), it ? it->attr : 0);
    RET(it ? noErr : menuItemNotFoundErr);
}
static void f_ChangeMenuItemAttributes(qd_t *q)
{
    item_t *it = item(find(q, A(0)), (uint16_t)A(1));
    if (it) it->attr = (it->attr | A(2)) & ~A(3);
    RET(it ? noErr : menuItemNotFoundErr);
}
static void f_CheckMenuItem(qd_t *q) { item_t *it = item(find(q, A(0)), (uint16_t)A(1)); if (it) it->mark = (uint8_t)A(2) ? 0x12 : 0; }
static void f_SetItemMark(qd_t *q) { item_t *it = item(find(q, A(0)), (uint16_t)A(1)); if (it) it->mark = (uint8_t)A(2); }
static void f_GetItemMark(qd_t *q) { item_t *it = item(find(q, A(0)), (uint16_t)A(1)); if (A(2)) qd_w16(q, A(2), it ? it->mark : 0); }
static void f_SetMenuItemRefCon(qd_t *q) { item_t *it = item(find(q, A(0)), (uint16_t)A(1)); if (it) it->refcon = A(2); RET(it ? noErr : menuItemNotFoundErr); }
static void f_GetMenuItemRefCon(qd_t *q)
{
    item_t *it = item(find(q, A(0)), (uint16_t)A(1));
    if (A(2)) qd_w32(q, A(2), it ? it->refcon : 0);
    RET(it ? noErr : menuItemNotFoundErr);
}
/* GetIndMenuItemWithCommandID(menu or NULL for the menu bar, commandID, index, MenuRef *, MenuItemIndex *) */
static void f_GetIndMenuItemWithCommandID(qd_t *q)
{
    menu_t *om = NULL;
    int oi = 0;
    item_t *it = by_cmd_any(q, A(0), A(1), (int)A(2) ? (int)A(2) : 1, &om, &oi);
    if (A(3)) qd_w32(q, A(3), it ? om->ref : 0);
    if (A(4)) qd_w16(q, A(4), (uint16_t)oi);
    RET(it ? noErr : menuItemNotFoundErr);
}
static void f_CountMenuItemsWithCommandID(qd_t *q)
{
    int n = 0;
    while (by_cmd_any(q, A(0), A(1), n + 1, NULL, NULL)) n++;
    RET(n);
}
static void f_GetMenuBarHeight(qd_t *q) { RET(nbar ? 22 : 0); }

/* ---- used by the event loop and the compositor ---- */

/* the menu item for a Cmd key equivalent: ch is the character typed (unshifted), mods the Carbon modifiers */
int qd_menu_match_key(qd_t *q, int ch, uint32_t mods, uint32_t *menu, int *index, uint32_t *cmd)
{
    if (!(mods & 0x100) || !ch) return 0;                       /* cmdKey */
    int want = toupper(ch);
    uint8_t m = (uint8_t)((mods & 0x200 ? 1 : 0) | (mods & 0x800 ? 2 : 0) | (mods & 0x1000 ? 4 : 0));
    for (int b = 0; b < nbar; b++) {
        menu_t *stack[16];
        int sp = 0;
        stack[sp++] = find(q, bar[b]);
        while (sp) {
            menu_t *mn = stack[--sp];
            if (!mn || !mn->enabled) continue;
            for (int i = 0; i < mn->n; i++) {
                item_t *it = &mn->it[i];
                if (it->submenu && sp < 16) stack[sp++] = find(q, it->submenu);
                if (it->key != want || (it->mods & 8)) continue;
                /* shifted letters: the item asks for shift explicitly, or its key is a shifted symbol */
                if ((it->mods & 7) != m && !((m & 1) && !(it->mods & 1) && !isalpha(want) && (it->mods & 6) == (m & 6))) continue;
                if (it->text[0] == '-') return 0;
                *menu = mn->ref; *index = i + 1; *cmd = it->cmd;
                if (trace()) fprintf(stderr, "qrx-darwin: key equivalent %c -> menu %d item %d \"%s\" '%.4s'\n", want, mn->id, i + 1,
                                     it->text, (char *)&(uint32_t){ __builtin_bswap32(it->cmd) });
                return 1;
            }
        }
    }
    return 0;
}
int qd_menu_item_enabled(qd_t *q, uint32_t menu, int index)
{
    menu_t *m = find(q, menu);
    item_t *it = item(m, (uint32_t)index);
    return it && it->enabled && m->enabled;
}
/* the menu bar for drawing: titles of the menus in the bar */
int qd_menu_bar(qd_t *q, uint32_t *refs, const char **titles, int max)
{
    int n = 0;
    for (int b = 0; b < nbar && n < max; b++) {
        menu_t *m = find(q, bar[b]);
        if (!m) continue;
        refs[n] = m->ref;
        titles[n++] = m->title;
    }
    return n;
}
/* one item of a menu for drawing: 0 past the end */
int qd_menu_item(qd_t *q, uint32_t menu, int index, const char **text, int *enabled, int *key, int *mods, uint32_t *submenu, uint32_t *cmd)
{
    menu_t *m = find(q, menu);
    item_t *it = item(m, (uint32_t)index);
    if (!it) return 0;
    *text = it->text;
    *enabled = it->enabled && m->enabled && it->text[0] != '-';
    *key = it->key;
    *mods = it->mods;
    *submenu = it->submenu;
    *cmd = it->cmd;
    return 1;
}

/* ---- menus built natively (AppKit) ---- */
uint32_t qd_menu_new(qd_t *q, const char *title)
{
    menu_t *m = create(q, (int16_t)(1000 + nmenus));
    if (!m) return 0;
    snprintf(m->title, sizeof m->title, "%s", title ? title : "");
    return m->ref;
}
void qd_menu_clear(qd_t *q, uint32_t menu) { menu_t *m = find(q, menu); if (m) m->n = 0; }
void qd_menu_set_title_c(qd_t *q, uint32_t menu, const char *title) { menu_t *m = find(q, menu); if (m) snprintf(m->title, sizeof m->title, "%s", title ? title : ""); }
/* key: the equivalent's character (0 none); mods: Carbon menu modifiers (shift 1, option 2, control 4, no command 8) */
void qd_menu_add(qd_t *q, uint32_t menu, const char *text, int key, int mods, uint32_t cmd, uint32_t submenu, int enabled, int mark)
{
    menu_t *m = find(q, menu);
    if (!m || m->n >= MAX_ITEMS) return;
    item_t *it = &m->it[m->n++];
    memset(it, 0, sizeof *it);
    snprintf(it->text, sizeof it->text, "%s", text ? text : "");
    it->key = (uint16_t)(key > 0 && key < 0x80 ? toupper(key) : key);
    it->mods = (uint8_t)mods;
    it->cmd = cmd;
    it->submenu = submenu;
    it->enabled = (uint8_t)(enabled != 0);
    it->mark = (uint8_t)(mark ? 0x12 : 0);
}
void qd_menu_set_enabled(qd_t *q, uint32_t menu, int index, int enabled)
{
    item_t *it = item(find(q, menu), (uint32_t)index);
    if (it) it->enabled = (uint8_t)(enabled != 0);
}
void qd_menu_set_bar(qd_t *q, const uint32_t *refs, int n)
{
    nbar = 0;
    for (int i = 0; i < n && nbar < 32; i++)
        if (find(q, refs[i])) {
            bar[nbar++] = refs[i];
            find(q, refs[i])->in_bar = 1;
        }
    qd_host_mark_2d();
}

#define X(n) { "_" #n, f_##n }
const qd_export_t qd_menu[] = {
    X(CreateNewMenu), X(NewMenu), X(DisposeMenu), { "_ReleaseMenu", f_DisposeMenu }, X(GetMenuID), X(SetMenuID),
    X(SetMenuTitleWithCFString), X(SetMenuTitle), X(CopyMenuTitleAsCFString), X(InsertMenu), X(DeleteMenu), X(ClearMenuBar),
    X(GetMenuHandle), X(GetMenuRef), X(CountMenuItems), { "_CountMItems", f_CountMenuItems },
    X(AppendMenuItemTextWithCFString), X(InsertMenuItemTextWithCFString), X(AppendMenu), X(InsertMenuItem),
    { "_MacAppendMenu", f_AppendMenu }, { "_MacInsertMenuItem", f_InsertMenuItem },
    X(DeleteMenuItem), X(DeleteMenuItems), X(SetMenuItemData), X(CopyMenuItemData), X(GetMenuItemCommandID),
    X(SetMenuItemCommandID), X(SetMenuItemCommandKey), X(GetMenuItemCommandKey), X(SetItemCmd), X(SetMenuItemModifiers),
    X(GetMenuItemModifiers), X(SetMenuItemHierarchicalMenu), X(GetMenuItemHierarchicalMenu), X(SetMenuItemTextWithCFString),
    X(SetMenuItemText), { "_SetItem", f_SetMenuItemText }, X(CopyMenuItemTextAsCFString), X(GetMenuItemText),
    { "_GetItem", f_GetMenuItemText }, X(EnableMenuItem), X(DisableMenuItem), { "_MacEnableMenuItem", f_EnableMenuItem },
    { "_EnableItem", f_EnableMenuItem }, { "_DisableItem", f_DisableMenuItem }, X(IsMenuItemEnabled), X(EnableMenuCommand),
    X(DisableMenuCommand), X(IsMenuCommandEnabled), X(GetMenuItemAttributes), X(ChangeMenuItemAttributes), X(CheckMenuItem),
    { "_MacCheckMenuItem", f_CheckMenuItem }, { "_CheckItem", f_CheckMenuItem }, X(SetItemMark), X(GetItemMark),
    X(SetMenuItemRefCon), X(GetMenuItemRefCon), X(GetIndMenuItemWithCommandID), X(CountMenuItemsWithCommandID),
    X(GetMenuBarHeight),
    { NULL, NULL }
};
