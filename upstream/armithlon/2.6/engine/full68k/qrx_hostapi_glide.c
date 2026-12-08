#include <math.h>
#include <stdio.h>
/* 3dfx Glide 2.x and 3.x for x86 programs on the host GPU. Vertices come in screen
 * space; the combine units reduce to texture on/off and modulate/replace. */
#include "qrx_hostapi.h"
#include "qrx_hostgpu.h"
#include <stdlib.h>
#include <string.h>
#define GF(n) static uint32_t n(x86cpu *c,const uint32_t *a)
#define NOARGS (void)c;(void)a
static QRXHGState st;
static unsigned win_w=640,win_h=480;
static bool origin_lower,glide3;
static bool stw_tmu0,w_buffer;      /* the texture unit has its own 1/w; depth comes from 1/w */
/* Vertex layout: Glide 2's fixed struct until grVertexLayout says otherwise. */
static struct { int xy,z,q,a,rgb,pargb,st0,q0; } lay={0,24,32,28,12,-1,36,44};
static bool tex_on,const_color,const_alpha;
static uint32_t ccf[5]={3,1,0,1,0},acf[5]={3,1,0,1,0};
static float constant[4]={1,1,1,1};
static float clip_scale_s=1/256.f,clip_scale_t=1/256.f;
static const unsigned res_w[]={320,320,400,512,640,640,640,640,800,960,856,512,1024,1280,1600};
static const unsigned res_h[]={200,240,256,384,200,350,400,480,600,720,480,256,768,1024,1200};
GF(gr_ok){NOARGS;return 1;}
GF(gr_noop){NOARGS;return 0;}
/* The colour format of grSstWinOpen (ARGB 0, ABGR 1, RGBA 2, BGRA 3) holds for every colour the
   program hands over: clear, constant, fog, packed vertex colours. Turok 2 uses RGBA. */
static uint32_t cformat;
static void col4(uint32_t v,float o[4]){
    uint32_t r,g,b,al;
    switch(cformat){
    case 1:al=v>>24;b=(v>>16)&255u;g=(v>>8)&255u;r=v&255u;break;
    case 2:r=v>>24;g=(v>>16)&255u;b=(v>>8)&255u;al=v&255u;break;
    case 3:b=v>>24;g=(v>>16)&255u;r=(v>>8)&255u;al=v&255u;break;
    default:al=v>>24;r=(v>>16)&255u;g=(v>>8)&255u;b=v&255u;break;
    }
    o[0]=r/255.f;o[1]=g/255.f;o[2]=b/255.f;o[3]=al/255.f;
}
GF(grSstWinOpen){
    NOARGS;
    cformat=a[3]&3u;
    unsigned r=a[1]<15?a[1]:7;
    win_w=res_w[r];win_h=res_h[r];
    origin_lower=a[4]==1;
    qrx_hg_state_default(&st);
    st.front_ccw=false;
    return qrx_hg_open(win_w,win_h)?1u:0u;
}
GF(grSstQueryHardware){
    /* GrHwConfiguration: num_sst, then a Voodoo-like SST with one TMU. The renderer binds one
       texture per triangle (grTexCombine is not modelled), so with two TMUs Descent 3 drew wall
       texture and lightmap in one pass and got a mix of both; with one it draws two passes. */
    for(uint32_t i=0;i<64;i+=4)x86_wr32(c,a[0]+i,0);
    x86_wr32(c,a[0],1);x86_wr32(c,a[0]+4,1);
    x86_wr32(c,a[0]+8,4);x86_wr32(c,a[0]+12,1);x86_wr32(c,a[0]+16,1);
    return 1;
}
GF(grSstQueryBoards){x86_wr32(c,a[0],1);return 1;}
GF(grSstScreenWidth){NOARGS;return win_w;}
GF(grSstScreenHeight){NOARGS;return win_h;}
GF(grSstOrigin){NOARGS;origin_lower=a[0]==1;return 0;}
GF(grBufferClear){
    NOARGS;
    float z=(a[2]&0xFFFFu)/65535.f;
    /* as on a Voodoo: only the buffers whose writes are on (Quake II's MiniGL turns colour off to clear depth) */
    float f4[4];col4(a[0],f4);
    qrx_hg_clear(st.color_write,st.depth_write,f4[0],f4[1],f4[2],(a[1]&255u)/255.f,z);
    return 0;
}
GF(grBufferSwap){NOARGS;qrx_hg_present();return 0;}
static inline float vf(x86cpu *c,uint32_t p,int off,float def){return off<0?def:api_float(x86_rd32(c,p+(uint32_t)off));}
static void make(x86cpu *c,uint32_t p,QRXHGVertex *v){
    float x=vf(c,p,lay.xy,0),y=api_float(x86_rd32(c,p+(uint32_t)lay.xy+4u));
    /* The chip keeps 12 bits of pixel position. Glide 2 programs add 786432 to snap a float to
       its grid, as the 3Dfx guide tells them to, and rely on that. */
    if(x>=4096.f||x<=-4096.f)x-=4096.f*floorf(x/4096.f);
    if(y>=4096.f||y<=-4096.f)y-=4096.f*floorf(y/4096.f);
    float oow=vf(c,p,lay.q,1),z=vf(c,p,lay.z,0)/65535.f;
    if(oow<=0)oow=1;
    float w=1.f/oow;
    /* A W buffer does not look at ooz, which programs then leave unset. Nearer is smaller. */
    if(w_buffer)z=oow<1.f?1.f-oow:0.f;
    float nx=2.f*x/(float)win_w-1.f,ny=2.f*y/(float)win_h-1.f;
    if(!origin_lower)ny=-ny;
    v->x=nx*w;v->y=ny*w;v->z=z*w;v->w=w;
    float it[4]={1,1,1,1};
    if(lay.pargb>=0){
        col4(x86_rd32(c,p+(uint32_t)lay.pargb),it);
    }else{
        it[0]=vf(c,p,lay.rgb,255)/255.f;
        it[1]=lay.rgb<0?1.f:api_float(x86_rd32(c,p+(uint32_t)lay.rgb+4u))/255.f;
        it[2]=lay.rgb<0?1.f:api_float(x86_rd32(c,p+(uint32_t)lay.rgb+8u))/255.f;
        it[3]=vf(c,p,lay.a,255)/255.f;
    }
    /* The combine unit, as far as a texture-modulating pipeline can follow it: the vertex carries
       what the unit puts on top of the texture (or the whole result without one). */
    for(int k=0;k<4;k++){
        const uint32_t *f=k<3?ccf:acf;
        float loc=f[2]==1?constant[k]:it[k];
        float oth=f[3]==2?constant[k]:f[3]==1?1.f:it[k];
        float la=acf[2]==1?constant[3]:it[3];
        float fac;
        switch(f[1]&7u){
        case 0:fac=0;break;case 1:fac=loc;break;case 2:fac=f[3]==2?constant[3]:it[3];break;
        case 3:fac=la;break;default:fac=1;break;
        }
        if(f[1]&8u)fac=1.f-fac;
        float o;
        switch(f[0]){
        case 0:o=0;break;case 1:o=loc;break;case 2:o=la;break;
        case 3:o=fac*oth;break;default:o=f[3]==1?loc:fac*oth+loc;break;
        }
        if(f[4])o=1.f-o;
        if(o<0)o=0;if(o>1)o=1;
        (&v->r)[k]=o;
    }
    /* In Glide 2 the unit's own 1/w counts only after grHints said so. */
    float tq=glide3||stw_tmu0?vf(c,p,lay.q0,oow):oow;
    if(tq<=0)tq=oow;
    v->u=vf(c,p,lay.st0,0)/tq*clip_scale_s;
    v->v=(lay.st0<0?0.f:api_float(x86_rd32(c,p+(uint32_t)lay.st0+4u)))/tq*clip_scale_t;
}
static uint32_t cur_tex;
static uint32_t glide_cull;
static void draw(const QRXHGVertex *v,unsigned n){
    st.texture=tex_on?cur_tex:0;
    /* Glide takes the sign of the area from the vertices' own x and y; with the origin in the
       lower left those run up the screen, which turns the sign seen in rows around (Quake II's
       MiniGL draws its world with GR_CULL_NEGATIVE and the origin there). */
    {
        uint32_t m=glide_cull;
        if(origin_lower&&m)m^=3u;
        st.cull=m==0?HG_CULL_NONE:m==1?HG_CULL_BACK:HG_CULL_FRONT;
    }
    qrx_hg_triangles(&st,v,n);
}
GF(grDrawTriangle){
    QRXHGVertex v[3];
    make(c,a[0],&v[0]);make(c,a[1],&v[1]);make(c,a[2],&v[2]);
    draw(v,3);
    return 0;
}
/* A fan over `n` pointers or contiguous vertices. */
static QRXHGVertex fan[3u*4096u];
GF(grDrawPlanarPolygonVertexList){
    uint32_t n=a[0];
    if(n<3||n>4096)return 0;
    /* list is an array of Glide 2 vertices with stride = struct size */
    const uint32_t stride=60;
    QRXHGVertex first,prev,cur;
    make(c,a[1],&first);make(c,a[1]+stride,&prev);
    unsigned o=0;
    for(uint32_t i=2;i<n;i++){
        make(c,a[1]+i*stride,&cur);
        fan[o++]=first;fan[o++]=prev;fan[o++]=cur;
        prev=cur;
    }
    draw(fan,o);
    return 0;
}
/* Glide 3 arrays. mode: 3 strip? use Glide values: POINTS 0, LINE_STRIP 1, LINES 2,
 * POLYGON 3, TRIANGLE_STRIP 4, TRIANGLE_FAN 5, TRIANGLES 6 */
