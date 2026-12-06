#include "db_mms.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define SQLITE_BUSY_TIMEOUT_MS 10000

static void copy_file_if_missing(const char *src_path, const char *dst_path) {
    struct stat st;
    if (stat(dst_path, &st) == 0 && st.st_size > 0) return;

    FILE *src = fopen(src_path, "rb");
    if (!src) return;
    FILE *dst = fopen(dst_path, "wb");
    if (dst) {
        char buf[65536];
        size_t n;
        while ((n = fread(buf, 1, sizeof(buf), src)) > 0) {
            fwrite(buf, 1, n, dst);
        }
        fflush(dst);
        fsync(fileno(dst));
        fclose(dst);
    }
    fclose(src);
}

static void backup_sqlite_if_missing(const char *src_path, const char *dst_path) {
    struct stat st;
    if (stat(dst_path, &st) == 0 && st.st_size > 0) return;

    sqlite3 *src_db = NULL;
    sqlite3 *dst_db = NULL;
    bool ok = false;

    if (sqlite3_open_v2(src_path, &src_db, SQLITE_OPEN_READONLY, NULL) == SQLITE_OK) {
        sqlite3_busy_timeout(src_db, SQLITE_BUSY_TIMEOUT_MS);
        sqlite3_exec(src_db, "PRAGMA temp_store=MEMORY;", NULL, NULL, NULL);
        if (sqlite3_open_v2(dst_path, &dst_db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) == SQLITE_OK) {
            sqlite3_exec(dst_db, "PRAGMA temp_store=MEMORY; PRAGMA journal_mode=DELETE;", NULL, NULL, NULL);
            sqlite3_backup *bk = sqlite3_backup_init(dst_db, "main", src_db, "main");
            if (bk) {
                int rc = sqlite3_backup_step(bk, -1);
                int frc = sqlite3_backup_finish(bk);
                ok = (rc == SQLITE_DONE && frc == SQLITE_OK);
            }
        }
    }

    if (dst_db) sqlite3_close(dst_db);
    if (src_db) sqlite3_close(src_db);

    if (!ok) {
        unlink(dst_path);
        copy_file_if_missing(src_path, dst_path);
    }
}

void mms_create_initial_backups(void) {
    backup_sqlite_if_missing(APP_DB_PATH, APP_DB_BACKUP_PATH);
    backup_sqlite_if_missing(APPINFO_DB_PATH, APPINFO_DB_BACKUP_PATH);
}

static bool schema_table_exists(sqlite3 *db, const char *schema, const char *table_name) {
    sqlite3_stmt *stmt = NULL;
    bool exists = false;
    char *sql = sqlite3_mprintf("SELECT 1 FROM \"%w\".sqlite_master WHERE type='table' AND name = ?;", schema);
    if (sql) {
        if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) == SQLITE_OK) {
            sqlite3_bind_text(stmt, 1, table_name, -1, SQLITE_STATIC);
            if (sqlite3_step(stmt) == SQLITE_ROW) exists = true;
            sqlite3_finalize(stmt);
        }
        sqlite3_free(sql);
    }
    return exists;
}

static int discover_user_ids(sqlite3 *db, char uids[MAX_USER_PROFILES][32]) {
    sqlite3_stmt *stmt = NULL;
    const char *sql = "SELECT name FROM sqlite_master WHERE type='table' AND name LIKE 'tbl_iconinfo_%';";
    int count = 0;

    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) == SQLITE_OK) {
        const char *prefix = "tbl_iconinfo_";
        size_t prefix_len = strlen(prefix);
        while (sqlite3_step(stmt) == SQLITE_ROW && count < MAX_USER_PROFILES) {
            const char *tname = (const char *)sqlite3_column_text(stmt, 0);
            if (tname && strncmp(tname, prefix, prefix_len) == 0) {
                strncpy(uids[count], tname + prefix_len, 31);
                uids[count][31] = '\0';
                count++;
            }
        }
        sqlite3_finalize(stmt);
    }
    return count;
}

