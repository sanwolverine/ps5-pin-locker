#include "locker_store.h"

#include <sqlite3.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

/* ========================================================================= */
/*                           MINIMAL SHA-256                                 */
/* ========================================================================= */

typedef struct {
    uint8_t data[64];
    uint32_t datalen;
    uint64_t bitlen;
    uint32_t state[8];
} Sha256Ctx;

#define ROTRIGHT(a, b) (((a) >> (b)) | ((a) << (32 - (b))))
#define CH(x, y, z) (((x) & (y)) ^ (~(x) & (z)))
#define MAJ(x, y, z) (((x) & (y)) ^ ((x) & (z)) ^ ((y) & (z)))
#define EP0(x) (ROTRIGHT(x, 2) ^ ROTRIGHT(x, 13) ^ ROTRIGHT(x, 22))
#define EP1(x) (ROTRIGHT(x, 6) ^ ROTRIGHT(x, 11) ^ ROTRIGHT(x, 25))
#define SIG0(x) (ROTRIGHT(x, 7) ^ ROTRIGHT(x, 18) ^ ((x) >> 3))
#define SIG1(x) (ROTRIGHT(x, 17) ^ ROTRIGHT(x, 19) ^ ((x) >> 10))

static const uint32_t K256[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2
};

static void sha256_transform(Sha256Ctx *ctx, const uint8_t data[]) {
    uint32_t m[64];
    for (int i = 0, j = 0; i < 16; ++i, j += 4) {
        m[i] = ((uint32_t)data[j] << 24) | ((uint32_t)data[j + 1] << 16) |
               ((uint32_t)data[j + 2] << 8) | ((uint32_t)data[j + 3]);
    }
    for (int i = 16; i < 64; ++i) {
        m[i] = SIG1(m[i - 2]) + m[i - 7] + SIG0(m[i - 15]) + m[i - 16];
    }

    uint32_t a = ctx->state[0], b = ctx->state[1], c = ctx->state[2], d = ctx->state[3];
    uint32_t e = ctx->state[4], f = ctx->state[5], g = ctx->state[6], h = ctx->state[7];

    for (int i = 0; i < 64; ++i) {
        uint32_t t1 = h + EP1(e) + CH(e, f, g) + K256[i] + m[i];
        uint32_t t2 = EP0(a) + MAJ(a, b, c);
        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }

    ctx->state[0] += a; ctx->state[1] += b; ctx->state[2] += c; ctx->state[3] += d;
    ctx->state[4] += e; ctx->state[5] += f; ctx->state[6] += g; ctx->state[7] += h;
}

static void sha256_init(Sha256Ctx *ctx) {
    ctx->datalen = 0;
    ctx->bitlen = 0;
    ctx->state[0] = 0x6a09e667; ctx->state[1] = 0xbb67ae85;
    ctx->state[2] = 0x3c6ef372; ctx->state[3] = 0xa54ff53a;
    ctx->state[4] = 0x510e527f; ctx->state[5] = 0x9b05688c;
    ctx->state[6] = 0x1f83d9ab; ctx->state[7] = 0x5be0cd19;
}

static void sha256_update(Sha256Ctx *ctx, const uint8_t *data, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        ctx->data[ctx->datalen++] = data[i];
        if (ctx->datalen == 64) {
            sha256_transform(ctx, ctx->data);
            ctx->bitlen += 512;
            ctx->datalen = 0;
        }
    }
}

static void sha256_final(Sha256Ctx *ctx, uint8_t hash[32]) {
    uint32_t i = ctx->datalen;
    if (ctx->datalen < 56) {
        ctx->data[i++] = 0x80;
        while (i < 56) ctx->data[i++] = 0x00;
    } else {
        ctx->data[i++] = 0x80;
        while (i < 64) ctx->data[i++] = 0x00;
        sha256_transform(ctx, ctx->data);
        memset(ctx->data, 0, 56);
    }
    ctx->bitlen += ctx->datalen * 8;
    for (int b = 0; b < 8; b++) {
        ctx->data[63 - b] = (uint8_t)((ctx->bitlen >> (b * 8)) & 0xFF);
    }
    sha256_transform(ctx, ctx->data);

    for (i = 0; i < 8; ++i) {
        hash[i * 4 + 0] = (ctx->state[i] >> 24) & 0xFF;
        hash[i * 4 + 1] = (ctx->state[i] >> 16) & 0xFF;
        hash[i * 4 + 2] = (ctx->state[i] >> 8) & 0xFF;
        hash[i * 4 + 3] = ctx->state[i] & 0xFF;
    }
}