static void draw_array(x86cpu *c,uint32_t mode,uint32_t n,uint32_t ptrs,uint32_t base,uint32_t stride){
    if(n<3)return;
    if(n>4096)n=4096;
    static QRXHGVertex tmp[4096];
    for(uint32_t i=0;i<n;i++)make(c,ptrs?x86_rd32(c,ptrs+i*4u):base+i*stride,&tmp[i]);
    unsigned o=0;
    if(mode==6)for(uint32_t i=0;i+2<n;i+=3){fan[o++]=tmp[i];fan[o++]=tmp[i+1];fan[o++]=tmp[i+2];}
    else if(mode==4)for(uint32_t i=0;i+2<n;i++){
        fan[o++]=tmp[i&1?i+1:i];fan[o++]=tmp[i&1?i:i+1];fan[o++]=tmp[i+2];
    }
    else if(mode==5||mode==3)for(uint32_t i=1;i+1<n;i++){fan[o++]=tmp[0];fan[o++]=tmp[i];fan[o++]=tmp[i+1];}
    draw(fan,o);
}
GF(grDrawVertexArray){draw_array(c,a[0],a[1],a[2],0,0);return 0;}
GF(grDrawVertexArrayContiguous){draw_array(c,a[0],a[1],0,a[2],a[3]);return 0;}
GF(grVertexLayout){
    NOARGS;
    if(!glide3){
        glide3=true;
        lay.xy=lay.z=lay.q=lay.a=lay.rgb=lay.pargb=lay.st0=lay.q0=-1;
        lay.xy=0;
    }
    int off=a[2]?(int)a[1]:-1;
    switch(a[0]){
    case 0x01:lay.xy=off;break;case 0x02:lay.z=off;break;case 0x03:case 0x04:lay.q=off;break;
    /* glide.h: GR_PARAM_A 0x10, RGB 0x20 (three floats), PARGB 0x30 (packed), ST0 0x40, Q0 0x50 */
    case 0x10:lay.a=off;break;case 0x20:lay.rgb=off;break;case 0x30:lay.pargb=off;break;
    case 0x40:lay.st0=off;break;case 0x50:lay.q0=off;break;
    default:break;
    }
    return 0;
}
GF(grDepthBufferMode){NOARGS;st.depth_test=a[0]!=0;w_buffer=a[0]==2||a[0]==4;return 0;}
/* The shader fades linearly over w. A fog table says how much fog there is at 64 fixed values of
 * w: from it come where the fog begins and where it is full. */
GF(grFogMode){NOARGS;st.fog=(a[0]&0xFFu)==2u;return 0;}
GF(grFogColorValue){
    NOARGS;
    float f4[4];col4(a[0],f4);
    st.fog_rgb[0]=f4[0];st.fog_rgb[1]=f4[1];st.fog_rgb[2]=f4[2];
    return 0;
}
static float fog_index_to_w(unsigned i){return ldexpf(1.f,3+(int)(i>>2))/(float)(8u-(i&3u));}
GF(grFogTable){
    float start=-1.f,end=-1.f;
    for(unsigned i=0;i<64u;i++){
        unsigned v=x86_rd8(c,a[0]+i);
        if(v<8u)start=fog_index_to_w(i);
        if(v>=248u&&end<0.f)end=fog_index_to_w(i);
    }
    if(end<0.f)end=fog_index_to_w(63);
    if(start<0.f)start=fog_index_to_w(0);
    if(start>=end)start=end*0.5f;
    st.fog_start=start;st.fog_end=end;
    return 0;
}
GF(grHints){NOARGS;if(a[0]==0)stw_tmu0=(a[1]&2u)!=0;return 0;}     /* GR_HINT_STWHINT, W_DIFF_TMU0 */
GF(grDepthBufferFunction){NOARGS;st.depth_func=(uint8_t)(a[0]&7u);return 0;}
GF(grDepthMask){NOARGS;st.depth_write=a[0]!=0;return 0;}
GF(grColorMask){NOARGS;st.color_write=a[0]!=0;return 0;}
GF(grCullMode){
    NOARGS;
    /* NEGATIVE culls negative signed area, as seen in the screen coordinates. */
    glide_cull=a[0];
    return 0;
}
/* 2 and 6 name the other side's colour: as a source factor GR_BLEND_DST_COLOR, as a destination
   factor GR_BLEND_SRC_COLOR. Descent 3 multiplies its lightmaps onto the walls with DST_COLOR, ZERO. */
