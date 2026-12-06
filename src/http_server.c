#include "http_server.h"
#include "locker_store.h"
#include "ps5_sys.h"
#include "web_ui.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void send_http(int fd, int status, const char *status_text, const char *ctype,
                      const void *body, size_t body_len) {
    char hdr[512];
    int hlen = snprintf(hdr, sizeof(hdr),
                        "HTTP/1.1 %d %s\r\n"
                        "Content-Type: %s\r\n"
                        "Content-Length: %zu\r\n"
                        "Cache-Control: no-store, no-cache, must-revalidate\r\n"
                        "Access-Control-Allow-Origin: *\r\n"
                        "Access-Control-Allow-Headers: Content-Type, X-Session-Token\r\n"
                        "Connection: close\r\n\r\n",
                        status, status_text, ctype, body_len);
    send(fd, hdr, (size_t)hlen, 0);
    if (body && body_len > 0) {
        size_t sent = 0;
        while (sent < body_len) {
            ssize_t n = send(fd, (const char *)body + sent, body_len - sent, 0);
            if (n <= 0) break;
            sent += (size_t)n;
        }
    }
}

static size_t parse_content_length(const char *hdr_start, const char *hdr_end) {
    const char *key = "content-length:";
    size_t klen = 15;
    const char *line = hdr_start;
    while (line < hdr_end) {
        if ((size_t)(hdr_end - line) >= klen) {
            bool match = true;
            for (size_t k = 0; k < klen; k++) {
                if (tolower((unsigned char)line[k]) != key[k]) {
                    match = false;
                    break;
                }
            }
            if (match) return (size_t)strtoul(line + klen, NULL, 10);
        }
        const char *nl = memchr(line, '\n', (size_t)(hdr_end - line));
        if (!nl) break;
        line = nl + 1;
    }
    return 0;
}

static void extract_header_value(const char *hdr_start, const char *hdr_end,
                                 const char *name, char *out, size_t out_sz) {
    out[0] = '\0';
    size_t nlen = strlen(name);
    const char *line = hdr_start;
    while (line < hdr_end) {
        if ((size_t)(hdr_end - line) > nlen + 1) {
            bool match = true;
            for (size_t k = 0; k < nlen; k++) {
                if (tolower((unsigned char)line[k]) != tolower((unsigned char)name[k])) {
                    match = false;
                    break;
                }
            }
            if (match && line[nlen] == ':') {
                const char *v = line + nlen + 1;
                while (v < hdr_end && (*v == ' ' || *v == '\t')) v++;
                size_t i = 0;
                while (v < hdr_end && *v != '\r' && *v != '\n' && i < out_sz - 1) {
                    out[i++] = *v++;
                }
                out[i] = '\0';
                return;
            }
        }
        const char *nl = memchr(line, '\n', (size_t)(hdr_end - line));
        if (!nl) break;
        line = nl + 1;
    }
}

