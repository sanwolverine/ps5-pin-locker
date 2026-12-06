#ifndef LOCKER_STORE_H
#define LOCKER_STORE_H

#include <stdbool.h>
#include <stddef.h>

#define LOCKER_STATE_DIR    "/data/pinlocker"
#define LOCKER_DB_PATH      "/data/pinlocker/locker.db"
#define LOCKER_PID_PATH     "/data/pinlocker/locker.pid"

typedef struct {
    char title_id[32];
    char title_name[192];
    int hide_tile;
    int lock_launch;
    int orig_disp_loc;
    int unlocked;
} LockedTitle;

typedef struct {
    int guard_enabled;
    int auto_lock_sec;
    int has_pin;
    int session_valid;
    int lockout_remaining;
    int locked_count;
    int hidden_count;
} LockerStatus;

bool locker_init(const char *db_path);
void locker_close(void);

bool locker_has_pin(void);
bool locker_is_valid_pin_format(const char *pin);
bool locker_setup_pin(const char *pin);
bool locker_verify_and_login(const char *pin, char *out_token, size_t token_sz, int *out_retry_after);
bool locker_change_pin(const char *old_pin, const char *new_pin);

bool locker_validate_token(const char *token);
void locker_logout(void);
void locker_tick(void);

void locker_get_status(const char *token, LockerStatus *out);
bool locker_set_config(int guard_enabled, int auto_lock_sec);

bool locker_upsert_title(const char *title_id, const char *title_name,
                         int hide_tile, int lock_launch, int orig_disp_loc, int unlocked);
bool locker_update_orig_loc(const char *title_id, int orig_disp_loc);
bool locker_remove_title(const char *title_id);
bool locker_get_title(const char *title_id, LockedTitle *out);
int locker_list_titles(LockedTitle **out_items);

void locker_lock_all(void);
void locker_unlock_all(void);

bool locker_is_launch_blocked(const char *title_id, char *out_name, size_t name_sz);

#endif