static uint8_t blend(uint32_t f,bool src){
    switch(f){
    case 0:return HG_BLEND_ZERO;case 1:return HG_BLEND_SRC_ALPHA;case 2:return src?HG_BLEND_DST_COLOR:HG_BLEND_SRC_COLOR;
    case 3:return HG_BLEND_DST_ALPHA;case 4:return HG_BLEND_ONE;case 5:return HG_BLEND_INV_SRC_ALPHA;
    case 6:return src?HG_BLEND_INV_DST_COLOR:HG_BLEND_INV_SRC_COLOR;case 7:return HG_BLEND_INV_DST_ALPHA;default:return HG_BLEND_ONE;
    }
}
GF(grAlphaBlendFunction){
    NOARGS;
    st.src=blend(a[0],true);st.dst=blend(a[1],false);
    st.blend=!(st.src==HG_BLEND_ONE&&st.dst==HG_BLEND_ZERO);
    return 0;
}
GF(grAlphaTestFunction){NOARGS;st.alpha_func=(uint8_t)(a[0]&7u);st.alpha_test=a[0]!=7;return 0;}
GF(grAlphaTestReferenceValue){NOARGS;st.alpha_ref=(a[0]&255u)/255.f;return 0;}
GF(grConstantColorValue){
    NOARGS;
    col4(a[0],constant);
    return 0;
}
/* Only the alpha takes the texture while the colour is ZERO: a shadow blob (Turok 2). Modulating
   black by the texture keeps it black, and the texture's alpha gives the shape. */
static bool tex_alpha_only(void){return ccf[0]==0&&acf[3]==1&&acf[0]>=3;}
/* func, factor, local, other, invert. other 1 = texture; local 1 = constant colour. */
GF(grColorCombine){
    NOARGS;
    for(int k=0;k<5;k++)ccf[k]=a[k];
    tex_on=(a[3]==1&&a[0]>=3)||tex_alpha_only();
    const_color=a[2]==1;
    st.env=(a[0]==3&&a[1]==8&&!a[4])?HG_ENV_REPLACE:HG_ENV_MODULATE;
    return 0;
}
GF(grAlphaCombine){
    NOARGS;
    for(int k=0;k<5;k++)acf[k]=a[k];
    const_alpha=a[2]==1;
    tex_on=(ccf[3]==1&&ccf[0]>=3)||tex_alpha_only();
    return 0;
}
/* Texture memory is a key space: start address -> GPU texture. */
#define SLOTS 8192u
typedef struct { uint32_t start; uint32_t hg; unsigned w,h; bool used; } Slot;
static Slot slots[SLOTS];
/* A slot per start address and size: MiniGLs (Quake II's 3dfxgl) download each mipmap level to the
   same address with only largeLod changed, and the largest one must not be overwritten by the
   1x1 level; grTexSource then asks for the size it wants. */
/* Open addressing: the hash takes all of the address (a multiplicative hash's high bits; the low
   ones alone made textures 64 KB apart share a slot, and Need for Speed II lost its car and sky).
   The slot for (start, w, h), or a free one; when the probe finds neither, the first slot probed. */
#define SLOT_PROBE 32u
static Slot *slot_for(uint32_t start,unsigned w,unsigned h){
    uint32_t k=((start>>3)^(uint32_t)w*40503u^(uint32_t)h*9973u)*2654435761u;
    uint32_t i0=(k>>19)&(SLOTS-1u);
    Slot *free_slot=NULL;
    for(uint32_t n=0;n<SLOT_PROBE;n++){
        Slot *s=&slots[(i0+n)&(SLOTS-1u)];
        if(s->used&&s->start==start&&s->w==w&&s->h==h)return s;
        if(!s->used&&!free_slot)free_slot=s;
    }
    return free_slot?free_slot:&slots[i0];
}
static uint32_t palette[256];
static void tex_dims(int large,int aspect,unsigned *w,unsigned *h){
    int ls,ar;
    if(glide3){ls=large;ar=aspect;}       /* LOD_LOG2_x = x, ASPECT_LOG2 signed */
    else{ls=8-large;ar=3-aspect;}          /* LOD_256=0, ASPECT_1x1=3 */
    unsigned base=1u<<(ls<0?0:ls>11?11:ls);
    if(ar>=0){*w=base;*h=base>>ar;}else{*w=base>>-ar;*h=base;}
    if(!*w)*w=1;
    if(!*h)*h=1;
}
static unsigned texel_bytes(uint32_t fmt){return fmt<8?1u:2u;}
static void decode(x86cpu *c,uint32_t src,unsigned w,unsigned h,uint32_t fmt,uint8_t *d){
    for(uint32_t i=0;i<w*h;i++,d+=4){
        uint32_t v=texel_bytes(fmt)==1?x86_rd8(c,src+i):x86_rd16(c,src+i*2u);
        uint32_t r=255,g=255,b=255,al=255;
        switch(fmt){
        case 0:r=(v>>5)*255/7;g=((v>>2)&7)*255/7;b=(v&3)*255/3;break;
        case 2:al=v;break;
        case 3:r=g=b=v;break;
        case 4:r=g=b=(v&15)*17;al=(v>>4)*17;break;
        case 5:{uint32_t p=palette[v&255];r=(p>>16)&255;g=(p>>8)&255;b=p&255;break;}
        case 8:al=v>>8;r=((v>>5)&7)*255/7;g=((v>>2)&7)*255/7;b=(v&3)*255/3;break;
        case 0xA:r=(v>>11)*255/31;g=((v>>5)&63)*255/63;b=(v&31)*255/31;break;
        case 0xB:al=(v>>15)?255:0;r=((v>>10)&31)*255/31;g=((v>>5)&31)*255/31;b=(v&31)*255/31;break;
        case 0xC:al=(v>>12)*17;r=((v>>8)&15)*17;g=((v>>4)&15)*17;b=(v&15)*17;break;
        case 0xD:r=g=b=v&255;al=v>>8;break;
        case 0xE:{uint32_t p=palette[v&255];r=(p>>16)&255;g=(p>>8)&255;b=p&255;al=v>>8;break;}
        default:break;
        }
        d[0]=(uint8_t)r;d[1]=(uint8_t)g;d[2]=(uint8_t)b;d[3]=(uint8_t)al;
    }
}
/* GrTexInfo: small, large, aspect, format, data; each a dword */
GF(grTexDownloadMipMap){
    uint32_t start=a[1],info=a[3];
    int large=(int)x86_rd32(c,info+4),aspect=(int)x86_rd32(c,info+8);
    uint32_t fmt=x86_rd32(c,info+12),data=x86_rd32(c,info+16);
    unsigned w,h;
    tex_dims(large,aspect,&w,&h);
    Slot *s=slot_for(start,w,h);
    uint8_t *px=malloc((size_t)w*h*4u);
    if(!px)return 0;
    decode(c,data,w,h,fmt,px);
    {static int on=-1;if(on<0)on=getenv("QRX_GLIDE_TEXLOG")!=NULL;if(on)fprintf(stderr,"[Glide] tex %08x %ux%u fmt %u\n",(unsigned)start,w,h,(unsigned)fmt);}
    s->hg=qrx_hg_texture(s->used?s->hg:0,w,h,px,true,true,true);
    s->start=start;s->w=w;s->h=h;s->used=true;
    free(px);
    return 0;
}
/* ConvertAndDownloadRle (Glide 2.43, Descent 3): (tmu, start, thisLod, largeLod, aspect, format,
   evenOdd, bm_data, bm_h, u0, v0, width, height, dest_width, dest_height, tlut). bm_data is a
   Descent RLE bitmap: 4 bytes, then one length byte per row, then the rows; a byte 0xE0+n repeats
   the next byte n times (n = 0 ends the row). The 8-bit indices go through tlut (16-bit texels
   in format) into a dest_width x dest_height level, padded with the last column and row. */