static void bytes_to_hex(const uint8_t *in, size_t len, char *out) {
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < len; i++) {
        out[i * 2 + 0] = hex[(in[i] >> 4) & 0xF];
        out[i * 2 + 1] = hex[in[i] & 0xF];
    }
    out[len * 2] = '\0';
}

static bool ct_streq(const char *a, const char *b) {
    if (!a || !b) return false;
    size_t la = strlen(a);
    size_t lb = strlen(b);
    if (la != lb || la == 0) return false;
    uint8_t diff = 0;
    for (size_t i = 0; i < la; i++) {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }
    return diff == 0;
}

static void hash_pin(const char *salt_hex, const char *pin, char out_hex[65]) {
    uint8_t digest[32];
    Sha256Ctx ctx;

    sha256_init(&ctx);
    sha256_update(&ctx, (const uint8_t *)salt_hex, strlen(salt_hex));
    sha256_update(&ctx, (const uint8_t *)":", 1);
    sha256_update(&ctx, (const uint8_t *)pin, strlen(pin));
    sha256_final(&ctx, digest);

    for (int i = 0; i < 10000; i++) {
        sha256_init(&ctx);
        sha256_update(&ctx, digest, 32);
        sha256_update(&ctx, (const uint8_t *)salt_hex, strlen(salt_hex));
        sha256_final(&ctx, digest);
    }

    bytes_to_hex(digest, 32, out_hex);
}

/* ========================================================================= */
/*                         LOCKER STATE & SQLITE                             */
/* ========================================================================= */

static sqlite3 *g_db = NULL;
static char g_session_token[65] = {0};
static time_t g_session_last_active = 0;
static int g_failed_attempts = 0;
static time_t g_lockout_until = 0;

static bool set_setting(const char *key, const char *val) {
    if (!g_db) return false;
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, "INSERT OR REPLACE INTO settings (key, value) VALUES (?, ?);", -1, &stmt, NULL) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(stmt, 1, key, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 2, val, -1, SQLITE_STATIC);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

static bool get_setting(const char *key, char *out, size_t out_sz) {
    if (!g_db || !out || out_sz == 0) return false;
    out[0] = '\0';
    sqlite3_stmt *stmt = NULL;
    bool ok = false;
    if (sqlite3_prepare_v2(g_db, "SELECT value FROM settings WHERE key = ?;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, key, -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const char *v = (const char *)sqlite3_column_text(stmt, 0);
            if (v) {
                strncpy(out, v, out_sz - 1);
                out[out_sz - 1] = '\0';
                ok = true;
            }
        }
        sqlite3_finalize(stmt);
    }
    return ok;
}

static int get_setting_int(const char *key, int def_val) {
    char buf[32];
    if (!get_setting(key, buf, sizeof(buf)) || buf[0] == '\0') return def_val;
    return atoi(buf);
}

bool locker_init(const char *db_path) {
    mkdir(LOCKER_STATE_DIR, 0777);

    if (sqlite3_open(db_path, &g_db) != SQLITE_OK) {
        if (g_db) {
            sqlite3_close(g_db);
            g_db = NULL;
        }
        return false;
    }

    sqlite3_busy_timeout(g_db, 5000);
    const char *schema_sql =
        "PRAGMA journal_mode=WAL;"
        "CREATE TABLE IF NOT EXISTS settings ("
        "  key TEXT PRIMARY KEY,"
        "  value TEXT NOT NULL"
        ");"
        "CREATE TABLE IF NOT EXISTS locked_titles ("
        "  title_id TEXT PRIMARY KEY,"
        "  title_name TEXT NOT NULL,"
        "  hide_tile INTEGER NOT NULL DEFAULT 1,"
        "  lock_launch INTEGER NOT NULL DEFAULT 1,"
        "  orig_disp_loc INTEGER NOT NULL DEFAULT 138,"
        "  unlocked INTEGER NOT NULL DEFAULT 0"
        ");"
        "INSERT OR IGNORE INTO settings (key, value) VALUES ('guard_enabled', '1');"
        "INSERT OR IGNORE INTO settings (key, value) VALUES ('auto_lock_sec', '600');"
        "UPDATE locked_titles SET unlocked = 0;";

    if (sqlite3_exec(g_db, schema_sql, NULL, NULL, NULL) != SQLITE_OK) {
        locker_close();
        return false;
    }

    memset(g_session_token, 0, sizeof(g_session_token));
    g_session_last_active = 0;
    g_failed_attempts = 0;
    g_lockout_until = 0;
    return true;
}

