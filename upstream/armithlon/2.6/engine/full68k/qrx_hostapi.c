#include "qrx_hostapi.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
uint32_t qrx_hostapi_scratch;
void qrx_hostapi_context(QRXFullCPU *cpu, x86cpu *x86, uint32_t scratch){
    (void)cpu;(void)x86;
    if(scratch)qrx_hostapi_scratch=scratch;
}
/* _name@N and name both find name. */
/* kernel32 functions so small and so often called (the C runtime of Visual C++ 2015 and later
 * calls them around every errno access) that a trip to the 68k side for each costs more than
 * the work: TLS slots and the last error in the calling thread's TEB (FS base), as Windows and
 * qrx-win32 keep them (TLS at +0xE10, the TlsSlots of the Windows TEB that Mono and others read inline, 64 slots; last error at +0x34). */
static uint32_t k32_TlsGetValue(x86cpu *c,const uint32_t *a){return a[0]<64u?x86_rd32(c,c->sbase[X86_FS]+0xE10u+a[0]*4u):0u;}
static uint32_t k32_TlsSetValue(x86cpu *c,const uint32_t *a){if(a[0]<64u)x86_wr32(c,c->sbase[X86_FS]+0xE10u+a[0]*4u,a[1]);return 1;}
static uint32_t k32_GetLastError(x86cpu *c,const uint32_t *a){(void)a;return x86_rd32(c,c->sbase[X86_FS]+0x34u);}
static uint32_t k32_SetLastError(x86cpu *c,const uint32_t *a){x86_wr32(c,c->sbase[X86_FS]+0x34u,a[0]);return 0;}
const QRXHostApi qrx_api_k32[]={
    {"TlsGetValue",1,k32_TlsGetValue},{"TlsSetValue",2,k32_TlsSetValue},
    {"GetLastError",0,k32_GetLastError},{"SetLastError",1,k32_SetLastError},
    {NULL,0,NULL}
};
const QRXHostApi *qrx_hostapi_find(const char *name){
    char plain[64];
    size_t n=strlen(name);
    if(n>=sizeof(plain))return NULL;
    if(name[0]=='_'){name++;n--;}
    memcpy(plain,name,n);plain[n]=0;
    char *at=strchr(plain,'@');
    int bytes=-1;                               /* the stdcall size of a decorated name */
    if(at){*at=0;if(at[1]>='0'&&at[1]<='9')bytes=atoi(at+1);}
    /* Glide 3 functions share names with Glide 2 but take fewer arguments: the size decides */
    if(bytes>=0)
        for(const QRXHostApi *f=qrx_api_glide3;f->name;f++)
            if(!strcmp(f->name,plain)&&f->nargs*4==bytes)return f;
    static const QRXHostApi *const tables[]={qrx_api_k32,qrx_api_gl,qrx_api_glide,qrx_api_d3d,qrx_api_vk,qrx_api_vk_procs,NULL};
    for(unsigned t=0;tables[t];t++)
        for(const QRXHostApi *f=tables[t];f->name;f++)
            if(!strcmp(f->name,plain)){
                /* the import says how many bytes the callee pops; trust it over the table, or the
                   stack is off by the difference after every call */
                if(bytes>=0&&f->nargs*4!=bytes){
                    static QRXHostApi fixed[64];
                    static unsigned nfixed;
                    for(unsigned i=0;i<nfixed;i++)if(fixed[i].fn==f->fn&&fixed[i].nargs*4==bytes)return &fixed[i];
                    if(nfixed<64){
                        fixed[nfixed]=*f;fixed[nfixed].nargs=bytes/4;
                        if(getenv("QRX_GL_LOG")||getenv("QRX_GLIDE_TEXLOG"))fprintf(stderr,"[API] %s: %d bytes of arguments, the table had %d\n",plain,bytes,f->nargs*4);
                        return &fixed[nfixed++];
                    }
                }
                return f;
            }
    /* the rest of OpenGL 1.1: does nothing, but with the right stack (qrx_hostapi_gl.c) */
    {
        extern const QRXHostApi *qrx_gl_rest_find(const char *name);
        const QRXHostApi *f=qrx_gl_rest_find(plain);
        if(f){static int log=-1;if(log<0)log=getenv("QRX_GL_LOG")!=NULL;if(log)fprintf(stderr,"[GL] %s does nothing here\n",plain);}
        return f;
    }
}
