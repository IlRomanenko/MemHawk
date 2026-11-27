// The bad plugin of the dlopen workload: it calls a function it does not
// define, so dlopen(RTLD_NOW) must refuse to load it with an undefined-symbol
// error. Nothing here ever runs: dlopen rejects the module before any of its
// code executes, and the workload only asserts the failure.

extern "C" {

// Defined nowhere, on purpose. The explicit default visibility keeps the
// undefined reference in the dynamic symbol table although the project
// compiles everything with -fvisibility=hidden.
__attribute__((visibility("default"))) void itest_plugin_bad_missing();

// 'used' keeps the call - and with it the undefined reference - alive under
// LTO, although nothing calls this function either.
__attribute__((visibility("default"), used)) void itest_plugin_bad_entry()
{
    itest_plugin_bad_missing();
}

} // extern "C"
