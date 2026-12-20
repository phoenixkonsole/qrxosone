/* Direct3D 8 and 9 for x86 programs on the host GPU: the fixed-function pipeline (lighting
 * partly), vs.1.1 programs (Direct3D 8) and Direct3D 9 shader programs up to shader model 3
 * (vertex programs here, pixel programs in the renderer); no cube or volume textures. COM objects live in x86
 * memory; their vtables point into a thunk range only the host door ever sees. A
 * method the host lacks returns D3DERR_INVALIDCALL with the right stack cleanup. */
#include "qrx_hostapi.h"
#include "qrx_hostgpu.h"
#include "qrx_d3dsh.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#define DF(n) static uint32_t n(x86cpu *c,const uint32_t *a)
#define NOARGS (void)c;(void)a
#define D3D_OK 0u
#define D3DERR_INVALIDCALL 0x8876086Cu
#define D3DERR_NOTAVAILABLE 0x8876086Au
typedef struct { const char *name; int nargs; } VMethod;
#include "qrx_d3d_vtables.inc"

/* ---- x86 memory the host owns, obtained through the guest. A function that needs
 * memory asks for it and returns; the door then re-runs the same call. */
static uint32_t alloc_ready,alloc_ready_size;
uint32_t qrx_hostapi_alloc_request;
void qrx_hostapi_alloc_result(uint32_t addr,uint32_t size){alloc_ready=addr;alloc_ready_size=size;}
static uint32_t host_alloc(uint32_t size){
    if(alloc_ready&&alloc_ready_size==size){uint32_t p=alloc_ready;alloc_ready=0;return p;}
    qrx_hostapi_alloc_request=size;
    return 0;
}
#define NEED(var,size) uint32_t var=host_alloc(size);if(!var)return 0
/* for the other APIs (Glide's linear frame buffer): the same, outside this file */
uint32_t qrx_hostapi_alloc(uint32_t size){return host_alloc(size);}

/* ---- vtables */
#define THUNK_BASE 0x7F000000u
#define HOST_THUNK_FIRST 2600u
#define HOST_THUNK_LAST 4095u
const QRXHostApi *qrx_d3d_thunks[HOST_THUNK_LAST+1u];
static uint32_t next_thunk=HOST_THUNK_FIRST;
typedef struct { const char *iface,*method; QRXHostApiFn fn; } Impl;
static const Impl impls[];
static QRXHostApiFn sb_wrap(const char *iface,const char *method,QRXHostApiFn fn);
static const QRXHostApi *make_entry(const char *iface,const VMethod *m){
    QRXHostApi *e=malloc(sizeof(*e));
    QRXHostApiFn fn=NULL;
    extern uint32_t qrx_d3d_unimpl(x86cpu*,const uint32_t*);
    for(const Impl *i=impls;i->iface;i++)
        if(!strcmp(i->method,m->name)&&(!i->iface[0]||!strcmp(i->iface,iface))){fn=i->fn;break;}
    if(fn)fn=sb_wrap(iface,m->name,fn);
    e->name=m->name;e->nargs=m->nargs;e->fn=fn?fn:qrx_d3d_unimpl;
    return e;
}
typedef struct { const char *name; const VMethod *m; uint32_t vt; unsigned count; uint32_t first_thunk; } VTable;
static VTable vtables[]={
    {"D3D9",vt_IDirect3D9,0,0},{"Dev9",vt_IDirect3DDevice9,0,0},{"VB9",vt_IDirect3DVertexBuffer9,0,0},{"IB9",vt_IDirect3DIndexBuffer9,0,0},{"Tex9",vt_IDirect3DTexture9,0,0},{"Surf9",vt_IDirect3DSurface9,0,0},
    {"D3D8",vt_IDirect3D8,0,0},{"Dev8",vt_IDirect3DDevice8,0,0},{"VB8",vt_IDirect3DVertexBuffer8,0,0},{"IB8",vt_IDirect3DIndexBuffer8,0,0},{"Tex8",vt_IDirect3DTexture8,0,0},{"Surf8",vt_IDirect3DSurface8,0,0},
    {"Decl9",vt_IDirect3DVertexDeclaration9,0,0},{"VS9",vt_IDirect3DVertexShader9,0,0},{"PS9",vt_IDirect3DPixelShader9,0,0},{"SB9",vt_IDirect3DStateBlock9,0,0},{"Query9",vt_IDirect3DQuery9,0,0},
};
enum { VT_D3D9,VT_DEV9,VT_VB9,VT_IB9,VT_TEX9,VT_SURF9,VT_D3D8,VT_DEV8,VT_VB8,VT_IB8,VT_TEX8,VT_SURF8,VT_DECL9,VT_VS9,VT_PS9,VT_SB9,VT_QUERY9 };
/* An object is { vtable, handle, refs }. The first request of an interface also
 * allocates its vtable, which then persists. */
static uint32_t ensure_vtable(x86cpu *c,unsigned which){
    VTable *v=&vtables[which];
    if(v->vt)return v->vt;
    unsigned n=0;
    while(v->m[n].name)n++;
    uint32_t mem=host_alloc(n*4u);
    if(!mem)return 0;
    /* A later process needs the table in its own memory, with the same thunks. */
    if(v->first_thunk){
        for(unsigned i=0;i<n;i++)x86_wr32(c,mem+i*4u,THUNK_BASE+v->first_thunk+i);
        v->vt=mem;
        return mem;
    }
    v->first_thunk=next_thunk;
    for(unsigned i=0;i<n;i++){
        if(next_thunk>HOST_THUNK_LAST)break;
        qrx_d3d_thunks[next_thunk]=make_entry(v->name,&v->m[i]);
        x86_wr32(c,mem+i*4u,THUNK_BASE+next_thunk);
        next_thunk++;
    }
    v->vt=mem;v->count=n;
    return mem;
}
static uint32_t sb_scratch;       /* guest memory for the pointer arguments of a replayed Set call */
void qrx_d3d_new_process(void){
    sb_scratch=0;
    for(size_t i=0;i<sizeof(vtables)/sizeof(vtables[0]);i++)vtables[i].vt=0;
}
/* For function pointers handed out at run time, such as vkGetInstanceProcAddr's. */
uint32_t qrx_hostapi_thunk_for(const QRXHostApi *f){
    for(uint32_t i=HOST_THUNK_FIRST;i<next_thunk;i++)if(qrx_d3d_thunks[i]==f)return THUNK_BASE+i;
    if(next_thunk>HOST_THUNK_LAST)return 0;
    qrx_d3d_thunks[next_thunk]=f;
    return THUNK_BASE+next_thunk++;
}
uint32_t qrx_hostapi_host_alloc(uint32_t size){return host_alloc(size);}
static uint32_t new_object(x86cpu *c,unsigned which,uint32_t handle){
    uint32_t vt=ensure_vtable(c,which);
    if(!vt)return 0;
    uint32_t o=host_alloc(16);
    if(!o)return 0;
    x86_wr32(c,o,vt);x86_wr32(c,o+4,handle);x86_wr32(c,o+8,1);
    return o;
}
uint32_t qrx_d3d_unimpl(x86cpu *c,const uint32_t *a){NOARGS;return D3DERR_INVALIDCALL;}
#define HANDLE(obj) x86_rd32(c,(obj)+4u)

/* ---- device state */
typedef struct { float m[16]; } M4;
#define M_ID_INIT {{1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1}}
static M4 m_world=M_ID_INIT,m_view=M_ID_INIT,m_proj=M_ID_INIT;
static QRXHGState st;
static bool st_ready;
static unsigned bb_w=640,bb_h=480;
static uint32_t fvf;
static bool is8;
#define OBJ_MAX 16384u
typedef struct {
    int kind;                 /* 1 vertex buffer, 2 index buffer, 3 texture, 4 surface */
    uint32_t mem,size,format,w,h,pitch;
    uint32_t parent,level;    /* a surface: its texture (0 for a free one) and mip level */
    uint32_t hg; bool linear,wrap_s,wrap_t;
    uint32_t mipmem;          /* a texture: scratch for locking its lower levels */
    uint32_t self;            /* the guest COM object */
} D3DObj;
static D3DObj objs[OBJ_MAX];
static uint32_t next_obj=1;
static uint32_t stream_vb,stream_stride,stream_offset,index_ib;
static uint32_t cur_rt;         /* the object whose texture is drawn into (qrx_hg_render_target), 0 the screen */
static int32_t base_vertex;
static uint32_t cur_tex_handle;
static bool tex_stage_disable,tex_stage_replace;
static uint32_t tex_coord_index;            /* stage 0's D3DTSS_TEXCOORDINDEX: which uv set it reads */
static void ensure_state(void){if(!st_ready){qrx_hg_state_default(&st);st.front_ccw=false;st.cull=HG_CULL_BACK;st.depth_test=true;st_ready=true;}}
/* D3D multiplies row vectors: v' = v * World * View * Proj. */
static void mul(M4 *r,const M4 *a,const M4 *b){
    M4 t;
    for(int i=0;i<4;i++)for(int j=0;j<4;j++){
        float v=0;for(int k=0;k<4;k++)v+=a->m[i*4+k]*b->m[k*4+j];
        t.m[i*4+j]=v;
    }
    *r=t;
}
/* ---- IDirect3D8/9 */
DF(com_AddRef){uint32_t r=x86_rd32(c,a[0]+8)+1u;x86_wr32(c,a[0]+8,r);return r;}
DF(com_Release){uint32_t r=x86_rd32(c,a[0]+8);if(r)r--;x86_wr32(c,a[0]+8,r);return r;}
DF(com_QI){NOARGS;if(a[2])x86_wr32(c,a[2],0);return 0x80004002u;}
DF(d3d_one){NOARGS;return 1;}
DF(d3d_ok){NOARGS;return D3D_OK;}
DF(d3d_not_available){NOARGS;return D3DERR_NOTAVAILABLE;}
DF(GetAdapterIdentifier){
    /* drivers, description strings, then ids: enough to be all zero but a name.
       D3D8 has no DeviceName[32]: writing the D3D9 size there overran Max Payne's stack. */
    uint32_t out=a[3],size=is8?1068u:1100u;
    for(uint32_t i=0;i<size;i+=4)x86_wr32(c,out+i,0);
    static const char n[]="QRX ARMithlon host GPU";
    for(uint32_t i=0;i<sizeof(n);i++){x86_wr8(c,out+i,(uint8_t)n[i]);x86_wr8(c,out+512+i,(uint8_t)n[i]);}
    return D3D_OK;
}
static const unsigned modes[][2]={{640,480},{800,600},{1024,768},{1280,720}};
DF(GetAdapterModeCount){NOARGS;return 4;}
#define D3DFMT_X8R8G8B8 22u
DF(EnumAdapterModes9){
    /* this, adapter, format, mode, out */
    unsigned m=a[3]<4?a[3]:0;
    x86_wr32(c,a[4],modes[m][0]);x86_wr32(c,a[4]+4,modes[m][1]);x86_wr32(c,a[4]+8,60);x86_wr32(c,a[4]+12,D3DFMT_X8R8G8B8);
    return D3D_OK;
}
DF(EnumAdapterModes8){
    unsigned m=a[2]<4?a[2]:0;
    x86_wr32(c,a[3],modes[m][0]);x86_wr32(c,a[3]+4,modes[m][1]);x86_wr32(c,a[3]+8,60);x86_wr32(c,a[3]+12,D3DFMT_X8R8G8B8);
    return D3D_OK;
}
DF(GetAdapterDisplayMode){
    x86_wr32(c,a[2],640);x86_wr32(c,a[2]+4,480);x86_wr32(c,a[2]+8,60);x86_wr32(c,a[2]+12,D3DFMT_X8R8G8B8);
    return D3D_OK;
}
/* Direct3D 9 reports shader model 3.0 (QRX_D3D9_SM=0 hides shaders: fixed function only) */
static int d3d9_shaders(void){const char *e=getenv("QRX_D3D9_SM");return e&&*e?*e!='0':1;}
static void fill_caps(x86cpu *c,uint32_t caps){
    /* D3DCAPS8 is 212 bytes, D3DCAPS9 304; the fields written here are the same in both. */
    uint32_t size=is8?212u:304u;
    for(uint32_t i=0;i<size;i+=4)x86_wr32(c,caps+i,0);
    x86_wr32(c,caps,1);                       /* D3DDEVTYPE_HAL */
    x86_wr32(c,caps+20,0x80000001u);          /* PresentationIntervals: ONE, IMMEDIATE */
    /* DevCaps: TL vertices and textures in any memory, DRAWPRIM, HWRASTERIZATION, and hardware
       transform and lighting as a GeForce2 has it (no vertex shaders): 3DMark2001 then draws its
       game tests with the fixed-function pipeline instead of shaders. */
    x86_wr32(c,caps+28,0x000807C0u|0x00010000u);
    x86_wr32(c,caps+32,0x000008F2u);          /* PrimitiveMiscCaps: MASKZ, CULLNONE/CW/CCW, COLORWRITEENABLE, BLENDOP */
    x86_wr32(c,caps+36,0x00000020u|0x00000002u);
    x86_wr32(c,caps+40,0xFFu);                /* ZCmpCaps */
    x86_wr32(c,caps+44,0x1FFFu);              /* SrcBlendCaps */
    x86_wr32(c,caps+48,0x1FFFu);              /* DestBlendCaps */
    x86_wr32(c,caps+52,0xFFu);                /* AlphaCmpCaps */
    x86_wr32(c,caps+56,0x00084208u);          /* ShadeCaps: colour, specular and alpha Gouraud, Gouraud fog */
    x86_wr32(c,caps+60,0x00004005u);          /* TextureCaps: PERSPECTIVE, ALPHA, MIPMAP */
    x86_wr32(c,caps+64,0x03030303u);          /* TextureFilterCaps: point and linear */
    x86_wr32(c,caps+76,0x0000001Fu);          /* TextureAddressCaps */
    x86_wr32(c,caps+88,2048u);x86_wr32(c,caps+92,2048u);   /* MaxTextureWidth, Height */
    x86_wr32(c,caps+100,8192u);               /* MaxTextureRepeat */
    x86_wr32(c,caps+104,8192u);               /* MaxTextureAspectRatio */
    x86_wr32(c,caps+108,1u);                  /* MaxAnisotropy */
    x86_wr32(c,caps+144,0x00FFFFFFu);         /* TextureOpCaps */
    x86_wr32(c,caps+148,2u);x86_wr32(c,caps+152,2u);       /* MaxTextureBlendStages, MaxSimultaneousTextures */
    x86_wr32(c,caps+156,0x0000003Bu);         /* VertexProcessingCaps: TEXGEN, MATERIALSOURCE7, DIRECTIONALLIGHTS, POSITIONALLIGHTS, LOCALVIEWER */
    x86_wr32(c,caps+160,8u);                  /* MaxActiveLights */
    x86_wr32(c,caps+180,0xFFFFu);             /* MaxPrimitiveCount */
    x86_wr32(c,caps+184,0xFFFFu);             /* MaxVertexIndex */
    x86_wr32(c,caps+188,1u);                  /* MaxStreams */
    x86_wr32(c,caps+192,256u);                /* MaxStreamStride */
    if(!is8&&d3d9_shaders()){
        /* Direct3D 9 with shaders: vertex shaders run on the CPU, pixel shaders in the renderer */
        x86_wr32(c,caps+148,8u);x86_wr32(c,caps+152,8u);   /* MaxTextureBlendStages, MaxSimultaneousTextures */
        x86_wr32(c,caps+188,4u);              /* MaxStreams */
        x86_wr32(c,caps+196,0xFFFE0300u);     /* VertexShaderVersion 3.0 */
        x86_wr32(c,caps+200,256u);            /* MaxVertexShaderConst */
        x86_wr32(c,caps+204,0xFFFF0300u);     /* PixelShaderVersion 3.0 */
        {float f=65504.0f;uint32_t u;memcpy(&u,&f,4);x86_wr32(c,caps+208,u);}
        x86_wr32(c,caps+236,0x3FFu);          /* DeclTypes: UBYTE4 .. FLOAT16_4 */
        x86_wr32(c,caps+240,1u);              /* NumSimultaneousRTs */
        x86_wr32(c,caps+244,0x03000300u);     /* StretchRectFilterCaps: point, linear */
        x86_wr32(c,caps+248,1u);x86_wr32(c,caps+252,24u);x86_wr32(c,caps+256,32u);x86_wr32(c,caps+260,4u);   /* VS20Caps */
        x86_wr32(c,caps+264,0x1Fu);x86_wr32(c,caps+268,24u);x86_wr32(c,caps+272,32u);x86_wr32(c,caps+276,4u);x86_wr32(c,caps+280,512u);   /* PS20Caps */
        x86_wr32(c,caps+288,65535u);x86_wr32(c,caps+292,65535u);x86_wr32(c,caps+296,512u);x86_wr32(c,caps+300,512u);
    }
}
/* The depth buffer and the back buffer exist only on the host: a name for them is enough. */
static uint32_t surface_out(x86cpu *c,uint32_t out){
    uint32_t o=new_object(c,is8?VT_SURF8:VT_SURF9,0);
    if(!o)return 0;
    x86_wr32(c,out,o);
    return D3D_OK;
}
DF(GetDepthStencilSurface){return surface_out(c,a[1]);}
/* The render target set last, so that a game that saves it with GetRenderTarget and puts it back
   later (GameMaker: Studio around its surfaces) gets its surface again and not the screen. */
static uint32_t cur_rt_surf;
DF(GetRenderTarget){
    uint32_t out=is8?a[1]:a[2];
    if(cur_rt_surf){x86_wr32(c,cur_rt_surf+8,x86_rd32(c,cur_rt_surf+8)+1u);x86_wr32(c,out,cur_rt_surf);return D3D_OK;}
    return surface_out(c,out);
}
DF(GetBackBuffer){return surface_out(c,is8?a[3]:a[4]);}
DF(GetDeviceCapsD3D){fill_caps(c,a[3]);return D3D_OK;}
DF(GetDeviceCapsDev){fill_caps(c,a[1]);return D3D_OK;}
static uint64_t lg_frame;   /* frames presented, for the traces */
/* QRX_D3D8_TRACE=first:last: frames whose Direct3D 8/9 draws (and, in hostapi_inproc, calls) go to stderr;
   "dN,first:last" counts the frames from the N-th CreateDevice (realtime runs shift frame numbers). */
static unsigned dev_count;static uint64_t dev_frame0;
int qrx_d3d8_tracing(void){
    static int have;static uint64_t lo=1,hi=0;static unsigned dev_n;
    if(!have){
        const char *e=getenv("QRX_D3D8_TRACE"),*cc;have=1;
        if(e&&*e=='d'){dev_n=(unsigned)strtoul(e+1,(char **)&e,0);if(*e==',')e++;}
        if(e){cc=strchr(e,':');lo=strtoull(e,NULL,0);hi=cc?strtoull(cc+1,NULL,0):lo;}
    }
    if(dev_n){if(dev_count<dev_n)return 0;return lg_frame-dev_frame0>=lo&&lg_frame-dev_frame0<=hi;}
    return lg_frame>=lo&&lg_frame<=hi;
}
static bool rt_log(void){static int lg=-1;if(lg<0)lg=getenv("QRX_D3D_RTLOG")!=NULL;return lg;}
static uint32_t dev_obj;      /* the device last created, for GetDevice */
static uint32_t d3d_obj;      /* the IDirect3D8/9 last created, for GetDirect3D */
/* IDirect3DResource8/9::GetDevice and friends (TextureCompressor.dll asks a texture for it) */
DF(GetDevice){
    if(!a[1])return D3DERR_INVALIDCALL;
    x86_wr32(c,a[1],dev_obj);
    if(dev_obj)x86_wr32(c,dev_obj+8,x86_rd32(c,dev_obj+8)+1u);   /* AddRef, as com_AddRef counts */
    return dev_obj?D3D_OK:D3DERR_INVALIDCALL;
}
/* d3d8!DebugSetMute: the debug runtime's switch, nothing to do */
DF(DebugSetMute){NOARGS;return 0;}
/* The client size of a window (height << 16 | width), 0 if unknown: set by a host that has the
   windows (qrx-win32's in-process build). */
uint32_t (*qrx_d3d_client_size)(uint32_t hwnd);
/* A windowed backbuffer of width or height 0 takes the client area of the device window (the
   focus window when the parameters name none), as in Direct3D 8/9: Rocket Club leaves both 0
   and hit-tests its mouse in backbuffer pixels. */
static void bb_from_window(x86cpu *c,uint32_t pp,uint32_t focus,unsigned *w,unsigned *h){
    uint32_t win,hw,sz;
    if(*w&&*h)return;
    win=x86_rd32(c,pp+(is8?28u:32u));hw=x86_rd32(c,pp+(is8?24u:28u));
    if(!win||!qrx_d3d_client_size)return;
    sz=qrx_d3d_client_size(hw?hw:focus);
    if(!sz)return;
    if(!*w)*w=sz&0xFFFFu;
    if(!*h)*h=sz>>16;
}
DF(CreateDevice){
    /* this, adapter, type, hwnd, flags, presentparams, out */
    uint32_t pp=a[5];
    cur_rt_surf=0;
    is8=x86_rd32(c,a[0])==vtables[VT_D3D8].vt;
    bb_w=x86_rd32(c,pp);bb_h=x86_rd32(c,pp+4);
    bb_from_window(c,pp,a[3],&bb_w,&bb_h);
    if(!bb_w)bb_w=640;
    if(!bb_h)bb_h=480;
    uint32_t dev=new_object(c,is8?VT_DEV8:VT_DEV9,0);
    if(!dev)return 0;
    ensure_state();
    /* D3DRS_ZENABLE starts on only with EnableAutoDepthStencil, and D3DRS_ZFUNC as LESSEQUAL:
       Kaptain Brawe has no depth buffer, never clears one and draws every quad at z 0. */
    st.depth_test=x86_rd32(c,pp+(is8?32u:36u))!=0;st.depth_func=3;
    if(!qrx_hg_open(bb_w,bb_h))return D3DERR_NOTAVAILABLE;
    dev_obj=dev;dev_count++;dev_frame0=lg_frame;cur_rt=0;
    if(rt_log())fprintf(stderr,"d3d: frame %llu CreateDevice %ux%u -> %x\n",(unsigned long long)lg_frame,bb_w,bb_h,dev);
    x86_wr32(c,a[6],dev);
    return D3D_OK;
}
/* IDirect3DDevice8/9::Reset (this, presentparams): a new backbuffer size, the viewport back to
   all of it. Unity creates the device at the small first window and resets it at 1024x768. */
DF(DevReset){
    uint32_t pp=a[1];
    if(!pp)return D3DERR_INVALIDCALL;
    unsigned w=x86_rd32(c,pp),h=x86_rd32(c,pp+4);
    bb_from_window(c,pp,0,&w,&h);
    if(!w)w=bb_w;
    if(!h)h=bb_h;
    cur_rt_surf=0;cur_rt=0;
    if(qrx_hg_render_target)qrx_hg_render_target(0);
    if((w!=bb_w||h!=bb_h)&&!qrx_hg_open(w,h))return D3DERR_NOTAVAILABLE;
    bb_w=w;bb_h=h;
    ensure_state();
    st.vx=st.vy=st.vw=st.vh=0;
    st.depth_test=x86_rd32(c,pp+(is8?32u:36u))!=0;
    if(rt_log())fprintf(stderr,"d3d: frame %llu Reset %ux%u\n",(unsigned long long)lg_frame,bb_w,bb_h);
    return D3D_OK;
}
DF(Direct3DCreate9){
    NOARGS;is8=false;
    return d3d_obj=new_object(c,VT_D3D9,0);
}
DF(Direct3DCreate8){
    NOARGS;is8=true;
    return d3d_obj=new_object(c,VT_D3D8,0);
}
/* ---- device */
DF(BeginEnd){NOARGS;return D3D_OK;}
/* Render to texture (SetRenderTarget with a texture's surface) on a host that draws into one
   target: the picture so far is kept aside, the texture's draws go to the target's top-left
   corner, and on the way back that corner becomes the texture and the kept picture returns.
   3DMark2001 renders its reflections and the car chase's shadows so. */
