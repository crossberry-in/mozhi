# Mozhi interpreter -- C++17 implementation; vendored libraries remain C
#
# Targets:
#   make            build the `mozhi` binary (./build/mozhi)
#   make debug      build with sanitizers (ASan + UBSan)
#   make test       build and run unit, integration and hardening tests
#   make clean      remove build artifacts
#
# Requirements: a C++17 compiler and a C compiler, libsqlite3-dev, pthreads (built-in on glibc)
# TLS:          lazy-loaded at runtime (mz_tls.h) - no libssl-dev needed to build

CC      ?= gcc
CXX     ?= g++
CXXFLAGS ?= -std=c++17
CFLAGS  ?= -O3 -Wall -Wextra -Wno-unused-parameter
LDLIBS  ?= -lm -lpthread -lsqlite3 -ldl

# TLS: HTTPS code paths are compiled when MZ_HAVE_OPENSSL is defined.
# v3.20.0 performance: libssl/libcrypto are NO LONGER linked directly.
# src/mz_tls.cpp dlopen()s them on the first HTTPS request (mz_tls.h), so
# ordinary CLI startup no longer pays the loader + init cost of both
# libraries (measured: ~2.3 ms -> ~1.1 ms per invocation). No OpenSSL dev
# packages are required to build; HTTPS degrades to the documented
# no-TLS error at runtime when the shared libraries are absent.
# Build with MOZHI_NO_TLS=1 to force a no-TLS binary.
ifneq ($(MOZHI_NO_TLS),1)
  CFLAGS  += -DMZ_HAVE_OPENSSL
endif

SRC_DIR     := src
MOD_DIR     := src/modules
INC_DIR     := include
BUILD_DIR   := build
SHA_VENDOR  := vendor/sha-rfc6234

