// ixprobe.cpp - reports whether the Interception driver is openable from this token,
// and which device slots the mouse/keyboard occupy. Run from bin\ so interception.dll resolves.
#include <windows.h>
#include <cstdio>
#include "interception.h"

int main() {
    HMODULE dll = LoadLibraryA("interception.dll");
    if (!dll) {
        std::printf("LoadLibrary(interception.dll) failed: %lu\n", GetLastError());
        return 2;
    }

    auto create  = (InterceptionContext(*)())GetProcAddress(dll, "interception_create_context");
    auto destroy = (void(*)(InterceptionContext))GetProcAddress(dll, "interception_destroy_context");
    auto ismouse = (int(*)(InterceptionDevice))GetProcAddress(dll, "interception_is_mouse");
    auto iskbd   = (int(*)(InterceptionDevice))GetProcAddress(dll, "interception_is_keyboard");
    auto hwid    = (unsigned int(*)(InterceptionContext, InterceptionDevice, void*, unsigned int))
                   GetProcAddress(dll, "interception_get_hardware_id");

    if (!create || !destroy || !ismouse || !iskbd) {
        std::printf("required exports missing\n");
        return 3;
    }

    InterceptionContext ctx = create();
    if (!ctx) {
        std::printf("create_context: NULL  -> driver refused this token\n");
        return 1;
    }
    std::printf("create_context: OK\n");

    int mice = 0, kbds = 0;
    for (int d = 1; d <= 20; ++d) {
        if (ismouse(d)) {
            unsigned char id[512]{};
            unsigned int n = hwid ? hwid(ctx, d, id, (unsigned int)sizeof id) : 0;
            std::printf("  mouse slot %d  hwid_len=%u%s\n", d, n, n ? "  <-- real hardware" : "  (empty)");
            ++mice;
        }
        if (iskbd(d))   { std::printf("  kbd   slot %d\n", d); ++kbds; }
    }
    std::printf("mice=%d  keyboards=%d\n", mice, kbds);

    destroy(ctx);
    std::printf("released\n");
    return 0;
}
