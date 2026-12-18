/* Robust x64 SEH test: every faulting operation lives in its own __declspec(noinline)
 * function called from inside the __try, so the return address the unwinder sees is
 * squarely inside the __try scope (independent of inline-codegen quirks). */
#include <windows.h>
#include <stdio.h>

static volatile int *g_null = 0;
static int g_fin, g_u[4], g_un;
static void mu(int v){ if(g_un<4) g_u[g_un++]=v; }

__attribute__((noinline)) static void do_av(void){ *g_null = 0x55; }
__attribute__((noinline)) static int  do_div(int a){ volatile int z=0; return a/z; }
__attribute__((noinline)) static void do_raise(void){ ULONG_PTR p[1]={0x1234}; RaiseException(0xE0004242,0,1,p); }

/* 1. access violation caught, code + fault address reported */
static void t_av(void){
    DWORD code=0; ULONG_PTR addr=1;
    __try { do_av(); }
    __except (code=GetExceptionCode(),
              addr=GetExceptionInformation()->ExceptionRecord->ExceptionInformation[1],
              EXCEPTION_EXECUTE_HANDLER) {}
    printf("1 av code=%08lx writeaddr=%llx\n",(unsigned long)code,(unsigned long long)addr);
}
static int do_div_wrap(DWORD *code);
/* 2. divide by zero caught */
static void t_div(void){
    DWORD code=0; int r=do_div_wrap(&code);
    printf("2 div code=%08lx r=%d\n",(unsigned long)code,r);
}
static int do_div_wrap(DWORD *code){
    int r=-7;
    __try { r=do_div(100); }
    __except (*code=GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) { r=-1; }
    return r;
}
/* 3. RaiseException with parameter */
static void t_raise(void){
    DWORD code=0; ULONG_PTR p=0;
    __try { do_raise(); }
    __except (code=GetExceptionCode(),
              p=GetExceptionInformation()->ExceptionRecord->ExceptionInformation[0],
              EXCEPTION_EXECUTE_HANDLER) {}
    printf("3 raise code=%08lx p0=%llx\n",(unsigned long)code,(unsigned long long)p);
}
/* 4. __finally runs while an access violation unwinds through it */
static void inner_fin(void){ __try { do_av(); } __finally { g_fin=1; } }
static void t_fin(void){
    int caught=0;
    __try { inner_fin(); } __except (EXCEPTION_EXECUTE_HANDLER) { caught=1; }
    printf("4 finally_unwind fin=%d caught=%d\n", g_fin, caught);
}
/* 5. deep cross-frame unwind, __finally order */
static void d3(void){ __try { do_av(); } __finally { mu(3); } }
static void d2(void){ __try { d3(); }    __finally { mu(2); } }
static void d1(void){ __try { d2(); }    __finally { mu(1); } }
static void t_deep(void){
    int caught=0;
    __try { d1(); } __except (EXCEPTION_EXECUTE_HANDLER) { caught=1; }
    printf("5 deep seq=%d,%d,%d caught=%d\n", g_u[0],g_u[1],g_u[2], caught);
}
/* 6. nested: inner CONTINUE_SEARCH, outer EXECUTE_HANDLER */
static int s[3], ns;
static void ms(int v){ if(ns<3) s[ns++]=v; }
static void t_nested(void){
    __try {
        __try { do_av(); }
        __except (ms(1), EXCEPTION_CONTINUE_SEARCH) { ms(99); }
    } __except (ms(2), EXCEPTION_EXECUTE_HANDLER) { ms(3); }
    printf("6 nested seq=%d,%d,%d\n", s[0],s[1],s[2]);
}

int main(void){
    t_av();
    t_div();
    t_raise();
    t_fin();
    t_deep();
    t_nested();
    printf("DONE\n");
    return 0;
}