SRCS := $(wildcard $(SRC_DIR)/*.cpp) $(wildcard $(MOD_DIR)/*.cpp)
C_SRCS := $(wildcard $(SHA_VENDOR)/*.c) $(wildcard $(SRC_DIR)/*.c)
OBJS := $(patsubst %.cpp,$(BUILD_DIR)/%.o,$(SRCS)) $(patsubst %.c,$(BUILD_DIR)/%.o,$(C_SRCS))
DEPS := $(OBJS:.o=.d)

.DEFAULT_GOAL := all

# Assembly hot-op primitives (native/fast_ops.S: x86_64/AArch64 Linux only;
# macOS and Windows compile the C fallbacks in include/fast_ops.h).
# MZ_NO_ASM_OPS=1 forces the C fallbacks everywhere (used by the asm test
# to compare backends).
UNAME_S := $(shell uname -s)
UNAME_M := $(shell uname -m)
ifeq ($(MZ_NO_ASM_OPS),1)
  ASM_OPS :=
  # The header picks the asm declarations unless MZ_NO_ASM_OPS is visible
  # to the compiler; without this the fallback link fails on undefined
  # fast_int_* symbols.
  override CPPFLAGS += -DMZ_NO_ASM_OPS
else ifneq (,$(filter Linux,$(UNAME_S)))
  ifneq (,$(filter x86_64 aarch64,$(UNAME_M)))
    ASM_OPS := $(BUILD_DIR)/native/fast_ops.o
  endif
endif
# Cross-compile veto: uname describes the HOST, not the target. When CC
# targets macOS or Windows the ELF-only fast_ops.S must not be assembled;
# include/fast_ops.h falls back to the C implementations only when it sees
# MZ_NO_ASM_OPS, so define it here or the link fails on fast_int_*.
ifneq (,$(findstring -macos,$(CC))$(findstring -windows,$(CC)))
  ASM_OPS :=
  override CPPFLAGS += -DMZ_NO_ASM_OPS
endif
ASM_OPS_SRC := $(if $(ASM_OPS),native/fast_ops.S,)
OBJS += $(ASM_OPS)

$(BUILD_DIR)/native/fast_ops.o: native/fast_ops.S include/fast_ops.h
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) -c $< -o $@

BIN := $(BUILD_DIR)/mozhi

# One public executable: link the internal compiler, never search PATH for a
# second Mozhi command. MOZHI_NATIVE=0 explicitly builds a source-only runtime.
MOZHI_NATIVE ?= 1
RUSTC ?= rustc
RUSTFLAGS ?= -O
RUST_TARGET_FLAGS ?=
NATIVE_LIB := $(BUILD_DIR)/libmozhi_compiler.a
ifeq ($(MOZHI_NATIVE),1)
override CPPFLAGS += -DMZ_EMBEDDED_NATIVE
NATIVE_DEPS := $(NATIVE_LIB)
# Rust std's system dependencies on Linux; Darwin uses libSystem instead.
NATIVE_LDLIBS ?= $(if $(filter Linux,$(shell uname -s)),-ldl -lrt -lutil,)
endif

# Keep includes when native mode marks CPPFLAGS as override above. Without the
# matching override GNU make silently drops this append on clean native builds.
override CPPFLAGS += -I$(INC_DIR) -I$(SHA_VENDOR)
override CPPFLAGS += -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE

.PHONY: all debug test test-native-integers clean

all: $(BIN)

$(BIN): $(OBJS) $(NATIVE_DEPS)
	$(CXX) $(CXXFLAGS) $(CFLAGS) -o $@ $(OBJS) $(NATIVE_DEPS) $(LDLIBS) $(if $(NATIVE_DEPS),$(NATIVE_LDLIBS),)

$(NATIVE_LIB): $(wildcard ../mozhi-fast/src/*.rs) $(wildcard ../mozhi-fast/src/native_build/*.rs)
	@mkdir -p $(dir $@)
	$(RUSTC) --edition=2021 --crate-name mozhi_compiler --crate-type staticlib $(RUSTFLAGS) $(RUST_TARGET_FLAGS) ../mozhi-fast/src/embedded.rs -o $@

$(BUILD_DIR)/%.o: %.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(BUILD_DIR)/%.o: %.c
	@mkdir -p $(dir $@)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

debug: CFLAGS := -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -Wall -Wextra -Wno-unused-parameter
debug: clean
debug: $(BIN)

# Contributor-only emitters are test tools, never installed public commands.
$(BUILD_DIR)/native-emit: ../benchmarks/native/emit.rs $(wildcard ../mozhi-fast/src/*.rs) $(wildcard ../mozhi-fast/src/native_build/*.rs)
	@mkdir -p $(dir $@)
	$(RUSTC) --edition=2021 -O $< -o $@

$(BUILD_DIR)/native-emit-before: ../benchmarks/native/emit.rs ../benchmarks/native/baseline_native_build.rs $(wildcard ../mozhi-fast/src/*.rs)
	@mkdir -p $(dir $@)
	$(RUSTC) --edition=2021 -O --cfg mozhi_baseline $< -o $@

test-native-integers: $(BIN) $(BUILD_DIR)/native-emit $(BUILD_DIR)/native-emit-before
	MOZHI_BIN="$(abspath $(BIN))" MOZHI_NATIVE_EMITTER="$(abspath $(BUILD_DIR)/native-emit)" MOZHI_NATIVE_BASELINE_EMITTER="$(abspath $(BUILD_DIR)/native-emit-before)" python3 ../tests/native_integer_test.py

# v3.13 speed regression suite: verified mz-vs-python3 workloads with
# relative + absolute regression guards (tests/speed_regression_test.py).
test-speed: $(BIN)
	MOZHI_BIN="$(abspath $(BIN))" python3 ../tests/speed_regression_test.py

# Executes the arch backend harness (assembly on x86_64/aarch64 Linux,
# C fallbacks elsewhere); CI arm64 runners run the real aarch64 .S here.
test-fastops: $(BIN)
	@mkdir -p $(BUILD_DIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -I$(INC_DIR) ../bench/fast_ops_harness.c $(ASM_OPS_SRC) -o $(BUILD_DIR)/fast_ops_harness
	$(BUILD_DIR)/fast_ops_harness

test: $(BIN) test-native-integers test-speed test-fastops
	python3 ../tests/asm_ops_test.py
	python3 ../tests/unified_build_test.py
	python3 ../tests/pkg_resolve_test.py
	MOZHI_BIN="$(abspath $(BIN))" python3 ../tests/native_mz_backend_test.py
	python3 ../tests/native_build_test.py
	MOZHI_BIN="$(abspath $(BIN))" python3 ../tests/live_dev_test.py
	$(BIN) ../tests/math.test.mz && $(BIN) ../tests/json.test.mz && $(BIN) ../tests/map.test.mz && $(BIN) ../tests/fs_sandbox.test.mz && $(BIN) ../tests/shadow.test.mz && $(BIN) ../tests/hash.test.mz && $(BIN) ../tests/closure.test.mz && $(BIN) ../tests/shortcircuit.test.mz && $(BIN) ../tests/retref.test.mz && bash ../tests/integration_test.sh && bash ../tests/hardening_test.sh && bash ../tests/lang_features_test.sh && bash ../tests/http_client_test.sh && bash ../tests/diagnostics_test.sh && bash ../tests/ai_test.sh && bash ../tests/mz_alias_test.sh && bash ../tests/pkg_test.sh && bash ../tests/pkg_native_test.sh && bash ../tests/pkg_fast_test.sh && bash ../tests/app_test.sh && bash ../tests/py_frontend_test.sh && $(BIN) ../tests/py_import.test.mz && bash ../tests/import_mzx_test.sh && bash ../tests/mzx_module_test.sh && (test -d ../../mozhi-doc && python3 ../../mozhi-doc/scripts/gen_error_docs.py --check || echo "note: mozhi-doc not found, docs consistency check skipped")

clean:
	rm -rf $(BUILD_DIR)

-include $(DEPS)
