# Mozhi interpreter -- C implementation
#
# Targets:
#   make            build the `mozhi` binary (./build/mozhi)
#   make debug      build with sanitizers (ASan + UBSan)
#   make test       build and run unit, integration and hardening tests
#   make clean      remove build artifacts
#
# Requirements: gcc or clang, libsqlite3-dev, pthreads (built-in on glibc)
# Optional:     libssl-dev (enables HTTPS: AI Diagnosis + https in http client)

CC      ?= gcc
CFLAGS  ?= -O2 -Wall -Wextra -Wno-unused-parameter
LDLIBS  ?= -lm -lpthread -lsqlite3

# Auto-detect OpenSSL: enables MZ_HAVE_OPENSSL (AI Diagnosis HTTPS).
# Build with MOZHI_NO_TLS=1 to force a no-TLS binary.
OPENSSL_LIBS := $(shell pkg-config --libs openssl 2>/dev/null)
ifeq ($(strip $(OPENSSL_LIBS)),)
  OPENSSL_CFLAGS :=
else ifneq ($(MOZHI_NO_TLS),1)
  CFLAGS  += -DMZ_HAVE_OPENSSL $(shell pkg-config --cflags openssl 2>/dev/null)
  LDLIBS  += $(OPENSSL_LIBS)
endif

SRC_DIR     := src
MOD_DIR     := src/modules
INC_DIR     := include
BUILD_DIR   := build
SHA_VENDOR  := vendor/sha-rfc6234

SRCS := $(wildcard $(SRC_DIR)/*.c) $(wildcard $(MOD_DIR)/*.c) \
	$(wildcard $(SHA_VENDOR)/*.c)
OBJS := $(patsubst %.c,$(BUILD_DIR)/%.o,$(SRCS))
DEPS := $(OBJS:.o=.d)

BIN := $(BUILD_DIR)/mozhi

CPPFLAGS += -I$(INC_DIR) -I$(SHA_VENDOR)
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
	python3 ../tests/pkg_resolve_test.py
	python3 ../tests/native_build_test.py
	$(BIN) ../tests/math.test.mz && $(BIN) ../tests/json.test.mz && $(BIN) ../tests/map.test.mz && $(BIN) ../tests/fs_sandbox.test.mz && $(BIN) ../tests/shadow.test.mz && $(BIN) ../tests/hash.test.mz && $(BIN) ../tests/closure.test.mz && $(BIN) ../tests/shortcircuit.test.mz && $(BIN) ../tests/retref.test.mz && bash ../tests/integration_test.sh && bash ../tests/hardening_test.sh && bash ../tests/lang_features_test.sh && bash ../tests/http_client_test.sh && bash ../tests/diagnostics_test.sh && bash ../tests/ai_test.sh && bash ../tests/mz_alias_test.sh && bash ../tests/pkg_test.sh && bash ../tests/app_test.sh && (test -d ../../mozhi-doc && python3 ../../mozhi-doc/scripts/gen_error_docs.py --check || echo "note: mozhi-doc not found, docs consistency check skipped")

clean:
	rm -rf $(BUILD_DIR)

-include $(DEPS)