void locker_close(void) {
    if (g_db) {
        sqlite3_close(g_db);
        g_db = NULL;
    }
}

bool locker_is_valid_pin_format(const char *pin) {
    if (!pin) return false;
    size_t len = strlen(pin);
    if (len < 4 || len > 12) return false;
    for (size_t i = 0; i < len; i++) {
        if (pin[i] < '0' || pin[i] > '9') return false;
    }
    return true;
}

bool locker_has_pin(void) {
    char hash[80];
    return get_setting("pin_hash", hash, sizeof(hash)) && hash[0] != '\0';
}

static bool store_new_pin(const char *pin) {
    uint8_t salt_raw[16];
    char salt_hex[33];
    char digest_hex[65];

    arc4random_buf(salt_raw, sizeof(salt_raw));
    bytes_to_hex(salt_raw, sizeof(salt_raw), salt_hex);
    hash_pin(salt_hex, pin, digest_hex);

    return set_setting("pin_salt", salt_hex) && set_setting("pin_hash", digest_hex);
}

bool locker_setup_pin(const char *pin) {
    if (locker_has_pin()) return false;
    if (!locker_is_valid_pin_format(pin)) return false;
    return store_new_pin(pin);
}

static bool check_pin_internal(const char *pin) {
    if (!locker_is_valid_pin_format(pin)) return false;
    char salt_hex[40], expected_hex[80], actual_hex[65];
    if (!get_setting("pin_salt", salt_hex, sizeof(salt_hex)) ||
        !get_setting("pin_hash", expected_hex, sizeof(expected_hex))) {
        return false;
    }
    hash_pin(salt_hex, pin, actual_hex);
    return ct_streq(actual_hex, expected_hex);
}

bool locker_verify_and_login(const char *pin, char *out_token, size_t token_sz, int *out_retry_after) {
    if (out_retry_after) *out_retry_after = 0;
    time_t now = time(NULL);

    if (g_lockout_until > now) {
        if (out_retry_after) *out_retry_after = (int)(g_lockout_until - now);
        return false;
    }

    if (!check_pin_internal(pin)) {
        g_failed_attempts++;
        if (g_failed_attempts >= 5) {
            g_lockout_until = now + 30;
            g_failed_attempts = 0;
            if (out_retry_after) *out_retry_after = 30;
        }
        return false;
    }

    g_failed_attempts = 0;
    g_lockout_until = 0;

    uint8_t tok_raw[32];
    arc4random_buf(tok_raw, sizeof(tok_raw));
    bytes_to_hex(tok_raw, sizeof(tok_raw), g_session_token);
    g_session_last_active = now;

    if (out_token && token_sz > 0) {
        strncpy(out_token, g_session_token, token_sz - 1);
        out_token[token_sz - 1] = '\0';
    }
    return true;
}

bool locker_change_pin(const char *old_pin, const char *new_pin) {
    if (!check_pin_internal(old_pin)) return false;
    if (!locker_is_valid_pin_format(new_pin)) return false;
    return store_new_pin(new_pin);
}

bool locker_validate_token(const char *token) {
    if (!token || g_session_token[0] == '\0') return false;
    locker_tick();
    if (g_session_token[0] == '\0') return false;
    if (!ct_streq(token, g_session_token)) return false;
    g_session_last_active = time(NULL);
    return true;
}

void locker_logout(void) {
    memset(g_session_token, 0, sizeof(g_session_token));
    g_session_last_active = 0;
}