static bool rtt_on;
static uint32_t rtt_obj,rtt_w,rtt_h,rtt_save;
static uint8_t *rtt_read(unsigned *w,unsigned *h){
    uint8_t *f=NULL;
    if(!qrx_hg_read_target(NULL,w,h)||!*w||!*h)return NULL;
    if(!(f=malloc((size_t)*w**h*4u)))return NULL;
    if(!qrx_hg_read_target(f,w,h)){free(f);return NULL;}
    return f;
}
static void rtt_finish(void){
    unsigned fw=0,fh=0;
    uint8_t *f=rtt_read(&fw,&fh);
    if(f&&rtt_obj&&objs[rtt_obj].hg){
        uint32_t w=rtt_w<fw?rtt_w:fw,h=rtt_h<fh?rtt_h:fh;
        uint8_t *t=malloc((size_t)rtt_w*rtt_h*4u);
        if(t){
            memset(t,0,(size_t)rtt_w*rtt_h*4u);
            for(uint32_t y=0;y<h;y++)memcpy(t+(size_t)y*rtt_w*4u,f+(size_t)y*fw*4u,(size_t)w*4u);
            objs[rtt_obj].hg=qrx_hg_texture(objs[rtt_obj].hg,rtt_w,rtt_h,t,true,true,true);
            free(t);
        }
    }
    free(f);
}
static void rtt_restore(void){
    QRXHGState q;qrx_hg_state_default(&q);
    q.depth_test=false;q.depth_write=false;q.texture=rtt_save;q.env=HG_ENV_REPLACE;q.cull=HG_CULL_NONE;
    QRXHGVertex v[6]={{-1,1,0,1,0,0,1,1,1,1},{1,1,0,1,1,0,1,1,1,1},{1,-1,0,1,1,1,1,1,1,1},
                      {-1,1,0,1,0,0,1,1,1,1},{1,-1,0,1,1,1,1,1,1,1},{-1,-1,0,1,0,1,1,1,1,1}};
    if(rtt_save)qrx_hg_triangles(&q,v,6);
}
DF(SetRenderTarget){
    /* this, render target surface, depth surface (D3D8); D3D9: this, index, surface */
    uint32_t so=is8?a[1]:a[2],sh=so?HANDLE(so):0,tex=0;
    ensure_state();
    if(sh&&objs[sh].kind==4&&objs[sh].parent&&objs[objs[sh].parent].kind==3)tex=objs[sh].parent;
    /* a render target of its own (CreateRenderTarget; THPS3 draws its skater's shadow there): drawn
       into a GPU texture of its own, not onto the screen */
    else if(sh&&sh<OBJ_MAX&&objs[sh].kind==4&&!objs[sh].parent){
        if(!objs[sh].hg)objs[sh].hg=qrx_hg_texture(0,objs[sh].w,objs[sh].h,NULL,true,false,false);
        tex=sh;
    }
    {static int lg=-1;if(lg<0)lg=getenv("QRX_D3D_RTLOG")!=NULL;
     if(lg)fprintf(stderr,"d3d: frame %llu SetRenderTarget %x kind %d parent %x -> %s %ux%u\n",(unsigned long long)lg_frame,so,sh?objs[sh].kind:-1,sh?objs[sh].parent:0,tex?"texture":"screen",tex?objs[tex].w:bb_w,tex?objs[tex].h:bb_h);}
    cur_rt_surf=tex?so:0;
    if(qrx_hg_render_target&&(!tex||objs[tex].hg)&&!rtt_on){
        /* the backend draws into the texture itself */
        if(qrx_hg_render_target(tex?objs[tex].hg:0)){
            cur_rt=tex;
            if(tex){st.vx=0;st.vy=0;st.vw=(int)objs[tex].w;st.vh=(int)objs[tex].h;}
            else{st.vx=st.vy=st.vw=st.vh=0;}
            return D3D_OK;
        }
    }
    if(tex){
        if(rtt_on)rtt_finish();
        else{
            unsigned fw=0,fh=0;
            uint8_t *f=rtt_read(&fw,&fh);
            if(f){rtt_save=qrx_hg_texture(rtt_save,fw,fh,f,false,false,false);free(f);}
            rtt_on=true;
        }
        rtt_obj=tex;rtt_w=objs[tex].w;rtt_h=objs[tex].h;
        st.vx=0;st.vy=0;st.vw=(int)rtt_w;st.vh=(int)rtt_h;
    }else{
        if(rtt_on){rtt_finish();rtt_restore();rtt_on=false;}
        st.vx=st.vy=st.vw=st.vh=0;
    }
    return D3D_OK;
}

/* StretchRect and ColorFill between the screen and textures (a texture's level 0, or a render
   target of its own). The screen can be read only while it is the target. */
static int surf_tex(uint32_t h){
    if(!h||h>=OBJ_MAX)return 0;
    D3DObj *o=&objs[h];
    if(o->kind!=4)return -1;
    if(o->parent){if(o->level||objs[o->parent].kind!=3||!objs[o->parent].hg)return -1;return (int)o->parent;}
    if(!o->hg)o->hg=qrx_hg_texture(0,o->w,o->h,NULL,true,false,false);
    return o->hg?(int)h:-1;
}
static void rect_of(x86cpu *c,uint32_t r,uint32_t w,uint32_t h,int *x0,int *y0,int *x1,int *y1){
    if(!r){*x0=0;*y0=0;*x1=(int)w;*y1=(int)h;return;}
    *x0=(int)x86_rd32(c,r);*y0=(int)x86_rd32(c,r+4);*x1=(int)x86_rd32(c,r+8);*y1=(int)x86_rd32(c,r+12);
}
static bool target_switch(int to){
    if((uint32_t)to==cur_rt)return true;
    if(!qrx_hg_render_target||rtt_on)return false;
    if(!qrx_hg_render_target(to?objs[to].hg:0))return false;
    return true;
}
static void target_back(void){if(qrx_hg_render_target&&!rtt_on)qrx_hg_render_target(cur_rt?objs[cur_rt].hg:0);}
DF(StretchRect9){
    /* this, source, source rect, destination, destination rect, filter */
    int sx=surf_tex(a[1]?HANDLE(a[1]):0),dx=surf_tex(a[3]?HANDLE(a[3]):0);
    if(rt_log())fprintf(stderr,"d3d: frame %llu StretchRect %x (%d) -> %x (%d)\n",(unsigned long long)lg_frame,a[1],sx,a[3],dx);
    if(sx<0||dx<0||(!sx&&!dx))return D3D_OK;
    uint32_t sw=sx?objs[sx].w:bb_w,sh=sx?objs[sx].h:bb_h,dw=dx?objs[dx].w:bb_w,dh=dx?objs[dx].h:bb_h;
    int s0,t0,s1,t1,x0,y0,x1,y1;
    rect_of(c,a[2],sw,sh,&s0,&t0,&s1,&t1);rect_of(c,a[4],dw,dh,&x0,&y0,&x1,&y1);
    if(x1<=x0||y1<=y0||s1<=s0||t1<=t0)return D3D_OK;
    bool lin=a[5]>=2;
    if(sx){
        if(sx==dx)return D3D_OK;
        if(!target_switch(dx))return D3D_OK;
        D3DObj *so=&objs[sx];
        qrx_hg_texture_sampler(so->hg,lin,false,false);
        QRXHGState q;qrx_hg_state_default(&q);
        q.depth_test=false;q.depth_write=false;q.texture=so->hg;q.env=HG_ENV_REPLACE;q.cull=HG_CULL_NONE;
        q.vx=x0;q.vy=y0;q.vw=x1-x0;q.vh=y1-y0;
        float u0=(float)s0/(float)sw,v0=(float)t0/(float)sh,u1=(float)s1/(float)sw,v1=(float)t1/(float)sh;
        QRXHGVertex v[6]={{-1,1,0,1,u0,v0,1,1,1,1},{1,1,0,1,u1,v0,1,1,1,1},{1,-1,0,1,u1,v1,1,1,1,1},
                          {-1,1,0,1,u0,v0,1,1,1,1},{1,-1,0,1,u1,v1,1,1,1,1},{-1,-1,0,1,u0,v1,1,1,1,1}};
        qrx_hg_triangles(&q,v,6);
        qrx_hg_texture_sampler(so->hg,so->linear,so->wrap_s,so->wrap_t);
        if((uint32_t)dx!=cur_rt)target_back();
        return D3D_OK;
    }
    /* the screen into a texture */
    if(cur_rt!=0||rtt_on)return D3D_OK;
    unsigned fw=0,fh=0;
    uint8_t *f=rtt_read(&fw,&fh);
    if(!f)return D3D_OK;
    D3DObj *d=&objs[dx];
    uint32_t w=(uint32_t)(x1-x0),h=(uint32_t)(y1-y0);
    uint8_t *px=malloc((size_t)w*h*4u);
    if(px){
        for(uint32_t y=0;y<h;y++)for(uint32_t x=0;x<w;x++){
            unsigned fx=(unsigned)(s0+(int)((uint64_t)x*(uint32_t)(s1-s0)/w)),fy=(unsigned)(t0+(int)((uint64_t)y*(uint32_t)(t1-t0)/h));
            if(fx>=fw)fx=fw-1;if(fy>=fh)fy=fh-1;
            memcpy(px+((size_t)y*w+x)*4u,f+((size_t)fy*fw+fx)*4u,4);
        }
        if(x0==0&&y0==0&&w==d->w&&h==d->h)d->hg=qrx_hg_texture(d->hg,w,h,px,d->linear,d->wrap_s,d->wrap_t);
        else if(x0>=0&&y0>=0&&(uint32_t)x1<=d->w&&(uint32_t)y1<=d->h)qrx_hg_texture_sub(d->hg,(unsigned)x0,(unsigned)y0,w,h,px);
        free(px);
    }
    free(f);
    return D3D_OK;
}
DF(ColorFill9){
    /* this, surface, rect, colour */
    int dx=surf_tex(a[1]?HANDLE(a[1]):0);
    if(rt_log())fprintf(stderr,"d3d: frame %llu ColorFill %x (%d) %08x\n",(unsigned long long)lg_frame,a[1],dx,a[3]);
    if(dx<=0)return D3D_OK;                  /* the screen: Present shows the picture drawn (see StretchRect) */
    if(!target_switch(dx))return D3D_OK;
    uint32_t col=a[3];
    int x0,y0,x1,y1;rect_of(c,a[2],objs[dx].w,objs[dx].h,&x0,&y0,&x1,&y1);
    qrx_hg_clear_rect(true,false,((col>>16)&255u)/255.f,((col>>8)&255u)/255.f,(col&255u)/255.f,(col>>24)/255.f,1.f,x0,y0,x1-x0,y1-y0);
    if((uint32_t)dx!=cur_rt)target_back();
    return D3D_OK;
}
DF(Present){
    NOARGS;qrx_hg_present();lg_frame++;
    if(rt_log()&&lg_frame%100u==0)fprintf(stderr,"d3d: frame %llu Present (host frame %llu)\n",(unsigned long long)lg_frame,(unsigned long long)qrx_hg_frames());
    return D3D_OK;
}
DF(Clear){
    /* this, count, rects, flags, color, z, stencil */
    /* D3D clears the viewport, or the given rectangles within it (THPS3 clears the corner where it
       draws its shadow after the scene) */
    uint32_t col=a[4];
    bool cc=(a[3]&1u)!=0,cd=(a[3]&2u)!=0;
    float r=((col>>16)&255u)/255.f,g=((col>>8)&255u)/255.f,b=(col&255u)/255.f,al=(col>>24)/255.f,z=api_float(a[5]);
    ensure_state();
    if(st.vw<=0||st.vh<=0){qrx_hg_clear(cc,cd,r,g,b,al,z);return D3D_OK;}
    if(!a[1]||!a[2]){qrx_hg_clear_rect(cc,cd,r,g,b,al,z,st.vx,st.vy,st.vw,st.vh);return D3D_OK;}
    for(uint32_t i=0;i<a[1]&&i<256u;i++){
        int x0=(int)x86_rd32(c,a[2]+i*16u),y0=(int)x86_rd32(c,a[2]+i*16u+4u),x1=(int)x86_rd32(c,a[2]+i*16u+8u),y1=(int)x86_rd32(c,a[2]+i*16u+12u);
        if(x0<st.vx)x0=st.vx;if(y0<st.vy)y0=st.vy;
        if(x1>st.vx+st.vw)x1=st.vx+st.vw;if(y1>st.vy+st.vh)y1=st.vy+st.vh;
        if(x1>x0&&y1>y0)qrx_hg_clear_rect(cc,cd,r,g,b,al,z,x0,y0,x1-x0,y1-y0);
    }
    return D3D_OK;
}
DF(SetViewport){
    ensure_state();
    /* Drawing into a texture, a viewport larger than it fails, as in Direct3D, and the one
       SetRenderTarget set (the whole texture) stays: GameMaker 8 sets its window's 640x480 while
       it draws the room into a 320x240 texture. */
    if(cur_rt||rtt_on){
        uint32_t tw=rtt_on?rtt_w:objs[cur_rt].w,th=rtt_on?rtt_h:objs[cur_rt].h;
        uint32_t x=x86_rd32(c,a[1]),y=x86_rd32(c,a[1]+4),vw=x86_rd32(c,a[1]+8),vh=x86_rd32(c,a[1]+12);
        if((uint64_t)x+vw>tw||(uint64_t)y+vh>th)return D3DERR_INVALIDCALL;
    }
    st.vx=(int)x86_rd32(c,a[1]);st.vy=(int)x86_rd32(c,a[1]+4);st.vw=(int)x86_rd32(c,a[1]+8);st.vh=(int)x86_rd32(c,a[1]+12);
    return D3D_OK;
}
DF(SetTransform){
    M4 m;
    for(uint32_t i=0;i<16;i++)m.m[i]=api_float(x86_rd32(c,a[2]+i*4u));
    if(a[1]==2)m_view=m;
    else if(a[1]==3)m_proj=m;
    else if(a[1]==256)m_world=m;
    return D3D_OK;
}
static uint8_t blend_of(uint32_t v){
    switch(v){
    case 1:return HG_BLEND_ZERO;case 2:return HG_BLEND_ONE;case 3:return HG_BLEND_SRC_COLOR;case 4:return HG_BLEND_INV_SRC_COLOR;
    case 5:return HG_BLEND_SRC_ALPHA;case 6:return HG_BLEND_INV_SRC_ALPHA;case 7:return HG_BLEND_DST_ALPHA;case 8:return HG_BLEND_INV_DST_ALPHA;
    case 9:return HG_BLEND_DST_COLOR;case 10:return HG_BLEND_INV_DST_COLOR;default:return HG_BLEND_ONE;
    }
}
/* Points: D3DRS_POINTSIZE 154, _MIN 155, POINTSPRITEENABLE 156, POINTSCALEENABLE 157,
   POINTSCALE_A/B/C 158-160, POINTSIZE_MAX 166 (floats as their bits) */
static float pt_size=1.f,pt_min=1.f,pt_max=64.f,pt_a=1.f,pt_b=0.f,pt_c=0.f;
static bool pt_sprite,pt_scale;
static uint32_t rs8[256];   /* as the program set them, for the Get calls */
/* texture stage states, from Direct3D's defaults: stage 0 modulates, the others are off */
static uint32_t tss8[8][32]={[0]={[1]=4,[2]=2,[4]=2,[5]=2,[11]=0},[1]={[1]=1,[2]=2,[4]=1,[5]=2,[11]=1},[2]={[1]=1,[2]=2,[4]=1,[5]=2,[11]=2},[3]={[1]=1,[2]=2,[4]=1,[5]=2,[11]=3},[4]={[1]=1,[2]=2,[4]=1,[5]=2,[11]=4},[5]={[1]=1,[2]=2,[4]=1,[5]=2,[11]=5},[6]={[1]=1,[2]=2,[4]=1,[5]=2,[11]=6},[7]={[1]=1,[2]=2,[4]=1,[5]=2,[11]=7}};
static uint32_t cur_vs8,cur_tex_obj,cur_vb_obj,cur_ib_obj;
DF(SetRenderState){
    NOARGS;ensure_state();
    uint32_t v=a[2];
    if(a[1]<256)rs8[a[1]]=v;
    switch(a[1]){
    case 154:pt_size=api_float(v);break;
    case 155:pt_min=api_float(v);break;
    case 156:pt_sprite=v!=0;break;
    case 157:pt_scale=v!=0;break;
    case 158:pt_a=api_float(v);break;
    case 159:pt_b=api_float(v);break;
    case 160:pt_c=api_float(v);break;
    case 166:pt_max=api_float(v);break;
    case 7:st.depth_test=v!=0;break;
    case 14:st.depth_write=v!=0;break;
    case 15:st.alpha_test=v!=0;break;
    case 19:st.src=blend_of(v);break;
    case 20:st.dst=blend_of(v);break;
    case 22:st.cull=v==1?HG_CULL_NONE:v==3?HG_CULL_BACK:HG_CULL_FRONT;break; /* front is clockwise */
    case 23:st.depth_func=(uint8_t)((v-1u)&7u);break;
    case 24:st.alpha_ref=(v&255u)/255.f;break;
    case 25:st.alpha_func=(uint8_t)((v-1u)&7u);break;
    case 27:st.blend=v!=0;break;
    default:break;
    }
    return D3D_OK;
}
static void sampler_state(uint32_t type,uint32_t v,bool stage_numbers){
    D3DObj *o=cur_tex_handle&&cur_tex_handle<OBJ_MAX?&objs[cur_tex_handle]:NULL;
    if(!o||!o->hg)return;
    uint32_t addr_u=stage_numbers?13u:1u,addr_v=stage_numbers?14u:2u,mag=stage_numbers?16u:5u;
    if(type==addr_u)o->wrap_s=v==1;
    else if(type==addr_v)o->wrap_t=v==1;
    else if(type==mag)o->linear=v>=2;
    else return;
    qrx_hg_texture_sampler(o->hg,o->linear,o->wrap_s,o->wrap_t);
}
DF(SetTextureStageState){
    NOARGS;ensure_state();
    if(a[1]<8&&a[2]<32)tss8[a[1]][a[2]]=a[3];
    if(a[1]!=0)return D3D_OK;
    if(a[2]==1){tex_stage_disable=a[3]==1;tex_stage_replace=a[3]==2;st.env=tex_stage_replace?HG_ENV_REPLACE:HG_ENV_MODULATE;}
    if(a[2]==11)tex_coord_index=a[3]&0xFFFFu;             /* D3DTSS_TEXCOORDINDEX (generation flags ignored) */
    if(is8)sampler_state(a[2],a[3],true);
    return D3D_OK;
}
/* per sampler, for shader programs: the texture handle and the sampler states (D3DSAMP_*) */
static uint32_t tex9[16];
static uint32_t samp9[16][14]={[0 ... 15]={0,1,1,1,0,1,1,0,0,0,0,0,0,0}};
DF(SetSamplerState){NOARGS;if(a[1]<16&&a[2]<14)samp9[a[1]][a[2]]=a[3];if(a[1]==0)sampler_state(a[2],a[3],false);return D3D_OK;}
DF(GetSamplerState9){x86_wr32(c,a[3],a[1]<16&&a[2]<14?samp9[a[1]][a[2]]:0);return D3D_OK;}
DF(SetTexture){
    if(a[1]<16)tex9[a[1]]=a[2]?HANDLE(a[2]):0;
    if(a[1]!=0)return D3D_OK;
    cur_tex_obj=a[2];
    cur_tex_handle=a[2]?HANDLE(a[2]):0;
    return D3D_OK;
}
static bool decl_by_fvf;          /* Direct3D 9: SetFVF came after SetVertexDeclaration */
DF(SetFVF){NOARGS;fvf=a[1];decl_by_fvf=true;return D3D_OK;}
DF(GetFVF){x86_wr32(c,a[1],fvf);return D3D_OK;}
/* Direct3D 8 vertex shaders. A declaration whose single stream has the FVF order (position,
   blend weights, normal, point size, diffuse, specular, 2-float texture sets) is that FVF; without
   a function it is the fixed-function pipeline with that layout. Programmable shaders are not run:
   they are logged, and draw as the FVF of their declaration. */
#define VS8_MAX 256u
typedef struct { uint8_t stream, reg, type; uint16_t off; } VsIn;
static struct { uint32_t fvf; bool program; uint32_t *code; unsigned ncode; VsIn in[16]; unsigned nin; } vs8[VS8_MAX];
/* streams 1..15 for the shaders' declarations (stream 0 is stream_vb/stream_stride) */
static uint32_t stream_vbs[16],stream_strides[16],stream_offs[16];
static float vs_c[256][4];
static int vs_cur=-1;              /* the shader program of the current draws, -1 none */
static uint32_t vs_s0base;         /* stream 0's memory, to find a vertex's number from its address */
static unsigned vs8_n;
static void vs_parse_decl(x86cpu *c,uint32_t decl,unsigned k);
static uint32_t decl_fvf(x86cpu *c,uint32_t decl,bool *ok){
    uint32_t f=0,i;int next=0;bool pos=false;
    *ok=true;
    for(i=0;i<64;i++){
        uint32_t t=x86_rd32(c,decl+i*4u),type=t>>29;
        if(t==0xFFFFFFFFu||type==7)break;                        /* D3DVSD_END */
        if(type==1){if((t&0xFu)!=0)*ok=false;continue;}          /* D3DVSD_STREAM: only stream 0 */
        if(type==4){i+=((t>>25)&0xFu)*4u;continue;}               /* D3DVSD_CONST: count*4 dwords follow */
        if(type!=2){continue;}
        if(t&(1u<<28)){*ok=false;continue;}                      /* D3DVSD_SKIP */
        {
            uint32_t dt=(t>>16)&0xFu,reg=t&0x1Fu;
            if(reg==0){if(dt==2){f|=2;pos=true;}else if(dt==3){f|=4;pos=true;}else *ok=false;next=1;}   /* XYZ, XYZRHW */
            else if(reg==3&&next<=3){f|=0x10u;next=4;}
            else if(reg==4&&next<=4){f|=0x20u;next=5;}
            else if(reg==5&&next<=5){f|=0x40u;next=6;}
            else if(reg==6&&next<=6){f|=0x80u;next=7;}
            else if(reg>=7&&reg<=14&&(int)reg>=next){unsigned k=reg-7u;if(((f>>8)&15u)!=k)*ok=false;f=(f&~0xF00u)|((k+1u)<<8);if(dt!=1)f|=(uint32_t)(dt==0?3u:dt==2?1u:2u)<<(16+2*k);next=(int)reg+1;}
            else *ok=false;
        }
    }
    if(!pos)*ok=false;
    return f;
}
DF(CreateVertexShader8){
    /* this, declaration, function, handle out, usage */
    NOARGS;
    bool ok;uint32_t f=decl_fvf(c,a[1],&ok);
    if(vs8_n>=VS8_MAX)return D3DERR_INVALIDCALL;
    vs8[vs8_n].fvf=f;vs8[vs8_n].program=a[2]!=0;
    vs_parse_decl(c,a[1],vs8_n);
    vs8[vs8_n].code=NULL;vs8[vs8_n].ncode=0;
    if(a[2]){                                   /* the function: its tokens up to the end token */
        unsigned n=0;
        while(n<65536u&&x86_rd32(c,a[2]+n*4u)!=0x0000FFFFu)n++;
        vs8[vs8_n].code=malloc((n+1u)*4u);
        if(vs8[vs8_n].code){for(unsigned k=0;k<=n;k++)vs8[vs8_n].code[k]=x86_rd32(c,a[2]+k*4u);vs8[vs8_n].ncode=n;}
    }
    if(!a[2]&&!ok){static unsigned logged;if(logged++<20)fprintf(stderr,"[D3D] CreateVertexShader: fixed function, declaration not an FVF layout (fvf %03x)\n",(unsigned)f);}
    x86_wr32(c,a[3],0x10001u+vs8_n*2u);
    vs8_n++;
    return D3D_OK;
}
DF(SetVertexShader8){
    NOARGS;
    cur_vs8=a[1];
    vs_cur=-1;
    if(a[1]<0x10000u)fvf=a[1];
    else{uint32_t k=(a[1]-0x10001u)/2u;if(k<vs8_n){fvf=vs8[k].fvf;if(vs8[k].code&&!getenv("QRX_D3D_NOVS"))vs_cur=(int)k;}}
    return D3D_OK;
}
DF(SetVertexShaderConstant8){
    /* this, register, data, count (of 4-float constants) */
    NOARGS;
    for(uint32_t i=0;i<a[3]&&a[1]+i<256u;i++)for(int k=0;k<4;k++)vs_c[a[1]+i][k]=api_float(x86_rd32(c,a[2]+(i*4u+(uint32_t)k)*4u));
    return D3D_OK;
}
DF(GetVertexShaderConstant8){
    NOARGS;
    for(uint32_t i=0;i<a[3]&&a[1]+i<256u;i++)for(int k=0;k<4;k++){float f=vs_c[a[1]+i][k];uint32_t u;memcpy(&u,&f,4);x86_wr32(c,a[2]+(i*4u+(uint32_t)k)*4u,u);}
    return D3D_OK;
}
/* ---- vs.1.0/1.1 programs, run per vertex: the inputs from the declaration's streams, the
   outputs (oPos in clip space, oD0, oT) into the rasterizer's vertex */