GF(ConvertAndDownloadRle){
    uint32_t start=a[1],fmt=a[5],bm=a[7],bmh=a[8],u0=a[9],v0=a[10],wd=a[11],ht=a[12],dw=a[13],dh=a[14],tlut=a[15];
    if(!dw||!dh||dw>2048||dh>2048||!bm||!tlut)return 0;
    if((int)a[2]!=(int)a[3])return 0;                   /* only the largest level is kept here */
    uint16_t *lv=calloc((size_t)dw*dh,2);
    uint8_t *row=malloc(4096),*px=malloc((size_t)dw*dh*4u);
    if(!lv||!row||!px){free(lv);free(row);free(px);return 0;}
    uint32_t off=4u+bmh;
    for(uint32_t i=0;i<v0;i++)off+=x86_rd8(c,bm+4u+i);
    for(uint32_t y=0;y<ht&&y<dh;y++){
        uint32_t p=bm+off,n=0;
        while(n<4096){
            uint8_t b=x86_rd8(c,p++);
            if((b&0xE0u)==0xE0u){
                uint32_t k=b&0x1Fu;
                if(!k)break;
                uint8_t v=x86_rd8(c,p++);
                while(k--&&n<4096)row[n++]=v;
            }else row[n++]=b;
            if(n>=u0+wd)break;
        }
        for(uint32_t x=0;x<dw;x++){
            uint32_t sx=x<wd?x:(wd?wd-1:0);
            uint32_t idx=u0+sx<n?row[u0+sx]:0;
            lv[y*dw+x]=x86_rd16(c,tlut+idx*2u);
        }
        off+=x86_rd8(c,bm+4u+v0+y);
    }
    for(uint32_t y=ht;y<dh;y++)if(ht)memcpy(lv+y*dw,lv+(ht-1)*dw,dw*2u);
    /* the texels as if downloaded: through the common decoder, from a host copy */
    for(uint32_t i=0;i<dw*dh;i++){
        uint32_t v=lv[i],r=255,g=255,b=255,al=255;
        switch(fmt){
        case 0xA:r=(v>>11)*255/31;g=((v>>5)&63)*255/63;b=(v&31)*255/31;break;
        case 0xB:al=(v>>15)?255:0;r=((v>>10)&31)*255/31;g=((v>>5)&31)*255/31;b=(v&31)*255/31;break;
        case 0xC:al=(v>>12)*17;r=((v>>8)&15)*17;g=((v>>4)&15)*17;b=(v&15)*17;break;
        default:r=(v>>11)*255/31;g=((v>>5)&63)*255/63;b=(v&31)*255/31;break;
        }
        px[i*4]=(uint8_t)r;px[i*4+1]=(uint8_t)g;px[i*4+2]=(uint8_t)b;px[i*4+3]=(uint8_t)al;
    }
    Slot *s=slot_for(start,dw,dh);
    s->hg=qrx_hg_texture(s->used?s->hg:0,dw,dh,px,true,true,true);
    s->start=start;s->w=dw;s->h=dh;s->used=true;
    free(lv);free(row);free(px);
    return 0;
}
GF(grTexSource){
    uint32_t start=a[1],info=a[3];
    int large=(int)x86_rd32(c,info+4),aspect=(int)x86_rd32(c,info+8);
    unsigned w,h;
    tex_dims(large,aspect,&w,&h);
    Slot *s=slot_for(start,w,h);
    cur_tex=s->used&&s->start==start&&s->w==w&&s->h==h?s->hg:0;
    {static int on=-1;if(on<0)on=getenv("QRX_GLIDE_TEXLOG")!=NULL;if(on&&!cur_tex)fprintf(stderr,"[Glide] source %08x %ux%u: not downloaded\n",(unsigned)start,w,h);}
    /* s and t run to 256 along the long side, whatever the texture's real size. */
    unsigned longest=w>h?w:h;
    clip_scale_s=(float)longest/(float)w/256.f;
    clip_scale_t=(float)longest/(float)h/256.f;
    return 0;
}
GF(grTexTextureMemRequired){
    int large=(int)x86_rd32(c,a[1]+4),aspect=(int)x86_rd32(c,a[1]+8);
    uint32_t fmt=x86_rd32(c,a[1]+12);
    unsigned w,h;
    tex_dims(large,aspect,&w,&h);
    uint32_t total=0;
    while(w>1||h>1){total+=w*h*texel_bytes(fmt);w=w>1?w/2:1;h=h>1?h/2:1;}
    total+=texel_bytes(fmt);
    return (total+7u)&~7u;
}
GF(grTexMaxAddress){NOARGS;return 64u*1024u*1024u;}
/* The Gu calls of Glide 2: the library keeps the texture description behind a number. */
#define GU_MAX 4096u
typedef struct { uint32_t fmt; unsigned w,h; uint32_t hg; } GuTex;
static GuTex gu_tex[GU_MAX];
static uint32_t gu_count;
GF(guTexMemReset){NOARGS;gu_count=0;return 0;}
GF(guTexAllocateMemory){
    /* tmu, even/odd, width, height, format, mipmap, small lod, large lod, aspect, ... */
    NOARGS;
    if(gu_count>=GU_MAX)return 0xFFFFFFFFu;
    GuTex *t=&gu_tex[gu_count];
    t->fmt=a[4];
    tex_dims((int)a[7],(int)a[8],&t->w,&t->h);
    return gu_count++;
}
GF(guTexDownloadMipMap){
    if(a[0]>=gu_count)return 0;
    GuTex *t=&gu_tex[a[0]];
    uint8_t *px=malloc((size_t)t->w*t->h*4u);
    if(!px)return 0;
    decode(c,a[1],t->w,t->h,t->fmt,px);
    t->hg=qrx_hg_texture(t->hg,t->w,t->h,px,true,true,true);
    free(px);
    return 0;
}
GF(guTexSource){
    NOARGS;
    if(a[0]>=gu_count)return 0;
    const GuTex *t=&gu_tex[a[0]];
    cur_tex=t->hg;
    unsigned longest=t->w>t->h?t->w:t->h;
    clip_scale_s=(float)longest/(float)t->w/256.f;
    clip_scale_t=(float)longest/(float)t->h/256.f;
    return 0;
}
GF(grTexDownloadTablePartial){
    /* tmu, type, data, first, last */
    for(uint32_t i=a[3];i<=a[4]&&i<256u;i++)palette[i]=x86_rd32(c,a[2]+(i-a[3])*4u);
    return 0;
}
/* Glide 3 has the same names with fewer arguments (no tmu): qrx_hostapi_find picks these by the
   import's stdcall size. (type, data, first, last) / (type, data) / (table) */