bool mms_open(MmsContext *ctx) {
    memset(ctx, 0, sizeof(*ctx));

    if (sqlite3_open(APP_DB_PATH, &ctx->app_db) != SQLITE_OK) {
        if (ctx->app_db) {
            sqlite3_close(ctx->app_db);
            ctx->app_db = NULL;
        }
        return false;
    }
    sqlite3_busy_timeout(ctx->app_db, SQLITE_BUSY_TIMEOUT_MS);
    sqlite3_exec(ctx->app_db, "PRAGMA temp_store=MEMORY;", NULL, NULL, NULL);

    if (sqlite3_open(APPINFO_DB_PATH, &ctx->appinfo_db) == SQLITE_OK) {
        sqlite3_busy_timeout(ctx->appinfo_db, SQLITE_BUSY_TIMEOUT_MS);
        sqlite3_exec(ctx->appinfo_db, "PRAGMA temp_store=MEMORY;", NULL, NULL, NULL);
    } else {
        if (ctx->appinfo_db) {
            sqlite3_close(ctx->appinfo_db);
            ctx->appinfo_db = NULL;
        }
    }

    ctx->uid_count = discover_user_ids(ctx->app_db, ctx->uids);
    if (ctx->uid_count <= 0) {
        mms_close(ctx);
        return false;
    }
    return true;
}

void mms_close(MmsContext *ctx) {
    if (ctx->appinfo_db) {
        sqlite3_close(ctx->appinfo_db);
        ctx->appinfo_db = NULL;
    }
    if (ctx->app_db) {
        sqlite3_close(ctx->app_db);
        ctx->app_db = NULL;
    }
    ctx->uid_count = 0;
}

static char *update_concept_info_json(const char *json_in, int new_disp_loc) {
    if (!json_in) return NULL;
    size_t len = strlen(json_in);
    char *out = malloc(len + 256);
    if (!out) return NULL;

    const char *key_pos = strstr(json_in, "\"key\":\"display_location\"");
    if (!key_pos) key_pos = strstr(json_in, "\"key\":\"DISPLAYLOCATION\"");
    if (!key_pos) {
        strcpy(out, json_in);
        return out;
    }

    const char *data_pos = key_pos;
    while (data_pos > json_in && strncmp(data_pos, "\"data\":", 7) != 0) {
        data_pos--;
    }

    if (strncmp(data_pos, "\"data\":", 7) == 0) {
        size_t prefix_len = (size_t)(data_pos - json_in) + 7;
        memcpy(out, json_in, prefix_len);
        const char *num_end = data_pos + 7;
        while (*num_end == ' ' || *num_end == '-' || (*num_end >= '0' && *num_end <= '9')) {
            num_end++;
        }
        sprintf(out + prefix_len, "%d%s", new_disp_loc, num_end);
        return out;
    }

    strcpy(out, json_in);
    return out;
}

int mms_list_titles(MmsContext *ctx, MmsTitleInfo **out_items) {
    *out_items = NULL;
    if (!ctx || !ctx->app_db || ctx->uid_count <= 0) return 0;

    char sql[512];
    snprintf(sql, sizeof(sql),
             "SELECT c.titleId, coalesce(c.titleName, i.titleName, c.titleId), "
             "coalesce(i.dispLocation, c.dispLocation, 138), coalesce(c.categoryType, 0), "
             "coalesce(i.visible, 1), coalesce(i.pinnedStatus, 2) "
             "FROM tbl_contentinfo c LEFT JOIN tbl_iconinfo_%s i ON c.titleId = i.titleId "
             "WHERE c.titleId != 'PINL00001' "
             "ORDER BY (c.titleId LIKE 'NPXS%%') ASC, coalesce(c.titleName, i.titleName, c.titleId) COLLATE NOCASE ASC;",
             ctx->uids[0]);

    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(ctx->app_db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        return 0;
    }

    int count = 0;
    int cap = 0;
    while (sqlite3_step(stmt) == SQLITE_ROW) {
        const char *tid = (const char *)sqlite3_column_text(stmt, 0);
        const char *tname = (const char *)sqlite3_column_text(stmt, 1);
        if (!tid) continue;

        if (count >= cap) {
            int new_cap = (cap == 0) ? 64 : cap * 2;
            MmsTitleInfo *nb = realloc(*out_items, (size_t)new_cap * sizeof(MmsTitleInfo));
            if (!nb) break;
            *out_items = nb;
            cap = new_cap;
        }

        MmsTitleInfo *item = &(*out_items)[count++];
        memset(item, 0, sizeof(*item));
        strncpy(item->title_id, tid, sizeof(item->title_id) - 1);
        strncpy(item->title_name, tname ? tname : tid, sizeof(item->title_name) - 1);
        item->disp_loc = sqlite3_column_int(stmt, 2);
        item->category_type = sqlite3_column_int(stmt, 3);
        item->visible = sqlite3_column_int(stmt, 4);
        item->pinned = sqlite3_column_int(stmt, 5);
    }

    sqlite3_finalize(stmt);
    return count;
}