static const uint8_t vs_nsrc[26]={0,1,2,2,3,2,1,1,2,2,2,2,2,2,1,1,1,2,3,1,2,2,2,2,2};
static float vs_dot(const float *x,const float *y,int n){float r=0;for(int i=0;i<n;i++)r+=x[i]*y[i];return r;}
static void vs_fetch_in(x86cpu *c,uint32_t addr,uint32_t type,float *o){
    o[0]=o[1]=o[2]=0;o[3]=1;
    switch(type){
    case 0:case 1:case 2:case 3:for(uint32_t k=0;k<=type;k++)o[k]=api_float(x86_rd32(c,addr+k*4u));break;
    case 4:{uint32_t v=x86_rd32(c,addr);o[0]=((v>>16)&255u)/255.f;o[1]=((v>>8)&255u)/255.f;o[2]=(v&255u)/255.f;o[3]=(v>>24)/255.f;break;}
    case 5:{uint32_t v=x86_rd32(c,addr);for(int k=0;k<4;k++)o[k]=(float)((v>>(8*k))&255u);break;}
    case 6:o[0]=(float)(int16_t)x86_rd16(c,addr);o[1]=(float)(int16_t)x86_rd16(c,addr+2);break;
    case 7:for(int k=0;k<4;k++)o[k]=(float)(int16_t)x86_rd16(c,addr+2u*(uint32_t)k);break;
    }
}
static void vs_parse_decl(x86cpu *c,uint32_t decl,unsigned k){
    unsigned stream=0,n=0;uint32_t off[16]={0};
    static const uint8_t tsz[8]={4,8,12,16,4,4,4,8};
    for(uint32_t i=0;i<256;i++){
        uint32_t t=x86_rd32(c,decl+i*4u),type=t>>29;
        if(t==0xFFFFFFFFu||type==7)break;
        if(type==1){if(!(t&(1u<<28)))stream=t&0xFu;continue;}
        if(type==4){                               /* D3DVSD_CONST: constants with the declaration */
            uint32_t cnt=(t>>25)&0xFu,at=t&0x7Fu;
            for(uint32_t j=0;j<cnt;j++)for(int q=0;q<4;q++)if(at+j<256u)vs_c[at+j][q]=api_float(x86_rd32(c,decl+(i+1u+j*4u+(uint32_t)q)*4u));
            i+=cnt*4u;continue;
        }
        if(type!=2)continue;
        if(t&(1u<<28)){off[stream]+=4u*((t>>16)&0xFu);continue;}   /* D3DVSD_SKIP: dwords */
        {   uint32_t dt=(t>>16)&0xFu;
            if(n<16){vs8[k].in[n]=(VsIn){(uint8_t)stream,(uint8_t)(t&0x1Fu),(uint8_t)dt,(uint16_t)off[stream]};n++;}
            off[stream]+=tsz[dt&7u];
        }
    }
    vs8[k].nin=n;
}
static void vs_run(x86cpu *c,uint32_t p,uint32_t stride,QRXHGVertex *vo){
    float v[16][4],r[12][4],oPos[4]={0,0,0,1},oD[2][4]={{1,1,1,1},{0,0,0,0}},oT[8][4];
    int a0=0;
    const uint32_t *t=vs8[vs_cur].code;unsigned n=vs8[vs_cur].ncode;
    memset(v,0,sizeof v);memset(r,0,sizeof r);memset(oT,0,sizeof oT);
    {   uint32_t idx=stride&&p>=vs_s0base?(p-vs_s0base)/stride:0;
        for(unsigned i=0;i<vs8[vs_cur].nin;i++){
            const VsIn *in=&vs8[vs_cur].in[i];
            uint32_t addr;
            if(in->stream==0)addr=p+in->off;
            else{uint32_t h=stream_vbs[in->stream];if(!h||h>=OBJ_MAX)continue;addr=objs[h].mem+idx*stream_strides[in->stream]+in->off;}
            if(in->reg<16)vs_fetch_in(c,addr,in->type,v[in->reg]);
        }
    }
    for(unsigned pc=1;pc<n;){
        uint32_t ins=t[pc++],op=ins&0xFFFFu;
        if(op==0xFFFEu){pc+=(ins>>16)&0x7FFFu;continue;}        /* comment */
        if(op==0x51u){pc+=5;continue;}                          /* def: dest and four floats */
        if(op==0)continue;
        unsigned ns=op<25?vs_nsrc[op]:(op==0x4Eu||op==0x4Fu)?1u:0u;
        if(!ns&&op!=0)return;                                   /* an instruction vs.1.1 has not */
        uint32_t dt=t[pc++];
        float s[3][4];
        uint32_t sreg[3],stype[3];
        for(unsigned j=0;j<ns;j++){
            uint32_t st_=t[pc++],ty=(st_>>28)&7u,rn=st_&0x7FFu;
            const float *src;static const float zero[4]={0,0,0,0};
            if(st_&(1u<<13))rn+=(uint32_t)a0;                   /* c[a0.x + n] */
            sreg[j]=rn;stype[j]=ty;
            src=ty==0&&rn<12?r[rn]:ty==1&&rn<16?v[rn]:ty==2&&rn<256?vs_c[rn]:zero;
            uint32_t sw=(st_>>16)&0xFFu;
            for(int k=0;k<4;k++)s[j][k]=src[(sw>>(2*k))&3u];
            uint32_t mod=(st_>>24)&0xFu;
            if(mod==1)for(int k=0;k<4;k++)s[j][k]=-s[j][k];
        }
        float d[4]={0,0,0,0};
        switch(op){
        case 1:memcpy(d,s[0],16);break;
        case 2:for(int k=0;k<4;k++)d[k]=s[0][k]+s[1][k];break;
        case 3:for(int k=0;k<4;k++)d[k]=s[0][k]-s[1][k];break;
        case 4:for(int k=0;k<4;k++)d[k]=s[0][k]*s[1][k]+s[2][k];break;
        case 5:for(int k=0;k<4;k++)d[k]=s[0][k]*s[1][k];break;
        case 6:{float x=s[0][3];x=x==1.f?1.f:x==0.f?INFINITY:1.f/x;d[0]=d[1]=d[2]=d[3]=x;break;}
        case 7:{float x=fabsf(s[0][3]);x=x==1.f?1.f:x==0.f?INFINITY:1.f/sqrtf(x);d[0]=d[1]=d[2]=d[3]=x;break;}
        case 8:d[0]=d[1]=d[2]=d[3]=vs_dot(s[0],s[1],3);break;
        case 9:d[0]=d[1]=d[2]=d[3]=vs_dot(s[0],s[1],4);break;
        case 10:for(int k=0;k<4;k++)d[k]=s[0][k]<s[1][k]?s[0][k]:s[1][k];break;
        case 11:for(int k=0;k<4;k++)d[k]=s[0][k]>=s[1][k]?s[0][k]:s[1][k];break;
        case 12:for(int k=0;k<4;k++)d[k]=s[0][k]<s[1][k]?1.f:0.f;break;
        case 13:for(int k=0;k<4;k++)d[k]=s[0][k]>=s[1][k]?1.f:0.f;break;
        case 14:case 0x4E:{float x=s[0][3];d[0]=d[1]=d[2]=d[3]=exp2f(x);if(op==0x4E){d[0]=exp2f(floorf(x));d[1]=x-floorf(x);d[3]=1;}break;}
        case 15:case 0x4F:{float x=fabsf(s[0][3]);float l=x==0?-INFINITY:log2f(x);d[0]=d[1]=d[2]=d[3]=l;if(op==0x4F&&x!=0){int e;float m=frexpf(x,&e);d[0]=(float)(e-1);d[1]=m*2.f;d[3]=1;}break;}
        case 16:{float nl=s[0][0],nh=s[0][1],pw=s[0][3];if(pw<-127.9961f)pw=-127.9961f;if(pw>127.9961f)pw=127.9961f;
            d[0]=1;d[1]=nl>0?nl:0;d[2]=nl>0&&nh>0?powf(nh,pw):0;d[3]=1;break;}
        case 17:d[0]=1;d[1]=s[0][1]*s[1][1];d[2]=s[0][2];d[3]=s[1][3];break;
        case 18:for(int k=0;k<4;k++)d[k]=s[0][k]*(s[1][k]-s[2][k])+s[2][k];break;
        case 19:for(int k=0;k<4;k++)d[k]=s[0][k]-floorf(s[0][k]);break;
        case 20:case 21:case 22:case 23:case 24:{
            int rows=op==20?4:op==21?3:op==22?4:op==23?3:2,len=op<=21?4:3;
            for(int k=0;k<rows;k++){
                const float *m;uint32_t rn=sreg[1]+(uint32_t)k;static const float zero[4]={0,0,0,0};
                m=stype[1]==2&&rn<256?vs_c[rn]:stype[1]==0&&rn<12?r[rn]:zero;
                d[k]=vs_dot(s[0],m,len);
            }
            break;}
        }
        uint32_t dty=(dt>>28)&7u,drn=dt&0x7FFu,wm=(dt>>16)&0xFu;
        float *dst=dty==0&&drn<12?r[drn]:dty==4?(drn==0?oPos:NULL):dty==5&&drn<2?oD[drn]:dty==6&&drn<8?oT[drn]:NULL;
        if(dty==3){a0=(int)floorf(d[0]+0.5f);continue;}          /* mov a0.x (rounded as the drivers did) */
        if(!dst)continue;
        for(int k=0;k<4;k++)if(wm&(1u<<k))dst[k]=d[k];
    }
    vo->x=oPos[0];vo->y=oPos[1];vo->z=oPos[2];vo->w=oPos[3];
    for(int k=0;k<4;k++){float x=oD[0][k];oD[0][k]=x<0?0:x>1?1:x;}
    vo->r=oD[0][0];vo->g=oD[0][1];vo->b=oD[0][2];vo->a=oD[0][3];
    vo->u=oT[0][0];vo->v=oT[0][1];          /* with a shader each stage reads its own oT */
}
/* Direct3D 9 vertex declarations: a single-stream layout in FVF order is that FVF (the same
   rule as Direct3D 8 above), for draws with the fixed function. The elements are kept for
   shader programs (draw_verts_sh), which read any stream and type. */
#define DECL9_MAX 512u
static uint32_t decl9_fvf[DECL9_MAX];
static unsigned decl9_n;
typedef struct { uint8_t stream, type, usage, index; uint16_t off; } Decl9El;
static struct { Decl9El el[16]; unsigned n; } decl9_el[DECL9_MAX];
static uint32_t decl9_to_fvf(x86cpu *c,uint32_t el,bool *ok){
    uint32_t f=0,off=0,i;unsigned ntex=0;bool pos=false;
    static const unsigned tsz[]={4,8,12,16,4};
    *ok=true;
    for(i=0;i<64;i++,el+=8){
        uint32_t w0=x86_rd32(c,el),w1=x86_rd32(c,el+4);
        uint32_t stream=w0&0xFFFFu,offset=w0>>16,type=w1&0xFFu,usage=(w1>>16)&0xFFu,idx=w1>>24;
        if(stream==0xFFu)break;
        if(stream!=0){*ok=false;continue;}
        if(offset!=off)*ok=false;
        if(usage==0&&type==2){f|=2;pos=true;off+=12;}
        else if(usage==9&&type==3){f|=4;pos=true;off+=16;}
        else if(usage==3&&type==2){f|=0x10u;off+=12;}
        else if(usage==4&&type==0){f|=0x20u;off+=4;}
        else if(usage==10&&type==4&&idx==0){f|=0x40u;off+=4;}
        else if(usage==10&&type==4&&idx==1){f|=0x80u;off+=4;}
        else if(usage==5&&type<=3&&idx==ntex){
            if(type!=1)f|=(uint32_t)(type==0?3u:type==2?1u:2u)<<(16+2*ntex);
            ntex++;f=(f&~0xF00u)|(ntex<<8);off+=tsz[type];
        }else{*ok=false;off+=type<5?tsz[type]:4;}
    }
    if(!pos)*ok=false;
    return f;
}
DF(CreateVertexDeclaration9){
    /* this, elements, decl out */
    bool ok;uint32_t f=decl9_to_fvf(c,a[1],&ok);
    if(decl9_n>=DECL9_MAX)return D3DERR_INVALIDCALL;
    uint32_t o=new_object(c,VT_DECL9,decl9_n+1u);
    if(!o)return 0;
    if(!ok){static unsigned logged;if(logged++<20)fprintf(stderr,"[D3D] CreateVertexDeclaration: not an FVF layout (fvf %03x)\n",(unsigned)f);}
    {   uint32_t el=a[1];unsigned n=0;
        for(unsigned i=0;i<64&&n<16;i++,el+=8){
            uint32_t w0=x86_rd32(c,el),w1=x86_rd32(c,el+4);
            if((w0&0xFFFFu)==0xFFu)break;
            if((w1&0xFFu)>=17u)continue;                         /* UNUSED */
            decl9_el[decl9_n].el[n++]=(Decl9El){(uint8_t)(w0&0xFu),(uint8_t)(w1&0xFFu),(uint8_t)((w1>>16)&0xFFu),(uint8_t)(w1>>24),(uint16_t)(w0>>16)};
        }
        decl9_el[decl9_n].n=n;
    }
    decl9_fvf[decl9_n++]=f;
    x86_wr32(c,a[2],o);
    return D3D_OK;
}
static uint32_t cur_decl9,cur_vs9,cur_ps9;
DF(SetVertexDeclaration9){
    NOARGS;
    cur_decl9=a[1];decl_by_fvf=false;
    if(a[1]){uint32_t h=HANDLE(a[1]);if(h&&h<=decl9_n)fvf=decl9_fvf[h-1u];}
    return D3D_OK;
}
DF(GetVertexDeclaration9){x86_wr32(c,a[1],cur_decl9);if(cur_decl9)x86_wr32(c,cur_decl9+8,x86_rd32(c,cur_decl9+8)+1);return D3D_OK;}
/* Direct3D 9 shader programs: vertex programs run here per vertex, pixel programs in the
   renderer (qrx_hg_program), both from include/qrx_d3dsh.h. QRX_D3D9_NOSHADERS=1: as before,
   the fixed function with the declaration's FVF. */
#define SH9_MAX 4096u
static struct { QShader sh; uint32_t hg; } *sh9[SH9_MAX];
static unsigned sh9_n;
static bool sh9_off(void){static int v=-1;if(v<0)v=getenv("QRX_D3D9_NOSHADERS")!=NULL;return v;}
static uint32_t create_shader9(x86cpu *c,const uint32_t *a,bool ps){
    uint32_t o=new_object(c,ps?VT_PS9:VT_VS9,0);
    if(!o)return 0;
    unsigned h=0;
    if(a[1]&&sh9_n+1u<SH9_MAX){
        unsigned n=0;
        while(n<65536u&&x86_rd32(c,a[1]+n*4u)!=0x0000FFFFu)n++;
        uint32_t *t=malloc((n+1u)*4u);
        if(t){
            for(unsigned k=0;k<=n;k++)t[k]=x86_rd32(c,a[1]+k*4u);
            sh9[sh9_n+1u]=calloc(1,sizeof(*sh9[0]));
            if(sh9[sh9_n+1u]&&qsh_parse(&sh9[sh9_n+1u]->sh,t,n+1u)&&sh9[sh9_n+1u]->sh.ps==ps){
                h=++sh9_n;
                if(ps&&qrx_hg_program)sh9[h]->hg=qrx_hg_program(t,n+1u);
            }else{
                static unsigned logged;
                if(logged++<20)fprintf(stderr,"[D3D] Create%sShader (Direct3D 9, version %08x): not run (%s)\n",ps?"Pixel":"Vertex",(unsigned)t[0],sh9[sh9_n+1u]?sh9[sh9_n+1u]->sh.err:"no memory");
                free(sh9[sh9_n+1u]);sh9[sh9_n+1u]=NULL;
            }
            free(t);
        }
    }
    x86_wr32(c,o+4,h);
    x86_wr32(c,a[2],o);
    return D3D_OK;
}
DF(CreateVertexShader9){return create_shader9(c,a,false);}
DF(CreatePixelShader9){return create_shader9(c,a,true);}
/* constants */
static float ps_c9[224][4];
static int32_t vs_i9[16][4],ps_i9[16][4];
static uint32_t vs_b9,ps_b9;
static uint32_t set_consts(x86cpu *c,const uint32_t *a,int which){
    /* this, start, data, count */
    uint32_t st0=a[1],p=a[2],n=a[3];
    for(uint32_t i=0;i<n;i++){
        uint32_t r=st0+i;
        switch(which){
        case 0:if(r<256)for(int k=0;k<4;k++)vs_c[r][k]=api_float(x86_rd32(c,p+(i*4u+(uint32_t)k)*4u));break;
        case 1:if(r<224)for(int k=0;k<4;k++)ps_c9[r][k]=api_float(x86_rd32(c,p+(i*4u+(uint32_t)k)*4u));break;
        case 2:if(r<16)for(int k=0;k<4;k++)vs_i9[r][k]=(int32_t)x86_rd32(c,p+(i*4u+(uint32_t)k)*4u);break;
        case 3:if(r<16)for(int k=0;k<4;k++)ps_i9[r][k]=(int32_t)x86_rd32(c,p+(i*4u+(uint32_t)k)*4u);break;
        case 4:if(r<32){if(x86_rd32(c,p+i*4u))vs_b9|=1u<<r;else vs_b9&=~(1u<<r);}break;
        case 5:if(r<32){if(x86_rd32(c,p+i*4u))ps_b9|=1u<<r;else ps_b9&=~(1u<<r);}break;
        }
    }
    return D3D_OK;
}
DF(SetVSConstF9){return set_consts(c,a,0);}
DF(SetPSConstF9){return set_consts(c,a,1);}
DF(SetVSConstI9){return set_consts(c,a,2);}
DF(SetPSConstI9){return set_consts(c,a,3);}
DF(SetVSConstB9){return set_consts(c,a,4);}
DF(SetPSConstB9){return set_consts(c,a,5);}
static uint32_t get_constsf(x86cpu *c,const uint32_t *a,bool ps){
    for(uint32_t i=0;i<a[3];i++){uint32_t r=a[1]+i;if(r>=(ps?224u:256u))break;
        for(int k=0;k<4;k++){float f=ps?ps_c9[r][k]:vs_c[r][k];uint32_t u;memcpy(&u,&f,4);x86_wr32(c,a[2]+(i*4u+(uint32_t)k)*4u,u);}}
    return D3D_OK;
}
DF(GetVSConstF9){return get_constsf(c,a,false);}
DF(GetPSConstF9){return get_constsf(c,a,true);}
DF(SetVertexShader9){NOARGS;cur_vs9=a[1];return D3D_OK;}
DF(GetVertexShader9){x86_wr32(c,a[1],cur_vs9);if(cur_vs9)x86_wr32(c,cur_vs9+8,x86_rd32(c,cur_vs9+8)+1);return D3D_OK;}
DF(SetPixelShader9){NOARGS;cur_ps9=a[1];return D3D_OK;}
DF(GetPixelShader9){x86_wr32(c,a[1],cur_ps9);if(cur_ps9)x86_wr32(c,cur_ps9+8,x86_rd32(c,cur_ps9+8)+1);return D3D_OK;}
DF(GetFunction9){NOARGS;if(a[2])x86_wr32(c,a[2],0);return D3D_OK;}
/* Queries: the GPU here has always finished (events), and everything is visible (occlusion) */
DF(CreateQuery9){
    uint32_t t=a[1];
    if(t<2u||t>16u)return D3DERR_NOTAVAILABLE;
    if(!a[2])return D3D_OK;                   /* NULL: only whether the type is supported */
    uint32_t o=new_object(c,VT_QUERY9,t);if(!o)return 0;x86_wr32(c,a[2],o);return D3D_OK;
}
DF(Query9_GetType){return HANDLE(a[0]);}
DF(Query9_GetDataSize){uint32_t t=HANDLE(a[0]);return t==10u?8u:t==8u||t==9u?4u:t==11u||t==12u?8u:4u;}
DF(Query9_GetData){
    uint32_t t=HANDLE(a[0]),out=a[1],n=a[2];
    if(out&&n>=4u){
        x86_wr32(c,out,t==9u?640u*480u:t==10u?(uint32_t)lg_frame:1u);   /* occlusion: pixels; timestamp: a counter */
        for(uint32_t i=4;i<n&&i<64u;i+=4)x86_wr32(c,out+i,t==11u&&i==8u?1u:0u);
        if(t==12u&&n>=8u){x86_wr32(c,out,1000000u);x86_wr32(c,out+4,0);}   /* TIMESTAMPFREQ */
    }
    return D3D_OK;
}
DF(TestCooperativeLevel){NOARGS;return D3D_OK;}
/* ---- geometry */
static unsigned fvf_stride(uint32_t f){
    unsigned s=0;
    switch(f&0xEu){case 2:s=12;break;case 4:s=16;break;default:s=12+4u*(((f&0xEu)-6u)/2u+1u);break;}
    if(f&0x10u)s+=12;
    if(f&0x20u)s+=4;
    if(f&0x40u)s+=4;
    if(f&0x80u)s+=4;
    s+=8u*((f>>8)&15u);
    return s;
}
static float vtx_psize;          /* D3DFVF_PSIZE of the vertex read last */
static uint32_t lg_rs[256];
/* Fixed-function lighting of the DirectX 7 device, for programs that set a material (Blitz3D fades
   and tints its entities so): emissive + ambient + the lights' diffuse by N.L, alpha from the
   diffuse source. Untransformed vertices only; specular is left out. */
