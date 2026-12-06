#ifndef DB_MMS_H
#define DB_MMS_H

#include <stdbool.h>
#include <sqlite3.h>

#define APP_DB_PATH             "/system_data/priv/mms/app.db"
#define APPINFO_DB_PATH         "/system_data/priv/mms/appinfo.db"
#define APP_DB_BACKUP_PATH      "/system_data/priv/mms/app.db.pinlocker.bak"
#define APPINFO_DB_BACKUP_PATH  "/system_data/priv/mms/appinfo.db.pinlocker.bak"

#define DISP_LOCATION_HIDDEN    0
#define DISP_LOCATION_GAMES     138
#define DISP_LOCATION_MEDIA     188

#define CONCEPT_LOC_HIDDEN      0
#define CONCEPT_LOC_GAMES       1162
#define CONCEPT_LOC_MEDIA       2236

#define CATEGORY_PS5_GAME       0
#define CATEGORY_PS4_GAME       61440
#define CATEGORY_MEDIA_APP      65536

#define MAX_USER_PROFILES       16

typedef struct {
    char title_id[32];
    char title_name[192];
    int disp_loc;
    int category_type;
    int visible;
    int pinned;
} MmsTitleInfo;

typedef struct {
    sqlite3 *app_db;
    sqlite3 *appinfo_db;
    char uids[MAX_USER_PROFILES][32];
    int uid_count;
} MmsContext;

/**
 * Create a one-time WAL-safe backup of app.db and appinfo.db if missing.
 */
void mms_create_initial_backups(void);

/**
 * Open app.db and appinfo.db and discover local user profile tables.
 */
bool mms_open(MmsContext *ctx);

/**
 * Close open MMS database handles.
 */
void mms_close(MmsContext *ctx);

/**
 * Query all non-locker installed applications/games. Caller must free(*out_items).
 */
int mms_list_titles(MmsContext *ctx, MmsTitleInfo **out_items);

/**
 * Fetch metadata for a single titleId.
 */
bool mms_get_title_info(MmsContext *ctx, const char *title_id, MmsTitleInfo *out_info);

/**
 * Hide or restore a title across app.db, per-user icon/concept tables, and appinfo.db.
 */
bool mms_set_visibility(MmsContext *ctx, const char *title_id, bool hide, int restore_loc);

/**
 * Move an installed title between Games (DISP_LOCATION_GAMES) and Media (DISP_LOCATION_MEDIA)
 * while preserving categoryType and concept bitmasks (1162 / 2236) to avoid padlocks.
 */
bool mms_shift_tab(MmsContext *ctx, const char *title_id, int target_loc);

/**
 * Restore home layout and visibility from the initial .pinlocker.bak backup.
 */
int mms_restore_backup(MmsContext *ctx);

#endif
