#include "locker_store.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

int main(void) {
    const char *db_path = "/tmp/test_locker.db";
    unlink(db_path);
    unlink("/tmp/test_locker.db-wal");
    unlink("/tmp/test_locker.db-shm");

    assert(locker_init(db_path));
    assert(!locker_has_pin());

    /* Reject invalid PIN formats */
    assert(!locker_is_valid_pin_format("123"));
    assert(!locker_is_valid_pin_format("12ab"));
    assert(!locker_is_valid_pin_format("1234567890123"));
    assert(locker_is_valid_pin_format("4242"));

    /* Setup Master PIN */
    assert(!locker_setup_pin("12"));
    assert(locker_setup_pin("4242"));
    assert(locker_has_pin());
    assert(!locker_setup_pin("9999")); /* cannot overwrite via setup */

    /* Failed attempts trigger 30s lockout on 5th try */
    char token[96] = {0};
    int retry = 0;
    for (int i = 0; i < 4; i++) {
        assert(!locker_verify_and_login("0000", token, sizeof(token), &retry));
        assert(retry == 0);
    }
    assert(!locker_verify_and_login("0000", token, sizeof(token), &retry));
    assert(retry > 0);
    /* Even correct PIN is rejected during active lockout */
    assert(!locker_verify_and_login("4242", token, sizeof(token), &retry));
    assert(retry > 0);

    /* Re-init resets in-memory lockout & unlocked flags, keeps PIN & locked titles */
    assert(locker_upsert_title("PPSA01234", "Test Game", 1, 1, 138, 1));
    locker_close();

    assert(locker_init(db_path));
    assert(locker_has_pin());

    /* Fail-closed: unlocked must reset to 0 after re-init */
    char blocked_name[192] = {0};
    assert(locker_is_launch_blocked("PPSA01234", blocked_name, sizeof(blocked_name)));
    assert(strcmp(blocked_name, "Test Game") == 0);

    /* Valid login */
    retry = 0;
    assert(locker_verify_and_login("4242", token, sizeof(token), &retry));
    assert(strlen(token) == 64);
    assert(locker_validate_token(token));
    assert(!locker_validate_token("deadbeef"));

    /* Change PIN */
    assert(!locker_change_pin("9999", "1337"));
    assert(locker_change_pin("4242", "1337"));
    locker_logout();
    assert(!locker_validate_token(token));
    assert(!locker_verify_and_login("4242", token, sizeof(token), &retry));
    assert(locker_verify_and_login("1337", token, sizeof(token), &retry));

    /* Unlock & re-lock */
    assert(locker_upsert_title("PPSA01234", "Test Game", 1, 1, 138, 1));
    assert(locker_update_orig_loc("PPSA01234", 188));
    LockedTitle fetched;
    assert(locker_get_title("PPSA01234", &fetched));
    assert(fetched.orig_disp_loc == 188);
    assert(!locker_is_launch_blocked("PPSA01234", blocked_name, sizeof(blocked_name)));
    locker_lock_all();
    assert(locker_is_launch_blocked("PPSA01234", blocked_name, sizeof(blocked_name)));

    /* Guard disable toggle */
    assert(locker_set_config(0, 300));
    assert(!locker_is_launch_blocked("PPSA01234", blocked_name, sizeof(blocked_name)));
    assert(locker_set_config(1, 300));
    assert(locker_is_launch_blocked("PPSA01234", blocked_name, sizeof(blocked_name)));

    assert(locker_remove_title("PPSA01234"));
    assert(!locker_is_launch_blocked("PPSA01234", blocked_name, sizeof(blocked_name)));

    locker_close();
    unlink(db_path);
    printf("All locker_store tests passed!\n");
    return 0;
}