GF(gr3TexDownloadTablePartial){
    glide3=true;
    for(uint32_t i=a[2];i<=a[3]&&i<256u;i++)palette[i]=x86_rd32(c,a[1]+(i-a[2])*4u);
    return 0;
}
GF(gr3TexDownloadTable){
    glide3=true;
    if(a[0]==2)for(uint32_t i=0;i<256;i++)palette[i]=x86_rd32(c,a[1]+i*4u);
    return 0;
}
const QRXHostApi qrx_api_glide3[]={
    {"grTexDownloadTablePartial",4,gr3TexDownloadTablePartial},{"grTexDownloadTable",2,gr3TexDownloadTable},
    {"grTexNCCTable",1,gr_noop},{"grSstWinClose",1,gr_noop},  /* Glide 3 closes a context */
    {NULL,0,NULL}
};
GF(grTriStats){if(a[0])x86_wr32(c,a[0],0);if(a[1])x86_wr32(c,a[1],0);return 0;}
GF(grTexDownloadTable){
    /* Glide 2: (tmu,type,data), Glide 3: (type,data). Palette: 256 ARGB dwords. */
    uint32_t data=glide3?a[1]:a[2];
    for(uint32_t i=0;i<256;i++)palette[i]=x86_rd32(c,data+i*4u);
    return 0;
}
/* grGet(pname, plength, params): Glide 3's constants (glide.h). The number of bytes written. */
GF(grGet){
    uint32_t v[4]={0,0,0,0},n=1;
    switch(a[0]){
    case 0x01:v[0]=16;break;                                    /* GR_BITS_DEPTH */
    case 0x02:v[0]=5;v[1]=6;v[2]=5;v[3]=0;n=4;break;            /* GR_BITS_RGBA */
    case 0x03:n=2;break;                                        /* GR_FIFO_FULLNESS: empty */
    case 0x04:v[0]=64;break;                                    /* GR_FOG_TABLE_ENTRIES */
    case 0x05:v[0]=32;break;                                    /* GR_GAMMA_TABLE_ENTRIES */
    case 0x06:v[0]=312;break;                                   /* GR_GLIDE_STATE_SIZE */
    case 0x07:v[0]=256;break;                                   /* GR_GLIDE_VERTEXLAYOUT_SIZE */
    case 0x08:v[0]=0;break;                                     /* GR_IS_BUSY */
    case 0x09:v[0]=0;break;                                     /* GR_LFB_PIXEL_PIPE */
    case 0x0A:v[0]=256;break;                                   /* GR_MAX_TEXTURE_SIZE */
    case 0x0B:v[0]=3;break;                                     /* GR_MAX_TEXTURE_ASPECT_RATIO (log2, 8:1) */
    case 0x0C:v[0]=4u<<20;break;                                /* GR_MEMORY_FB */
    case 0x0D:v[0]=64u<<20;break;                               /* GR_MEMORY_TMU, as grTexMaxAddress */
    case 0x0E:v[0]=0;break;                                     /* GR_MEMORY_UMA */
    case 0x0F:v[0]=1;break;                                     /* GR_NUM_BOARDS */
    case 0x10:v[0]=0;break;                                     /* GR_NON_POWER_OF_TWO_TEXTURES */
    case 0x11:v[0]=1;break;                                     /* GR_NUM_FB */
    case 0x12:v[0]=0;break;                                     /* GR_NUM_SWAP_HISTORY_BUFFER */
    case 0x13:v[0]=1;break;                                     /* GR_NUM_TMU (see grSstQueryHardware) */
    case 0x14:v[0]=0;break;                                     /* GR_PENDING_BUFFERSWAPS: none, the host has drawn */
    case 0x15:case 0x16:v[0]=1;break;                           /* GR_REVISION_FB, _TMU */
    /* 0x17-0x21: GR_STATS_*, 0 */
    case 0x22:v[0]=0;break;                                     /* GR_SWAP_HISTORY */
    case 0x23:v[0]=0;break;                                     /* GR_SUPPORTS_PASSTHRU */
    case 0x24:v[0]=16;break;                                    /* GR_TEXTURE_ALIGN */
    case 0x25:n=2;break;                                        /* GR_VIDEO_POSITION */
    case 0x26:v[2]=win_w;v[3]=win_h;n=4;break;                  /* GR_VIEWPORT */
    case 0x27:v[0]=0;v[1]=0xFFFF;n=2;break;                     /* GR_WDEPTH_MIN_MAX: nearest, farthest */
    case 0x28:v[0]=0xFFFF;v[1]=0;n=2;break;                     /* GR_ZDEPTH_MIN_MAX: nearest, farthest (Turok 2 clears with it) */
    case 0x2A:v[0]=8;break;                                     /* GR_BITS_GAMMA */
    default:break;                                              /* statistics and the rest: 0 */
    }
    if(a[1]<n*4u)n=a[1]/4u;
    for(uint32_t i=0;i<n&&a[2];i++)x86_wr32(c,a[2]+i*4u,v[i]);
    return n*4u;
}
/* (smallLod, largeLod, aspect, format): bytes of the levels from large down to small */
GF(grTexCalcMemRequired){
    NOARGS;
    unsigned w,h,sw,sh;
    tex_dims((int)a[1],(int)a[2],&w,&h);
    tex_dims((int)a[0],(int)a[2],&sw,&sh);
    uint32_t total=0;
    for(;;){total+=w*h*texel_bytes(a[3]);if(w<=sw&&h<=sh)break;if(w==1&&h==1)break;w=w>1?w/2:1;h=h>1?h/2:1;}
    return (total+7u)&~7u;
}
/* (tmu, start, thisLod, largeLod, aspect, format, evenOdd, data, first row, last row): rows of one
   level, data pointing at the first of them. Only the largest level is kept (the host GPU makes
   its own smaller ones); Quake II's MiniGL updates lightmaps this way. */
GF(grTexDownloadMipMapLevelPartial){
    if(a[2]!=a[3])return 1;
    unsigned w,h;
    tex_dims((int)a[3],(int)a[4],&w,&h);
    uint32_t first=a[8],last=a[9];
    if(first>last||first>=h)return 1;
    if(last>=h)last=h-1;
    Slot *s=slot_for(a[1],w,h);
    if(!s->used||s->start!=a[1]||s->w!=w||s->h!=h){
        s->hg=qrx_hg_texture(s->used?s->hg:0,w,h,NULL,true,true,true);
        s->start=a[1];s->w=w;s->h=h;s->used=true;
    }
    unsigned rows=last-first+1;
    uint8_t *px=malloc((size_t)w*rows*4u);
    if(!px)return 1;
    decode(c,a[7],w,rows,a[5],px);
    qrx_hg_texture_sub(s->hg,0,first,w,rows,px);
    free(px);
    return 1;
}
/* (tmu, start, thisLod, largeLod, aspect, format, evenOdd, data): one whole level; only the
   largest is kept (Descent 3). */
