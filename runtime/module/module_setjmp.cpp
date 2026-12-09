// The address of the C library's setjmp, for the game module (PPCRuntimeApi::host_setjmp).
// Its own file without <csetjmp>, whose one-argument declaration of _setjmp would clash:
// on x64 Windows the call is _setjmp(jmp_buf, frame), as clang-cl emits it for setjmp().
extern "C" int _setjmp(void* buf, void* frame);

void* Module_HostSetjmp() { return (void*)&_setjmp; }