typedef struct { uint32_t type; float dif[4], amb[4], pos[3], dir[3], range, a0, a1, a2; bool on; } LgLight;
static LgLight lg_lights[8];
static float lg_mat[4][4];                /* diffuse, ambient, specular, emissive: r g b a */
static bool lg_mat_set, lg_light_draw;
static void argb4(uint32_t c,float *o){o[0]=((c>>16)&255u)/255.f;o[1]=((c>>8)&255u)/255.f;o[2]=(c&255u)/255.f;o[3]=(c>>24)/255.f;}
static void lg_light_vertex(float x,float y,float z,const float *n,bool has_col,uint32_t col,QRXHGVertex *v){
    float vc[4]={1,1,1,1},dif[4],amb[4],emi[4],out[3],ga[4];
    if(has_col)argb4(col,vc);
    /* COLORVERTEX (141): the material sources (145 diffuse, 147 ambient, 148 emissive) 0 material, 1 color1 */
    bool cv=lg_rs[141]!=0&&has_col;
    for(int k=0;k<4;k++){dif[k]=cv&&lg_rs[145]==1?vc[k]:lg_mat[0][k];amb[k]=cv&&lg_rs[147]==1?vc[k]:lg_mat[1][k];emi[k]=cv&&lg_rs[148]==1?vc[k]:lg_mat[3][k];}
    argb4(lg_rs[139],ga);                 /* AMBIENT */
    for(int k=0;k<3;k++)out[k]=emi[k]+ga[k]*amb[k];
    const float *w=m_world.m;
    float px=x*w[0]+y*w[4]+z*w[8]+w[12],py=x*w[1]+y*w[5]+z*w[9]+w[13],pz=x*w[2]+y*w[6]+z*w[10]+w[14];
    float nx=0,ny=0,nz=0;
    if(n){nx=n[0]*w[0]+n[1]*w[4]+n[2]*w[8];ny=n[0]*w[1]+n[1]*w[5]+n[2]*w[9];nz=n[0]*w[2]+n[1]*w[6]+n[2]*w[10];
        float l=sqrtf(nx*nx+ny*ny+nz*nz);if(l>0){nx/=l;ny/=l;nz/=l;}}
    for(int i=0;i<8;i++){
        const LgLight *L=&lg_lights[i];
        if(!L->on)continue;
        float lx,ly,lz,att=1.f;
        if(L->type==3){lx=-L->dir[0];ly=-L->dir[1];lz=-L->dir[2];}
        else{
            lx=L->pos[0]-px;ly=L->pos[1]-py;lz=L->pos[2]-pz;
            float d=sqrtf(lx*lx+ly*ly+lz*lz);
            if(L->range>0&&d>L->range)continue;
            float q=L->a0+L->a1*d+L->a2*d*d;att=q>0?1.f/q:1.f;
        }
        float l=sqrtf(lx*lx+ly*ly+lz*lz);if(l>0){lx/=l;ly/=l;lz/=l;}
        float nl=n?nx*lx+ny*ly+nz*lz:0;if(nl<0)nl=0;
        for(int k=0;k<3;k++)out[k]+=att*(L->amb[k]*amb[k]+L->dif[k]*dif[k]*nl);
    }
    v->r=out[0]>1?1:out[0];v->g=out[1]>1?1:out[1];v->b=out[2]>1?1:out[2];v->a=dif[3]>1?1:dif[3]<0?0:dif[3];
}
static uint32_t rv_stride;            /* the stride of the draw (for the shader's vertex number) */
static void read_vertex(x86cpu *c,uint32_t p,const M4 *wvp,QRXHGVertex *v){
    if(vs_cur>=0){vs_run(c,p,rv_stride,v);return;}
    float x=api_float(x86_rd32(c,p)),y=api_float(x86_rd32(c,p+4)),z=api_float(x86_rd32(c,p+8));
    uint32_t q=p+12;
    if((fvf&0xEu)==4){
        float rhw=api_float(x86_rd32(c,q));q+=4;
        float w=rhw>0?1.f/rhw:1.f;
        float vw=st.vw>0?(float)st.vw:(float)bb_w,vh=st.vh>0?(float)st.vh:(float)bb_h;
        v->x=(2.f*x/vw-1.f)*w;v->y=(1.f-2.f*y/vh)*w;v->z=z*w;v->w=w;
    }else{
        const float *m=wvp->m;
        v->x=x*m[0]+y*m[4]+z*m[8]+m[12];
        v->y=x*m[1]+y*m[5]+z*m[9]+m[13];
        v->z=x*m[2]+y*m[6]+z*m[10]+m[14];
        v->w=x*m[3]+y*m[7]+z*m[11]+m[15];
    }
    float nrm[3];bool has_n=false;
    if(fvf&0x10u){nrm[0]=api_float(x86_rd32(c,q));nrm[1]=api_float(x86_rd32(c,q+4));nrm[2]=api_float(x86_rd32(c,q+8));has_n=true;q+=12;}
    if(fvf&0x20u){vtx_psize=api_float(x86_rd32(c,q));q+=4;}
    v->r=v->g=v->b=v->a=1.f;
    uint32_t col=0;
    if(fvf&0x40u){
        col=x86_rd32(c,q);q+=4;
        v->r=((col>>16)&255u)/255.f;v->g=((col>>8)&255u)/255.f;v->b=(col&255u)/255.f;v->a=(col>>24)/255.f;
    }
    if(lg_light_draw&&(fvf&0xEu)!=4)lg_light_vertex(x,y,z,has_n?nrm:NULL,(fvf&0x40u)!=0,col,v);
    if(fvf&0x80u)q+=4;
    v->u=v->v=0;
    if((fvf>>8)&15u){
        /* the set stage 0 names, when the vertex has it (3DMark2000's lightmapped Game 2 draws
           its base textures from set 1, its lightmaps from set 0) */
        if(tex_coord_index<((fvf>>8)&15u))q+=8u*tex_coord_index;
        v->u=api_float(x86_rd32(c,q));v->v=api_float(x86_rd32(c,q+4));
    }
}
#define MAX_PRIM_VERTS 196608u
static QRXHGVertex *scratch_tri;
/* type: 4 list, 5 strip, 6 fan. Vertices come from a reader. */
static uint32_t index_count(uint32_t type,uint32_t prims){
    switch(type){case 4:return prims*3;case 5:case 6:return prims+2;default:return 0;}
}
static uint32_t legacy_tex_override;
static bool legacy_tex_active;
/* Point lists (1) as squares, point sprites with their own 0..1 coordinates; line lists (2)
   and strips (3) as quads one pixel wide. The software renderer and GL draw triangles only. */
static void draw_points_lines(x86cpu *c,uint32_t type,uint32_t prims,uint32_t base,uint32_t stride,uint32_t indices,bool idx32,uint32_t first,const M4 *wvp){
    uint32_t n=type==1?prims:type==2?prims*2u:prims+1u,out=0;
    float vw=st.vw>0?(float)st.vw:(float)bb_w,vh=st.vh>0?(float)st.vh:(float)bb_h;
    if(!n)return;
    QRXHGVertex p[2];
    uint8_t cull=st.cull;
    st.texture=0;
    if(legacy_tex_active){if(!tex_stage_disable)st.texture=legacy_tex_override;}
    else if(cur_tex_handle&&cur_tex_handle<OBJ_MAX&&!tex_stage_disable)st.texture=objs[cur_tex_handle].hg;
    st.cull=HG_CULL_NONE;
    for(uint32_t i=0;i<n;i++){
        if(out+6u>MAX_PRIM_VERTS){qrx_hg_triangles(&st,scratch_tri,out);out=0;}   /* 65535 sprites at once: in parts */
        uint32_t ii=i;
        if(indices)ii=idx32?x86_rd32(c,indices+i*4u):x86_rd16(c,indices+i*2u);else ii+=first;
        vtx_psize=pt_size;
        read_vertex(c,base+ii*stride,wvp,&p[type==1?0:i&1u]);
        if(type==1){
            float sz=vtx_psize,w=p[0].w;
            if(pt_scale&&(fvf&0xEu)!=4){float d=w>0?w:-w,k=pt_a+pt_b*d+pt_c*d*d;sz=k>0?vh*sz*sqrtf(1.f/k):sz;}
            if(sz<pt_min)sz=pt_min;
            if(sz>pt_max)sz=pt_max;
            if(sz<1.f)sz=1.f;
            float hx=sz/vw*w,hy=sz/vh*w;
            QRXHGVertex q[4];
            for(int k=0;k<4;k++){
                q[k]=p[0];
                q[k].x+=(k==1||k==2)?hx:-hx;q[k].y+=(k>=2)?-hy:hy;
                if(pt_sprite){q[k].u=(k==1||k==2)?1.f:0.f;q[k].v=k>=2?1.f:0.f;}
            }
            scratch_tri[out++]=q[0];scratch_tri[out++]=q[1];scratch_tri[out++]=q[2];
            scratch_tri[out++]=q[0];scratch_tri[out++]=q[2];scratch_tri[out++]=q[3];
        }else if((type==2&&(i&1u))||(type==3&&i>0)){
            QRXHGVertex *s0=&p[(i-1u)&1u],*s1=&p[i&1u];
            float dx=s1->x/(s1->w?s1->w:1.f)-s0->x/(s0->w?s0->w:1.f),dy=s1->y/(s1->w?s1->w:1.f)-s0->y/(s0->w?s0->w:1.f);
            float len=sqrtf(dx*dx*vw*vw+dy*dy*vh*vh);
            float nx=len>0?-dy*vh/len/vw:1.f/vw,ny=len>0?dx*vw/len/vh:0.f;   /* one pixel across, in NDC */
            QRXHGVertex q[4]={*s0,*s1,*s1,*s0};
            q[0].x+=nx*s0->w;q[0].y+=ny*s0->w;q[1].x+=nx*s1->w;q[1].y+=ny*s1->w;
            q[2].x-=nx*s1->w;q[2].y-=ny*s1->w;q[3].x-=nx*s0->w;q[3].y-=ny*s0->w;
            scratch_tri[out++]=q[0];scratch_tri[out++]=q[1];scratch_tri[out++]=q[2];
            scratch_tri[out++]=q[0];scratch_tri[out++]=q[2];scratch_tri[out++]=q[3];
        }
    }
    if(out)qrx_hg_triangles(&st,scratch_tri,out);
    st.cull=cull;
}

/* ---- Direct3D 9 draws with shader programs. Each vertex once (a small cache by index), the
   vertex program's outputs matched to the pixel program's inputs by semantics. Without a vertex
   program the fixed-function vertex feeds the pixel program (COLOR0/1, TEXCOORD#); without a
   pixel program the vertex program's POSITION, COLOR0 and TEXCOORD0 feed the fixed function. */
static void fetch9(x86cpu *c,uint32_t addr,unsigned type,float *o){
    o[0]=o[1]=o[2]=0;o[3]=1;
    switch(type){
    case 8:{uint32_t v=x86_rd32(c,addr);for(int k=0;k<4;k++)o[k]=((v>>(8*k))&255u)/255.f;break;}
    case 9:for(int k=0;k<2;k++){float f=(float)(int16_t)x86_rd16(c,addr+2u*(uint32_t)k)/32767.f;o[k]=f<-1?-1:f;}break;
    case 10:for(int k=0;k<4;k++){float f=(float)(int16_t)x86_rd16(c,addr+2u*(uint32_t)k)/32767.f;o[k]=f<-1?-1:f;}break;
    case 11:for(int k=0;k<2;k++)o[k]=x86_rd16(c,addr+2u*(uint32_t)k)/65535.f;break;
    case 12:for(int k=0;k<4;k++)o[k]=x86_rd16(c,addr+2u*(uint32_t)k)/65535.f;break;
    case 13:{uint32_t v=x86_rd32(c,addr);o[0]=(float)(v&1023u);o[1]=(float)((v>>10)&1023u);o[2]=(float)((v>>20)&1023u);break;}
    case 14:{uint32_t v=x86_rd32(c,addr);for(int k=0;k<3;k++){int32_t q=(int32_t)((v>>(10*k))&1023u);if(q&512)q-=1024;float f=q/511.f;o[k]=f<-1?-1:f;}break;}
    case 15:case 16:{
        for(int k=0;k<(type==15?2:4);k++){
            uint16_t h=x86_rd16(c,addr+2u*(uint32_t)k);uint32_t sgn=(h>>15)&1u,e=(h>>10)&31u,m=h&1023u;float f;
            if(e==0)f=ldexpf((float)m,-24);else if(e==31)f=m?NAN:INFINITY;else f=ldexpf((float)(m|1024u),(int)e-25);
            o[k]=sgn?-f:f;
        }
        break;}
    default:vs_fetch_in(c,addr,type,o);break;
    }
}
/* the FVF as a declaration (stream 0) */
static unsigned fvf_decl(uint32_t f,Decl9El *el){
    unsigned n=0,off=0;
    if((f&0xEu)==4){el[n++]=(Decl9El){0,3,QSH_POSITIONT,0,(uint16_t)off};off+=16;}
    else{el[n++]=(Decl9El){0,2,QSH_POSITION,0,(uint16_t)off};off+=12;
        unsigned nb=(f&0xEu)>=6?((f&0xEu)-6u)/2u+1u:0;
        if(nb){el[n++]=(Decl9El){0,(uint8_t)(nb-1u),QSH_BLENDWEIGHT,0,(uint16_t)off};off+=4u*nb;}}
    if(f&0x10u){el[n++]=(Decl9El){0,2,QSH_NORMAL,0,(uint16_t)off};off+=12;}
    if(f&0x20u){el[n++]=(Decl9El){0,0,QSH_PSIZE,0,(uint16_t)off};off+=4;}
    if(f&0x40u){el[n++]=(Decl9El){0,4,QSH_COLOR,0,(uint16_t)off};off+=4;}
    if(f&0x80u){el[n++]=(Decl9El){0,4,QSH_COLOR,1,(uint16_t)off};off+=4;}
    for(unsigned k=0;k<((f>>8)&15u)&&n<16;k++){
        unsigned fmt=(f>>(16+2*k))&3u,cnt=fmt==0?2:fmt==1?3:fmt==2?4:1;
        el[n++]=(Decl9El){0,(uint8_t)(cnt-1u),QSH_TEXCOORD,(uint8_t)k,(uint16_t)off};off+=4u*cnt;
    }
    return n;
}
static QShCtx sh_x;
#define SHV_MAXF (4u+4u*QSH_MAXIO)
static float *shv_tri;             /* the triangles' vertices, nf floats each */
static float *shv_cache;           /* shaded vertices by cache slot */
static int32_t shv_key[4096];
static bool draw_verts_sh(x86cpu *c,uint32_t type,uint32_t prims,uint32_t base,uint32_t stride,uint32_t indices,bool idx32,uint32_t first,const M4 *wvp){
    if(sh9_off())return false;
    const QShader *vs=NULL,*ps=NULL;uint32_t ps_hg=0;
    if(cur_vs9){uint32_t h=HANDLE(cur_vs9);if(h&&h<SH9_MAX&&sh9[h])vs=&sh9[h]->sh;}
    if(cur_ps9&&qrx_hg_triangles_prog){uint32_t h=HANDLE(cur_ps9);if(h&&h<SH9_MAX&&sh9[h]&&sh9[h]->hg){ps=&sh9[h]->sh;ps_hg=sh9[h]->hg;}}
    if(!vs&&!ps)return false;
    if(vs&&vs->pos_slot<0)return false;
    /* the declaration */
    Decl9El fe[16];const Decl9El *el;unsigned nel;
    if(cur_decl9&&!decl_by_fvf){uint32_t h=HANDLE(cur_decl9);if(!h||h>decl9_n)return false;el=decl9_el[h-1u].el;nel=decl9_el[h-1u].n;}
    else{nel=fvf_decl(fvf,fe);el=fe;}
    /* vertex program inputs -> declaration elements */
    int in_el[QSH_MAXIO];
    if(vs)for(unsigned k=0;k<vs->nin;k++){
        in_el[k]=-1;
        for(unsigned e=0;e<nel;e++){
            unsigned u=el[e].usage;if(u==QSH_POSITIONT)u=QSH_POSITION;
            if(u==vs->in[k].usage&&el[e].index==vs->in[k].index){in_el[k]=(int)e;break;}
        }
    }
    /* pixel program inputs <- vertex program outputs */
    unsigned nv=ps?ps->nin:0,nf=4u+4u*nv;
    int vary_src[QSH_MAXIO];
    for(unsigned j=0;j<nv;j++){
        vary_src[j]=-1;
        if(vs)for(unsigned k=0;k<vs->nout;k++)if(vs->out[k].usage==ps->in[j].usage&&vs->out[k].index==ps->in[j].index){vary_src[j]=(int)k;break;}
    }
    int o_col=-1,o_tex=-1;
    if(vs&&!ps)for(unsigned k=0;k<vs->nout;k++){
        if(vs->out[k].usage==QSH_COLOR&&vs->out[k].index==0)o_col=(int)k;
        if(vs->out[k].usage==QSH_TEXCOORD&&vs->out[k].index==tex_coord_index)o_tex=(int)k;
    }
    uint32_t n=index_count(type,prims);
    if(!n||prims*3u>MAX_PRIM_VERTS)return false;
    unsigned of=ps?nf:10u;                         /* floats per output vertex */
    if(!shv_tri)shv_tri=malloc((size_t)MAX_PRIM_VERTS*SHV_MAXF*sizeof(float));
    if(!shv_cache)shv_cache=malloc(4096u*SHV_MAXF*sizeof(float));
    if(!shv_tri||!shv_cache)return false;
    memset(shv_key,0xFF,sizeof shv_key);
    QShCtx *x=&sh_x;
    x->c=(const float (*)[4])vs_c;x->nc=256;x->ci=(const int32_t (*)[4])vs_i9;x->cb=vs_b9;x->sample=NULL;
    QRXHGVertex hv;
    /* one vertex into dst (of floats) */
#define SHADE(ii,dst) do{ \
        uint32_t ii_=(ii),p_=base+ii_*stride;float *d_=(dst); \
        if(vs){ \
            uint32_t vn_=stride&&p_>=vs_s0base?(p_-vs_s0base)/stride:ii_; \
            for(unsigned k_=0;k_<vs->nin;k_++){ \
                if(in_el[k_]<0){x->in[k_][0]=x->in[k_][1]=x->in[k_][2]=0;x->in[k_][3]=1;continue;} \
                const Decl9El *e_=&el[in_el[k_]];uint32_t a_; \
                if(e_->stream==0)a_=p_+e_->off; \
                else{uint32_t h_=stream_vbs[e_->stream];if(!h_||h_>=OBJ_MAX){x->in[k_][0]=x->in[k_][1]=x->in[k_][2]=0;x->in[k_][3]=1;continue;} \
                    a_=objs[h_].mem+stream_offs[e_->stream]+vn_*stream_strides[e_->stream]+e_->off;} \
                fetch9(c,a_,e_->type,x->in[k_]); \
            } \
            for(unsigned k_=0;k_<vs->nout;k_++){x->out[k_][0]=x->out[k_][1]=x->out[k_][2]=0;x->out[k_][3]=vs->out[k_].usage==QSH_COLOR?1.f:0.f;} \
            qsh_run(vs,x); \
            memcpy(d_,x->out[vs->pos_slot],16); \
            if(ps){for(unsigned j_=0;j_<nv;j_++){if(vary_src[j_]>=0)memcpy(d_+4+4*j_,x->out[vary_src[j_]],16);else memset(d_+4+4*j_,0,16);}} \
            else{QRXHGVertex *v_=(QRXHGVertex *)d_; \
                if(o_col>=0){float *q_=x->out[o_col];v_->r=q_[0]<0?0:q_[0]>1?1:q_[0];v_->g=q_[1]<0?0:q_[1]>1?1:q_[1];v_->b=q_[2]<0?0:q_[2]>1?1:q_[2];v_->a=q_[3]<0?0:q_[3]>1?1:q_[3];} \
                else v_->r=v_->g=v_->b=v_->a=1.f; \
                if(o_tex>=0){v_->u=x->out[o_tex][0];v_->v=x->out[o_tex][1];}else v_->u=v_->v=0; } \
        }else{ \
            read_vertex(c,p_,wvp,&hv); \
            d_[0]=hv.x;d_[1]=hv.y;d_[2]=hv.z;d_[3]=hv.w; \
            for(unsigned j_=0;j_<nv;j_++){float *q_=d_+4+4*j_;q_[0]=q_[1]=q_[2]=0;q_[3]=0; \
                if(ps->in[j_].usage==QSH_COLOR&&ps->in[j_].index==0){q_[0]=hv.r;q_[1]=hv.g;q_[2]=hv.b;q_[3]=hv.a;} \
                else if(ps->in[j_].usage==QSH_TEXCOORD){ \
                    for(unsigned e_=0;e_<nel;e_++)if(el[e_].usage==QSH_TEXCOORD&&el[e_].index==ps->in[j_].index&&el[e_].stream==0){fetch9(c,p_+el[e_].off,el[e_].type,q_);break;} } \
                else if(ps->in[j_].usage==QSH_COLOR&&ps->in[j_].index==1){ \
                    for(unsigned e_=0;e_<nel;e_++)if(el[e_].usage==QSH_COLOR&&el[e_].index==1&&el[e_].stream==0){fetch9(c,p_+el[e_].off,el[e_].type,q_);break;} } } \
        } }while(0)
#define FETCHV(i,dst) do{ \
        uint32_t ii=(i); \
        if(indices)ii=idx32?x86_rd32(c,indices+ii*4u):x86_rd16(c,indices+ii*2u); \
        else ii+=first; \
        unsigned slot_=ii&4095u; \
        if(shv_key[slot_]!=(int32_t)ii){SHADE(ii,shv_cache+(size_t)slot_*SHV_MAXF);shv_key[slot_]=(int32_t)ii;} \
        memcpy((dst),shv_cache+(size_t)slot_*SHV_MAXF,of*sizeof(float)); }while(0)
    uint32_t out=0;
    float va[SHV_MAXF],vb[SHV_MAXF],vd[SHV_MAXF];
#define TRI(p) (shv_tri+(size_t)(p)*of)
    if(type==4){for(uint32_t i=0;i<n;i++){FETCHV(i,TRI(out));out++;}}
    else if(type==5){
        FETCHV(0,va);FETCHV(1,vb);
        for(uint32_t i=2;i<n;i++){
            FETCHV(i,vd);
            if(i&1u){memcpy(TRI(out),vb,of*4);memcpy(TRI(out+1),va,of*4);}else{memcpy(TRI(out),va,of*4);memcpy(TRI(out+1),vb,of*4);}
            memcpy(TRI(out+2),vd,of*4);out+=3;
            memcpy(va,vb,of*4);memcpy(vb,vd,of*4);
        }
    }else{
        FETCHV(0,va);FETCHV(1,vb);
        for(uint32_t i=2;i<n;i++){
            FETCHV(i,vd);
            memcpy(TRI(out),va,of*4);memcpy(TRI(out+1),vb,of*4);memcpy(TRI(out+2),vd,of*4);out+=3;
            memcpy(vb,vd,of*4);
        }
    }
#undef TRI
#undef FETCHV
#undef SHADE
    {static int nc=-1;if(nc<0)nc=getenv("QRX_D3D_NOCULL")!=NULL;if(nc)st.cull=HG_CULL_NONE;}
    if(qrx_d3d8_tracing()&&out)
        fprintf(stderr,"[D3D9S] f%llu type %u prims %u vs %d ps %d nv %u blend %d %u/%u z %d%d cull %u vp %d,%d %dx%d v0 %.3g %.3g %.3g %.3g\n",(unsigned long long)lg_frame,(unsigned)type,(unsigned)prims,
            vs?1:0,ps?1:0,nv,st.blend,st.src,st.dst,st.depth_test,st.depth_write,st.cull,st.vx,st.vy,st.vw,st.vh,shv_tri[0],shv_tri[1],shv_tri[2],shv_tri[3]);
    if(ps){
        static QRXHGProgState P;
        P.s=st;P.program=ps_hg;P.nvary=nv;
        for(int k=0;k<16;k++){
            uint32_t h=tex9[k];
            P.tex[k]=h&&h<OBJ_MAX?objs[h].hg:0;
            uint32_t au=samp9[k][1],av=samp9[k][2];
            P.samp[k]=(uint8_t)((samp9[k][5]>=2||samp9[k][6]>=2?HG_SAMP_LINEAR:0)|(au==1?HG_SAMP_WRAP_S:au==2||au==5?HG_SAMP_MIRROR_S:0)|(av==1?HG_SAMP_WRAP_T:av==2||av==5?HG_SAMP_MIRROR_T:0));
        }
        memcpy(P.c,ps_c9,sizeof P.c);memcpy(P.ci,ps_i9,sizeof P.ci);P.cb=ps_b9;
        qrx_hg_triangles_prog(&P,shv_tri,out);
    }else{
        st.texture=0;
        if(cur_tex_handle&&cur_tex_handle<OBJ_MAX&&!tex_stage_disable)st.texture=objs[cur_tex_handle].hg;
        qrx_hg_triangles(&st,(const QRXHGVertex *)shv_tri,out);
    }
    return true;
}
static void draw_verts(x86cpu *c,uint32_t type,uint32_t prims,uint32_t base,uint32_t stride,uint32_t indices,bool idx32,uint32_t first){
    ensure_state();
    rv_stride=stride;
    if(!scratch_tri)scratch_tri=malloc(MAX_PRIM_VERTS*sizeof(QRXHGVertex));
    M4 wv,wvp;
    mul(&wv,&m_world,&m_view);mul(&wvp,&wv,&m_proj);
    if(type>=1&&type<=3){draw_points_lines(c,type,prims,base,stride,indices,idx32,first,&wvp);return;}
    if(!is8&&!legacy_tex_active&&(cur_vs9||cur_ps9)&&draw_verts_sh(c,type,prims,base,stride,indices,idx32,first,&wvp))return;
    uint32_t n=index_count(type,prims);
    if(!n||prims*3u>MAX_PRIM_VERTS){
        static unsigned logged;
        if(logged++<20)fprintf(stderr,"[D3D] draw of type %u, %u primitives: not drawn\n",(unsigned)type,(unsigned)prims);
        return;
    }
    uint32_t out=0;
    QRXHGVertex a,b,d;
#define FETCH(i,dst) do{ \
        uint32_t ii=(i); \
        if(indices)ii=idx32?x86_rd32(c,indices+ii*4u):x86_rd16(c,indices+ii*2u); \
        else ii+=first; \
        read_vertex(c,base+ii*stride,&wvp,&(dst)); }while(0)
    if(type==4){
        for(uint32_t i=0;i<n;i++)FETCH(i,scratch_tri[out++]);
    }else if(type==5){
        FETCH(0,a);FETCH(1,b);
        for(uint32_t i=2;i<n;i++){
            FETCH(i,d);
            if(i&1u){scratch_tri[out++]=b;scratch_tri[out++]=a;scratch_tri[out++]=d;}
            else{scratch_tri[out++]=a;scratch_tri[out++]=b;scratch_tri[out++]=d;}
            a=b;b=d;
        }
    }else{
        FETCH(0,a);FETCH(1,b);
        for(uint32_t i=2;i<n;i++){
            FETCH(i,d);
            scratch_tri[out++]=a;scratch_tri[out++]=b;scratch_tri[out++]=d;
            b=d;
        }
    }