GF(grTexDownloadMipMapLevel){
    if(a[2]!=a[3])return 0;
    unsigned w,h;
    tex_dims((int)a[3],(int)a[4],&w,&h);
    Slot *s=slot_for(a[1],w,h);
    uint8_t *px=malloc((size_t)w*h*4u);
    if(!px)return 0;
    decode(c,a[7],w,h,a[5],px);
    s->hg=qrx_hg_texture(s->used?s->hg:0,w,h,px,true,true,true);
    s->start=a[1];s->w=w;s->h=h;s->used=true;
    free(px);
    return 0;
}
/* (n, index list, vertex list): a fan over vlist[ilist[i]] (Glide 2's vertices are 60 bytes) */
GF(grDrawPolygon){
    uint32_t n=a[0];
    if(n<3||n>4096)return 0;
    QRXHGVertex first,prev,cur;
    make(c,a[2]+x86_rd32(c,a[1])*60u,&first);make(c,a[2]+x86_rd32(c,a[1]+4u)*60u,&prev);
    unsigned o=0;
    for(uint32_t i=2;i<n;i++){
        make(c,a[2]+x86_rd32(c,a[1]+i*4u)*60u,&cur);
        fan[o++]=first;fan[o++]=prev;fan[o++]=cur;
        prev=cur;
    }
    draw(fan,o);
    return 0;
}
GF(grConstantColorValue4){
    NOARGS;
    constant[3]=api_float(a[0])/255.f;constant[0]=api_float(a[1])/255.f;
    constant[1]=api_float(a[2])/255.f;constant[2]=api_float(a[3])/255.f;
    return 0;
}
GF(guEndianSwapBytes){NOARGS;return (a[0]>>8&0xFFu)|(a[0]&0xFFu)<<8;}
GF(guEndianSwapWords){NOARGS;return a[0]>>16|a[0]<<16;}
GF(guFogTableIndexToW){NOARGS;float f=fog_index_to_w(a[0]&63u);uint32_t r;memcpy(&r,&f,4);return r;}
GF(guTexMemQueryAvail){NOARGS;return 4u*1024u*1024u;}
GF(gr_minus1){NOARGS;return 0xFFFFFFFFu;}
/* Glide 2's fog tables: 64 entries, entry i for w = fog_index_to_w(i) */
static void fog_write(x86cpu *c,uint32_t table,int kind,float p0,float p1){
    for(unsigned i=0;i<64u;i++){
        float w=fog_index_to_w(i),f;
        if(kind==0)f=1.f-expf(-p0*w);
        else if(kind==1){float d=p0*w;f=1.f-expf(-d*d);}
        else f=p1>p0?(w-p0)/(p1-p0):1.f;
        f=f<0.f?0.f:f>1.f?1.f:f;
        x86_wr8(c,table+i,(uint8_t)(f*255.f+0.5f));
    }
}
GF(guFogGenerateExp){fog_write(c,a[0],0,api_float(a[1]),0);return 0;}
GF(guFogGenerateExp2){fog_write(c,a[0],1,api_float(a[1]),0);return 0;}
GF(guFogGenerateLinear){fog_write(c,a[0],2,api_float(a[1]),api_float(a[2]));return 0;}
/* grGlideGetState/SetState: the program's GrState block keeps a number of a state saved here */
typedef struct { QRXHGState st; bool tex_on,const_color,const_alpha; float constant[4],css,cst; uint32_t cur_tex,cull,ccf[5],acf[5]; } SavedState;
#define SAVED_MAX 64u
static SavedState saved[SAVED_MAX];
static uint32_t saved_next;
GF(grGlideGetState){
    uint32_t i=saved_next++%SAVED_MAX;
    SavedState *v=&saved[i];
    v->st=st;v->tex_on=tex_on;v->const_color=const_color;v->const_alpha=const_alpha;memcpy(v->constant,constant,sizeof constant);memcpy(v->ccf,ccf,sizeof ccf);memcpy(v->acf,acf,sizeof acf);
    v->css=clip_scale_s;v->cst=clip_scale_t;v->cur_tex=cur_tex;v->cull=glide_cull;
    x86_wr32(c,a[0],0x51525853u);x86_wr32(c,a[0]+4,i);
    return 0;
}
GF(grGlideSetState){
    if(x86_rd32(c,a[0])!=0x51525853u)return 0;
    const SavedState *v=&saved[x86_rd32(c,a[0]+4)%SAVED_MAX];
    st=v->st;tex_on=v->tex_on;const_color=v->const_color;const_alpha=v->const_alpha;memcpy(constant,v->constant,sizeof constant);memcpy(ccf,v->ccf,sizeof ccf);memcpy(acf,v->acf,sizeof acf);
    clip_scale_s=v->css;clip_scale_t=v->cst;cur_tex=v->cur_tex;glide_cull=v->cull;
    return 0;
}
/* Glide 3's strings, in the second half of the host API scratch page (OpenGL uses the first) */
GF(grGetString){
    const char *t;
    switch(a[0]){
    case 0xA0:t="";break;                       /* GR_EXTENSION */
    case 0xA1:t="Voodoo2";break;                /* GR_HARDWARE */
    case 0xA2:t="Glide";break;                  /* GR_RENDERER */
    case 0xA3:t="3Dfx Interactive";break;       /* GR_VENDOR */
    case 0xA4:t="3.10.00.0658";break;           /* GR_VERSION */
    default:return 0;
    }
    uint32_t p=qrx_hostapi_scratch+2048u+(a[0]-0xA0u)*64u;
    for(unsigned i=0;;i++){x86_wr8(c,p+i,(uint8_t)t[i]);if(!t[i])break;}
    return p;
}
/* (template, output): GrResolution = resolution, refresh, colour buffers, aux buffers. The size in
   bytes without an output, else the number written. GR_QUERY_ANY (~0) matches anything. */
GF(grQueryResolutions){
    static const uint32_t res[][4]={{7,0,2,1},{8,0,2,1},{0xC,0,2,1},{0xD,0,2,1}};   /* 640x480 ... 1280x1024, 60 Hz */
    uint32_t n=0;
    for(unsigned i=0;i<4;i++){
        bool ok=true;
        for(unsigned k=0;k<4&&a[0];k++){uint32_t want=x86_rd32(c,a[0]+k*4u);if(want!=0xFFFFFFFFu&&want!=res[i][k]&&!(k>=2&&want<=res[i][k]))ok=false;}
        if(!ok)continue;
        if(a[1])for(unsigned k=0;k<4;k++)x86_wr32(c,a[1]+n*16u+k*4u,res[i][k]);
        n++;
    }
    return a[1]?n:n*16u;
}
/* Linear frame buffer regions (Need for Speed II SE): written as a textured quad over the frame,
   read back from the host GPU's last frame. */
