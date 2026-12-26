CC ?= gcc
ifeq ($(shell command -v $(CC) 2>/dev/null),)
$(error C compiler '$(CC)' not found. Install gcc or clang.)
endif

CCACHE ?= $(shell command -v ccache 2>/dev/null)
ZIG    ?= $(shell command -v zig 2>/dev/null)
USE_ZIG ?= 0
STATIC  ?= 0
DIST    := build/dist

ifeq ($(STATIC),1)
STATIC_FLAG := -static
else
STATIC_FLAG :=
endif

ifdef CCACHE
CC_WRAP := $(CCACHE) $(CC)
else
CC_WRAP := $(CC)
endif

TARGET      := build/uartx
DEBUG_BIN   := build/uartx-debug
TEST_BIN    := build/test_core
BENCH_BIN   := build/bench_uartx
PGO_DIR     := build/pgo-data

PREFIX      ?= /usr/local
BINDIR      := $(PREFIX)/bin

CFLAGS_BASE := -std=c11 -Iinclude -Wall -Wextra -Werror -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion
CFLAGS_REL  := $(CFLAGS_BASE) -O3 -flto=auto -DNDEBUG -fvisibility=hidden -ffunction-sections -fdata-sections
LDFLAGS_REL := -O3 -flto=auto -Wl,--gc-sections $(STATIC_FLAG) -lm
CFLAGS_DBG  := $(CFLAGS_BASE) -O0 -g3 -fsanitize=address,undefined -fno-omit-frame-pointer
LDFLAGS_DBG := -fsanitize=address,undefined -lm

LIB_SRCS := \
	src/types.c \
	src/time_util.c \
	src/ringbuf.c \
	src/usb_db.c \
	src/codec.c \
	src/json.c \
	src/matcher.c \
	src/hal_posix.c \
	src/hal_win32.c \
	src/session.c \
	src/dispatch.c \
	src/ipc.c \
	src/mcp.c \
	src/cli.c

APP_SRCS := $(LIB_SRCS) src/main.c

.PHONY: all run debug release kill download install uninstall test clean audit bench pgo cross

all: release

build:
	@mkdir -p build

release: build
	$(CC_WRAP) $(CFLAGS_REL) $(APP_SRCS) -o $(TARGET) $(LDFLAGS_REL)

debug: build
	$(CC_WRAP) $(CFLAGS_DBG) $(APP_SRCS) -o $(DEBUG_BIN) $(LDFLAGS_DBG)
	./$(DEBUG_BIN) --help >/dev/null

run: release
	./$(TARGET) discover

kill:
	-./$(TARGET) daemon stop 2>/dev/null || true
	-pkill -x uartx 2>/dev/null || true

download:
	@echo "uartx has zero external runtime dependencies; nothing to download."

install: release
	install -d "$(DESTDIR)$(BINDIR)"
	install -m 755 $(TARGET) "$(DESTDIR)$(BINDIR)/uartx"

uninstall: kill
	rm -f "$(DESTDIR)$(BINDIR)/uartx"

test: build release
	$(CC) $(CFLAGS_DBG) $(LIB_SRCS) tests/test_core.c -o $(TEST_BIN) $(LDFLAGS_DBG)
	./$(TEST_BIN)
	python3 tests/test_e2e.py ./$(TARGET)

bench: build release
	$(CC) $(CFLAGS_REL) $(LIB_SRCS) bench/bench_uartx.c -o $(BENCH_BIN) $(LDFLAGS_REL)
	./$(BENCH_BIN)

pgo: build
	@rm -rf $(PGO_DIR) && mkdir -p $(PGO_DIR)/app $(PGO_DIR)/bench
	$(CC) $(CFLAGS_REL) -fprofile-generate=$(PGO_DIR)/app $(APP_SRCS) -o build/uartx-pgo $(LDFLAGS_REL)
	python3 tests/test_e2e.py ./build/uartx-pgo >/dev/null
	$(CC) $(CFLAGS_REL) -fprofile-use=$(PGO_DIR)/app -fprofile-correction -Wno-missing-profile $(APP_SRCS) -o build/uartx-pgo $(LDFLAGS_REL)
	$(CC) $(CFLAGS_REL) -fprofile-generate=$(PGO_DIR)/bench $(LIB_SRCS) bench/bench_uartx.c -o build/bench_pgo $(LDFLAGS_REL)
	./build/bench_pgo >/dev/null
	$(CC) $(CFLAGS_REL) -fprofile-use=$(PGO_DIR)/bench -fprofile-correction -Wno-missing-profile $(LIB_SRCS) bench/bench_uartx.c -o build/bench_pgo $(LDFLAGS_REL)

audit:
	python3 tools/cc_audit.py src

cross: build
	@mkdir -p $(DIST)
	@echo "Cross-compiling uartx into $(DIST) (USE_ZIG=$(USE_ZIG), CCACHE=$(if $(CCACHE),yes,no))"
	@for spec in \
		"gcc:x86_64-linux-musl:uartx-linux-amd64:-O3 -flto=auto -Wl,--gc-sections -lm" \
		"aarch64-linux-gnu-gcc:aarch64-linux-musl:uartx-linux-arm64:-O3 -flto=auto -Wl,--gc-sections -lm" \
		"riscv64-linux-gnu-gcc:riscv64-linux-musl:uartx-linux-riscv64:-O3 -flto=auto -Wl,--gc-sections -lm" \
		"x86_64-w64-mingw32-gcc:x86_64-windows-gnu:uartx-windows-amd64.exe:-O3 -flto=auto -Wl,--gc-sections -lm -lws2_32 -lsetupapi -lcfgmgr32" \
		":aarch64-windows-gnu:uartx-windows-arm64.exe:-lm -lws2_32 -lsetupapi -lcfgmgr32" \
		":x86_64-macos:uartx-darwin-amd64:-lm" \
		":aarch64-macos:uartx-darwin-arm64:-lm"; \
	do \
		IFS=: read -r native_cc zig_target out ldflags <<< "$$spec"; \
		if [ "$(USE_ZIG)" != "1" ] && [ -n "$$native_cc" ] && command -v "$$native_cc" >/dev/null 2>&1; then \
			echo "  [native] $$out ($$native_cc)"; \
			$(if $(CCACHE),$(CCACHE) ,)$$native_cc $(CFLAGS_REL) $(APP_SRCS) -o "$(DIST)/$$out" $(STATIC_FLAG) $$ldflags; \
		elif [ -n "$(ZIG)" ]; then \
			echo "  [zig]    $$out ($$zig_target)"; \
			$(ZIG) cc -target "$$zig_target" -std=c11 -Iinclude -O3 -DNDEBUG -fvisibility=hidden -ffunction-sections -fdata-sections $(APP_SRCS) -o "$(DIST)/$$out" -lm; \
		else \
			echo "  [skip]   $$out (no native compiler or zig)"; \
		fi; \
	done

clean:
	rm -rf build