#undef FETCH
    st.texture=0;
    if(legacy_tex_active){if(!tex_stage_disable)st.texture=legacy_tex_override;}
    else if(cur_tex_handle&&cur_tex_handle<OBJ_MAX&&!tex_stage_disable)st.texture=objs[cur_tex_handle].hg;
    {   /* QRX_D3D8_TRACE=first:last: the Direct3D 8/9 draws of those frames on stderr */
        if(!legacy_tex_active&&qrx_d3d8_tracing()&&out)
            fprintf(stderr,"[D3D8T] f%llu type %u prims %u fvf %x stride %u tex %u blend %d %u/%u z %d%d/%u cull %u at %d/%u cw %d vp %d,%d %dx%d v0 %.3g %.3g %.3g %.3g rgba %.2f %.2f %.2f %.2f uv %.3g %.3g\n",
                (unsigned long long)lg_frame,(unsigned)type,(unsigned)prims,(unsigned)fvf,(unsigned)stride,(unsigned)st.texture,st.blend,st.src,st.dst,st.depth_test,st.depth_write,st.depth_func,st.cull,
                st.alpha_test,st.alpha_func,st.color_write,st.vx,st.vy,st.vw,st.vh,scratch_tri[0].x,scratch_tri[0].y,scratch_tri[0].z,scratch_tri[0].w,
                scratch_tri[0].r,scratch_tri[0].g,scratch_tri[0].b,scratch_tri[0].a,scratch_tri[0].u,scratch_tri[0].v);
    }
    {static int nc=-1;if(nc<0)nc=getenv("QRX_D3D_NOCULL")!=NULL;if(nc)st.cull=HG_CULL_NONE;}   /* debugging: draw both faces */
    qrx_hg_triangles(&st,scratch_tri,out);
}
/* For Direct3D 5 to 7: a chosen texture and 16-bit indices, with the array as vertex base. */
static void draw_verts_tex(x86cpu *c,uint32_t type,uint32_t prims,uint32_t verts,uint32_t stride,uint32_t idx,uint32_t tex){
    legacy_tex_override=tex;legacy_tex_active=true;
    draw_verts(c,type,prims,verts,stride,idx,false,0);
    legacy_tex_active=false;
}
DF(DrawPrimitiveUP){vs_s0base=a[3];draw_verts(c,a[1],a[2],a[3],a[4],0,false,0);return D3D_OK;}
DF(DrawIndexedPrimitiveUP9){
    /* this, type, minindex, numverts, prims, indices, fmt, vertices, stride */
    vs_s0base=a[7];
    draw_verts(c,a[1],a[4],a[7],a[8],a[5],a[6]==102,0);
    return D3D_OK;
}
DF(DrawPrimitive){
    if(!stream_vb)return D3DERR_INVALIDCALL;
    vs_s0base=objs[stream_vb].mem+stream_offset;
    draw_verts(c,a[1],a[3],objs[stream_vb].mem+stream_offset,stream_stride,0,false,a[2]);
    return D3D_OK;
}
static void draw_indexed(x86cpu *c,uint32_t type,int32_t base_v,uint32_t start,uint32_t prims){
    if(!stream_vb||!index_ib)return;
    D3DObj *ib=&objs[index_ib];
    bool idx32=ib->format==102;
    vs_s0base=objs[stream_vb].mem+stream_offset;
    draw_verts(c,type,prims,objs[stream_vb].mem+stream_offset+(uint32_t)base_v*stream_stride,stream_stride,ib->mem+start*(idx32?4u:2u),idx32,0);
}
DF(DrawIndexedPrimitive9){draw_indexed(c,a[1],(int32_t)a[2],a[5],a[6]);return D3D_OK;}
DF(DrawIndexedPrimitive8){draw_indexed(c,a[1],base_vertex,a[4],a[5]);return D3D_OK;}
DF(SetStreamSource9){
    if(a[1]<16){stream_vbs[a[1]]=a[2]?HANDLE(a[2]):0;stream_strides[a[1]]=a[4];stream_offs[a[1]]=a[3];}
    if(a[1]!=0)return D3D_OK;
    stream_vb=a[2]?HANDLE(a[2]):0;stream_offset=a[3];stream_stride=a[4];
    return D3D_OK;
}
DF(SetStreamSource8){
    if(a[1]<16){stream_vbs[a[1]]=a[2]?HANDLE(a[2]):0;stream_strides[a[1]]=a[3];}
    if(a[1]!=0)return D3D_OK;
    cur_vb_obj=a[2];
    stream_vb=a[2]?HANDLE(a[2]):0;stream_offset=0;stream_stride=a[3];
    return D3D_OK;
}
DF(SetIndices9){index_ib=a[1]?HANDLE(a[1]):0;return D3D_OK;}
DF(SetIndices8){cur_ib_obj=a[1];index_ib=a[1]?HANDLE(a[1]):0;base_vertex=(int32_t)a[2];return D3D_OK;}

/* ---- state blocks (Direct3D 8 and 9). Every Set call of the device is noted with its arguments
   (pointer arguments with the data they point to). A block is a list of such calls: recorded
   between BeginStateBlock and EndStateBlock (not applied then), or a snapshot of the noted state
   for CreateStateBlock; Capture takes the current values of its calls, Apply replays them. The
   DirectX SDK's CD3DFont sets its font texture and states so (Rocket Club). */
enum { SBK_RS=1,SBK_TSS,SBK_SAMP,SBK_TEX,SBK_FVF,SBK_TRANS,SBK_VP,SBK_VS,SBK_PS,SBK_DECL,SBK_STREAM,SBK_IDX,
       SBK_VSF,SBK_VSI,SBK_VSB,SBK_PSF,SBK_PSI,SBK_PSB,SBK_VSC8 };
typedef struct { uint32_t k,seq; QRXHostApiFn fn; uint32_t a[6]; uint8_t bl,bi,used; uint8_t blob[64]; } SbEnt;
typedef struct { SbEnt *e; unsigned n,cap; int type; bool live; } SBlock;
#define SB_CUR 16384u
static SbEnt sb_cur[SB_CUR];
static SBlock *sbs; static unsigned sbs_n;
static unsigned sb_rec;           /* the block being recorded (index+1), 0 none */
static uint32_t sb_seq;
static bool sb_pixel_kind(uint32_t k){k>>=24;return k==SBK_RS||k==SBK_TSS||k==SBK_SAMP||k==SBK_PS||k==SBK_PSF||k==SBK_PSI||k==SBK_PSB;}
static bool sb_vertex_kind(uint32_t k){k>>=24;return k==SBK_RS||k==SBK_FVF||k==SBK_VS||k==SBK_DECL||k==SBK_VSF||k==SBK_VSI||k==SBK_VSB||k==SBK_VSC8||k==SBK_TSS;}
static SbEnt *sb_cur_slot(uint32_t k,bool add){
    uint32_t i=(k*2654435761u)>>18&(SB_CUR-1u);
    for(unsigned n=0;n<SB_CUR;n++,i=(i+1u)&(SB_CUR-1u)){
        if(sb_cur[i].used&&sb_cur[i].k==k)return &sb_cur[i];
        if(!sb_cur[i].used){if(!add)return NULL;sb_cur[i].used=1;sb_cur[i].k=k;return &sb_cur[i];}
    }
    return NULL;
}
static SbEnt *sb_blk_slot(SBlock *b,uint32_t k){
    for(unsigned i=0;i<b->n;i++)if(b->e[i].k==k)return &b->e[i];
    if(b->n==b->cap){unsigned nc=b->cap?b->cap*2u:32u;SbEnt *ne=realloc(b->e,nc*sizeof(SbEnt));if(!ne)return NULL;b->e=ne;b->cap=nc;}
    SbEnt *e=&b->e[b->n++];memset(e,0,sizeof(*e));e->k=k;e->used=1;return e;
}
static void sb_fill(SbEnt *e,x86cpu *c,const uint32_t *a,unsigned na,QRXHostApiFn fn,unsigned bi,unsigned bl){
    e->fn=fn;e->seq=++sb_seq;
    for(unsigned i=0;i<6;i++)e->a[i]=i<na?a[i]:0;
    e->bi=(uint8_t)bi;e->bl=(uint8_t)bl;
    for(unsigned i=0;i<bl;i++)e->blob[i]=x86_rd8(c,a[bi]+i);
}
/* one Set call: its key(s), arguments and data */
static void sb_note(x86cpu *c,const uint32_t *a,unsigned kind,QRXHostApiFn fn,SBlock *b){
    uint32_t key=0;unsigned na=2,bi=0,bl=0,per=0;
    switch(kind){
    case SBK_RS:key=a[1];na=3;break;
    case SBK_TSS:case SBK_SAMP:key=a[1]<<8|(a[2]&255u);na=4;break;
    case SBK_TEX:key=a[1];na=3;break;
    case SBK_TRANS:key=a[1];na=3;bi=2;bl=64;break;
    case SBK_VP:bi=1;bl=24;break;
    case SBK_STREAM:key=a[1];na=5;break;
    case SBK_IDX:na=3;break;
    case SBK_VSF:case SBK_VSI:case SBK_PSF:case SBK_PSI:case SBK_VSC8:per=16;break;
    case SBK_VSB:case SBK_PSB:per=4;break;
    default:break;
    }
    if(per){                           /* shader constants: one entry per register */
        for(uint32_t i=0;i<a[3]&&i<256u;i++){
            uint32_t k=(uint32_t)kind<<24|((a[1]+i)&0xFFFFFFu);
            SbEnt *e=b?sb_blk_slot(b,k):sb_cur_slot(k,true);
            if(!e)return;
            uint32_t aa[4]={a[0],a[1]+i,a[2]+i*per,1};
            sb_fill(e,c,aa,4,fn,2,per);
        }
        return;
    }
    uint32_t k=(uint32_t)kind<<24|(key&0xFFFFFFu);
    SbEnt *e=b?sb_blk_slot(b,k):sb_cur_slot(k,true);
    if(e)sb_fill(e,c,a,na,fn,bi,bl);
}
static uint32_t sb_call(x86cpu *c,const uint32_t *a,unsigned kind,QRXHostApiFn fn){
    if(sb_rec&&sb_rec<=sbs_n){sb_note(c,a,kind,fn,&sbs[sb_rec-1u]);return D3D_OK;}
    uint32_t r=fn(c,a);
    if(r==D3D_OK)sb_note(c,a,kind,fn,NULL);
    return r;
}
#define SBW(name,kind,real) DF(name){return sb_call(c,a,kind,real);}
SBW(sbw_RS,SBK_RS,SetRenderState) SBW(sbw_TSS,SBK_TSS,SetTextureStageState) SBW(sbw_SAMP,SBK_SAMP,SetSamplerState)
SBW(sbw_TEX,SBK_TEX,SetTexture) SBW(sbw_FVF,SBK_FVF,SetFVF) SBW(sbw_TRANS,SBK_TRANS,SetTransform) SBW(sbw_VP,SBK_VP,SetViewport)
SBW(sbw_VS8,SBK_VS,SetVertexShader8) SBW(sbw_VS9,SBK_VS,SetVertexShader9) SBW(sbw_PS9,SBK_PS,SetPixelShader9) SBW(sbw_DECL,SBK_DECL,SetVertexDeclaration9)
SBW(sbw_ST9,SBK_STREAM,SetStreamSource9) SBW(sbw_ST8,SBK_STREAM,SetStreamSource8) SBW(sbw_IB9,SBK_IDX,SetIndices9) SBW(sbw_IB8,SBK_IDX,SetIndices8)
SBW(sbw_VSF,SBK_VSF,SetVSConstF9) SBW(sbw_VSI,SBK_VSI,SetVSConstI9) SBW(sbw_VSB,SBK_VSB,SetVSConstB9)
SBW(sbw_PSF,SBK_PSF,SetPSConstF9) SBW(sbw_PSI,SBK_PSI,SetPSConstI9) SBW(sbw_PSB,SBK_PSB,SetPSConstB9) SBW(sbw_VSC8,SBK_VSC8,SetVertexShaderConstant8)
static QRXHostApiFn sb_wrap(const char *iface,const char *method,QRXHostApiFn fn){
    static const struct { QRXHostApiFn real,w; } map[]={
        {SetRenderState,sbw_RS},{SetTextureStageState,sbw_TSS},{SetSamplerState,sbw_SAMP},{SetTexture,sbw_TEX},{SetFVF,sbw_FVF},
        {SetTransform,sbw_TRANS},{SetViewport,sbw_VP},{SetVertexShader8,sbw_VS8},{SetVertexShader9,sbw_VS9},{SetPixelShader9,sbw_PS9},
        {SetVertexDeclaration9,sbw_DECL},{SetStreamSource9,sbw_ST9},{SetStreamSource8,sbw_ST8},{SetIndices9,sbw_IB9},{SetIndices8,sbw_IB8},
        {SetVSConstF9,sbw_VSF},{SetVSConstI9,sbw_VSI},{SetVSConstB9,sbw_VSB},{SetPSConstF9,sbw_PSF},{SetPSConstI9,sbw_PSI},{SetPSConstB9,sbw_PSB},
        {SetVertexShaderConstant8,sbw_VSC8},
    };
    (void)method;
    if(strcmp(iface,"Dev8")&&strcmp(iface,"Dev9"))return fn;
    if(getenv("QRX_D3D_NOSTATEBLOCK"))return fn;
    for(size_t i=0;i<sizeof(map)/sizeof(map[0]);i++)if(map[i].real==fn)return map[i].w;
    return fn;
}
static unsigned sb_new(int type){
    SBlock *nb=realloc(sbs,(sbs_n+1u)*sizeof(SBlock));
    if(!nb)return 0;
    sbs=nb;memset(&sbs[sbs_n],0,sizeof(SBlock));sbs[sbs_n].type=type;sbs[sbs_n].live=true;
    return ++sbs_n;
}
static int sb_cmp(const void *x,const void *y){const SbEnt *p=x,*q=y;return p->seq<q->seq?-1:p->seq>q->seq;}
/* the noted state of a type (1 all, 2 pixel, 3 vertex) into the block, in the order it was set */
static void sb_snapshot(SBlock *b){
    b->n=0;
    for(unsigned i=0;i<SB_CUR;i++){
        SbEnt *s=&sb_cur[i];
        if(!s->used||!s->fn)continue;
        if(b->type==2&&!sb_pixel_kind(s->k))continue;
        if(b->type==3&&!sb_vertex_kind(s->k))continue;
        SbEnt *e=sb_blk_slot(b,s->k);
        if(e)*e=*s;
    }
    if(b->n>1)qsort(b->e,b->n,sizeof(SbEnt),sb_cmp);
}
static void sb_capture(SBlock *b){
    if(b->type){sb_snapshot(b);return;}
    for(unsigned i=0;i<b->n;i++){SbEnt *s=sb_cur_slot(b->e[i].k,false);if(s&&s->fn)b->e[i]=*s;}
}
static uint32_t sb_apply(x86cpu *c,SBlock *b){
    if(!sb_scratch){NEED(p,256u);sb_scratch=p;}
    for(unsigned i=0;i<b->n;i++){
        SbEnt *e=&b->e[i];
        uint32_t aa[6];
        memcpy(aa,e->a,sizeof(aa));
        if(e->bl){for(unsigned j=0;j<e->bl;j++)x86_wr8(c,sb_scratch+j,e->blob[j]);aa[e->bi]=sb_scratch;}
        if(e->fn(c,aa)==D3D_OK){SbEnt *s=sb_cur_slot(e->k,true);if(s){*s=*e;s->seq=++sb_seq;s->used=1;}}
    }
    return D3D_OK;
}
static SBlock *sb_of(uint32_t id){return id&&id<=sbs_n&&sbs[id-1u].live?&sbs[id-1u]:NULL;}
static void sb_free(uint32_t id){SBlock *b=sb_of(id);if(b){free(b->e);b->e=NULL;b->n=b->cap=0;b->live=false;}}
static int sb_log(void){static int on=-1;if(on<0)on=getenv("QRX_SB_LOG")!=NULL;return on;}
DF(BeginStateBlock){NOARGS;if(sb_log())fprintf(stderr,"[SB] Begin (recording %u)\n",sb_rec);if(sb_rec)return D3DERR_INVALIDCALL;sb_rec=sb_new(0);return D3D_OK;}
DF(EndStateBlock9){
    if(!sb_rec)return D3DERR_INVALIDCALL;
    uint32_t o=new_object(c,VT_SB9,sb_rec);if(!o)return 0;     /* re-run after an allocation: still recording */
    if(sb_log())fprintf(stderr,"[SB] End9 block %u, %u calls\n",sb_rec,sbs[sb_rec-1u].n);
    x86_wr32(c,a[1],o);sb_rec=0;return D3D_OK;
}
DF(CreateStateBlock9){
    unsigned id=sb_new((int)(a[1]>=1u&&a[1]<=3u?a[1]:1u));
    if(!id)return D3DERR_INVALIDCALL;
    uint32_t o=new_object(c,VT_SB9,id);
    if(!o){sb_free(id);return 0;}
    sb_snapshot(&sbs[id-1u]);
    x86_wr32(c,a[2],o);return D3D_OK;
}
DF(SB9_Capture){SBlock *b=sb_of(HANDLE(a[0]));if(b)sb_capture(b);return D3D_OK;}
DF(SB9_Apply){SBlock *b=sb_of(HANDLE(a[0]));return b?sb_apply(c,b):D3D_OK;}
DF(SB9_Release){uint32_t r=x86_rd32(c,a[0]+8);if(r)r--;x86_wr32(c,a[0]+8,r);if(!r)sb_free(HANDLE(a[0]));return r;}
DF(EndStateBlock8){if(!sb_rec)return D3DERR_INVALIDCALL;x86_wr32(c,a[1],sb_rec);sb_rec=0;return D3D_OK;}
DF(CreateStateBlock8){
    unsigned id=sb_new((int)(a[1]>=1u&&a[1]<=3u?a[1]:1u));
    if(!id)return D3DERR_INVALIDCALL;
    sb_snapshot(&sbs[id-1u]);x86_wr32(c,a[2],id);return D3D_OK;
}
DF(ApplyStateBlock8){SBlock *b=sb_of(a[1]);return b?sb_apply(c,b):D3D_OK;}
DF(CaptureStateBlock8){SBlock *b=sb_of(a[1]);if(b)sb_capture(b);return D3D_OK;}
DF(DeleteStateBlock8){sb_free(a[1]);return D3D_OK;}
/* ---- resources */
static uint32_t next_handle(void){return next_obj<OBJ_MAX?next_obj++:0;}
static uint32_t pending_mem,pending_size;
static uint32_t alloc_block(uint32_t size){
    if(pending_mem&&pending_size==size)return pending_mem;
    uint32_t m=host_alloc(size);
    if(m){pending_mem=m;pending_size=size;}
    return m;
}
static uint32_t create_buffer(x86cpu *c,uint32_t size,uint32_t format,unsigned vt,int kind,uint32_t out){
    uint32_t mem=alloc_block(size?size:16u);
    if(!mem)return 0;
    /* new_object may still ask for memory: pending_mem stays for the re-run */
    uint32_t h=next_obj;
    uint32_t o=new_object(c,vt,h);
    if(!o)return 0;
    next_obj++;
    objs[h]=(D3DObj){.kind=kind,.mem=mem,.size=size,.format=format,.self=o};
    pending_mem=0;
    x86_wr32(c,out,o);
    return D3D_OK;
}
DF(CreateVertexBuffer9){return create_buffer(c,a[1],0,VT_VB9,1,a[5]);}
DF(CreateVertexBuffer8){return create_buffer(c,a[1],0,VT_VB8,1,a[5]);}
DF(CreateIndexBuffer9){return create_buffer(c,a[1],a[3],VT_IB9,2,a[5]);}
DF(CreateIndexBuffer8){return create_buffer(c,a[1],a[3],VT_IB8,2,a[5]);}
DF(Buffer_Lock9){
    /* this, offset, size, out, flags */
    D3DObj *o=&objs[HANDLE(a[0])];
    x86_wr32(c,a[3],o->mem+a[1]);
    return D3D_OK;
}
static unsigned fmt_bytes(uint32_t f){
    switch(f){case 21:case 22:case 32:case 33:return 4;case 23:case 25:case 26:case 51:case 60:return 2;case 28:case 50:return 1;default:return 0;}
}
/* DXTC: FOURCC 'DXT1'..'DXT5', 4x4 blocks of 8 (DXT1) or 16 bytes. 3DMark2001's default
   settings ask for DXT1 and DXT3; they are decoded to RGBA when they reach the GPU. */
#define FOURCC_DXT(n) (0x00545844u|((uint32_t)('0'+(n))<<24))
static unsigned fmt_block(uint32_t f){
    if(f==FOURCC_DXT(1))return 8;
    if(f==FOURCC_DXT(2)||f==FOURCC_DXT(3)||f==FOURCC_DXT(4)||f==FOURCC_DXT(5))return 16;
    return 0;
}
static bool fmt_ok(uint32_t f){return fmt_bytes(f)||fmt_block(f);}
static uint32_t fmt_pitch(uint32_t f,uint32_t w){return fmt_block(f)?((w+3u)/4u)*fmt_block(f):w*fmt_bytes(f);}
static uint32_t fmt_rows(uint32_t f,uint32_t h){return fmt_block(f)?(h+3u)/4u:h;}
static uint32_t fmt_size(uint32_t f,uint32_t w,uint32_t h){return fmt_pitch(f,w)*fmt_rows(f,h);}
static uint32_t create_texture(x86cpu *c,uint32_t w,uint32_t h,uint32_t levels,uint32_t fmt,unsigned vt,uint32_t out){
    if(!fmt_ok(fmt)||!w||!h){fprintf(stderr,"[D3D] CreateTexture %ux%u levels %u format %u: refused\n",(unsigned)w,(unsigned)h,(unsigned)levels,(unsigned)fmt);return D3DERR_INVALIDCALL;}
    uint32_t mem=alloc_block(fmt_size(fmt,w,h));
    if(!mem)return 0;
    {static int tl=-1;if(tl<0)tl=getenv("QRX_TEX_LOG")!=NULL;if(tl)fprintf(stderr,"[D3D] CreateTexture %ux%u levels %u format %u -> %u\n",(unsigned)w,(unsigned)h,(unsigned)levels,(unsigned)fmt,(unsigned)next_obj);}
    uint32_t handle=next_obj;
    uint32_t o=new_object(c,vt,handle);
    if(!o)return 0;
    next_obj++;
    objs[handle]=(D3DObj){.kind=3,.mem=mem,.size=fmt_size(fmt,w,h),.format=fmt,.w=w,.h=h,.pitch=fmt_pitch(fmt,w),.level=levels,.linear=true,.wrap_s=true,.wrap_t=true,.self=o};
    objs[handle].hg=qrx_hg_texture(0,w,h,NULL,true,true,true);
    {static int tl=-1;if(tl<0)tl=getenv("QRX_D3D_TEXLOG")!=NULL;   /* debugging: which texture is which */
     if(tl)fprintf(stderr,"[TEX] hg %u guest %08x %ux%u levels %u format %u\n",(unsigned)objs[handle].hg,(unsigned)o,(unsigned)w,(unsigned)h,(unsigned)levels,(unsigned)fmt);}
    pending_mem=0;
    x86_wr32(c,out,o);
    return D3D_OK;
}
/* this,w,h,levels,usage,format,pool,out[,shared] */
DF(CreateTexture){return create_texture(c,a[1],a[2],a[3],a[5],is8?VT_TEX8:VT_TEX9,a[7]);}
/* IDirect3DResource8/9::GetType: D3DRTYPE_SURFACE 1, TEXTURE 3, VERTEXBUFFER 6, INDEXBUFFER 7.
   D3DX (statically in 3DMark2001) asks before it loads a texture. */