static uint32_t lfb_tex;
static uint32_t px565(uint32_t v){uint32_t r=(v>>11)&31u,g=(v>>5)&63u,b=v&31u;return (r*255u/31u)|((g*255u/63u)<<8)|((b*255u/31u)<<16)|0xFF000000u;}
GF(grLfbWriteRegion){
    /* (dst buffer, x, y, src format, w, h, stride, data) */
    uint32_t x=a[1],y=a[2],fmt=a[3],w=a[4],h=a[5],stride=a[6],src=a[7];
    if(!w||!h||w>2048||h>2048||!src)return 1;
    uint32_t *px=malloc((size_t)w*h*4u);
    if(!px)return 0;
    for(uint32_t r=0;r<h;r++)for(uint32_t k=0;k<w;k++){
        uint32_t o=src+r*stride,v;
        switch(fmt){
        case 1:v=x86_rd16(c,o+k*2u);v=(((v>>10)&31u)*255u/31u)|((((v>>5)&31u)*255u/31u)<<8)|(((v&31u)*255u/31u)<<16)|0xFF000000u;break;   /* 555 */
        case 2:v=x86_rd16(c,o+k*2u);v=(((v>>10)&31u)*255u/31u)|((((v>>5)&31u)*255u/31u)<<8)|(((v&31u)*255u/31u)<<16)|((v>>15)?0xFF000000u:0);break; /* 1555 */
        case 4:case 5:v=x86_rd32(c,o+k*4u);v=((v>>16)&255u)|(v&0xFF00u)|((v&255u)<<16)|(fmt==5?(v&0xFF000000u):0xFF000000u);break;      /* 888, 8888 */
        default:v=px565(x86_rd16(c,o+k*2u));break;                                                                                  /* 565 */
        }
        px[r*w+k]=v;
    }
    lfb_tex=qrx_hg_texture(lfb_tex,w,h,px,false,false,false);
    free(px);
    QRXHGState q; qrx_hg_state_default(&q);
    q.depth_test=false;q.depth_write=false;q.texture=lfb_tex;q.env=HG_ENV_REPLACE;q.cull=HG_CULL_NONE;
    float x0=2.f*(float)x/(float)win_w-1.f,x1=2.f*(float)(x+w)/(float)win_w-1.f;
    float y0=1.f-2.f*(float)y/(float)win_h,y1=1.f-2.f*(float)(y+h)/(float)win_h;
    if(origin_lower){y0=-y0;y1=-y1;}
    QRXHGVertex v[6]={{x0,y0,0,1,0,0,1,1,1,1},{x1,y0,0,1,1,0,1,1,1,1},{x1,y1,0,1,1,1,1,1,1,1},
                      {x0,y0,0,1,0,0,1,1,1,1},{x1,y1,0,1,1,1,1,1,1,1},{x0,y1,0,1,0,1,1,1,1,1}};
    qrx_hg_triangles(&q,v,6);
    return 1;
}
GF(grLfbReadRegion){
    /* (src buffer, x, y, w, h, stride, dst): RGB565 */
    uint32_t x=a[1],y=a[2],w=a[3],h=a[4],stride=a[5],dst=a[6];
    unsigned fw=0,fh=0;
    uint8_t *f=NULL;
    if(!w||!h||!dst)return 1;
#ifndef __APPLE__
    if(qrx_hg_read_target(NULL,&fw,&fh)&&(f=malloc((size_t)fw*fh*4u))&&!qrx_hg_read_target(f,&fw,&fh)){free(f);f=NULL;}
#endif
    for(uint32_t r=0;r<h;r++)for(uint32_t k=0;k<w;k++){
        uint32_t sx=x+k,sy=origin_lower?(fh-1u-(y+r)):(y+r),v=0;
        if(f&&sx<fw&&sy<fh){const uint8_t *p=f+((size_t)sy*fw+sx)*4u;v=((uint32_t)(p[0]>>3)<<11)|((uint32_t)(p[1]>>2)<<5)|(p[2]>>3);}
        x86_wr16(c,dst+r*stride+k*2u,(uint16_t)v);
    }
    free(f);
    return 1;
}
GF(grSstStatus){NOARGS;return 0x0FFFF03Fu;}    /* FIFO free, not busy, not in retrace */
/* grLfbLock: a frame-sized RGB565 buffer in x86 memory holding the current picture. On unlocking a
   write lock the pixels the program changed go over the frame, the rest stays as it was drawn. */
