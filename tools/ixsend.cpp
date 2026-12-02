// ixsend.cpp - injects one relative mouse stroke through an Interception device slot.
// Used to prove the filter chain end to end: the cursor delta tells you whether the
// app transformed the stroke or let it through untouched.
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include "interception.h"

int main(int argc, char** argv) {
    if (argc < 4) { std::printf("usage: ixsend <slot> <dx> <dy> [count] [interval_ms]\n"); return 2; }
    const int slot  = atoi(argv[1]);
    const int dx    = atoi(argv[2]);
    const int dy    = atoi(argv[3]);
    const int count = argc > 4 ? atoi(argv[4]) : 1;
    const int gap   = argc > 5 ? atoi(argv[5]) : 1;   // 1 ms ~= 1000 Hz packet spacing

    HMODULE dll = LoadLibraryA("interception.dll");
    if (!dll) { std::printf("interception.dll missing\n"); return 2; }

    auto create  = (InterceptionContext(*)())GetProcAddress(dll, "interception_create_context");
    auto destroy = (void(*)(InterceptionContext))GetProcAddress(dll, "interception_destroy_context");
    auto send    = (int(*)(InterceptionContext, InterceptionDevice, InterceptionStroke*, unsigned int))
                   GetProcAddress(dll, "interception_send");
    if (!create || !destroy || !send) { std::printf("exports missing\n"); return 2; }

    InterceptionContext ctx = create();
    if (!ctx) { std::printf("no context\n"); return 1; }

    InterceptionMouseStroke ms{};
    ms.flags = INTERCEPTION_MOUSE_MOVE_RELATIVE;
    ms.x = dx;
    ms.y = dy;

    int ok = 0;
    for (int i = 0; i < count; ++i) {
        if (send(ctx, (InterceptionDevice)slot, (InterceptionStroke*)&ms, 1) > 0) ++ok;
        if (gap > 0) Sleep((DWORD)gap);
    }
    std::printf("send slot=%d d=(%d,%d) x%d -> %d/%d\n", slot, dx, dy, count, ok, count);

    destroy(ctx);
    return ok == count ? 0 : 1;
}