bool mms_get_title_info(MmsContext *ctx, const char *title_id, MmsTitleInfo *out_info) {
    if (!ctx || !ctx->app_db || !title_id || !out_info || ctx->uid_count <= 0) return false;
    memset(out_info, 0, sizeof(*out_info));

    char sql[512];
    snprintf(sql, sizeof(sql),
             "SELECT c.titleId, coalesce(c.titleName, i.titleName, c.titleId), "
             "coalesce(i.dispLocation, c.dispLocation, 138), coalesce(c.categoryType, 0), "
             "coalesce(i.visible, 1), coalesce(i.pinnedStatus, 2) "
             "FROM tbl_contentinfo c LEFT JOIN tbl_iconinfo_%s i ON c.titleId = i.titleId "
             "WHERE c.titleId = ? LIMIT 1;",
             ctx->uids[0]);

    sqlite3_stmt *stmt = NULL;
    bool found = false;
    if (sqlite3_prepare_v2(ctx->app_db, sql, -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, title_id, -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const char *tid = (const char *)sqlite3_column_text(stmt, 0);
            const char *tname = (const char *)sqlite3_column_text(stmt, 1);
            if (tid) {
                strncpy(out_info->title_id, tid, sizeof(out_info->title_id) - 1);
                strncpy(out_info->title_name, tname ? tname : tid, sizeof(out_info->title_name) - 1);
                out_info->disp_loc = sqlite3_column_int(stmt, 2);
                out_info->category_type = sqlite3_column_int(stmt, 3);
                out_info->visible = sqlite3_column_int(stmt, 4);
                out_info->pinned = sqlite3_column_int(stmt, 5);
                found = true;
            }
        }
        sqlite3_finalize(stmt);
    }
    return found;
}

static void checkpoint_mms_wal(sqlite3 *app_db, sqlite3 *appinfo_db) {
    if (app_db) {
        sqlite3_wal_checkpoint_v2(app_db, NULL, SQLITE_CHECKPOINT_PASSIVE, NULL, NULL);
    }
    if (appinfo_db) {
        sqlite3_wal_checkpoint_v2(appinfo_db, NULL, SQLITE_CHECKPOINT_PASSIVE, NULL, NULL);
    }
}