static const char *find_json_key_value(const char *json, const char *key) {
    if (!json || !key) return NULL;
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return NULL;
    p += strlen(pat);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (*p != ':') return NULL;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static bool json_get_string(const char *json, const char *key, char *out, size_t out_sz) {
    out[0] = '\0';
    const char *p = find_json_key_value(json, key);
    if (!p || *p != '\"') return false;
    p++;
    size_t i = 0;
    while (*p && *p != '\"' && i < out_sz - 1) {
        if (*p == '\\' && p[1] != '\0') p++;
        out[i++] = *p++;
    }
    out[i] = '\0';
    return true;
}

static int json_get_int_bool(const char *json, const char *key, int def_val) {
    const char *p = find_json_key_value(json, key);
    if (!p) return def_val;
    if (strncmp(p, "true", 4) == 0) return 1;
    if (strncmp(p, "false", 5) == 0) return 0;
    if (*p == '\"') p++;
    if (*p == '-' || (*p >= '0' && *p <= '9')) return atoi(p);
    return def_val;
}

static void json_escape(const char *in, char *out, size_t max_len) {
    size_t j = 0;
    for (size_t i = 0; in && in[i] != '\0' && j + 2 < max_len; i++) {
        if (in[i] == '\"' || in[i] == '\\') out[j++] = '\\';
        if ((unsigned char)in[i] >= 0x20) out[j++] = in[i];
    }
    out[j] = '\0';
}

static const LockedTitle *find_locked(const LockedTitle *items, int count, const char *tid) {
    for (int i = 0; i < count; i++) {
        if (strcmp(items[i].title_id, tid) == 0) return &items[i];
    }
    return NULL;
}

static char *build_apps_json(MmsContext *mms) {
    MmsTitleInfo *mms_items = NULL;
    int mms_count = mms_list_titles(mms, &mms_items);

    LockedTitle *lock_items = NULL;
    int lock_count = locker_list_titles(&lock_items);

    size_t cap = 65536;
    char *buf = malloc(cap);
    if (!buf) {
        free(mms_items);
        free(lock_items);
        return NULL;
    }

    size_t len = (size_t)sprintf(buf, "[");
    bool first = true;

    for (int i = 0; i < mms_count; i++) {
        const MmsTitleInfo *m = &mms_items[i];
        const LockedTitle *lt = find_locked(lock_items, lock_count, m->title_id);

        char esc_tid[64], esc_name[384];
        json_escape(m->title_id, esc_tid, sizeof(esc_tid));
        json_escape(m->title_name, esc_name, sizeof(esc_name));

        if (len + 600 >= cap) {
            size_t new_cap = cap * 2;
            char *nb = realloc(buf, new_cap);
            if (!nb) break;
            buf = nb;
            cap = new_cap;
        }

        len += (size_t)snprintf(buf + len, cap - len,
                                "%s{\"tid\":\"%s\",\"title\":\"%s\",\"loc\":%d,\"cat\":%d,\"visible\":%d,"
                                "\"managed\":%d,\"hide_tile\":%d,\"lock_launch\":%d,\"unlocked\":%d}",
                                first ? "" : ",",
                                esc_tid, esc_name, m->disp_loc, m->category_type, m->visible,
                                lt ? 1 : 0,
                                lt ? lt->hide_tile : 0,
                                lt ? lt->lock_launch : 0,
                                lt ? lt->unlocked : 1);
        first = false;
    }

    snprintf(buf + len, cap - len, "]");
    free(mms_items);
    free(lock_items);
    return buf;
}

static bool match_route(const char *req, const char *prefix) {
    size_t n = strlen(prefix);
    return strncmp(req, prefix, n) == 0 &&
           (req[n] == ' ' || req[n] == '?' || req[n] == '\r' || req[n] == '\n');
}

static bool lock_guard_cb(const char *tid, char *out_name, size_t sz, void *ctx) {
    (void)ctx;
    return locker_is_launch_blocked(tid, out_name, sz);
}

bool http_handle_client(int client_fd, MmsContext *mms) {
    size_t cap = 65536;
    uint8_t *req = malloc(cap);
    if (!req) {
        close(client_fd);
        return true;
    }

    size_t received = 0;
    uint8_t *body_ptr = NULL;
    while (received < cap - 1) {
        ssize_t r = recv(client_fd, req + received, cap - 1 - received, 0);
        if (r <= 0) break;
        received += (size_t)r;
        req[received] = '\0';
        char *hdr_end = strstr((char *)req, "\r\n\r\n");
        if (hdr_end) {
            body_ptr = (uint8_t *)hdr_end + 4;
            break;
        }
    }

    if (received == 0 || !body_ptr) {
        free(req);
        close(client_fd);
        return true;
    }

    size_t header_bytes = (size_t)(body_ptr - req);
    size_t content_len = parse_content_length((const char *)req, (const char *)body_ptr);
    if (content_len > 1024 * 1024) {
        send_http(client_fd, 413, "Payload Too Large", "application/json", "{\"ok\":false}", 12);
        free(req);
        close(client_fd);
        return true;
    }

    size_t total_needed = header_bytes + content_len;
    if (total_needed > cap - 1) {
        uint8_t *nb = realloc(req, total_needed + 1);
        if (!nb) {
            free(req);
            close(client_fd);
            return true;
        }
        req = nb;
        body_ptr = req + header_bytes;
    }

    while (received < total_needed) {
        ssize_t r = recv(client_fd, req + received, total_needed - received, 0);
        if (r <= 0) break;
        received += (size_t)r;
    }
    req[received] = '\0';

    const char *req_str = (const char *)req;
    const char *body = (const char *)body_ptr;

    if (strncmp(req_str, "OPTIONS ", 8) == 0) {
        send_http(client_fd, 204, "No Content", "text/plain", "", 0);
        free(req);
        close(client_fd);
        return true;
    }

    char token[96];
    extract_header_value(req_str, body, "X-Session-Token", token, sizeof(token));

    bool keep_running = true;

    if (match_route(req_str, "GET /")) {
        send_http(client_fd, 200, "OK", "text/html; charset=utf-8", WEB_UI_HTML, strlen(WEB_UI_HTML));
    } else if (match_route(req_str, "GET /api/status")) {
        LockerStatus st;
        locker_get_status(token, &st);
        char resp[256];
        int n = snprintf(resp, sizeof(resp),
                         "{\"has_pin\":%s,\"authenticated\":%s,\"guard_enabled\":%d,"
                         "\"auto_lock_sec\":%d,\"lockout_remaining\":%d,"
                         "\"locked_count\":%d,\"hidden_count\":%d}",
                         st.has_pin ? "true" : "false",
                         st.session_valid ? "true" : "false",
                         st.guard_enabled,
                         st.auto_lock_sec,
                         st.lockout_remaining,
                         st.locked_count,
                         st.hidden_count);
        send_http(client_fd, 200, "OK", "application/json", resp, (size_t)n);
    } else if (match_route(req_str, "POST /api/setup")) {
        char pin[32];
        if (locker_has_pin()) {
            send_http(client_fd, 409, "Conflict", "application/json", "{\"ok\":false,\"error\":\"PIN already set\"}", 38);
        } else if (!json_get_string(body, "pin", pin, sizeof(pin)) || !locker_setup_pin(pin)) {
            send_http(client_fd, 400, "Bad Request", "application/json", "{\"ok\":false,\"error\":\"PIN must be 4-12 digits\"}", 46);
        } else {
            char new_tok[96] = {0};
            locker_verify_and_login(pin, new_tok, sizeof(new_tok), NULL);
            char resp[192];
            int n = snprintf(resp, sizeof(resp), "{\"ok\":true,\"token\":\"%s\"}", new_tok);
            send_http(client_fd, 200, "OK", "application/json", resp, (size_t)n);
        }
    } else if (match_route(req_str, "POST /api/login")) {
        char pin[32];
        char new_tok[96] = {0};
        int retry_after = 0;
        if (!locker_has_pin()) {
            send_http(client_fd, 400, "Bad Request", "application/json", "{\"ok\":false,\"error\":\"PIN not configured\"}", 43);
        } else if (json_get_string(body, "pin", pin, sizeof(pin)) &&
                   locker_verify_and_login(pin, new_tok, sizeof(new_tok), &retry_after)) {
            char resp[192];
            int n = snprintf(resp, sizeof(resp), "{\"ok\":true,\"token\":\"%s\"}", new_tok);
            send_http(client_fd, 200, "OK", "application/json", resp, (size_t)n);
        } else {
            char resp[160];
            int n = snprintf(resp, sizeof(resp), "{\"ok\":false,\"retry_after\":%d,\"error\":\"Invalid PIN\"}", retry_after);
            send_http(client_fd, 401, "Unauthorized", "application/json", resp, (size_t)n);
        }
    } else if (!locker_validate_token(token)) {
        send_http(client_fd, 401, "Unauthorized", "application/json", "{\"ok\":false,\"error\":\"PIN unlock required\"}", 44);
    } else if (match_route(req_str, "POST /api/logout")) {
        locker_logout();
        send_http(client_fd, 200, "OK", "application/json", "{\"ok\":true}", 11);
    } else if (match_route(req_str, "GET /api/apps")) {
        char *ajson = build_apps_json(mms);
        if (ajson) {
            send_http(client_fd, 200, "OK", "application/json", ajson, strlen(ajson));
            free(ajson);
        } else {
            send_http(client_fd, 500, "Internal Server Error", "application/json", "[]", 2);
        }
    } else if (match_route(req_str, "POST /api/title/lock")) {
        char tid[32];
        if (!json_get_string(body, "tid", tid, sizeof(tid)) || tid[0] == '\0') {
            send_http(client_fd, 400, "Bad Request", "application/json", "{\"ok\":false}", 12);
        } else {
            int hide_tile = json_get_int_bool(body, "hide_tile", 1);
            int lock_launch = json_get_int_bool(body, "lock_launch", 1);

            MmsTitleInfo info;
            int orig_loc = DISP_LOCATION_GAMES;
            char tname[192] = {0};
            if (mms_get_title_info(mms, tid, &info)) {
                strncpy(tname, info.title_name, sizeof(tname) - 1);
                if (info.disp_loc > 1) {
                    orig_loc = info.disp_loc;
                } else {
                    orig_loc = (info.category_type == CATEGORY_MEDIA_APP) ? DISP_LOCATION_MEDIA : DISP_LOCATION_GAMES;
                }
            } else {
                LockedTitle existing;
                if (locker_get_title(tid, &existing)) {
                    strncpy(tname, existing.title_name, sizeof(tname) - 1);
                    orig_loc = existing.orig_disp_loc;
                }
            }

            locker_upsert_title(tid, tname[0] ? tname : tid, hide_tile, lock_launch, orig_loc, 0);
            bool ui_changed = mms_set_visibility(mms, tid, hide_tile != 0, orig_loc);
            if (ui_changed) ps5_reload_shellui();
            ps5_enforce_launch_guard(lock_guard_cb, NULL);
            send_http(client_fd, 200, "OK", "application/json", "{\"ok\":true}", 11);
        }
    } else if (match_route(req_str, "POST /api/title/unlock")) {
        char tid[32];
        if (!json_get_string(body, "tid", tid, sizeof(tid)) || tid[0] == '\0') {
            send_http(client_fd, 400, "Bad Request", "application/json", "{\"ok\":false}", 12);
        } else {
            LockedTitle lt;
            if (locker_get_title(tid, &lt)) {
                locker_upsert_title(tid, lt.title_name, lt.hide_tile, lt.lock_launch, lt.orig_disp_loc, 1);
                if (lt.hide_tile) {
                    mms_set_visibility(mms, tid, false, lt.orig_disp_loc);
                    ps5_reload_shellui();
                }
            } else {
                mms_set_visibility(mms, tid, false, DISP_LOCATION_GAMES);
                ps5_reload_shellui();
            }
            send_http(client_fd, 200, "OK", "application/json", "{\"ok\":true}", 11);
        }
    } else if (match_route(req_str, "POST /api/title/remove")) {
        char tid[32];
        if (!json_get_string(body, "tid", tid, sizeof(tid)) || tid[0] == '\0') {
            send_http(client_fd, 400, "Bad Request", "application/json", "{\"ok\":false}", 12);
        } else {
            LockedTitle lt;
            int restore_loc = DISP_LOCATION_GAMES;
            if (locker_get_title(tid, &lt)) {
                restore_loc = lt.orig_disp_loc;
            }
            locker_remove_title(tid);
            mms_set_visibility(mms, tid, false, restore_loc);
            ps5_reload_shellui();
            send_http(client_fd, 200, "OK", "application/json", "{\"ok\":true}", 11);
        }
    } else if (match_route(req_str, "POST /api/title/shift")) {
        char tid[32], tab[16];
        if (!json_get_string(body, "tid", tid, sizeof(tid)) || tid[0] == '\0' ||
            !json_get_string(body, "tab", tab, sizeof(tab))) {
            send_http(client_fd, 400, "Bad Request", "application/json", "{\"ok\":false}", 12);
        } else {
            int target_loc = (strcmp(tab, "media") == 0) ? DISP_LOCATION_MEDIA :
                             ((strcmp(tab, "games") == 0) ? DISP_LOCATION_GAMES : 0);
            if (target_loc == 0) {
                send_http(client_fd, 400, "Bad Request", "application/json", "{\"ok\":false,\"error\":\"Invalid tab\"}", 35);
            } else {
                locker_update_orig_loc(tid, target_loc);
                if (mms_shift_tab(mms, tid, target_loc)) {
                    ps5_reload_shellui();
                    send_http(client_fd, 200, "OK", "application/json", "{\"ok\":true}", 11);
                } else {
                    send_http(client_fd, 500, "Internal Server Error", "application/json", "{\"ok\":false}", 12);
                }
            }
        }
    } else if (match_route(req_str, "POST /api/lock-all")) {
        locker_lock_all();
        LockedTitle *items = NULL;
        int n = locker_list_titles(&items);
        bool ui_changed = false;
        for (int i = 0; i < n; i++) {
            if (items[i].hide_tile) {
                if (mms_set_visibility(mms, items[i].title_id, true, items[i].orig_disp_loc)) {
                    ui_changed = true;
                }
            }
        }
        free(items);
        if (ui_changed) ps5_reload_shellui();
        ps5_enforce_launch_guard(lock_guard_cb, NULL);
        send_http(client_fd, 200, "OK", "application/json", "{\"ok\":true}", 11);
    } else if (match_route(req_str, "POST /api/unlock-all")) {
        locker_unlock_all();
        LockedTitle *items = NULL;
        int n = locker_list_titles(&items);
        bool ui_changed = false;
        for (int i = 0; i < n; i++) {
            if (items[i].hide_tile) {
                if (mms_set_visibility(mms, items[i].title_id, false, items[i].orig_disp_loc)) {
                    ui_changed = true;
                }
            }
        }
        free(items);
        if (ui_changed) ps5_reload_shellui();
        send_http(client_fd, 200, "OK", "application/json", "{\"ok\":true}", 11);
    } else if (match_route(req_str, "POST /api/config")) {
        int guard = json_get_int_bool(body, "guard_enabled", 1);
        int autolock = json_get_int_bool(body, "auto_lock_sec", 600);
        locker_set_config(guard, autolock);
        send_http(client_fd, 200, "OK", "application/json", "{\"ok\":true}", 11);
    } else if (match_route(req_str, "POST /api/change-pin")) {
        char old_pin[32], new_pin[32];
        if (!json_get_string(body, "old_pin", old_pin, sizeof(old_pin)) ||
            !json_get_string(body, "new_pin", new_pin, sizeof(new_pin)) ||
            !locker_change_pin(old_pin, new_pin)) {
            send_http(client_fd, 400, "Bad Request", "application/json", "{\"ok\":false,\"error\":\"Invalid old or new PIN\"}", 46);
        } else {
            send_http(client_fd, 200, "OK", "application/json", "{\"ok\":true}", 11);
        }
    } else if (match_route(req_str, "POST /api/restore-backup")) {
        locker_unlock_all();
        int rc = mms_restore_backup(mms);
        if (rc == 0) {
            ps5_reload_shellui();
            send_http(client_fd, 200, "OK", "application/json", "{\"ok\":true}", 11);
        } else {
            send_http(client_fd, 500, "Internal Server Error", "application/json", "{\"ok\":false,\"error\":\"Backup missing\"}", 38);
        }
    } else if (match_route(req_str, "POST /api/shutdown")) {
        send_http(client_fd, 200, "OK", "application/json", "{\"ok\":true}", 11);
        keep_running = false;
    } else {
        send_http(client_fd, 404, "Not Found", "application/json", "{\"ok\":false}", 12);
    }

    free(req);
    close(client_fd);
    return keep_running;
}
