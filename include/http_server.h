#ifndef HTTP_SERVER_H
#define HTTP_SERVER_H

#include <stdbool.h>
#include "db_mms.h"

/**
 * Handle a single incoming HTTP client connection.
 * Returns false if a shutdown was requested by an authenticated client, true otherwise.
 */
bool http_handle_client(int client_fd, MmsContext *mms);

#endif
