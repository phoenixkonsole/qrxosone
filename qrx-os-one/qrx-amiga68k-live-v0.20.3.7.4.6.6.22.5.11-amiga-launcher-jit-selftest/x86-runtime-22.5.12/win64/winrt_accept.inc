/* QRX OS One - qrx-win64: WinRT classes of optional Windows integration (media keys and the media
 * overlay, ...) that accept everything and do nothing, included by qrx_win64.c.
 *
 * A method succeeds and writes nothing (C++/WinRT callers start their out values empty), except where
 * a class's table says it hands out an object (another accepting object of a named kind) or an event
 * token. QueryInterface gives a tear-off per IID, so the table can tell apart interfaces that share a
 * slot number. Object: { vtbl, kind, refs, iid (16 bytes) }. */
typedef struct { int slot, arg; const char *iid, *child; int iidarg; } acc_rule;   /* child NULL: an event token; iidarg: the argument with the IID the child is asked for */
typedef struct { const char *kind; acc_rule r[16]; } acc_kind;
#define SMTC_IID "99fa3ff4-1742-42a6-902e-087d41f965ec"
#define SMTC2_IID "ea98d2f6-7f3c-4af2-a586-72889808efb1"
static const acc_kind g_acc[] = {
    /* activation factory + ISystemMediaTransportControlsInterop::GetForWindow(hwnd, riid, out) */
    { "Windows.Media.SystemMediaTransportControls", { { 6, 3, "ddb0472d-c911-4a1f-86d9-dc3d71a95f5a", "SMTC", 2 } } },
    /* ISystemMediaTransportControls: get_DisplayUpdater 8, add_ButtonPressed 32, add_PropertyChanged 34;
       ISystemMediaTransportControls2: add_PlaybackPositionChangeRequested 13, add_PlaybackRateChangeRequested 15,
       add_ShuffleEnabledChangeRequested 17, add_AutoRepeatModeChangeRequested 19 */
    { "SMTC", { { 8, 1, SMTC_IID, "DisplayUpdater" }, { 32, 2, SMTC_IID, NULL }, { 34, 2, SMTC_IID, NULL },
        { 13, 2, SMTC2_IID, NULL }, { 15, 2, SMTC2_IID, NULL }, { 17, 2, SMTC2_IID, NULL }, { 19, 2, SMTC2_IID, NULL } } },
    /* get_MusicProperties 12, get_VideoProperties 13, get_ImageProperties 14 (default interface only) */
    { "DisplayUpdater", { { 12, 1, "", "MediaProperties" }, { 13, 1, "", "MediaProperties" }, { 14, 1, "", "MediaProperties" } } },
    { "MediaProperties", { { 0, 0, NULL, NULL } } },
    /* IActivationFactory::ActivateInstance */
    { "Windows.Media.SystemMediaTransportControlsTimelineProperties", { { 6, 1, "", "TimelineProperties" }, { 6, 1, "00000035-0000-0000-c000-000000000046", "TimelineProperties" } } },
    { "TimelineProperties", { { 0, 0, NULL, NULL } } },
};
#define ACC_SLOTS 48
static int acc_kind_of(const char *k) { unsigned i; for (i = 0; i < sizeof g_acc / sizeof g_acc[0]; i++) if (!strcmp(g_acc[i].kind, k)) return (int)i; return -1; }
static uint64_t g_acc_vt;
static void acc_vtable(qwin *w);
static uint64_t acc_new(qwin *w, int kind, const uint8_t *iid)
{
    uint32_t o = tmp32(w, 40);
    acc_vtable(w);
    wr64(o, g_acc_vt); wr64(o + 8, (uint64_t)kind); wr64(o + 16, 1);
    if (iid) x64_write_mem(&g_cur->c, o + 24, iid, 16); else { wr64(o + 24, 0); wr64(o + 32, 0); }
    return o;
}
static uint64_t acc_QueryInterface(qwin *w, x64cpu *c, uint64_t *a)
{
    uint8_t g[16], z[16] = { 0 }, unk[16], insp[16], agile[16];
    x64_read_mem(c, A(1), g, 16);
    guid_bytes("00000000-0000-0000-c000-000000000046", unk); guid_bytes("af86e2e0-b12d-4c6a-9c5a-d7aa65101e90", insp); guid_bytes("94ea2b94-e9cc-49e0-c0ff-ee64ca8f5b90", agile);
    if (!memcmp(g, unk, 16) || !memcmp(g, insp, 16) || !memcmp(g, agile, 16)) { hc_AddRef(w, c, a); wr64(A(2), A(0)); return 0; }
    (void)z;
    wr64(A(2), acc_new(w, (int)rd64(A(0) + 8), g));
    return 0;
}
static uint64_t acc_slot(qwin *w, x64cpu *c, uint64_t *a, int k)
{
    const acc_kind *K = &g_acc[rd64(A(0) + 8) % (sizeof g_acc / sizeof g_acc[0])];
    uint8_t mine[16], want[16], zero[16] = { 0 };
    int i;
    x64_read_mem(c, A(0) + 24, mine, 16);
    if (k == 3) { if (A(1)) wr32(A(1), 0); if (A(2)) wr64(A(2), 0); return 0; }   /* GetIids */
    if (k == 4 || k == 5) { if (A(1)) { if (k == 4) wr64(A(1), 0); else wr32(A(1), 0); } return 0; }   /* GetRuntimeClassName, GetTrustLevel */
    for (i = 0; i < 16 && K->r[i].slot; i++) {
        const acc_rule *r = &K->r[i];
        if (r->slot != k) continue;
        if (r->iid && r->iid[0]) guid_bytes(r->iid, want); else memcpy(want, zero, 16);
        if (memcmp(mine, want, 16)) continue;
        if (r->child) {
            int ck = acc_kind_of(r->child);
            uint8_t ci[16];
            if (r->iidarg) x64_read_mem(c, A(r->iidarg), ci, 16);
            wr64(A(r->arg), acc_new(w, ck < 0 ? 0 : ck, r->iidarg ? ci : NULL));
        }
        else { static uint64_t tok = 0x1000; wr64(A(r->arg), tok++); }
        return 0;
    }
    return 0;
}
#define ACS(k) static uint64_t acc_s##k(qwin *w, x64cpu *c, uint64_t *a) { return acc_slot(w, c, a, k); }
ACS(3) ACS(4) ACS(5) ACS(6) ACS(7) ACS(8) ACS(9) ACS(10) ACS(11) ACS(12) ACS(13) ACS(14) ACS(15) ACS(16) ACS(17) ACS(18) ACS(19) ACS(20)
ACS(21) ACS(22) ACS(23) ACS(24) ACS(25) ACS(26) ACS(27) ACS(28) ACS(29) ACS(30) ACS(31) ACS(32) ACS(33) ACS(34) ACS(35) ACS(36) ACS(37)
ACS(38) ACS(39) ACS(40) ACS(41) ACS(42) ACS(43) ACS(44) ACS(45) ACS(46) ACS(47)
static void acc_vtable(qwin *w)
{
    static const w64fn f[ACC_SLOTS] = { acc_QueryInterface, hc_AddRef, hc_Release, acc_s3, acc_s4, acc_s5, acc_s6, acc_s7, acc_s8, acc_s9, acc_s10,
        acc_s11, acc_s12, acc_s13, acc_s14, acc_s15, acc_s16, acc_s17, acc_s18, acc_s19, acc_s20, acc_s21, acc_s22, acc_s23, acc_s24, acc_s25,
        acc_s26, acc_s27, acc_s28, acc_s29, acc_s30, acc_s31, acc_s32, acc_s33, acc_s34, acc_s35, acc_s36, acc_s37, acc_s38, acc_s39, acc_s40,
        acc_s41, acc_s42, acc_s43, acc_s44, acc_s45, acc_s46, acc_s47 };
    uint32_t k;
    char n[32];
    if (g_acc_vt) return;
    g_acc_vt = tmp32(w, ACC_SLOTS * 8u);
    for (k = 0; k < ACC_SLOTS; k++) { snprintf(n, sizeof n, "accept.%u", k); wr64(g_acc_vt + k * 8u, stub_fn(w, n, f[k])); }
}
/* RoGetActivationFactory: an accepting factory for the classes in the table */
static uint64_t accept_factory(qwin *w, x64cpu *c, const char *cn, uint64_t riid)
{
    int k = acc_kind_of(cn);
    uint8_t g[16];
    if (k < 0 || !strchr(cn, '.')) return 0;
    if (riid) x64_read_mem(c, riid, g, 16);
    return acc_new(w, k, riid ? g : NULL);
}