static bool apply_location_state(MmsContext *ctx, const char *title_id,
                                 int target_loc, int concept_loc,
                                 bool hide, bool update_nsx_flag) {
    if (!ctx || !ctx->app_db || !title_id || title_id[0] == '\0') return false;

    sqlite3 *app_db = ctx->app_db;
    sqlite3 *appinfo_db = ctx->appinfo_db;
    sqlite3_stmt *stmt = NULL;

    char local_cid[128] = {0};
    char *app_json = NULL;

    if (sqlite3_prepare_v2(app_db, "SELECT localConceptId, AppInfoJson FROM tbl_contentinfo WHERE titleId = ?;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, title_id, -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const char *cid = (const char *)sqlite3_column_text(stmt, 0);
            const char *aj = (const char *)sqlite3_column_text(stmt, 1);
            if (cid) strncpy(local_cid, cid, sizeof(local_cid) - 1);
            if (aj) app_json = strdup(aj);
        }
        sqlite3_finalize(stmt);
    }

    if (local_cid[0] == '\0') {
        snprintf(local_cid, sizeof(local_cid), "cid:local:%s", title_id);
    }

    int vis = hide ? 0 : 1;
    int del_flag = hide ? 1 : 0;
    int pushed_flag = hide ? 0 : 1;

    if (sqlite3_exec(app_db, "BEGIN IMMEDIATE;", NULL, NULL, NULL) != SQLITE_OK) {
        free(app_json);
        return false;
    }
    if (appinfo_db) {
        sqlite3_exec(appinfo_db, "BEGIN IMMEDIATE;", NULL, NULL, NULL);
    }

    /* 1. Update tbl_contentinfo (preserving categoryType, is3rdPartyVideoApp, and pprHubAppUri) */
    if (app_json && strstr(app_json, "\"field_list\"") != NULL) {
        char *patched_fl = update_concept_info_json(app_json, target_loc);
        char *qc = sqlite3_mprintf("UPDATE tbl_contentinfo SET dispLocation = %d, AppInfoJson = %Q WHERE titleId = %Q;",
                                   target_loc, patched_fl ? patched_fl : app_json, title_id);
        if (qc) {
            sqlite3_exec(app_db, qc, NULL, NULL, NULL);
            sqlite3_free(qc);
        }
        free(patched_fl);
    } else {
        char *qc = sqlite3_mprintf(
            "UPDATE tbl_contentinfo SET dispLocation = %d, "
            "AppInfoJson = CASE WHEN json_valid(AppInfoJson) AND instr(AppInfoJson, '\"field_list\"')=0 "
            "THEN json_set(AppInfoJson, '$.DISPLAYLOCATION', %d) ELSE AppInfoJson END WHERE titleId = %Q;",
            target_loc, target_loc, title_id);
        if (qc) {
            sqlite3_exec(app_db, qc, NULL, NULL, NULL);
            sqlite3_free(qc);
        }
    }
    free(app_json);

    /* 2. Update tbl_conceptmetadata */
    char *cjson = NULL;
    if (sqlite3_prepare_v2(app_db, "SELECT ConceptInfoJson FROM tbl_conceptmetadata WHERE localConceptId = ?;", -1, &stmt, NULL) == SQLITE_OK) {
        sqlite3_bind_text(stmt, 1, local_cid, -1, SQLITE_STATIC);
        if (sqlite3_step(stmt) == SQLITE_ROW) {
            const char *cj = (const char *)sqlite3_column_text(stmt, 0);
            if (cj) cjson = strdup(cj);
        }
        sqlite3_finalize(stmt);
    }
    char *patched_cjson = update_concept_info_json(cjson, concept_loc);
    if (patched_cjson) {
        char *qm = sqlite3_mprintf("UPDATE tbl_conceptmetadata SET dispLocation = %d, ConceptInfoJson = %Q WHERE localConceptId = %Q;",
                                   concept_loc, patched_cjson, local_cid);
        if (qm) {
            sqlite3_exec(app_db, qm, NULL, NULL, NULL);
            sqlite3_free(qm);
        }
        free(patched_cjson);
    }
    free(cjson);

    /* 3. Update per-user layout tables + Rest Mode / cold-boot persistence flags */
    for (int i = 0; i < ctx->uid_count; i++) {
        char *qu = update_nsx_flag
            ? sqlite3_mprintf(
                "UPDATE tbl_iconinfo_%s SET dispLocation = %d, visible = %d, emsDeletedFlag = %d, emsPushedFlag = %d WHERE titleId = %Q;"
                "UPDATE tbl_concepticoninfo_%s SET dispLocation = %d, validFlag = %d WHERE primaryTitleId = %Q OR localConceptId = %Q;"
                "INSERT OR REPLACE INTO tbl_info_%s (key, value) VALUES ('nsx_content_flag_%s', '{\"deleted\":%s,\"pushed\":%s}');",
                ctx->uids[i], target_loc, vis, del_flag, pushed_flag, title_id,
                ctx->uids[i], concept_loc, vis, title_id, local_cid,
                ctx->uids[i], title_id, hide ? "true" : "false", hide ? "false" : "true")
            : sqlite3_mprintf(
                "UPDATE tbl_iconinfo_%s SET dispLocation = %d, visible = 1, emsDeletedFlag = 0 WHERE titleId = %Q;"
                "UPDATE tbl_concepticoninfo_%s SET dispLocation = %d, validFlag = 1 WHERE primaryTitleId = %Q OR localConceptId = %Q;",
                ctx->uids[i], target_loc, title_id,
                ctx->uids[i], concept_loc, title_id, local_cid);
        if (qu) {
            sqlite3_exec(app_db, qu, NULL, NULL, NULL);
            sqlite3_free(qu);
        }

        if (hide) {
            char grp_table[64];
            snprintf(grp_table, sizeof(grp_table), "tbl_group_%s", ctx->uids[i]);
            if (schema_table_exists(app_db, "main", grp_table)) {
                char *qg = sqlite3_mprintf("DELETE FROM %s WHERE itemId = %Q;", grp_table, title_id);
                if (qg) {
                    sqlite3_exec(app_db, qg, NULL, NULL, NULL);
                    sqlite3_free(qg);
                }
            }
        }
    }

    /* 4. Sync appinfo.db */
    if (appinfo_db) {
        char *qa = sqlite3_mprintf(
            "UPDATE tbl_appinfo SET val = %d WHERE titleId = %Q AND key = 'DISPLAYLOCATION';"
            "UPDATE tbl_conceptinfo SET val = %d WHERE local_concept_id = %Q AND key = 'display_location';",
            target_loc, title_id, concept_loc, local_cid);
        if (qa) {
            sqlite3_exec(appinfo_db, qa, NULL, NULL, NULL);
            sqlite3_free(qa);
        }
        if (sqlite3_exec(appinfo_db, "COMMIT;", NULL, NULL, NULL) != SQLITE_OK) {
            sqlite3_exec(appinfo_db, "ROLLBACK;", NULL, NULL, NULL);
        }
    }

    if (sqlite3_exec(app_db, "COMMIT;", NULL, NULL, NULL) != SQLITE_OK) {
        sqlite3_exec(app_db, "ROLLBACK;", NULL, NULL, NULL);
        return false;
    }

    checkpoint_mms_wal(app_db, appinfo_db);
    return true;
}