static uint32_t lfb_mem,lfb_size,lfb_type,lfb_w,lfb_h;
static bool lfb_lower;
static uint16_t *lfb_shadow;
GF(grLfbLock){
    /* (type, buffer, write mode, origin, pixel pipeline, GrLfbInfo_t *) */
    uint32_t need=win_w*win_h*2u;
    if(lfb_size!=need){
        uint32_t m=qrx_hostapi_alloc(need);
        if(!m)return 0;                         /* the guest allocates, then this call runs again */
        lfb_mem=m;lfb_size=need;free(lfb_shadow);lfb_shadow=malloc(need);
    }
    if(!lfb_shadow)return 0;
    lfb_type=a[0]&1u;lfb_w=win_w;lfb_h=win_h;
    unsigned fw=0,fh=0;
    uint8_t *f=NULL;
#ifndef __APPLE__
    if(qrx_hg_read_target(NULL,&fw,&fh)&&(f=malloc((size_t)fw*fh*4u))&&!qrx_hg_read_target(f,&fw,&fh)){free(f);f=NULL;}
#endif
    bool lower=a[3]==1;
    lfb_lower=lower;
    for(uint32_t y=0;y<lfb_h;y++)for(uint32_t x=0;x<lfb_w;x++){
        uint32_t sy=lower?lfb_h-1u-y:y;
        uint16_t v=0;
        if(f&&x<fw&&sy<fh){const uint8_t *p=f+((size_t)sy*fw+x)*4u;v=(uint16_t)(((p[0]>>3)<<11)|((p[1]>>2)<<5)|(p[2]>>3));}
        lfb_shadow[y*lfb_w+x]=v;
        x86_wr16(c,lfb_mem+(y*lfb_w+x)*2u,v);
    }
    free(f);
    if(a[5]){
        x86_wr32(c,a[5]+4,lfb_mem);x86_wr32(c,a[5]+8,lfb_w*2u);
        x86_wr32(c,a[5]+12,0);x86_wr32(c,a[5]+16,lower?1u:0u);
    }
    return 1;
}
GF(grLfbUnlock){
    NOARGS;
    if(!lfb_mem||!lfb_shadow||lfb_type!=1)return 1;
    uint32_t *px=malloc((size_t)lfb_w*lfb_h*4u);
    if(!px)return 1;
    bool any=false;
    for(uint32_t i=0;i<lfb_w*lfb_h;i++){
        uint16_t v=x86_rd16(c,lfb_mem+i*2u);
        if(v==lfb_shadow[i]){px[i]=0;continue;}
        px[i]=px565(v);any=true;
    }
    if(any){
        lfb_tex=qrx_hg_texture(lfb_tex,lfb_w,lfb_h,px,false,false,false);
        QRXHGState q;qrx_hg_state_default(&q);
        q.depth_test=false;q.depth_write=false;q.texture=lfb_tex;q.env=HG_ENV_REPLACE;q.cull=HG_CULL_NONE;
        q.alpha_test=true;q.alpha_func=HG_CMP_GREATER;q.alpha_ref=0.5f;
        float t0=lfb_lower?1.f:0.f,t1=lfb_lower?0.f:1.f;    /* rows of a lower-left buffer run up */
        QRXHGVertex v[6]={{-1,1,0,1,0,t0,1,1,1,1},{1,1,0,1,1,t0,1,1,1,1},{1,-1,0,1,1,t1,1,1,1,1},
                          {-1,1,0,1,0,t0,1,1,1,1},{1,-1,0,1,1,t1,1,1,1,1},{-1,-1,0,1,0,t1,1,1,1,1}};
        qrx_hg_triangles(&q,v,6);
    }
    free(px);
    return 1;
}
#define API(n,na,f) {n,na,f}
const QRXHostApi qrx_api_glide[]={
    API("grLfbWriteRegion",8,grLfbWriteRegion),API("grLfbReadRegion",7,grLfbReadRegion),API("grSstStatus",0,grSstStatus),API("grGammaCorrectionValue",1,gr_noop),
    API("grGetString",1,grGetString),API("grQueryResolutions",2,grQueryResolutions),
    API("grAADrawLine",2,gr_noop),API("grAADrawPoint",1,gr_noop),API("grAADrawPolygon",3,grDrawPolygon),
    API("grAADrawPolygonVertexList",2,grDrawPlanarPolygonVertexList),API("grAADrawTriangle",6,grDrawTriangle),
    API("grAlphaControlsITRGBLighting",1,gr_noop),API("grCheckForRoom",1,gr_noop),API("grConstantColorValue4",4,grConstantColorValue4),
    API("grDisableAllEffects",0,gr_noop),API("grDrawPlanarPolygon",3,grDrawPolygon),API("grDrawPolygon",3,grDrawPolygon),
    API("grGlideShamelessPlug",1,gr_noop),API("grLfbWriteColorFormat",1,gr_noop),API("grLfbWriteColorSwizzle",2,gr_noop),
    API("grSplash",5,gr_noop),API("grSstVideoLine",0,gr_noop),API("grTexDetailControl",4,gr_noop),
    API("grTexDownloadMipMapLevel",8,grTexDownloadMipMapLevel),API("grTexMultibase",2,gr_noop),API("grTexMultibaseAddress",5,gr_noop),
    API("guAADrawTriangleWithClip",3,grDrawTriangle),API("guAlphaSource",1,gr_noop),API("guColorCombineFunction",1,gr_noop),
    API("guDrawPolygonVertexListWithClip",2,grDrawPlanarPolygonVertexList),API("guEncodeRLE16",4,gr_noop),
    API("guEndianSwapBytes",1,guEndianSwapBytes),API("guEndianSwapWords",1,guEndianSwapWords),API("guFogTableIndexToW",1,guFogTableIndexToW),
    API("guTexChangeAttributes",12,gr_ok),API("guTexCombineFunction",2,gr_noop),API("guTexCreateColorMipMap",0,gr_noop),
    API("guTexDownloadMipMapLevel",3,gr_noop),API("guTexGetCurrentMipMap",1,gr_minus1),API("guTexGetMipMapInfo",1,gr_noop),
    API("guTexMemQueryAvail",1,guTexMemQueryAvail),API("grTexNCCTable",2,gr_noop),API("gu3dfGetInfo",2,gr_noop),API("gu3dfLoad",2,gr_noop),
    API("grTexCalcMemRequired",4,grTexCalcMemRequired),API("ConvertAndDownloadRle",16,ConvertAndDownloadRle),API("grTexDownloadMipMapLevelPartial",10,grTexDownloadMipMapLevelPartial),
    API("guFogGenerateExp",2,guFogGenerateExp),API("guFogGenerateExp2",2,guFogGenerateExp2),API("guFogGenerateLinear",3,guFogGenerateLinear),
    API("grGlideGetState",1,grGlideGetState),API("grGlideSetState",1,grGlideSetState),API("grDrawPoint",1,gr_noop),
    API("grErrorSetCallback",1,gr_noop),API("grHints",2,grHints),API("grSstIdle",0,gr_noop),API("grBufferNumPending",0,gr_noop),API("grTriStats",2,grTriStats),API("grResetTriStats",0,gr_noop),
    API("grSstResetPerfStats",0,gr_noop),API("grSstPerfStats",1,gr_noop),API("grFogTable",1,grFogTable),API("grTexCombineFunction",2,gr_noop),API("grDrawLine",2,gr_noop),
    API("grLfbLock",6,grLfbLock),API("grLfbUnlock",2,grLfbUnlock),
    API("guTexMemReset",0,guTexMemReset),API("guTexAllocateMemory",15,guTexAllocateMemory),API("guTexDownloadMipMap",3,guTexDownloadMipMap),API("guTexSource",1,guTexSource),
    API("guDrawTriangleWithClip",3,grDrawTriangle),API("grTexDownloadTablePartial",5,grTexDownloadTablePartial),
    API("grGlideInit",0,gr_noop),API("grGlideShutdown",0,gr_noop),API("grSstSelect",1,gr_noop),API("grSstWinClose",0,gr_noop),API("grSstWinOpen",7,grSstWinOpen),
    API("grSstQueryHardware",1,grSstQueryHardware),API("grSstQueryBoards",1,grSstQueryBoards),API("grSstScreenWidth",0,grSstScreenWidth),API("grSstScreenHeight",0,grSstScreenHeight),
    API("grSstOrigin",1,grSstOrigin),API("grBufferClear",3,grBufferClear),API("grBufferSwap",1,grBufferSwap),API("grRenderBuffer",1,gr_noop),API("grFinish",0,gr_noop),API("grFlush",0,gr_noop),
    API("grDrawTriangle",3,grDrawTriangle),API("grDrawPlanarPolygonVertexList",2,grDrawPlanarPolygonVertexList),API("grDrawPolygonVertexList",2,grDrawPlanarPolygonVertexList),
    API("grDrawVertexArray",3,grDrawVertexArray),API("grDrawVertexArrayContiguous",4,grDrawVertexArrayContiguous),API("grVertexLayout",3,grVertexLayout),
    API("grCoordinateSpace",1,gr_noop),API("grDepthBufferMode",1,grDepthBufferMode),API("grDepthBufferFunction",1,grDepthBufferFunction),API("grDepthMask",1,grDepthMask),
    API("grColorMask",2,grColorMask),API("grCullMode",1,grCullMode),API("grAlphaBlendFunction",4,grAlphaBlendFunction),API("grAlphaTestFunction",1,grAlphaTestFunction),
    API("grAlphaTestReferenceValue",1,grAlphaTestReferenceValue),API("grConstantColorValue",1,grConstantColorValue),API("grColorCombine",5,grColorCombine),API("grAlphaCombine",5,grAlphaCombine),
    API("grTexCombine",7,gr_noop),API("grTexFilterMode",3,gr_noop),API("grTexClampMode",3,gr_noop),API("grTexMipMapMode",3,gr_noop),API("grTexLodBiasValue",2,gr_noop),
    API("grTexDownloadMipMap",4,grTexDownloadMipMap),API("grTexSource",4,grTexSource),API("grTexTextureMemRequired",2,grTexTextureMemRequired),API("grTexMinAddress",1,gr_noop),
    API("grTexMaxAddress",1,grTexMaxAddress),API("grTexDownloadTable",3,grTexDownloadTable),API("grGet",3,grGet),API("grClipWindow",4,gr_noop),API("grFogMode",1,grFogMode),API("grFogColorValue",1,grFogColorValue),
    API("grChromakeyMode",1,gr_noop),API("grChromakeyValue",1,gr_noop),API("grDitherMode",1,gr_noop),API("grLfbConstantAlpha",1,gr_noop),API("grLfbConstantDepth",1,gr_noop),
    API("grDepthBiasLevel",1,gr_noop),API("grEnable",1,gr_noop),API("grDisable",1,gr_noop),API("grGlideGetVersion",1,gr_ok),API("grSstControl",1,gr_ok),API("grSstVRetraceOn",0,gr_ok),API("grSstIsBusy",0,gr_noop),
    {NULL,0,NULL}
};
