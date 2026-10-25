# Mozhi interpreter -- C implementation
#
# Targets:
#   make            build the `mozhi` binary (./build/mozhi)
#   make debug      build with sanitizers (ASan + UBSan)
#   make test       build and run unit, integration and hardening tests
#   make clean      remove build artifacts
#
# Requirements: gcc or clang, libsqlite3-dev, pthreads (built-in on glibc)

CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra -Wno-unused-parameter
LDLIBS  ?= -lm -lpthread -lsqlite3

SRC_DIR     := src
MOD_DIR     := src/modules
INC_DIR     := include
BUILD_DIR   := build

SRCS := $(wildcard $(SRC_DIR)/*.c) $(wildcard $(MOD_DIR)/*.c)
OBJS := $(patsubst %.c,$(BUILD_DIR)/%.o,$(SRCS))
DEPS := $(OBJS:.o=.d)

BIN := $(BUILD_DIR)/mozhi

CPPFLAGS += -I$(INC_DIR)
CFLAGS   += -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE

.PHONY: all debug test clean

all: $(BIN)

$(BIN): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDLIBS)

$(BUILD_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

debug: CFLAGS := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -Wall -Wextra -Wno-unused-parameter
debug: clean
debug: $(BIN)

test: $(BIN)
	$(BIN) ../tests/math.test.mz && $(BIN) ../tests/json.test.mz && $(BIN) ../tests/map.test.mz && $(BIN) ../tests/fs_sandbox.test.mz && $(BIN) ../tests/shadow.test.mz && bash ../tests/integration_test.sh && bash ../tests/hardening_test.sh

clean:
	rm -rf $(BUILD_DIR)

-include $(DEPS)