void locker_tick(void) {
    if (g_session_token[0] == '\0') return;
    int timeout = get_setting_int("auto_lock_sec", 600);
    if (timeout > 0) {
        time_t now = time(NULL);
        if (now - g_session_last_active > timeout) {
            locker_logout();
        }
    }
}

void locker_get_status(const char *token, LockerStatus *out) {
    memset(out, 0, sizeof(*out));
    out->guard_enabled = get_setting_int("guard_enabled", 1);
    out->auto_lock_sec = get_setting_int("auto_lock_sec", 600);
    out->has_pin = locker_has_pin() ? 1 : 0;
    out->session_valid = locker_validate_token(token) ? 1 : 0;

    time_t now = time(NULL);
    if (g_lockout_until > now) {
        out->lockout_remaining = (int)(g_lockout_until - now);
    }

    if (g_db) {
        sqlite3_stmt *stmt = NULL;
        if (sqlite3_prepare_v2(g_db,
                "SELECT coalesce(sum(CASE WHEN unlocked=0 AND lock_launch=1 THEN 1 ELSE 0 END), 0), "
                "coalesce(sum(CASE WHEN unlocked=0 AND hide_tile=1 THEN 1 ELSE 0 END), 0) "
                "FROM locked_titles;", -1, &stmt, NULL) == SQLITE_OK) {
            if (sqlite3_step(stmt) == SQLITE_ROW) {
                out->locked_count = sqlite3_column_int(stmt, 0);
                out->hidden_count = sqlite3_column_int(stmt, 1);
            }
            sqlite3_finalize(stmt);
        }
    }
}

bool locker_set_config(int guard_enabled, int auto_lock_sec) {
    char buf1[16], buf2[16];
    if (auto_lock_sec < 0) auto_lock_sec = 0;
    if (auto_lock_sec > 86400) auto_lock_sec = 86400;
    snprintf(buf1, sizeof(buf1), "%d", guard_enabled ? 1 : 0);
    snprintf(buf2, sizeof(buf2), "%d", auto_lock_sec);
    return set_setting("guard_enabled", buf1) && set_setting("auto_lock_sec", buf2);
}

bool locker_upsert_title(const char *title_id, const char *title_name,
                         int hide_tile, int lock_launch, int orig_disp_loc, int unlocked) {
    if (!g_db || !title_id || title_id[0] == '\0') return false;
    sqlite3_stmt *stmt = NULL;
    const char *sql =
        "INSERT INTO locked_titles (title_id, title_name, hide_tile, lock_launch, orig_disp_loc, unlocked) "
        "VALUES (?, ?, ?, ?, ?, ?) "
        "ON CONFLICT(title_id) DO UPDATE SET "
        "title_name = CASE WHEN excluded.title_name != '' THEN excluded.title_name ELSE locked_titles.title_name END, "
        "hide_tile = excluded.hide_tile, "
        "lock_launch = excluded.lock_launch, "
        "orig_disp_loc = CASE WHEN excluded.orig_disp_loc > 1 THEN excluded.orig_disp_loc ELSE locked_titles.orig_disp_loc END, "
        "unlocked = excluded.unlocked;";

    if (sqlite3_prepare_v2(g_db, sql, -1, &stmt, NULL) != SQLITE_OK) return false;
    sqlite3_bind_text(stmt, 1, title_id, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 2, title_name ? title_name : title_id, -1, SQLITE_STATIC);
    sqlite3_bind_int(stmt, 3, hide_tile ? 1 : 0);
    sqlite3_bind_int(stmt, 4, lock_launch ? 1 : 0);
    sqlite3_bind_int(stmt, 5, orig_disp_loc > 1 ? orig_disp_loc : 138);
    sqlite3_bind_int(stmt, 6, unlocked ? 1 : 0);

    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

bool locker_update_orig_loc(const char *title_id, int orig_disp_loc) {
    if (!g_db || !title_id || orig_disp_loc <= 1) return false;
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, "UPDATE locked_titles SET orig_disp_loc = ? WHERE title_id = ?;", -1, &stmt, NULL) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_int(stmt, 1, orig_disp_loc);
    sqlite3_bind_text(stmt, 2, title_id, -1, SQLITE_STATIC);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

bool locker_remove_title(const char *title_id) {
    if (!g_db || !title_id) return false;
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db, "DELETE FROM locked_titles WHERE title_id = ?;", -1, &stmt, NULL) != SQLITE_OK) {
        return false;
    }
    sqlite3_bind_text(stmt, 1, title_id, -1, SQLITE_STATIC);
    int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE;
}

