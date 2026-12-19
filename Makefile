# PS5 Account Tools — standalone single-payload build.
#
# A self-contained web-served account manager: offline activation, NP fake
# sign-in/out, account-id display, and profile avatar customization. Everything
# runs in-process; the only embedded asset is the UI page.
#
# This project was split out of elf-arsenal and no longer references ../src:
# the few shared modules it used (offact, avatar) and the third-party libs
# (cJSON, stb) are vendored under src/, and credential escalation is done
# directly against the ps5-payload-sdk kernel API (-lkernel_sys).

ifdef PS5_PAYLOAD_SDK
    include $(PS5_PAYLOAD_SDK)/toolchain/prospero.mk
else
    $(error PS5_PAYLOAD_SDK is undefined)
endif

BIN := ps5-account-tools.elf

PS5_HOST ?= ps5
PS5_PORT ?= 9021
PS5_DEPLOY := $(PS5_PAYLOAD_SDK)/bin/prospero-deploy

# Application sources (all local).
SRCS := src/main.c
SRCS += src/websrv.c
SRCS += src/sys_lite.c
SRCS += src/accounts.c
SRCS += src/content.c
SRCS += src/npsignin.c
SRCS += src/offact.c
SRCS += src/avatar.c

# Vendored third-party (single-TU wrappers).
SRCS += src/third_party/cJSON.c
SRCS += src/third_party/stb_impl.c

# libmicrohttpd lives in the SDK's homebrew prefix. We link it directly rather
# than via prospero-pkg-config so the build doesn't require a host pkg-config.
HOMEBREW := $(PS5_PAYLOAD_SDK)/target/user/homebrew

CFLAGS := -Os -Wall
CFLAGS += -I src -I src/third_party
CFLAGS += -I $(HOMEBREW)/include

# -lkernel_sys provides the kernel_* escalation API used in sys_lite.c.
LDADD  := -lkernel_sys -lSceUserService -lSceSystemService -lSceRegMgr
LDADD  += -L $(HOMEBREW)/lib -lmicrohttpd -lsqlite3 -lpthread

# Only the UI is embedded (.incbin in websrv.c), resolved relative to this dir.
EMBEDS := assets/index.html

all: $(BIN)

$(BIN): $(SRCS) $(EMBEDS)
	$(CC) $(CFLAGS) -o $@ $(SRCS) $(LDADD)
	$(PS5_PAYLOAD_SDK)/bin/prospero-strip --strip-all $@

deploy: $(BIN)
	$(PS5_DEPLOY) -h $(PS5_HOST) -p $(PS5_PORT) $(BIN)

clean:
	rm -f $(BIN)

.PHONY: all deploy clean