DF(GetType){
    switch(objs[HANDLE(a[0])].kind){case 1:return 6;case 2:return 7;case 3:return 3;case 4:return 1;default:return 3;}
}
static uint32_t level_count(const D3DObj *o);
DF(GetLevelCount){return level_count(&objs[HANDLE(a[0])]);}
/* What a rectangle { left, top, right, bottom } starts at. */
static uint32_t rect_bits(x86cpu *c,const D3DObj *o,uint32_t rect){
    if(!rect)return o->mem;
    if(fmt_block(o->format))return o->mem+x86_rd32(c,rect+4u)/4u*o->pitch+x86_rd32(c,rect)/4u*fmt_block(o->format);
    return o->mem+x86_rd32(c,rect+4u)*o->pitch+x86_rd32(c,rect)*fmt_bytes(o->format);
}
static uint32_t level_size(uint32_t v,uint32_t level);
DF(Texture_LockRect){
    /* this, level, out{pitch,bits}, rect, flags. Only level 0 reaches the GPU; the lower
     * levels are written to scratch memory of their own, so that they leave level 0 alone. */
    D3DObj *o=&objs[HANDLE(a[0])];
    if(a[1]){
        uint32_t w=level_size(o->w,a[1]),h=level_size(o->h,a[1]),pitch=fmt_pitch(o->format,w);
        if(!o->mipmem)o->mipmem=alloc_block(fmt_size(o->format,level_size(o->w,1),level_size(o->h,1))+64u);
        if(!o->mipmem)return D3DERR_INVALIDCALL;
        x86_wr32(c,a[2],pitch);
        if(a[3]&&fmt_block(o->format))x86_wr32(c,a[2]+4,o->mipmem+x86_rd32(c,a[3]+4u)/4u*pitch+x86_rd32(c,a[3])/4u*fmt_block(o->format));
        else if(a[3])x86_wr32(c,a[2]+4,o->mipmem+x86_rd32(c,a[3]+4u)*pitch+x86_rd32(c,a[3])*fmt_bytes(o->format));
        else x86_wr32(c,a[2]+4,o->mipmem);
        return D3D_OK;
    }
    x86_wr32(c,a[2],o->pitch);x86_wr32(c,a[2]+4,rect_bits(c,o,a[3]));
    return D3D_OK;
}
static void texture_upload(x86cpu *c,D3DObj *o);
DF(Texture_UnlockRect){
    if(a[1]!=0)return D3D_OK;
    texture_upload(c,&objs[HANDLE(a[0])]);
    return D3D_OK;
}
/* One 4x4 DXT block into RGBA at px (row length w, clipped to w x h). */
static void dxt_color(uint16_t v,uint32_t *rgb){rgb[0]=((v>>11)&31u)*255u/31u;rgb[1]=((v>>5)&63u)*255u/63u;rgb[2]=(v&31u)*255u/31u;}
static void dxt_block(const uint8_t *b,uint32_t fmt,uint8_t *px,uint32_t w,uint32_t h,uint32_t bx,uint32_t by){
    const uint8_t *cb=fmt==FOURCC_DXT(1)?b:b+8;
    uint16_t c0=(uint16_t)(cb[0]|cb[1]<<8),c1=(uint16_t)(cb[2]|cb[3]<<8);
    uint32_t pal[4][4],bits=(uint32_t)cb[4]|(uint32_t)cb[5]<<8|(uint32_t)cb[6]<<16|(uint32_t)cb[7]<<24;
    dxt_color(c0,pal[0]);dxt_color(c1,pal[1]);pal[0][3]=pal[1][3]=255;
    if(c0>c1||fmt!=FOURCC_DXT(1)){
        for(int k=0;k<3;k++){pal[2][k]=(2u*pal[0][k]+pal[1][k])/3u;pal[3][k]=(pal[0][k]+2u*pal[1][k])/3u;}
        pal[2][3]=pal[3][3]=255;
    }else{
        for(int k=0;k<3;k++){pal[2][k]=(pal[0][k]+pal[1][k])/2u;pal[3][k]=0;}
        pal[2][3]=255;pal[3][3]=0;                                     /* 1-bit transparency */
    }
    uint8_t al[16];
    if(fmt==FOURCC_DXT(2)||fmt==FOURCC_DXT(3)){
        for(int i=0;i<16;i++)al[i]=(uint8_t)(((b[i/2]>>((i&1)*4))&15u)*17u);
    }else if(fmt==FOURCC_DXT(4)||fmt==FOURCC_DXT(5)){
        uint32_t a0=b[0],a1=b[1],ap[8];
        uint64_t ab=0;
        for(int i=0;i<6;i++)ab|=(uint64_t)b[2+i]<<(8*i);
        ap[0]=a0;ap[1]=a1;
        if(a0>a1)for(int i=1;i<7;i++)ap[i+1]=((7u-(uint32_t)i)*a0+(uint32_t)i*a1)/7u;
        else{for(int i=1;i<5;i++)ap[i+1]=((5u-(uint32_t)i)*a0+(uint32_t)i*a1)/5u;ap[6]=0;ap[7]=255;}
        for(int i=0;i<16;i++)al[i]=(uint8_t)ap[(ab>>(3*i))&7u];
    }else for(int i=0;i<16;i++)al[i]=255;
    for(uint32_t y=0;y<4;y++)for(uint32_t x=0;x<4;x++){
        uint32_t X=bx*4u+x,Y=by*4u+y,i=y*4u+x,*p=pal[(bits>>(2u*i))&3u];
        if(X>=w||Y>=h)continue;
        uint8_t *d=px+((size_t)Y*w+X)*4u;
        d[0]=(uint8_t)p[0];d[1]=(uint8_t)p[1];d[2]=(uint8_t)p[2];
        d[3]=fmt==FOURCC_DXT(1)?(uint8_t)p[3]:al[i];
    }
}
static void texture_upload(x86cpu *c,D3DObj *o){
    uint8_t *px=malloc((size_t)o->w*o->h*4u);
    if(!px)return;
    if(fmt_block(o->format)){
        unsigned bs=fmt_block(o->format);
        uint8_t blk[16];
        for(uint32_t by=0;by<fmt_rows(o->format,o->h);by++)for(uint32_t bx=0;bx<(o->w+3u)/4u;bx++){
            uint32_t at=o->mem+by*o->pitch+bx*bs;
            for(unsigned k=0;k<bs;k++)blk[k]=x86_rd8(c,at+k);
            dxt_block(blk,o->format,px,o->w,o->h,bx,by);
        }
        qrx_hg_texture(o->hg,o->w,o->h,px,o->linear,o->wrap_s,o->wrap_t);
        free(px);
        return;
    }
    for(uint32_t i=0;i<o->w*o->h;i++){
        uint8_t *d=px+(size_t)i*4u;
        uint32_t r=255,g=255,b=255,al=255;
        switch(o->format){
        case 21:case 22:{uint32_t v=x86_rd32(c,o->mem+i*4u);b=v&255u;g=(v>>8)&255u;r=(v>>16)&255u;al=o->format==21?v>>24:255u;break;}
        case 23:{uint32_t v=x86_rd16(c,o->mem+i*2u);r=(v>>11)*255/31;g=((v>>5)&63)*255/63;b=(v&31)*255/31;break;}
        case 25:{uint32_t v=x86_rd16(c,o->mem+i*2u);al=(v>>15)?255:0;r=((v>>10)&31)*255/31;g=((v>>5)&31)*255/31;b=(v&31)*255/31;break;}
        case 26:{uint32_t v=x86_rd16(c,o->mem+i*2u);al=(v>>12)*17;r=((v>>8)&15)*17;g=((v>>4)&15)*17;b=(v&15)*17;break;}
        case 50:r=g=b=x86_rd8(c,o->mem+i);break;
        case 51:{uint32_t v=x86_rd16(c,o->mem+i*2u);r=g=b=v&255u;al=v>>8;break;}      /* A8L8 */
        case 28:r=g=b=0;al=x86_rd8(c,o->mem+i);break;                                 /* A8: black, as D3D samples it (0,0,0,a) */
        case 32:case 33:{uint32_t v=x86_rd32(c,o->mem+i*4u);r=v&255u;g=(v>>8)&255u;b=(v>>16)&255u;al=o->format==32?v>>24:255u;break;}
        /* V8U8, a bump map: signed du/dv. The fixed-function pipe here has no BUMPENVMAP;
           the map reaches the GPU as a normal-map-like colour (0 -> 128). */
        case 60:{uint32_t v=x86_rd16(c,o->mem+i*2u);r=(uint8_t)((int8_t)(v&255u)+128);g=(uint8_t)((int8_t)(v>>8)+128);b=255;break;}
        default:break;
        }
        d[0]=(uint8_t)r;d[1]=(uint8_t)g;d[2]=(uint8_t)b;d[3]=(uint8_t)al;
    }
    {   /* QRX_TEX_DUMP=dir: also the Direct3D 8/9 textures, by their GPU texture number */
        const char *dd=getenv("QRX_TEX_DUMP");static unsigned nd;
        if(dd&&nd<2000){
            char fn[512];snprintf(fn,sizeof fn,"%s/t8-%04u-hg%u-%ux%u-f%u.pam",dd,nd++,(unsigned)o->hg,o->w,o->h,(unsigned)o->format);
            FILE *f=fopen(fn,"wb");
            if(f){fprintf(f,"P7\nWIDTH %u\nHEIGHT %u\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n",o->w,o->h);fwrite(px,4,(size_t)o->w*o->h,f);fclose(f);}
        }
    }
    qrx_hg_texture(o->hg,o->w,o->h,px,o->linear,o->wrap_s,o->wrap_t);
    free(px);
}
/* ---- surfaces: a texture's level, or free memory to copy from. Level 0 is the texture's own
 * memory; a lower level gets its own, since a surface can stay locked beside the others. */
#define SURF_VT (is8?VT_SURF8:VT_SURF9)
static uint32_t new_surface(x86cpu *c,uint32_t parent,uint32_t level,uint32_t w,uint32_t h,uint32_t fmt,uint32_t out){
    if(!fmt_ok(fmt)||!w||!h||next_obj>=OBJ_MAX)return D3DERR_INVALIDCALL;
    uint32_t mem=parent&&!level?objs[parent].mem:alloc_block(fmt_size(fmt,w,h));
    if(!mem)return 0;
    uint32_t handle=next_obj;
    uint32_t o=new_object(c,SURF_VT,handle);
    if(!o)return 0;
    next_obj++;
    objs[handle]=(D3DObj){.kind=4,.mem=mem,.size=fmt_size(fmt,w,h),.format=fmt,.w=w,.h=h,.pitch=fmt_pitch(fmt,w),.parent=parent,.level=level,.self=o};
    pending_mem=0;
    x86_wr32(c,out,o);
    return D3D_OK;
}
static uint32_t level_size(uint32_t v,uint32_t level){v=level<31u?v>>level:0u;return v?v:1u;}
static uint32_t level_count(const D3DObj *o){
    uint32_t n=1,big=o->w>o->h?o->w:o->h;
    if(o->level)return o->level;
    while(big>1u){big>>=1;n++;}          /* 0 asked for the whole chain */
    return n;
}
DF(GetSurfaceLevel){
    uint32_t t=HANDLE(a[0]);
    /* a level past the chain does not exist (D3DX filters mipmaps until this fails); asked
       again, a level is the same surface object, as on Windows */
    if(!t||t>=OBJ_MAX||a[1]>=level_count(&objs[t]))return D3DERR_INVALIDCALL;
    for(uint32_t i=1;i<next_obj;i++)
        if(objs[i].kind==4&&objs[i].parent==t&&objs[i].level==a[1]&&objs[i].self){
            uint32_t o=objs[i].self;
            if(x86_rd32(c,o+4)==i){x86_wr32(c,o+8,x86_rd32(c,o+8)+1u);x86_wr32(c,a[2],o);return D3D_OK;}
        }
    return new_surface(c,t,a[1],level_size(objs[t].w,a[1]),level_size(objs[t].h,a[1]),objs[t].format,a[2]);
}
DF(CreateImageSurface){return new_surface(c,0,0,a[1],a[2],a[3],a[4]);}
/* D3DSURFACE_DESC: D3D8 has a Size where D3D9 has the multisample quality further on. */
static void write_desc(x86cpu *c,uint32_t out,const D3DObj *o,uint32_t w,uint32_t h,uint32_t fmt){
    uint32_t bytes=fmt_size(fmt,w,h);
    (void)o;
    x86_wr32(c,out,fmt);x86_wr32(c,out+4,3);x86_wr32(c,out+8,0);x86_wr32(c,out+12,1);
    if(is8){x86_wr32(c,out+16,bytes);x86_wr32(c,out+20,0);x86_wr32(c,out+24,w);x86_wr32(c,out+28,h);}
    else{x86_wr32(c,out+16,0);x86_wr32(c,out+20,0);x86_wr32(c,out+24,w);x86_wr32(c,out+28,h);}
}
DF(Surface_GetDesc){
    uint32_t h=HANDLE(a[0]);
    if(!h)write_desc(c,a[1],NULL,bb_w,bb_h,D3DFMT_X8R8G8B8);      /* the host's own buffers */
    else write_desc(c,a[1],&objs[h],objs[h].w,objs[h].h,objs[h].format);
    return D3D_OK;
}
DF(Texture_GetLevelDesc){
    D3DObj *o=&objs[HANDLE(a[0])];
    write_desc(c,a[2],o,level_size(o->w,a[1]),level_size(o->h,a[1]),o->format);
    return D3D_OK;
}
DF(Surface_LockRect){
    uint32_t h=HANDLE(a[0]);
    if(!h)return D3DERR_INVALIDCALL;
    x86_wr32(c,a[1],objs[h].pitch);x86_wr32(c,a[1]+4,rect_bits(c,&objs[h],a[2]));
    return D3D_OK;
}
static void surface_changed(x86cpu *c,const D3DObj *o){
    if(o->parent&&!o->level)texture_upload(c,&objs[o->parent]);
}
DF(Surface_UnlockRect){
    uint32_t h=HANDLE(a[0]);
    if(h)surface_changed(c,&objs[h]);
    return D3D_OK;
}
/* (this, source, rects, count, destination, points): between surfaces of one format. */
static void copy_rect(x86cpu *c,const D3DObj *s,const D3DObj *d,uint32_t sx,uint32_t sy,uint32_t w,uint32_t h,uint32_t dx,uint32_t dy){
    unsigned bytes=fmt_bytes(s->format);
    if(fmt_block(s->format)){                                      /* whole blocks */
        unsigned bs=fmt_block(s->format);
        uint32_t bw=(w+3u)/4u,bh=(h+3u)/4u,sbx=sx/4u,sby=sy/4u,dbx=dx/4u,dby=dy/4u;
        for(uint32_t y=0;y<bh&&sby+y<fmt_rows(s->format,s->h)&&dby+y<fmt_rows(d->format,d->h);y++)
            for(uint32_t i=0;i<bw*bs&&sbx*bs+i<s->pitch&&dbx*bs+i<d->pitch;i++)
                x86_wr8(c,d->mem+(dby+y)*d->pitch+dbx*bs+i,x86_rd8(c,s->mem+(sby+y)*s->pitch+sbx*bs+i));
        return;
    }
    if(sx>=s->w||sy>=s->h||dx>=d->w||dy>=d->h)return;
    if(w>s->w-sx)w=s->w-sx;
    if(h>s->h-sy)h=s->h-sy;
    if(w>d->w-dx)w=d->w-dx;
    if(h>d->h-dy)h=d->h-dy;
    for(uint32_t y=0;y<h;y++){
        uint32_t from=s->mem+(sy+y)*s->pitch+sx*bytes,to=d->mem+(dy+y)*d->pitch+dx*bytes;
        for(uint32_t i=0;i<w*bytes;i++)x86_wr8(c,to+i,x86_rd8(c,from+i));
    }
}
/* From the screen (a back buffer surface has no memory of its own): what the GPU drew, read back
   into the destination's memory. THPS3 draws its shadow in a corner of the back buffer and copies
   it into a texture. */
static void copy_from_screen(x86cpu *c,D3DObj *d,uint32_t sx,uint32_t sy,uint32_t w,uint32_t h,uint32_t dx,uint32_t dy){
    unsigned fw=0,fh=0,bytes=fmt_bytes(d->format);
    uint8_t *f;
    if(!bytes||fmt_block(d->format)||!(f=rtt_read(&fw,&fh)))return;
    for(uint32_t y=0;y<h;y++)for(uint32_t x=0;x<w;x++){
        uint32_t X=sx+x,Y=sy+y,DX=dx+x,DY=dy+y;
        if(X>=fw||Y>=fh||DX>=d->w||DY>=d->h)continue;
        const uint8_t *p=f+((size_t)Y*fw+X)*4u;
        uint32_t at=d->mem+DY*d->pitch+DX*bytes;
        switch(d->format){
        case 21:case 22:x86_wr32(c,at,(uint32_t)p[2]|(uint32_t)p[1]<<8|(uint32_t)p[0]<<16|(d->format==21?(uint32_t)p[3]<<24:0xFF000000u));break;
        case 23:x86_wr16(c,at,(uint16_t)((p[0]>>3)<<11|(p[1]>>2)<<5|(p[2]>>3)));break;
        case 25:x86_wr16(c,at,(uint16_t)(0x8000u|(p[0]>>3)<<10|(p[1]>>3)<<5|(p[2]>>3)));break;
        case 26:x86_wr16(c,at,(uint16_t)((p[3]>>4)<<12|(p[0]>>4)<<8|(p[1]>>4)<<4|(p[2]>>4)));break;
        default:break;
        }
    }
    free(f);
}
DF(CopyRects){
    uint32_t sh=HANDLE(a[1]),dh=HANDLE(a[4]);
    if(!sh&&dh&&dh<OBJ_MAX&&objs[dh].kind==4){
        if(!a[2]||!a[3])copy_from_screen(c,&objs[dh],0,0,objs[dh].w,objs[dh].h,0,0);
        else for(uint32_t i=0;i<a[3];i++){
            uint32_t r=a[2]+i*16u,l=x86_rd32(c,r),t=x86_rd32(c,r+4u),dx=a[5]?x86_rd32(c,a[5]+i*8u):l,dy=a[5]?x86_rd32(c,a[5]+i*8u+4u):t;
            copy_from_screen(c,&objs[dh],l,t,x86_rd32(c,r+8u)-l,x86_rd32(c,r+12u)-t,dx,dy);
        }
        surface_changed(c,&objs[dh]);
        return D3D_OK;
    }
    if(!sh||!dh||fmt_bytes(objs[sh].format)!=fmt_bytes(objs[dh].format)||fmt_block(objs[sh].format)!=fmt_block(objs[dh].format))return D3DERR_INVALIDCALL;
    if(!a[2]||!a[3])copy_rect(c,&objs[sh],&objs[dh],0,0,objs[sh].w,objs[sh].h,0,0);
    else for(uint32_t i=0;i<a[3];i++){
        uint32_t r=a[2]+i*16u,l=x86_rd32(c,r),t=x86_rd32(c,r+4u),dx=a[5]?x86_rd32(c,a[5]+i*8u):l,dy=a[5]?x86_rd32(c,a[5]+i*8u+4u):t;
        copy_rect(c,&objs[sh],&objs[dh],l,t,x86_rd32(c,r+8u)-l,x86_rd32(c,r+12u)-t,dx,dy);
    }
    surface_changed(c,&objs[dh]);
    return D3D_OK;
}
DF(UpdateTexture){
    D3DObj *s=&objs[HANDLE(a[1])],*d=&objs[HANDLE(a[2])];
    copy_rect(c,s,d,0,0,s->w,s->h,0,0);
    texture_upload(c,d);
    return D3D_OK;
}
DF(GetAvailableTextureMem){NOARGS;return 256u*1024u*1024u;}
DF(CheckDeviceMultiSampleType){NOARGS;return a[5]==0?D3D_OK:D3DERR_NOTAVAILABLE;}   /* only "none" */
DF(ValidateDevice){if(a[1])x86_wr32(c,a[1],1);return D3D_OK;}
/* What CreateTexture can do, and depth formats: a game then picks one of these. */
DF(CheckDeviceFormat){
    NOARGS;
    if(fmt_block(a[6]))return D3D_OK;
    switch(a[6]){case 21:case 22:case 23:case 25:case 26:case 28:case 32:case 33:case 50:case 51:case 71:case 75:case 77:case 80:return D3D_OK;default:break;}
    {static unsigned logged;if(logged++<40)fprintf(stderr,"[D3D] CheckDeviceFormat usage %x type %u format %u: not available\n",(unsigned)a[4],(unsigned)a[5],(unsigned)a[6]);}
    return D3DERR_NOTAVAILABLE;
}
/* ---- the Get side of Direct3D 8 and what D3DX asks for besides drawing */
static uint32_t addref_out(x86cpu *c,uint32_t out,uint32_t obj){
    if(!out)return D3DERR_INVALIDCALL;
    x86_wr32(c,out,obj);
    if(obj)x86_wr32(c,obj+8,x86_rd32(c,obj+8)+1u);
    return D3D_OK;
}
DF(GetDirect3D){return addref_out(c,a[1],d3d_obj);}
DF(GetDisplayMode){                          /* D3D8: this,out; D3D9: this,swapchain,out */
    uint32_t o=is8?a[1]:a[2];
    x86_wr32(c,o,bb_w);x86_wr32(c,o+4,bb_h);x86_wr32(c,o+8,60);x86_wr32(c,o+12,D3DFMT_X8R8G8B8);
    return D3D_OK;
}
DF(GetCreationParameters){for(uint32_t i=0;i<16;i+=4)x86_wr32(c,a[1]+i,0);x86_wr32(c,a[1]+4,1);return D3D_OK;}
DF(GetRasterStatus){uint32_t o=is8?a[1]:a[2];x86_wr32(c,o,0);x86_wr32(c,o+4,0);return D3D_OK;}
DF(GetGammaRamp){uint32_t o=is8?a[1]:a[2];for(uint32_t i=0;i<768;i++)x86_wr16(c,o+i*2u,(uint16_t)((i&255u)*257u));return D3D_OK;}
DF(ShowCursor){NOARGS;return 0;}
DF(CreateRenderTarget8){return new_surface(c,0,0,a[1],a[2],a[3],a[6]);}   /* w,h,format,ms,lockable,out */
DF(CreateDepthStencil8){return surface_out(c,a[5]);}                        /* w,h,format,ms,out */
DF(CreateRenderTarget9){return new_surface(c,0,0,a[1],a[2],a[3],a[7]);}   /* w,h,format,ms,quality,lockable,out,shared */
DF(CreateDepthStencil9){return surface_out(c,a[7]);}                        /* w,h,format,ms,quality,discard,out,shared */
DF(CreateOffscreenPlain9){return new_surface(c,0,0,a[1],a[2],a[3],a[5]);}  /* w,h,format,pool,out,shared */
static M4 *transform_of(uint32_t t){return t==2?&m_view:t==3?&m_proj:t==256?&m_world:NULL;}
DF(GetTransform){
    M4 *m=transform_of(a[1]);
    for(uint32_t i=0;i<16;i++){float f=m?m->m[i]:(i%5==0?1.f:0.f);uint32_t u;memcpy(&u,&f,4);x86_wr32(c,a[2]+i*4u,u);}
    return D3D_OK;
}
DF(MultiplyTransform){
    M4 *m=transform_of(a[1]),b,r;
    if(!m)return D3D_OK;
    for(uint32_t i=0;i<16;i++)b.m[i]=api_float(x86_rd32(c,a[2]+i*4u));
    mul(&r,&b,m);*m=r;
    return D3D_OK;
}
DF(GetViewport){
    float z0=0.f,z1=1.f;uint32_t u0,u1;memcpy(&u0,&z0,4);memcpy(&u1,&z1,4);
    x86_wr32(c,a[1],(uint32_t)st.vx);x86_wr32(c,a[1]+4,(uint32_t)st.vy);
    x86_wr32(c,a[1]+8,st.vw>0?(uint32_t)st.vw:bb_w);x86_wr32(c,a[1]+12,st.vh>0?(uint32_t)st.vh:bb_h);
    x86_wr32(c,a[1]+16,u0);x86_wr32(c,a[1]+20,u1);
    return D3D_OK;
}
DF(GetRenderState8){x86_wr32(c,a[2],a[1]<256?rs8[a[1]]:0);return D3D_OK;}
DF(AutoGenFilter){NOARGS;return 2;}            /* D3DTEXF_LINEAR */
DF(GetTextureStageState8){x86_wr32(c,a[3],a[1]<8&&a[2]<32?tss8[a[1]][a[2]]:0);return D3D_OK;}
DF(GetTexture8){return addref_out(c,a[2],a[1]==0?cur_tex_obj:0);}
DF(GetVertexShader8){x86_wr32(c,a[1],cur_vs8?cur_vs8:fvf);return D3D_OK;}
DF(GetStreamSource8){
    if(a[1]!=0){x86_wr32(c,a[2],0);x86_wr32(c,a[3],0);return D3D_OK;}
    x86_wr32(c,a[3],stream_stride);
    return addref_out(c,a[2],cur_vb_obj);
}
DF(GetIndices8){x86_wr32(c,a[2],(uint32_t)base_vertex);return addref_out(c,a[1],cur_ib_obj);}
DF(Zero2){if(a[2])for(uint32_t i=0;i<16;i+=4)x86_wr32(c,a[2]+i,0);return D3D_OK;}   /* GetClipPlane and the like */
DF(Zero1){if(a[1])for(uint32_t i=0;i<16;i+=4)x86_wr32(c,a[1]+i,0);return D3D_OK;}
DF(GetMaterial8){for(uint32_t i=0;i<68;i+=4)x86_wr32(c,a[1]+i,0);return D3D_OK;}
DF(GetLight8){for(uint32_t i=0;i<104;i+=4)x86_wr32(c,a[2]+i,0);return D3D_OK;}
DF(GetLightEnable8){x86_wr32(c,a[2],0);return D3D_OK;}
/* State blocks: handed out, recorded nothing (the programs re-set what they need) */
DF(CreatePixelShader8){x86_wr32(c,a[2],1);return D3D_OK;}
DF(GetPixelShader8){x86_wr32(c,a[1],0);return D3D_OK;}
DF(Buffer_GetDesc8){
    /* D3DVERTEXBUFFER_DESC / D3DINDEXBUFFER_DESC: Format, Type, Usage, Pool, Size[, FVF] */
    const D3DObj *o=&objs[HANDLE(a[0])];
    x86_wr32(c,a[1],o->kind==2?(o->format?o->format:101u):100u);x86_wr32(c,a[1]+4,o->kind==2?7u:6u);
    x86_wr32(c,a[1]+8,0);x86_wr32(c,a[1]+12,0);x86_wr32(c,a[1]+16,o->size);
    if(o->kind==1)x86_wr32(c,a[1]+20,0);
    return D3D_OK;
}
DF(GetContainer8){
    const D3DObj *o=&objs[HANDLE(a[0])];
    if(!o->parent)return D3DERR_INVALIDCALL;
    return addref_out(c,a[2],objs[o->parent].self);
}
DF(GetPrivateData){NOARGS;return 0x88760866u;}         /* D3DERR_NOTFOUND */
DF(Return0){NOARGS;return 0;}
/* ---- which method runs what. An empty interface name matches them all. */

