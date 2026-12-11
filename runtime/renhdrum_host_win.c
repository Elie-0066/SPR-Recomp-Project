// Host services used by the official RenHDrum 0.7.2 recomp C bridge.
#ifdef _WIN32
#include <SDL3/SDL.h>
#include <stdarg.h>
#include <stdio.h>
#include "host.h"
#include "platform/platform.h"

void rh_host_log(const char *fmt, ...) {
    char message[1024];
    va_list args;
    va_start(args, fmt);
    vsnprintf(message, sizeof(message), fmt, args);
    va_end(args);
    const char *body = strncmp(message, "renhdrum: ", 9) == 0 ? message + 9 : message;
    rt_log("renhdrum: %s", body);
}

int64_t rh_host_now_ns(void) {
    return (int64_t)plat_now_ns();
}

int rh_host_sdl_init(uint32_t subsystems) {
    if ((subsystems & 0x10u) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) return 0;
    return 1;
}
#endif
