// The address of the C library's setjmp, for the game module (PPCRuntimeApi::host_setjmp).
// Its own file without <csetjmp>, whose declaration of _setjmp would clash. On x64 Windows
// the call is _setjmp(jmp_buf, frame), as clang-cl emits it for setjmp(). On Linux, _setjmp
// is the setjmp that does not save the signal mask, and it ignores the second argument.
extern "C" int _setjmp(void* buf, void* frame);

void* Module_HostSetjmp() { return (void*)&_setjmp; }
