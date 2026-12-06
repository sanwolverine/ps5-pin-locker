#include "db_mms.h"
#include "http_server.h"
#include "locker_store.h"
#include "ps5_sys.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#define LOCKER_VERSION  "1.0.0"
#define HTTP_PORT       9099

static volatile sig_atomic_t g_stop_requested = 0;

static void handle_sigterm(int sig) {
    (void)sig;
    g_stop_requested = 1;
}

static void stop_previous_instance(void) {
    FILE *fp = fopen(LOCKER_PID_PATH, "r");
    if (!fp) return;

    pid_t old_pid = 0;
    if (fscanf(fp, "%d", &old_pid) == 1 && old_pid > 10 && old_pid != getpid()) {
        if (kill(old_pid, 0) == 0) {
            kill(old_pid, SIGTERM);
            for (int i = 0; i < 15; i++) {
                usleep(50000);
                if (kill(old_pid, 0) != 0) break;
            }
        }
    }
    fclose(fp);
}

static void write_pid_file(void) {
    mkdir(LOCKER_STATE_DIR, 0777);
    FILE *fp = fopen(LOCKER_PID_PATH, "w");
    if (fp) {
        fprintf(fp, "%d\n", (int)getpid());
        fclose(fp);
    }
}

static void enforce_startup_hidden_tiles(MmsContext *mms) {
    LockedTitle *items = NULL;
    int count = locker_list_titles(&items);
    bool ui_changed = false;

    for (int i = 0; i < count; i++) {
        if (items[i].hide_tile) {
            MmsTitleInfo info;
            if (mms_get_title_info(mms, items[i].title_id, &info)) {
                if (info.visible != 0 || info.disp_loc > 1) {
                    if (mms_set_visibility(mms, items[i].title_id, true, items[i].orig_disp_loc)) {
                        ui_changed = true;
                    }
                }
            }
        }
    }

    free(items);
    if (ui_changed) {
        ps5_reload_shellui();
    }
}

static bool launch_guard_cb(const char *title_id, char *out_name, size_t name_sz, void *ctx) {
    (void)ctx;
    return locker_is_launch_blocked(title_id, out_name, name_sz);
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, handle_sigterm);
    signal(SIGINT, handle_sigterm);

    stop_previous_instance();
    write_pid_file();

    mms_create_initial_backups();

    if (!locker_init(LOCKER_DB_PATH)) {
        ps5_notify("PS5 PIN Locker Error: Failed to initialize %s", LOCKER_DB_PATH);
        unlink(LOCKER_PID_PATH);
        return 1;
    }

    MmsContext mms;
    if (!mms_open(&mms)) {
        ps5_notify("PS5 PIN Locker Error: Failed to open app.db");
        locker_close();
        unlink(LOCKER_PID_PATH);
        return 1;
    }

    enforce_startup_hidden_tiles(&mms);

    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        mms_close(&mms);
        locker_close();
        unlink(LOCKER_PID_PATH);
        return 1;
    }

    int opt = 1;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(HTTP_PORT);

    if (bind(server_fd, (struct sockaddr *)&addr, sizeof(addr)) < 0 || listen(server_fd, 8) < 0) {
        ps5_notify("PS5 PIN Locker: Port %d busy!", HTTP_PORT);
        close(server_fd);
        mms_close(&mms);
        locker_close();
        unlink(LOCKER_PID_PATH);
        return 1;
    }

    if (locker_has_pin()) {
        ps5_notify("PS5 PIN Locker v%s Active!\nWeb UI: http://<PS5_IP>:%d/", LOCKER_VERSION, HTTP_PORT);
    } else {
        ps5_notify("PS5 PIN Locker v%s Ready!\nSet Master PIN at http://<PS5_IP>:%d/", LOCKER_VERSION, HTTP_PORT);
    }

    bool running = true;
    struct pollfd pfd;
    pfd.fd = server_fd;
    pfd.events = POLLIN;

    while (running && !g_stop_requested) {
        pfd.revents = 0;
        int rc = poll(&pfd, 1, 250);
        if (rc > 0 && (pfd.revents & POLLIN)) {
            int client_fd = accept(server_fd, NULL, NULL);
            if (client_fd >= 0) {
                running = http_handle_client(client_fd, &mms);
            }
        } else if (rc < 0 && errno != EINTR) {
            break;
        }

        locker_tick();
        ps5_enforce_launch_guard(launch_guard_cb, NULL);
    }

    close(server_fd);
    mms_close(&mms);
    locker_close();
    unlink(LOCKER_PID_PATH);
    return 0;
}