bool mms_shift_tab(MmsContext *ctx, const char *title_id, int target_loc) {
    if (target_loc != DISP_LOCATION_GAMES && target_loc != DISP_LOCATION_MEDIA) {
        return false;
    }
    int concept_loc = (target_loc == DISP_LOCATION_MEDIA) ? CONCEPT_LOC_MEDIA : CONCEPT_LOC_GAMES;
    return apply_location_state(ctx, title_id, target_loc, concept_loc, false, false);
}

bool mms_set_visibility(MmsContext *ctx, const char *title_id, bool hide, int restore_loc) {
    if (!ctx || !ctx->app_db || !title_id || title_id[0] == '\0') return false;

    if (restore_loc <= 1) {
        MmsTitleInfo info;
        if (mms_get_title_info(ctx, title_id, &info)) {
            restore_loc = (info.category_type == CATEGORY_MEDIA_APP) ? DISP_LOCATION_MEDIA : DISP_LOCATION_GAMES;
        } else {
            restore_loc = DISP_LOCATION_GAMES;
        }
    }

    if (!hide && strncmp(title_id, "NPXS", 4) != 0) {
        mms_shift_tab(ctx, title_id, (restore_loc == DISP_LOCATION_MEDIA) ? DISP_LOCATION_MEDIA : DISP_LOCATION_GAMES);
    }

    int target_loc = hide ? DISP_LOCATION_HIDDEN : restore_loc;
    int concept_loc = hide ? CONCEPT_LOC_HIDDEN : ((restore_loc == DISP_LOCATION_MEDIA) ? CONCEPT_LOC_MEDIA : CONCEPT_LOC_GAMES);
    return apply_location_state(ctx, title_id, target_loc, concept_loc, hide, true);
}

