#include "ps5_sys.h"

#include <sys/types.h>
#include <sys/proc.h>
#include <sys/user.h>
#include <sys/sysctl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    int type;
    int req_id;
    int priority;
    int msg_id;
    int target_id;
    int user_id;
    int unk1;
    int unk2;
    int app_id;
    int error_num;
    int unk3;
    unsigned char use_icon_image_uri;
    char message[1024];
    char icon_uri[1024];
    char unk[1024];
} OrbisNotificationRequest;

typedef struct {
    uint32_t app_id;
    uint64_t unknown1;
    uint32_t app_type;
    char title_id[10];
    char unknown2[0x3c];
} app_info_t;

extern int sceKernelSendNotificationRequest(int device, OrbisNotificationRequest *req, size_t size, int blocking);
extern int sceKernelGetAppInfo(pid_t pid, app_info_t *info);

void ps5_notify(const char *fmt, ...) {
    OrbisNotificationRequest req;
    memset(&req, 0, sizeof(req));
    req.target_id = -1;
    req.use_icon_image_uri = 1;
    strncpy(req.icon_uri, "cxml://psnotification/tex_icon_system", sizeof(req.icon_uri) - 1);

    va_list args;
    va_start(args, fmt);
    vsnprintf(req.message, sizeof(req.message) - 1, fmt, args);
    va_end(args);

    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

static void *query_proc_list(size_t *out_size) {
    int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PROC, 0 };
    size_t buf_size = 0;

    if (sysctl(mib, 3, NULL, &buf_size, NULL, 0) < 0 || buf_size == 0) {
        return NULL;
    }

    size_t alloc_size = buf_size * 2;
    void *buf = malloc(alloc_size);
    if (!buf) return NULL;

    if (sysctl(mib, 3, buf, &alloc_size, NULL, 0) < 0) {
        free(buf);
        return NULL;
    }

    *out_size = alloc_size;
    return buf;
}

void ps5_reload_shellui(void) {
    size_t buf_size = 0;
    void *buf = query_proc_list(&buf_size);
    if (!buf) return;

    pid_t self_pid = getpid();
    uint8_t *ptr = (uint8_t *)buf;
    uint8_t *end = ptr + buf_size;

    while (ptr + sizeof(struct kinfo_proc) <= end) {
        struct kinfo_proc *ki = (struct kinfo_proc *)ptr;
        if (ki->ki_structsize <= 0 || ptr + ki->ki_structsize > end) break;

        if (ki->ki_pid > 10 && ki->ki_pid != self_pid &&
            strcmp(ki->ki_comm, "SceShellUI") == 0) {
            kill(ki->ki_pid, SIGKILL);
            break;
        }
        ptr += ki->ki_structsize;
    }

    free(buf);
}

#define NOTIFY_COOLDOWN_CACHE 16
typedef struct {
    char title_id[16];
    time_t last_sent;
} NotifyThrottleEntry;

static NotifyThrottleEntry g_notify_cache[NOTIFY_COOLDOWN_CACHE];

static bool should_send_block_notify(const char *title_id) {
    time_t now = time(NULL);
    int free_idx = 0;
    time_t oldest = now;

    for (int i = 0; i < NOTIFY_COOLDOWN_CACHE; i++) {
        if (strcmp(g_notify_cache[i].title_id, title_id) == 0) {
            if (now - g_notify_cache[i].last_sent < 4) {
                return false;
            }
            g_notify_cache[i].last_sent = now;
            return true;
        }
        if (g_notify_cache[i].title_id[0] == '\0') {
            free_idx = i;
            break;
        }
        if (g_notify_cache[i].last_sent < oldest) {
            oldest = g_notify_cache[i].last_sent;
            free_idx = i;
        }
    }

    strncpy(g_notify_cache[free_idx].title_id, title_id, sizeof(g_notify_cache[free_idx].title_id) - 1);
    g_notify_cache[free_idx].title_id[sizeof(g_notify_cache[free_idx].title_id) - 1] = '\0';
    g_notify_cache[free_idx].last_sent = now;
    return true;
}

int ps5_enforce_launch_guard(ps5_title_block_cb is_blocked_fn, void *ctx) {
    if (!is_blocked_fn) return 0;

    size_t buf_size = 0;
    void *buf = query_proc_list(&buf_size);
    if (!buf) return 0;

    int killed = 0;
    pid_t self_pid = getpid();
    uint8_t *ptr = (uint8_t *)buf;
    uint8_t *end = ptr + buf_size;

    while (ptr + sizeof(struct kinfo_proc) <= end) {
        struct kinfo_proc *ki = (struct kinfo_proc *)ptr;
        if (ki->ki_structsize <= 0 || ptr + ki->ki_structsize > end) break;

        if (ki->ki_pid > 10 && ki->ki_pid != self_pid &&
            strcmp(ki->ki_comm, "SceShellUI") != 0 &&
            strcmp(ki->ki_comm, "SceShellCore") != 0 &&
            strcmp(ki->ki_comm, "SceSysCore") != 0) {
            app_info_t info;
            memset(&info, 0, sizeof(info));
            if (sceKernelGetAppInfo(ki->ki_pid, &info) == 0 && info.title_id[0] != '\0') {
                char tid[16];
                memcpy(tid, info.title_id, sizeof(info.title_id));
                tid[sizeof(info.title_id)] = '\0';

                if (strncmp(tid, "NPXS", 4) != 0) {
                    char title_name[192] = {0};
                    if (is_blocked_fn(tid, title_name, sizeof(title_name), ctx)) {
                        if (kill(ki->ki_pid, SIGKILL) == 0) {
                            killed++;
                            if (should_send_block_notify(tid)) {
                                ps5_notify("%s (%s) is PIN-locked!\nUnlock via PS5 PIN Locker Web UI (port 9099).",
                                           title_name[0] ? title_name : tid, tid);
                            }
                        }
                    }
                }
            }
        }
        ptr += ki->ki_structsize;
    }

    free(buf);
    return killed;
}
