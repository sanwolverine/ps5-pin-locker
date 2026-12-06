PS5_HOST ?= ps5
PS5_PORT ?= 9021

ifdef PS5_PAYLOAD_SDK
    include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
else
    $(error PS5_PAYLOAD_SDK is undefined)
endif

ELF := ps5-pin-locker.elf
DIST_DIR := dist
WEBSRV_DIR := $(DIST_DIR)/websrv/PS5PinLocker

SRCS := src/main.c \
        src/ps5_sys.c \
        src/db_mms.c \
        src/locker_store.c \
        src/http_server.c \
        src/web_ui.c \
        third_party/sqlite3.c

CFLAGS := -O2 -Wall -Wextra -Iinclude -Ithird_party \
          -DSQLITE_THREADSAFE=0 \
          -DSQLITE_OMIT_LOAD_EXTENSION=1 \
          -DSQLITE_ENABLE_JSON1=1

LDFLAGS := -lkernel_sys

all: $(ELF)

$(ELF): $(SRCS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS)

package: $(ELF)
	mkdir -p $(WEBSRV_DIR)/sce_sys
	cp $(ELF) $(WEBSRV_DIR)/eboot.elf
	cp websrv_pkg/PS5PinLocker/homebrew.js $(WEBSRV_DIR)/homebrew.js
	cp websrv_pkg/PS5PinLocker/sce_sys/icon0.png $(WEBSRV_DIR)/sce_sys/icon0.png

test: $(ELF)
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $^

clean:
	rm -f $(ELF)
	rm -rf $(DIST_DIR)

.PHONY: all package test clean
