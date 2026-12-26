CC ?= gcc
ifeq ($(shell command -v $(CC) 2>/dev/null),)
$(error C compiler '$(CC)' not found. Install gcc or clang.)
endif

UNAME_S := $(shell uname -s 2>/dev/null || echo Unknown)
IS_CLANG := $(shell $(CC) --version 2>/dev/null | grep -qi clang && echo 1 || echo 0)

CCACHE  ?= $(shell command -v ccache 2>/dev/null)
ZIG     ?= $(shell command -v zig 2>/dev/null)
USE_ZIG ?= 0
STATIC  ?= 0
DIST    := build/dist

ifdef CCACHE
CC_WRAP := $(CCACHE) $(CC)
else
CC_WRAP := $(CC)
endif

ifeq ($(IS_CLANG),1)
LTO_FLAG := -flto
else
LTO_FLAG := -flto=auto
endif

ifeq ($(UNAME_S),Darwin)
GC_LDFLAGS   := -Wl,-dead_strip
OS_LIBS      := -lm
STATIC_FLAG  :=
else ifneq (,$(findstring MINGW,$(UNAME_S))$(findstring MSYS,$(UNAME_S))$(findstring CYGWIN,$(UNAME_S)))
GC_LDFLAGS   := -Wl,--gc-sections
OS_LIBS      := -lm -lws2_32 -lsetupapi -lcfgmgr32
STATIC_FLAG  := $(if $(filter 1,$(STATIC)),-static,)
else
GC_LDFLAGS   := -Wl,--gc-sections
OS_LIBS      := -lm
STATIC_FLAG  := $(if $(filter 1,$(STATIC)),-static,)
endif

TARGET      := build/uartx
DEBUG_BIN   := build/uartx-debug
TEST_BIN    := build/test_core
BENCH_BIN   := build/bench_uartx
PGO_DIR     := build/pgo-data
OBJ_REL_DIR := build/obj/rel
OBJ_DBG_DIR := build/obj/dbg

PREFIX      ?= /usr/local
BINDIR      := $(PREFIX)/bin

CFLAGS_BASE := -std=c11 -Iinclude -Wall -Wextra -Werror -Wpedantic -Wshadow -Wconversion -Wno-sign-conversion
CFLAGS_REL  := $(CFLAGS_BASE) -O3 $(LTO_FLAG) -DNDEBUG -fvisibility=hidden -ffunction-sections -fdata-sections $(EXTRA_CFLAGS)
LDFLAGS_REL := -O3 $(LTO_FLAG) $(GC_LDFLAGS) $(STATIC_FLAG) $(EXTRA_LDFLAGS) $(OS_LIBS)
CFLAGS_DBG  := $(CFLAGS_BASE) -O0 -g3 -fsanitize=address,undefined -fno-omit-frame-pointer $(EXTRA_CFLAGS)
LDFLAGS_DBG := -fsanitize=address,undefined $(EXTRA_LDFLAGS) $(OS_LIBS)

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

APP_SRCS     := $(LIB_SRCS) src/main.c
APP_REL_OBJS := $(patsubst src/%.c,$(OBJ_REL_DIR)/%.o,$(APP_SRCS))
APP_DBG_OBJS := $(patsubst src/%.c,$(OBJ_DBG_DIR)/%.o,$(APP_SRCS))
LIB_REL_OBJS := $(patsubst src/%.c,$(OBJ_REL_DIR)/%.o,$(LIB_SRCS))
LIB_DBG_OBJS := $(patsubst src/%.c,$(OBJ_DBG_DIR)/%.o,$(LIB_SRCS))

.PHONY: all run debug release kill download install uninstall test clean audit bench pgo cross

all: release

build:
	@mkdir -p build

$(OBJ_REL_DIR)/%.o: src/%.c
	@mkdir -p $(OBJ_REL_DIR)
	$(CC_WRAP) $(CFLAGS_REL) -c $< -o $@

$(OBJ_DBG_DIR)/%.o: src/%.c
	@mkdir -p $(OBJ_DBG_DIR)
	$(CC_WRAP) $(CFLAGS_DBG) -c $< -o $@

release: $(APP_REL_OBJS)
	$(CC) $(APP_REL_OBJS) -o $(TARGET) $(LDFLAGS_REL)

debug: $(APP_DBG_OBJS)
	$(CC) $(APP_DBG_OBJS) -o $(DEBUG_BIN) $(LDFLAGS_DBG)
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

test: build release $(LIB_DBG_OBJS)
	$(CC_WRAP) $(CFLAGS_DBG) -c tests/test_core.c -o $(OBJ_DBG_DIR)/test_core.o
	$(CC) $(LIB_DBG_OBJS) $(OBJ_DBG_DIR)/test_core.o -o $(TEST_BIN) $(LDFLAGS_DBG)
	./$(TEST_BIN)
	python3 tests/test_e2e.py ./$(TARGET)

bench: build release $(LIB_REL_OBJS)
	$(CC_WRAP) $(CFLAGS_REL) -c bench/bench_uartx.c -o $(OBJ_REL_DIR)/bench_uartx.o
	$(CC) $(LIB_REL_OBJS) $(OBJ_REL_DIR)/bench_uartx.o -o $(BENCH_BIN) $(LDFLAGS_REL)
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
	@echo "Cross-compiling uartx into $(DIST) (USE_ZIG=$(USE_ZIG), STATIC=$(STATIC), CCACHE=$(if $(CCACHE),yes,no))"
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
			objdir="build/obj-cross/$$out"; \
			mkdir -p "$$objdir"; \
			objs=""; \
			for src in $(APP_SRCS); do \
				obj="$$objdir/$$(basename "$$src" .c).o"; \
				$(if $(CCACHE),$(CCACHE) ,)$$native_cc $(CFLAGS_BASE) -O3 -flto=auto -DNDEBUG -fvisibility=hidden -ffunction-sections -fdata-sections -c "$$src" -o "$$obj" || exit 1; \
				objs="$$objs $$obj"; \
			done; \
			$$native_cc $$objs -o "$(DIST)/$$out" $(STATIC_FLAG) $$ldflags || exit 1; \
		elif [ -n "$(ZIG)" ]; then \
			echo "  [zig]    $$out ($$zig_target)"; \
			$(ZIG) cc -target "$$zig_target" -std=c11 -Iinclude -O3 -DNDEBUG -fvisibility=hidden -ffunction-sections -fdata-sections $(APP_SRCS) -o "$(DIST)/$$out" -lm || exit 1; \
		else \
			echo "  [skip]   $$out (no native compiler or zig)"; \
		fi; \
	done

clean:
	rm -rf build