/* ---- Direct3D 5, 6, 7: called through thunks from objects that live in the guest. */
#define D3DL_ARGS x86cpu *c,const uint32_t *a
typedef struct { uint32_t surface,gen; uint32_t hg; uint32_t w,h,mem; } LegacyTex;
#define LTEX_MAX 2048u
static LegacyTex ltex[LTEX_MAX];
static uint32_t ltex_n;
static uint8_t *ltex_buf;
static bool lg_colorkey_on;
static unsigned lg_tex_w,lg_tex_h;
static inline unsigned mask_shift(uint32_t m){return m?(unsigned)__builtin_ctz(m):0u;}
static inline uint32_t mask_expand(uint32_t v,uint32_t m){
    if(!m)return 255u;
    unsigned sh=mask_shift(m);
    uint32_t top=m>>sh,val=(v&m)>>sh;
    return top?(val*255u+top/2u)/top:255u;
}
/* A DirectDraw surface as a host texture, uploaded again whenever its generation moved. */
static uint32_t legacy_texture(x86cpu *c,uint32_t surface){
    if(!surface)return 0;
    uint32_t gen=x86_rd32(c,surface+28);
    uint32_t w=x86_rd32(c,surface+8),h=x86_rd32(c,surface+12),pitch=x86_rd32(c,surface+16),bpp=x86_rd32(c,surface+20),mem=x86_rd32(c,surface+24);
    LegacyTex *t=NULL;
    for(uint32_t i=0;i<ltex_n;i++)if(ltex[i].surface==surface){t=&ltex[i];break;}
    if(!t){
        /* full: the entries are reused in turn (3DMark 99 makes thousands of surfaces) */
        static uint32_t evict;
        if(ltex_n<LTEX_MAX)t=&ltex[ltex_n++];
        else{t=&ltex[evict++%LTEX_MAX];if(t->hg)qrx_hg_texture_free(t->hg);}
        t->surface=surface;t->hg=0;t->gen=gen-1u;
    }
    /* A released surface's object can come back as a new surface at the same address and with
       the same generation: its size and memory tell them apart. */
    if(t->hg&&t->gen==gen&&t->w==w&&t->h==h&&t->mem==mem)return t->hg;
    if(!w||!h||w>4096||h>4096||!mem)return 0;
    t->w=w;t->h=h;t->mem=mem;
    uint32_t rm=x86_rd32(c,surface+32),gm=x86_rd32(c,surface+36),bm=x86_rd32(c,surface+40),am=x86_rd32(c,surface+44);
    uint32_t ck_on=x86_rd32(c,surface+48),ck=x86_rd32(c,surface+52),pal=x86_rd32(c,surface+56);
    if(!rm&&!gm&&!bm){
        if(bpp==16){rm=0xF800;gm=0x07E0;bm=0x001F;}
        else{rm=0xFF0000;gm=0xFF00;bm=0xFF;}
    }
    static size_t cap;
    if(w*h*4u>cap){free(ltex_buf);cap=w*h*4u;ltex_buf=malloc(cap);}
    if(!ltex_buf)return 0;
    uint8_t *d=ltex_buf;
    for(uint32_t y=0;y<h;y++){
        uint32_t row=mem+y*pitch;
        for(uint32_t x=0;x<w;x++,d+=4){
            uint32_t px;
            if(bpp==8){
                uint32_t i=x86_rd8(c,row+x);
                uint32_t e=pal?x86_rd32(c,pal+i*4u):i*0x010101u;
                d[0]=(uint8_t)(e>>16);d[1]=(uint8_t)(e>>8);d[2]=(uint8_t)e;
                d[3]=ck_on&&i==ck?0:255;
                continue;
            }
            px=bpp==16?x86_rd16(c,row+x*2u):bpp==32?x86_rd32(c,row+x*4u):(uint32_t)x86_rd8(c,row+x*3u)|(uint32_t)x86_rd8(c,row+x*3u+1u)<<8|(uint32_t)x86_rd8(c,row+x*3u+2u)<<16;
            d[0]=(uint8_t)mask_expand(px,rm);d[1]=(uint8_t)mask_expand(px,gm);d[2]=(uint8_t)mask_expand(px,bm);
            d[3]=am?(uint8_t)mask_expand(px,am):255;
            if(ck_on&&px==ck)d[3]=0;
        }
    }
    t->hg=qrx_hg_texture(t->hg,w,h,ltex_buf,true,true,true);
    {   /* QRX_TEX_DUMP=dir: each uploaded texture as PAM (RGBA), for debugging */
        const char *dd=getenv("QRX_TEX_DUMP"),*df=getenv("QRX_TEX_DUMP_FROM");static unsigned nd;
        if(dd&&nd<600&&(!df||(unsigned)t->hg>=(unsigned)atoi(df))){   /* QRX_TEX_DUMP_FROM=n: textures n and up */
            char fn[512];snprintf(fn,sizeof fn,"%s/tex-%04u-%u-%ux%u-bpp%u-a%08x.pam",dd,nd++,(unsigned)t->hg,w,h,bpp,am);
            FILE *o=fopen(fn,"wb");
            if(o){fprintf(o,"P7\nWIDTH %u\nHEIGHT %u\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n",w,h);fwrite(ltex_buf,4,(size_t)w*h,o);fclose(o);}
        }
    }
    t->gen=gen;
    return t->hg;
}
static uint32_t legacy_cur;
static bool lg_noz;              /* no Z buffer surface: depth is cleared at every Present */
static void legacy_bind(x86cpu *c,uint32_t surface){legacy_cur=surface;(void)c;}
/* QRX_D3D_TRACE=first:last: the Direct3D 5-7 render states and draws of those frames on stderr */
static uint64_t lg_frame;
static bool lg_tracing(void){
    static int have;static uint64_t lo,hi;
    if(!have){const char *e=getenv("QRX_D3D_TRACE");have=1;if(e){lo=strtoull(e,NULL,0);const char *c=strchr(e,':');hi=c?strtoull(c+1,NULL,0):lo;}else{lo=1;hi=0;}}
    return lg_frame>=lo&&lg_frame<=hi;
}
/* The render states as the program set them, for GetRenderState: programs keep a cache of them
 * and set only what they read back as different (Final Reality asks about 1200 times a frame).
 * Defaults as Direct3D 5-7 has them. */
static M4 lg_tf[4];               /* GetTransform: world, view, projection as set */
static void lg_rs_defaults(void){
    memset(lg_rs,0,sizeof lg_rs);
    lg_rs[3]=1;                   /* TEXTUREADDRESS: WRAP */
    lg_rs[4]=1;                   /* TEXTUREPERSPECTIVE */
    lg_rs[7]=1;                   /* ZENABLE */
    lg_rs[8]=3;                   /* FILLMODE: SOLID */
    lg_rs[9]=2;                   /* SHADEMODE: GOURAUD */
    lg_rs[12]=13;                 /* ROP2: R2_COPYPEN */
    lg_rs[13]=0xFFFFFFFFu;        /* PLANEMASK */
    lg_rs[14]=1;                  /* ZWRITEENABLE */
    lg_rs[16]=1;                  /* LASTPIXEL */
    lg_rs[17]=1;lg_rs[18]=1;      /* TEXTUREMAG, TEXTUREMIN: NEAREST */
    lg_rs[19]=2;lg_rs[20]=1;      /* SRCBLEND ONE, DESTBLEND ZERO */
    lg_rs[21]=2;                  /* TEXTUREMAPBLEND: MODULATE */
    lg_rs[22]=3;                  /* CULLMODE: CCW */
    lg_rs[23]=4;                  /* ZFUNC: LESSEQUAL */
    lg_rs[25]=8;                  /* ALPHAFUNC: ALWAYS */
    lg_rs[37]=0x3F800000u;        /* FOGTABLEEND 1.0f */
    lg_rs[38]=0x3F800000u;        /* FOGTABLEDENSITY 1.0f */
    lg_rs[43]=1;lg_rs[44]=1;      /* TEXTUREADDRESSU, TEXTUREADDRESSV: WRAP */
    lg_rs[137]=1;                 /* LIGHTING */
    lg_rs[141]=1;lg_rs[145]=1;    /* COLORVERTEX, DIFFUSEMATERIALSOURCE: COLOR1 */
    lg_rs[146]=2;                 /* SPECULARMATERIALSOURCE: COLOR2 */
    memset(lg_lights,0,sizeof lg_lights);lg_mat_set=false;
    for(int i=0;i<4;i++)lg_tf[i]=(M4)M_ID_INIT;
}
DF(L_Open){NOARGS;bb_w=a[0];bb_h=a[1];qrx_hg_open(bb_w,bb_h);ensure_state();is8=false;lg_rs_defaults();return D3D_OK;}
/* (this, state, DWORD *value) */
DF(L_GetRenderState){
    static bool init;
    if(!init){init=true;lg_rs_defaults();}
    if(!a[2])return D3DERR_INVALIDCALL;
    x86_wr32(c,a[2],a[1]<256u?lg_rs[a[1]]:0u);
    return D3D_OK;
}
/* (this, D3DTRANSFORMSTATETYPE, D3DMATRIX *) */
DF(L_GetTransform){
    uint32_t k=a[1]==2?2u:a[1]==3?3u:1u;
    if(!a[2])return D3DERR_INVALIDCALL;
    for(uint32_t i=0;i<16;i++){float f=lg_tf[k].m[i];uint32_t u;memcpy(&u,&f,4);x86_wr32(c,a[2]+i*4u,u);}
    return D3D_OK;
}
/* A program that locks the Direct3D back buffer to draw on it itself (Rogue Squadron's loading and
 * intro screens): LockRT puts the picture drawn so far into its memory, UnlockRT draws the pixels it
 * changed over the frame. (mem, width, height, pitch, format: 0 RGB565, 1 RGB555, 2 XRGB8888) */
static uint32_t *rt_shadow;
static size_t rt_shadow_n;
static uint32_t rt_tex;
static uint32_t rt_px(uint32_t v,uint32_t fmt){            /* surface pixel -> 0xAABBGGRR bytes r,g,b,a */
    uint32_t r,g,b;
    if(fmt==2){r=(v>>16)&255u;g=(v>>8)&255u;b=v&255u;}
    else if(fmt==1){r=((v>>10)&31u)*255u/31u;g=((v>>5)&31u)*255u/31u;b=(v&31u)*255u/31u;}
    else{r=((v>>11)&31u)*255u/31u;g=((v>>5)&63u)*255u/63u;b=(v&31u)*255u/31u;}
    return r|g<<8|b<<16|0xFF000000u;
}
DF(L_LockRT){
    uint32_t mem=a[0],w=a[1],h=a[2],pitch=a[3],fmt=a[4];
    unsigned fw=0,fh=0;
    if(!mem||!w||!h||w>4096||h>4096)return D3D_OK;
    if(rt_shadow_n<(size_t)w*h){free(rt_shadow);rt_shadow=malloc((size_t)w*h*4u);rt_shadow_n=rt_shadow?(size_t)w*h:0;}
    if(!rt_shadow)return D3D_OK;
    uint8_t *f=NULL;
    if(qrx_hg_read_target(NULL,&fw,&fh)&&(f=malloc((size_t)fw*fh*4u))&&!qrx_hg_read_target(f,&fw,&fh)){free(f);f=NULL;}
    for(uint32_t y=0;y<h;y++)for(uint32_t x=0;x<w;x++){
        uint32_t v=0;
        if(f){
            uint32_t sx=fw==w?x:x*fw/w,sy=fh==h?y:y*fh/h;
            const uint8_t *p=f+((size_t)sy*fw+sx)*4u;
            if(fmt==2)v=(uint32_t)p[0]<<16|(uint32_t)p[1]<<8|p[2];
            else if(fmt==1)v=(uint32_t)(p[0]>>3)<<10|(uint32_t)(p[1]>>3)<<5|(p[2]>>3);
            else v=(uint32_t)(p[0]>>3)<<11|(uint32_t)(p[1]>>2)<<5|(p[2]>>3);
        }
        rt_shadow[(size_t)y*w+x]=v;
        if(fmt==2)x86_wr32(c,mem+y*pitch+x*4u,v);else x86_wr16(c,mem+y*pitch+x*2u,(uint16_t)v);
    }
    free(f);
    return D3D_OK;
}
DF(L_UnlockRT){
    uint32_t mem=a[0],w=a[1],h=a[2],pitch=a[3],fmt=a[4];
    if(!mem||!rt_shadow||rt_shadow_n<(size_t)w*h)return D3D_OK;
    uint32_t *px=malloc((size_t)w*h*4u);
    if(!px)return D3D_OK;
    bool any=false;
    for(uint32_t y=0;y<h;y++)for(uint32_t x=0;x<w;x++){
        uint32_t v=fmt==2?x86_rd32(c,mem+y*pitch+x*4u)&0xFFFFFFu:x86_rd16(c,mem+y*pitch+x*2u);
        size_t i=(size_t)y*w+x;
        if(v==rt_shadow[i]){px[i]=0;continue;}
        px[i]=rt_px(v,fmt);any=true;
    }
    {   /* QRX_RT_DUMP=dir: each unlocked surface as PPM, for debugging */
        const char *dd=getenv("QRX_RT_DUMP");static unsigned nd;
        if(dd&&nd<64){
            char fn[512];snprintf(fn,sizeof fn,"%s/rt-%03u.ppm",dd,nd++);
            FILE *o=fopen(fn,"wb");
            if(o){fprintf(o,"P6\n%u %u\n255\n",w,h);
                for(uint32_t y=0;y<h;y++)for(uint32_t x=0;x<w;x++){uint32_t v=fmt==2?x86_rd32(c,mem+y*pitch+x*4u):x86_rd16(c,mem+y*pitch+x*2u),q=rt_px(v,fmt);fputc(q&255,o);fputc(q>>8&255,o);fputc(q>>16&255,o);}
                fclose(o);fprintf(stderr,"[D3D] unlock %ux%u fmt %u changed %d -> %s\n",w,h,fmt,any,fn);}
        }
    }
    if(any){
        ensure_state();
        rt_tex=qrx_hg_texture(rt_tex,w,h,px,false,false,false);
        QRXHGState q;qrx_hg_state_default(&q);
        q.depth_test=false;q.depth_write=false;q.texture=rt_tex;q.env=HG_ENV_REPLACE;q.cull=HG_CULL_NONE;
        q.alpha_test=true;q.alpha_func=HG_CMP_GREATER;q.alpha_ref=0.5f;
        QRXHGVertex v[6]={{-1,1,0,1,0,0,1,1,1,1},{1,1,0,1,1,0,1,1,1,1},{1,-1,0,1,1,1,1,1,1,1},
                          {-1,1,0,1,0,0,1,1,1,1},{1,-1,0,1,1,1,1,1,1,1},{-1,-1,0,1,0,1,1,1,1,1}};
        qrx_hg_triangles(&q,v,6);
    }
    free(px);
    return D3D_OK;
}
DF(L_Present){NOARGS;qrx_hg_present();if(lg_noz)qrx_hg_clear(false,true,0,0,0,0,1.0f);lg_frame++;if(lg_tracing())fprintf(stderr,"[D3DT] ---- frame %llu\n",(unsigned long long)lg_frame);return D3D_OK;}
DF(L_Scene){NOARGS;return D3D_OK;}
/* (has): whether the program made a Z buffer. The devices report D3DPRASTERCAPS_ZBUFFERLESSHSR, as
   PowerVR did: without a Z buffer the hardware still hides surfaces and starts each frame with a clean
   depth, so the depth buffer is cleared at every Present then (Tomb Raider 2 and Rogue Squadron make
   none; Rogue's missions never clear depth themselves) */
DF(L_ZBuf){NOARGS;lg_noz=!a[0];return D3D_OK;}
static float vp_clip[4];    /* D3DVIEWPORT2 clip volume x, y, width, height (width 0: the usual -1..1) */
DF(L_ViewClip){for(int i=0;i<4;i++)vp_clip[i]=api_float(a[i]);return D3D_OK;}
DF(L_Viewport){NOARGS;ensure_state();st.vx=(int)a[0];st.vy=(int)a[1];st.vw=(int)a[2];st.vh=(int)a[3];return D3D_OK;}
DF(L_SetTransform){
    /* D3DTRANSFORMSTATE_WORLD 1, VIEW 2, PROJECTION 3 */
    M4 m;
    for(uint32_t i=0;i<16;i++)m.m[i]=api_float(x86_rd32(c,a[2]+i*4u));
    if(a[1]==2)m_view=m;
    else if(a[1]==3)m_proj=m;
    else if(a[1]==1||a[1]==256)m_world=m;
    lg_tf[a[1]==2?2:a[1]==3?3:1]=m;
    return D3D_OK;
}
/* IDirect3DVertexBuffer::ProcessVertices(this=dest, op, destIndex, count, srcVB, srcIndex, device,
   flags): the vertices of srcVB through world, view and projection onto the viewport, written as
   transformed vertices into this buffer. Tomb Raider IV transforms its rooms so and draws the
   result itself. The buffers live in the guest: +8 memory, +12 FVF, +16 count, +20 stride.
   Colours and texture coordinates are copied (lighting of Direct3D 6 lights is not done). */