int mms_restore_backup(MmsContext *ctx) {
    struct stat st;
    if (!ctx || !ctx->app_db || stat(APP_DB_BACKUP_PATH, &st) != 0) return -1;

    sqlite3 *app_db = ctx->app_db;
    sqlite3 *appinfo_db = ctx->appinfo_db;

    sqlite3_exec(app_db, "DETACH DATABASE bak;", NULL, NULL, NULL);
    char *q_att = sqlite3_mprintf("ATTACH DATABASE %Q AS bak;", APP_DB_BACKUP_PATH);
    int rc = q_att ? sqlite3_exec(app_db, q_att, NULL, NULL, NULL) : SQLITE_NOMEM;
    sqlite3_free(q_att);
    if (rc != SQLITE_OK) return -1;

    if (sqlite3_exec(app_db, "BEGIN IMMEDIATE;", NULL, NULL, NULL) != SQLITE_OK) {
        sqlite3_exec(app_db, "DETACH DATABASE bak;", NULL, NULL, NULL);
        return -1;
    }

    sqlite3_exec(app_db,
        "UPDATE tbl_contentinfo "
        "SET dispLocation = b.dispLocation, categoryType = b.categoryType, "
        "is3rdPartyVideoApp = b.is3rdPartyVideoApp, pprHubAppUri = b.pprHubAppUri, AppInfoJson = b.AppInfoJson "
        "FROM bak.tbl_contentinfo AS b WHERE tbl_contentinfo.titleId = b.titleId;"
        "UPDATE tbl_conceptmetadata "
        "SET dispLocation = b.dispLocation, ConceptInfoJson = b.ConceptInfoJson "
        "FROM bak.tbl_conceptmetadata AS b WHERE tbl_conceptmetadata.localConceptId = b.localConceptId;",
        NULL, NULL, NULL);

    for (int i = 0; i < ctx->uid_count; i++) {
        char tbl[64];
        snprintf(tbl, sizeof(tbl), "tbl_iconinfo_%s", ctx->uids[i]);
        if (schema_table_exists(app_db, "main", tbl) && schema_table_exists(app_db, "bak", tbl)) {
            char *q = sqlite3_mprintf(
                "UPDATE %s SET dispLocation = b.dispLocation, visible = b.visible, pinnedStatus = b.pinnedStatus, "
                "hubAppUri = b.hubAppUri, emsDeletedFlag = b.emsDeletedFlag, emsPushedFlag = b.emsPushedFlag "
                "FROM bak.%s AS b WHERE %s.titleId = b.titleId;",
                tbl, tbl, tbl);
            if (q) {
                sqlite3_exec(app_db, q, NULL, NULL, NULL);
                sqlite3_free(q);
            }
        }

        snprintf(tbl, sizeof(tbl), "tbl_concepticoninfo_%s", ctx->uids[i]);
        if (schema_table_exists(app_db, "main", tbl) && schema_table_exists(app_db, "bak", tbl)) {
            char *q = sqlite3_mprintf(
                "UPDATE %s SET dispLocation = b.dispLocation, validFlag = b.validFlag, hubAppUri = b.hubAppUri "
                "FROM bak.%s AS b WHERE %s.localConceptId = b.localConceptId;",
                tbl, tbl, tbl);
            if (q) {
                sqlite3_exec(app_db, q, NULL, NULL, NULL);
                sqlite3_free(q);
            }
        }

        snprintf(tbl, sizeof(tbl), "tbl_info_%s", ctx->uids[i]);
        if (schema_table_exists(app_db, "main", tbl) && schema_table_exists(app_db, "bak", tbl)) {
            char *q = sqlite3_mprintf(
                "DELETE FROM %s WHERE key LIKE 'nsx_content_flag_%%' "
                "AND substr(key, 18) IN (SELECT titleId FROM bak.tbl_contentinfo);"
                "INSERT OR REPLACE INTO %s (key, value) "
                "SELECT key, value FROM bak.%s WHERE key LIKE 'nsx_content_flag_%%';",
                tbl, tbl, tbl);
            if (q) {
                sqlite3_exec(app_db, q, NULL, NULL, NULL);
                sqlite3_free(q);
            }
        }
    }

    if (sqlite3_exec(app_db, "COMMIT;", NULL, NULL, NULL) != SQLITE_OK) {
        sqlite3_exec(app_db, "ROLLBACK;", NULL, NULL, NULL);
    }
    sqlite3_exec(app_db, "DETACH DATABASE bak;", NULL, NULL, NULL);

    if (appinfo_db && stat(APPINFO_DB_BACKUP_PATH, &st) == 0) {
        sqlite3_exec(appinfo_db, "DETACH DATABASE bak;", NULL, NULL, NULL);
        char *qa_att = sqlite3_mprintf("ATTACH DATABASE %Q AS bak;", APPINFO_DB_BACKUP_PATH);
        if (qa_att && sqlite3_exec(appinfo_db, qa_att, NULL, NULL, NULL) == SQLITE_OK) {
            if (sqlite3_exec(appinfo_db, "BEGIN IMMEDIATE;", NULL, NULL, NULL) == SQLITE_OK) {
                sqlite3_exec(appinfo_db,
                    "UPDATE tbl_appinfo SET val = b.val FROM bak.tbl_appinfo AS b "
                    "WHERE tbl_appinfo.titleId = b.titleId AND tbl_appinfo.key = b.key "
                    "AND b.key IN ('DISPLAYLOCATION', 'CATEGORY_TYPE', 'HUBAPP_URI');"
                    "UPDATE tbl_conceptinfo SET val = b.val FROM bak.tbl_conceptinfo AS b "
                    "WHERE tbl_conceptinfo.local_concept_id = b.local_concept_id AND tbl_conceptinfo.key = b.key "
                    "AND b.key IN ('display_location', 'hubapp_uri');",
                    NULL, NULL, NULL);
                if (sqlite3_exec(appinfo_db, "COMMIT;", NULL, NULL, NULL) != SQLITE_OK) {
                    sqlite3_exec(appinfo_db, "ROLLBACK;", NULL, NULL, NULL);
                }
            }
            sqlite3_exec(appinfo_db, "DETACH DATABASE bak;", NULL, NULL, NULL);
        }
        sqlite3_free(qa_att);
    }

    return 0;
}
