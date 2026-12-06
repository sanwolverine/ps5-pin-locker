#ifndef PS5_SYS_H
#define PS5_SYS_H

#include <stdbool.h>
#include <stddef.h>

/**
 * Send a native toast notification to the PS5 Shell UI.
 */
void ps5_notify(const char *fmt, ...);

/**
 * Restart SceShellUI so home screen changes in app.db take effect immediately.
 */
void ps5_reload_shellui(void);

/**
 * Callback returning true if the given title_id is currently PIN-blocked.
 */
typedef bool (*ps5_title_block_cb)(const char *title_id, char *out_name, size_t name_sz, void *ctx);

/**
 * Scan active processes via sysctl + sceKernelGetAppInfo and SIGKILL any blocked game.
 * Returns the number of blocked processes terminated during this scan.
 */
int ps5_enforce_launch_guard(ps5_title_block_cb is_blocked_fn, void *ctx);

#endif