DF(L_ProcessVertices){
    uint32_t dvb=a[0],op=a[1],di=a[2],n=a[3],svb=a[4],si=a[5];
    if(!dvb||!svb)return D3DERR_INVALIDCALL;
    uint32_t dmem=x86_rd32(c,dvb+8),dfvf=x86_rd32(c,dvb+12),dn=x86_rd32(c,dvb+16),dst=x86_rd32(c,dvb+20);
    uint32_t smem=x86_rd32(c,svb+8),sfvf=x86_rd32(c,svb+12),sn=x86_rd32(c,svb+16),sst=x86_rd32(c,svb+20);
    if(!dmem||!smem||si>=sn||di>=dn)return D3DERR_INVALIDCALL;
    if(n>sn-si)n=sn-si;
    if(n>dn-di)n=dn-di;
    M4 wv,wvp;mul(&wv,&m_world,&m_view);mul(&wvp,&wv,&m_proj);
    const float *m=wvp.m;
    float vx=(float)st.vx,vy=(float)st.vy,vw=st.vw>0?(float)st.vw:(float)bb_w,vh=st.vh>0?(float)st.vh:(float)bb_h;
    unsigned stex=(sfvf>>8)&15u,dtex=(dfvf>>8)&15u,ntex=stex<dtex?stex:dtex;
    unsigned spos=(sfvf&0xEu)==2?12u:(sfvf&0xEu)==4?16u:12u+4u*(((sfvf&0xEu)-6u)/2u+1u);
    unsigned dpos=(dfvf&0xEu)==4?16u:(dfvf&0xEu)==2?12u:12u+4u*(((dfvf&0xEu)-6u)/2u+1u);
    for(uint32_t i=0;i<n;i++){
        uint32_t p=smem+(si+i)*sst,q=dmem+(di+i)*dst;
        float x=api_float(x86_rd32(c,p)),y=api_float(x86_rd32(c,p+4)),z=api_float(x86_rd32(c,p+8));
        float ox=x,oy=y,oz=z,orhw=1.f;
        if(op&1u){
            float cx=x*m[0]+y*m[4]+z*m[8]+m[12],cy=x*m[1]+y*m[5]+z*m[9]+m[13];
            float cz=x*m[2]+y*m[6]+z*m[10]+m[14],cw=x*m[3]+y*m[7]+z*m[11]+m[15];
            if(cw>-1e-6f&&cw<1e-6f)cw=cw<0?-1e-6f:1e-6f;
            float r=1.f/cw;
            if(vp_clip[2]!=0.f&&vp_clip[3]!=0.f){ox=vx+vw*(cx*r-vp_clip[0])/vp_clip[2];oy=vy+vh*(vp_clip[1]-cy*r)/vp_clip[3];}
            else{ox=vx+(1.f+cx*r)*vw*0.5f;oy=vy+(1.f-cy*r)*vh*0.5f;}
            oz=cz*r;orhw=r;
        }
        float fo[4]={ox,oy,oz,orhw};
        if(lg_tracing()&&i==0){static unsigned pvn;if(pvn++<40){
            fprintf(stderr,"[D3DT] PV op %x n %u sfvf %03x/%u dfvf %03x/%u vp %d %d %d %d in %.2f %.2f %.2f out %.2f %.2f %.4f %.6f\n",(unsigned)op,(unsigned)n,(unsigned)sfvf,(unsigned)sst,(unsigned)dfvf,(unsigned)dst,st.vx,st.vy,st.vw,st.vh,x,y,z,ox,oy,oz,orhw);
            if(pvn<4)for(int r=0;r<4;r++)fprintf(stderr,"[D3DT]   W %.3f %.3f %.3f %.3f  V %.3f %.3f %.3f %.3f  P %.3f %.3f %.3f %.3f\n",m_world.m[r*4],m_world.m[r*4+1],m_world.m[r*4+2],m_world.m[r*4+3],m_view.m[r*4],m_view.m[r*4+1],m_view.m[r*4+2],m_view.m[r*4+3],m_proj.m[r*4],m_proj.m[r*4+1],m_proj.m[r*4+2],m_proj.m[r*4+3]);}}
        for(unsigned k=0;k<dpos/4u&&k<4u;k++){uint32_t u;memcpy(&u,&fo[k],4);x86_wr32(c,q+4u*k,u);}
        uint32_t sp=p+spos,dp=q+dpos;
        if(sfvf&0x10u)sp+=12;
        if(dfvf&0x10u){if(sfvf&0x10u){for(int k=0;k<3;k++)x86_wr32(c,dp+4u*k,x86_rd32(c,sp-12+4u*k));}dp+=12;}
        if(sfvf&0x20u)sp+=4;
        if(dfvf&0x20u)dp+=4;
        uint32_t dif=0xFFFFFFFFu,spec=0xFF000000u;
        if(sfvf&0x40u){dif=x86_rd32(c,sp);sp+=4;}
        if(sfvf&0x80u){spec=x86_rd32(c,sp);sp+=4;}
        if(dfvf&0x40u){x86_wr32(c,dp,dif);dp+=4;}
        if(dfvf&0x80u){x86_wr32(c,dp,spec);dp+=4;}
        for(unsigned t=0;t<ntex;t++){x86_wr32(c,dp+8u*t,x86_rd32(c,sp+8u*t));x86_wr32(c,dp+8u*t+4,x86_rd32(c,sp+8u*t+4));}
    }
    return D3D_OK;
}
DF(L_SetRenderState){
    ensure_state();
    uint32_t v=a[2];
    if(lg_tracing())fprintf(stderr,"[D3DT] rs %u = %u (%08x)\n",(unsigned)a[1],(unsigned)v,(unsigned)v);
    {static bool init;if(!init){init=true;lg_rs_defaults();}}
    if(a[1]<256u)lg_rs[a[1]]=v;
    switch(a[1]){
    case 1:legacy_bind(c,v);break;                        /* TEXTUREHANDLE */
    /* TEXTUREMAPBLEND: DECAL 1, MODULATE 2, DECALALPHA 3, MODULATEALPHA 4, DECALMASK 5, MODULATEMASK 6,
       COPY 7, ADD 8 (drawn as MODULATE) */
    case 21:st.env=v==1||v==5||v==7?HG_ENV_REPLACE:v==3?HG_ENV_DECAL:HG_ENV_MODULATE;break;
    case 41:lg_colorkey_on=v!=0;break;                    /* COLORKEYENABLE */
    case 7:st.depth_test=v!=0;break;
    case 14:st.depth_write=v!=0;break;
    case 15:st.alpha_test=v!=0;break;
    case 19:st.src=blend_of(v);break;
    case 20:st.dst=blend_of(v);break;
    case 22:st.cull=v==1?HG_CULL_NONE:v==3?HG_CULL_BACK:HG_CULL_FRONT;break;
    case 23:st.depth_func=(uint8_t)((v-1u)&7u);break;
    case 24:st.alpha_ref=(v&255u)/255.f;break;
    case 25:st.alpha_func=(uint8_t)((v-1u)&7u);break;
    case 27:st.blend=v!=0;break;
    default:break;
    }
    return D3D_OK;
}
DF(L_SetTexture3){if(a[1]==0)legacy_bind(c,a[2]?x86_rd32(c,a[2]+8):0);return D3D_OK;}
DF(L_SetTexture7){if(a[1]==0)legacy_bind(c,a[2]);return D3D_OK;}
DF(L_TextureStage){
    NOARGS;ensure_state();
    if(a[1]==0&&a[2]==1){tex_stage_disable=a[3]==1;tex_stage_replace=a[3]==2;st.env=tex_stage_replace?HG_ENV_REPLACE:HG_ENV_MODULATE;}
    if(a[1]==0&&a[2]==11)tex_coord_index=a[3]&0xFFFFu;    /* D3DTSS_TEXCOORDINDEX */
    return D3D_OK;
}
static void legacy_draw(x86cpu *c,uint32_t type,uint32_t f,uint32_t verts,uint32_t stride,uint32_t nverts,uint32_t idx,uint32_t nidx){
    if(type<4||type>6)return;                 /* points and lines are not drawn */
    uint32_t n=idx?nidx:nverts;
    uint32_t prims=type==4?n/3u:n>=2u?n-2u:0u;
    if(!prims)return;
    fvf=f;
    if(!stride)stride=fvf_stride(f);
    uint32_t saved=cur_tex_handle;
    cur_tex_handle=0;
    ensure_state();
    uint32_t tex=legacy_texture(c,legacy_cur);
    bool at=st.alpha_test;uint8_t af=st.alpha_func;float ar=st.alpha_ref;
    if(lg_colorkey_on&&tex){st.alpha_test=true;st.alpha_func=HG_CMP_GREATER;st.alpha_ref=0;}
    int vx=st.vx,vy=st.vy,vw=st.vw,vh=st.vh;
    /* Transformed vertices are screen coordinates: the viewport does not apply. */
    if((f&0xEu)==4){st.vx=st.vy=st.vw=st.vh=0;}
    if(lg_tracing()){
        fprintf(stderr,"[D3DT] draw type %u fvf %03x prims %u tex %u(%08x) blend %d %u/%u cull %u z %d/%d/%u at %d/%u/%.2f env %u\n",(unsigned)type,(unsigned)f,(unsigned)prims,(unsigned)tex,(unsigned)legacy_cur,
            st.blend,st.src,st.dst,st.cull,st.depth_test,st.depth_write,st.depth_func,st.alpha_test,st.alpha_func,st.alpha_ref,st.env);
        uint32_t i0=idx?x86_rd16(c,idx):0;
        uint32_t vp=verts+i0*stride;
        if(legacy_cur)fprintf(stderr,"[D3DT]   bound surface %ux%u bpp %u gen %u mem %08x\n",(unsigned)x86_rd32(c,legacy_cur+8),(unsigned)x86_rd32(c,legacy_cur+12),(unsigned)x86_rd32(c,legacy_cur+20),(unsigned)x86_rd32(c,legacy_cur+28),(unsigned)x86_rd32(c,legacy_cur+24));
        if((f&0xF00u)>=0x100u)for(uint32_t k=0;k<4&&k<(idx?nidx:nverts);k++){
            uint32_t vk=verts+(idx?x86_rd16(c,idx+k*2u):k)*stride,uo=stride-8u*((f>>8)&0xFu);
            fprintf(stderr,"[D3DT]   v%u xy %.1f %.1f uv %.4f %.4f\n",(unsigned)k,api_float(x86_rd32(c,vk)),api_float(x86_rd32(c,vk+4)),api_float(x86_rd32(c,vk+uo)),api_float(x86_rd32(c,vk+uo+4)));
        }
        fprintf(stderr,"[D3DT]   v0 %.3f %.3f %.3f %.3f col %08x spec %08x\n",api_float(x86_rd32(c,vp)),api_float(x86_rd32(c,vp+4)),api_float(x86_rd32(c,vp+8)),api_float(x86_rd32(c,vp+12)),(unsigned)x86_rd32(c,vp+16),(unsigned)x86_rd32(c,vp+20));
    }
    lg_light_draw=lg_mat_set&&lg_rs[137]!=0;
    if(lg_tracing()){
        QRXHGVertex tv;M4 id=M_ID_INIT;uint32_t i0=idx?x86_rd16(c,idx):0;
        read_vertex(c,verts+i0*stride,&id,&tv);
        fprintf(stderr,"[D3DT]   lit %d rgba %.2f %.2f %.2f %.2f mat dif %.2f %.2f %.2f %.2f emi %.2f %.2f %.2f cv %u src %u amb %08x lights %d%d\n",lg_light_draw,tv.r,tv.g,tv.b,tv.a,
            lg_mat[0][0],lg_mat[0][1],lg_mat[0][2],lg_mat[0][3],lg_mat[3][0],lg_mat[3][1],lg_mat[3][2],(unsigned)lg_rs[141],(unsigned)lg_rs[145],(unsigned)lg_rs[139],lg_lights[0].on,lg_lights[1].on);
    }
    draw_verts_tex(c,type,prims,verts,stride,idx,tex);
    lg_light_draw=false;
    st.vx=vx;st.vy=vy;st.vw=vw;st.vh=vh;
    st.alpha_test=at;st.alpha_func=af;st.alpha_ref=ar;
    cur_tex_handle=saved;
}
static uint32_t vtype_fvf(uint32_t t){return t==3?0x1C4u:t==2?0x1E2u:0x112u;}
DF(L_Draw2){legacy_draw(c,a[1],vtype_fvf(a[2]),a[3],0,a[4],0,0);return D3D_OK;}
DF(L_DrawIndexed2){legacy_draw(c,a[1],vtype_fvf(a[2]),a[3],0,a[4],a[5],a[6]);return D3D_OK;}
DF(L_DrawFVF){legacy_draw(c,a[1],a[2],a[3],0,a[4],0,0);return D3D_OK;}
DF(L_DrawIndexedFVF){legacy_draw(c,a[1],a[2],a[3],0,a[4],a[5],a[6]);return D3D_OK;}
/* Vertex buffers: +8 memory, +12 fvf, +20 stride */
DF(L_DrawVB){
    uint32_t vb=a[2],stride=x86_rd32(c,vb+20);
    legacy_draw(c,a[1],x86_rd32(c,vb+12),x86_rd32(c,vb+8)+a[3]*stride,stride,a[4],0,0);
    return D3D_OK;
}
DF(L_DrawIndexedVB3){legacy_draw(c,a[1],x86_rd32(c,a[2]+12),x86_rd32(c,a[2]+8),x86_rd32(c,a[2]+20),0,a[3],a[4]);return D3D_OK;}
/* (dev, D3DMATERIAL7*): diffuse, ambient, specular, emissive, power */
DF(L_Material){NOARGS;if(!a[1])return D3DERR_INVALIDCALL;for(int i=0;i<16;i++)lg_mat[i/4][i%4]=api_float(x86_rd32(c,a[1]+(uint32_t)i*4u));lg_mat_set=true;return D3D_OK;}
/* (dev, index, D3DLIGHT7*): type, diffuse, specular, ambient, position, direction, range, falloff, att0-2 */
DF(L_Light){
    NOARGS;
    if(a[1]>=8||!a[2])return a[1]>=8?D3D_OK:D3DERR_INVALIDCALL;
    LgLight *L=&lg_lights[a[1]];uint32_t p=a[2];
    L->type=x86_rd32(c,p);
    for(int k=0;k<4;k++){L->dif[k]=api_float(x86_rd32(c,p+4u+(uint32_t)k*4u));L->amb[k]=api_float(x86_rd32(c,p+36u+(uint32_t)k*4u));}
    for(int k=0;k<3;k++){L->pos[k]=api_float(x86_rd32(c,p+52u+(uint32_t)k*4u));L->dir[k]=api_float(x86_rd32(c,p+64u+(uint32_t)k*4u));}
    L->range=api_float(x86_rd32(c,p+76));L->a0=api_float(x86_rd32(c,p+84));L->a1=api_float(x86_rd32(c,p+88));L->a2=api_float(x86_rd32(c,p+92));
    if(L->a0==0&&L->a1==0&&L->a2==0)L->a0=1;
    return D3D_OK;
}
DF(L_LightEnable){NOARGS;if(a[1]<8)lg_lights[a[1]].on=a[2]!=0;return D3D_OK;}
DF(L_DrawIndexedVB7){
    uint32_t vb=a[2],stride=x86_rd32(c,vb+20);
    legacy_draw(c,a[1],x86_rd32(c,vb+12),x86_rd32(c,vb+8)+a[3]*stride,stride,a[4],a[5],a[6]);
    return D3D_OK;
}
static const Impl impls[]={
    {"Surf8","GetDesc",Surface_GetDesc},{"Surf9","GetDesc",Surface_GetDesc},{"Surf8","LockRect",Surface_LockRect},{"Surf9","LockRect",Surface_LockRect},
    {"Surf8","UnlockRect",Surface_UnlockRect},{"Surf9","UnlockRect",Surface_UnlockRect},
    {"","GetSurfaceLevel",GetSurfaceLevel},{"","ValidateDevice",ValidateDevice},{"Dev8","SetPixelShader",d3d_ok},{"","GetLevelDesc",Texture_GetLevelDesc},{"","GetLevelCount",GetLevelCount},{"Dev8","CreateImageSurface",CreateImageSurface},{"Dev8","CopyRects",CopyRects},
    {"","UpdateTexture",UpdateTexture},{"","GetAvailableTextureMem",GetAvailableTextureMem},
    {"","QueryInterface",com_QI},{"","AddRef",com_AddRef},{"SB9","Release",SB9_Release},{"","Release",com_Release},
    {"D3D9","GetAdapterCount",d3d_one},{"D3D8","GetAdapterCount",d3d_one},{"D3D9","GetAdapterIdentifier",GetAdapterIdentifier},{"D3D8","GetAdapterIdentifier",GetAdapterIdentifier},
    {"D3D9","GetAdapterModeCount",GetAdapterModeCount},{"D3D8","GetAdapterModeCount",GetAdapterModeCount},{"D3D9","EnumAdapterModes",EnumAdapterModes9},{"D3D8","EnumAdapterModes",EnumAdapterModes8},
    {"D3D9","GetAdapterDisplayMode",GetAdapterDisplayMode},{"D3D8","GetAdapterDisplayMode",GetAdapterDisplayMode},
    {"D3D9","CheckDeviceType",d3d_ok},{"D3D8","CheckDeviceType",d3d_ok},{"D3D9","CheckDeviceFormat",CheckDeviceFormat},{"D3D8","CheckDeviceFormat",CheckDeviceFormat},
    {"D3D9","CheckDepthStencilMatch",d3d_ok},{"D3D8","CheckDepthStencilMatch",d3d_ok},{"D3D9","CheckDeviceMultiSampleType",CheckDeviceMultiSampleType},{"D3D8","CheckDeviceMultiSampleType",CheckDeviceMultiSampleType},
    {"D3D9","GetDeviceCaps",GetDeviceCapsD3D},{"D3D8","GetDeviceCaps",GetDeviceCapsD3D},{"Dev9","GetDeviceCaps",GetDeviceCapsDev},{"Dev8","GetDeviceCaps",GetDeviceCapsDev},
    {"D3D9","CreateDevice",CreateDevice},{"D3D8","CreateDevice",CreateDevice},
    {"","SetRenderTarget",SetRenderTarget},{"","GetDepthStencilSurface",GetDepthStencilSurface},{"","GetRenderTarget",GetRenderTarget},{"","GetBackBuffer",GetBackBuffer},{"Dev8","ResourceManagerDiscardBytes",d3d_ok},
    {"","BeginScene",BeginEnd},{"","EndScene",BeginEnd},{"","Present",Present},{"","Clear",Clear},{"","SetViewport",SetViewport},{"","SetTransform",SetTransform},
    {"","SetRenderState",SetRenderState},{"","SetTextureStageState",SetTextureStageState},{"","SetSamplerState",SetSamplerState},{"","SetTexture",SetTexture},
    {"","SetFVF",SetFVF},{"","GetFVF",GetFVF},{"Dev8","SetVertexShader",SetVertexShader8},{"Dev8","CreateVertexShader",CreateVertexShader8},{"Dev8","DeleteVertexShader",d3d_ok},{"Dev8","SetVertexShaderConstant",SetVertexShaderConstant8},{"Dev8","GetVertexShaderConstant",GetVertexShaderConstant8},{"Dev9","SetVertexShader",SetVertexShader9},{"Dev9","GetVertexShader",GetVertexShader9},{"Dev9","CreateVertexShader",CreateVertexShader9},
    {"Dev9","CreateVertexDeclaration",CreateVertexDeclaration9},{"Dev9","SetVertexDeclaration",SetVertexDeclaration9},{"Dev9","GetVertexDeclaration",GetVertexDeclaration9},
    {"Dev9","CreatePixelShader",CreatePixelShader9},{"Dev9","SetPixelShader",SetPixelShader9},{"Dev9","GetPixelShader",GetPixelShader9},
    {"Dev9","CreateRenderTarget",CreateRenderTarget9},{"Dev9","CreateDepthStencilSurface",CreateDepthStencil9},{"Dev9","CreateOffscreenPlainSurface",CreateOffscreenPlain9},
    {"Dev9","SetDepthStencilSurface",d3d_ok},{"Dev9","StretchRect",StretchRect9},{"Dev9","ColorFill",ColorFill9},{"Dev9","GetRenderTargetData",d3d_ok},
    {"Dev9","GetCreationParameters",GetCreationParameters},{"Dev9","SetCursorProperties",d3d_ok},{"Dev9","SetCursorPosition",d3d_ok},{"Dev9","ShowCursor",ShowCursor},
    {"Dev9","Reset",DevReset},{"Dev9","GetRasterStatus",GetRasterStatus},{"Dev9","SetGammaRamp",d3d_ok},{"Dev9","GetGammaRamp",GetGammaRamp},
    {"Dev9","GetTransform",GetTransform},{"Dev9","MultiplyTransform",MultiplyTransform},{"Dev9","GetViewport",GetViewport},
    {"Dev9","GetMaterial",GetMaterial8},{"Dev9","GetLight",GetLight8},{"Dev9","GetLightEnable",GetLightEnable8},
    {"Dev9","SetClipPlane",d3d_ok},{"Dev9","GetClipPlane",Zero2},{"Dev9","SetClipStatus",d3d_ok},{"Dev9","GetClipStatus",Zero1},
    {"Dev9","GetRenderState",GetRenderState8},{"Dev9","GetTexture",GetTexture8},{"Dev9","GetTextureStageState",GetTextureStageState8},{"","GetAutoGenFilterType",AutoGenFilter},{"","SetAutoGenFilterType",d3d_ok},{"","GenerateMipSubLevels",d3d_ok},{"Dev9","EvictManagedResources",d3d_ok},
    {"Dev9","SetScissorRect",d3d_ok},{"Dev9","BeginStateBlock",BeginStateBlock},{"Dev9","EndStateBlock",EndStateBlock9},{"Dev9","CreateStateBlock",CreateStateBlock9},{"SB9","Capture",SB9_Capture},{"Dev9","CreateQuery",CreateQuery9},{"Query9","GetType",Query9_GetType},{"Query9","GetDataSize",Query9_GetDataSize},{"Query9","Issue",d3d_ok},{"Query9","GetData",Query9_GetData},{"SB9","Apply",SB9_Apply},{"Dev9","SetSoftwareVertexProcessing",d3d_ok},{"Dev9","SetNPatchMode",d3d_ok},{"Dev9","SetDialogBoxMode",d3d_ok},
    {"Dev9","SetVertexShaderConstantF",SetVSConstF9},{"Dev9","SetVertexShaderConstantI",SetVSConstI9},{"Dev9","SetVertexShaderConstantB",SetVSConstB9},
    {"Dev9","SetPixelShaderConstantF",SetPSConstF9},{"Dev9","SetPixelShaderConstantI",SetPSConstI9},{"Dev9","SetPixelShaderConstantB",SetPSConstB9},
    {"Dev9","GetVertexShaderConstantF",GetVSConstF9},{"Dev9","GetPixelShaderConstantF",GetPSConstF9},{"Dev9","GetSamplerState",GetSamplerState9},
    {"VS9","GetFunction",GetFunction9},{"PS9","GetFunction",GetFunction9},{"Decl9","GetDeclaration",GetFunction9},{"","TestCooperativeLevel",TestCooperativeLevel},
    {"","DrawPrimitiveUP",DrawPrimitiveUP},{"Dev9","DrawIndexedPrimitiveUP",DrawIndexedPrimitiveUP9},{"","DrawPrimitive",DrawPrimitive},
    {"Dev9","DrawIndexedPrimitive",DrawIndexedPrimitive9},{"Dev8","DrawIndexedPrimitive",DrawIndexedPrimitive8},
    {"Dev9","SetStreamSource",SetStreamSource9},{"Dev8","SetStreamSource",SetStreamSource8},{"Dev9","SetIndices",SetIndices9},{"Dev8","SetIndices",SetIndices8},
    {"Dev9","CreateVertexBuffer",CreateVertexBuffer9},{"Dev8","CreateVertexBuffer",CreateVertexBuffer8},{"Dev9","CreateIndexBuffer",CreateIndexBuffer9},{"Dev8","CreateIndexBuffer",CreateIndexBuffer8},
    {"","CreateTexture",CreateTexture},{"VB9","Lock",Buffer_Lock9},{"IB9","Lock",Buffer_Lock9},{"VB8","Lock",Buffer_Lock9},{"IB8","Lock",Buffer_Lock9},{"VB9","Unlock",d3d_ok},{"IB9","Unlock",d3d_ok},{"VB8","Unlock",d3d_ok},{"IB8","Unlock",d3d_ok},
    {"","LockRect",Texture_LockRect},{"","UnlockRect",Texture_UnlockRect},{"","PreLoad",d3d_ok},{"","GetType",GetType},{"","GetDevice",GetDevice},
    {"Dev8","GetDirect3D",GetDirect3D},{"Dev9","GetDirect3D",GetDirect3D},{"Dev8","GetDisplayMode",GetDisplayMode},{"Dev9","GetDisplayMode",GetDisplayMode},
    {"Dev8","GetCreationParameters",GetCreationParameters},{"Dev8","SetCursorProperties",d3d_ok},{"Dev8","SetCursorPosition",d3d_ok},{"Dev8","ShowCursor",ShowCursor},
    {"Dev8","Reset",DevReset},{"Dev8","GetRasterStatus",GetRasterStatus},{"Dev8","SetGammaRamp",d3d_ok},{"Dev8","GetGammaRamp",GetGammaRamp},
    {"Dev8","CreateRenderTarget",CreateRenderTarget8},{"Dev8","CreateDepthStencilSurface",CreateDepthStencil8},
    {"Dev8","GetTransform",GetTransform},{"Dev8","MultiplyTransform",MultiplyTransform},{"Dev8","GetViewport",GetViewport},
    {"Dev8","GetMaterial",GetMaterial8},{"Dev8","GetLight",GetLight8},{"Dev8","GetLightEnable",GetLightEnable8},
    {"Dev8","SetClipPlane",d3d_ok},{"Dev8","GetClipPlane",Zero2},{"Dev8","SetClipStatus",d3d_ok},{"Dev8","GetClipStatus",Zero1},
    {"Dev8","GetRenderState",GetRenderState8},{"Dev8","GetTextureStageState",GetTextureStageState8},{"Dev8","GetTexture",GetTexture8},
    {"Dev8","BeginStateBlock",BeginStateBlock},{"Dev8","EndStateBlock",EndStateBlock8},{"Dev8","ApplyStateBlock",ApplyStateBlock8},{"Dev8","CaptureStateBlock",CaptureStateBlock8},
    {"Dev8","DeleteStateBlock",DeleteStateBlock8},{"Dev8","CreateStateBlock",CreateStateBlock8},
    {"Dev8","SetPaletteEntries",d3d_ok},{"Dev8","SetCurrentTexturePalette",d3d_ok},{"Dev8","DrawIndexedPrimitiveUP",DrawIndexedPrimitiveUP9},
    {"Dev8","GetVertexShader",GetVertexShader8},{"Dev8","GetStreamSource",GetStreamSource8},{"Dev8","GetIndices",GetIndices8},
    {"Dev8","CreatePixelShader",CreatePixelShader8},{"Dev8","GetPixelShader",GetPixelShader8},{"Dev8","DeletePixelShader",d3d_ok},{"Dev8","SetPixelShaderConstant",d3d_ok},
    {"VB8","GetDesc",Buffer_GetDesc8},{"IB8","GetDesc",Buffer_GetDesc8},{"Surf8","GetContainer",GetContainer8},
    {"","SetPrivateData",d3d_ok},{"","GetPrivateData",GetPrivateData},{"","FreePrivateData",d3d_ok},
    {"","SetPriority",Return0},{"","GetPriority",Return0},{"","SetLOD",Return0},{"","GetLOD",Return0},{"","AddDirtyRect",d3d_ok},{"","SetLight",d3d_ok},{"","LightEnable",d3d_ok},{"","SetMaterial",d3d_ok},
    {NULL,NULL,NULL}
};
const QRXHostApi qrx_api_d3d[]={
    {"D3DL_Open",2,L_Open},{"D3DL_LockRT",5,L_LockRT},{"D3DL_UnlockRT",5,L_UnlockRT},{"D3DL_Present",1,L_Present},{"D3DL_Scene",1,L_Scene},{"D3DL_ZBuf",1,L_ZBuf},{"D3DL_Viewport",4,L_Viewport},{"D3DL_Clear",7,Clear},
    {"D3DL_SetTransform",3,L_SetTransform},{"D3DL_SetRenderState",3,L_SetRenderState},{"D3DL_GetRenderState",3,L_GetRenderState},{"D3DL_GetTransform",3,L_GetTransform},{"D3DL_SetTexture3",3,L_SetTexture3},{"D3DL_SetTexture7",3,L_SetTexture7},
    {"D3DL_TextureStage",4,L_TextureStage},{"D3DL_Draw2",6,L_Draw2},{"D3DL_DrawIndexed2",8,L_DrawIndexed2},{"D3DL_DrawFVF",6,L_DrawFVF},
    {"D3DL_DrawIndexedFVF",8,L_DrawIndexedFVF},{"D3DL_DrawVB",6,L_DrawVB},{"D3DL_DrawIndexedVB3",6,L_DrawIndexedVB3},{"D3DL_DrawIndexedVB7",8,L_DrawIndexedVB7},{"D3DL_Material",2,L_Material},{"D3DL_Light",3,L_Light},{"D3DL_LightEnable",3,L_LightEnable},{"D3DL_ProcessVertices",8,L_ProcessVertices},{"D3DL_ViewClip",4,L_ViewClip},
    {"Direct3DCreate9",1,Direct3DCreate9},{"Direct3DCreate8",1,Direct3DCreate8},{"DebugSetMute",0,DebugSetMute},
    {NULL,0,NULL}
};