bool locker_get_title(const char *title_id, LockedTitle *out) {
    if (!g_db || !title_id || !out) return false;
    memset(out, 0, sizeof(*out));
    sqlite3_stmt *stmt = NULL;
    bool found = false;
    if (sqlite3_prepare_v2(g_db,
            "SELECT title_id, title_name, hide_tile, lock_launch, orig_disp_loc, unlocked "
            "FROM locked_titles WHERE title_id = ?;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, title_id, -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const char *tid = (const char *)sqlite3_column_text(stmt, 0);
            const char *tname = (const char *)sqlite3_column_text(stmt, 1);
            if (tid) {
                strncpy(out->title_id, tid, sizeof(out->title_id) - 1);
                strncpy(out->title_name, tname ? tname : tid, sizeof(out->title_name) - 1);
                out->hide_tile = sqlite3_column_int(stmt, 2);
                out->lock_launch = sqlite3_column_int(stmt, 3);
                out->orig_disp_loc = sqlite3_column_int(stmt, 4);
                out->unlocked = sqlite3_column_int(stmt, 5);
                found = true;
            }
        }
        sqlite3_finalize(stmt);
    }
    return found;
}

int locker_list_titles(LockedTitle **out_items) {
    *out_items = NULL;
    if (!g_db) return 0;

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(g_db,
            "SELECT title_id, title_name, hide_tile, lock_launch, orig_disp_loc, unlocked "
            "FROM locked_titles ORDER BY title_name COLLATE NOCASE ASC;", -1, &stmt, NULL) != SQLITE_OK) {
        return 0;
    }

    int count = 0, cap = 0;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        const char *tid = (const char *)sqlite3_column_text(stmt, 0);
        const char *tname = (const char *)sqlite3_column_text(stmt, 1);
        if (!tid) continue;

        if (count >= cap) {
            int new_cap = (cap == 0) ? 32 : cap * 2;
            LockedTitle *nb = realloc(*out_items, (size_t)new_cap * sizeof(LockedTitle));
            if (!nb) break;
            *out_items = nb;
            cap = new_cap;
        }
        LockedTitle *item = &(*out_items)[count++];
        memset(item, 0, sizeof(*item));
        strncpy(item->title_id, tid, sizeof(item->title_id) - 1);
        strncpy(item->title_name, tname ? tname : tid, sizeof(item->title_name) - 1);
        item->hide_tile = sqlite3_column_int(stmt, 2);
        item->lock_launch = sqlite3_column_int(stmt, 3);
        item->orig_disp_loc = sqlite3_column_int(stmt, 4);
        item->unlocked = sqlite3_column_int(stmt, 5);
    }
    sqlite3_finalize(stmt);
    return count;
}

void locker_lock_all(void) {
    if (!g_db) return;
    sqlite3_exec(g_db, "UPDATE locked_titles SET unlocked = 0;", NULL, NULL, NULL);
}

void locker_unlock_all(void) {
    if (!g_db) return;
    sqlite3_exec(g_db, "UPDATE locked_titles SET unlocked = 1;", NULL, NULL, NULL);
}

bool locker_is_launch_blocked(const char *title_id, char *out_name, size_t name_sz) {
    if (!g_db || !title_id || title_id[0] == '\0') return false;
    if (get_setting_int("guard_enabled", 1) == 0) return false;

    sqlite3_stmt *stmt = NULL;
    bool blocked = false;
    if (sqlite3_prepare_v2(g_db,
            "SELECT title_name FROM locked_titles "
            "WHERE title_id = ? AND lock_launch = 1 AND unlocked = 0 LIMIT 1;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, title_id, -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const char *tname = (const char *)sqlite3_column_text(stmt, 0);
            if (out_name && name_sz > 0) {
                strncpy(out_name, tname ? tname : title_id, name_sz - 1);
                out_name[name_sz - 1] = '\0';
            }
            blocked = true;
        }
        sqlite3_finalize(stmt);
    }
    return blocked;
}
