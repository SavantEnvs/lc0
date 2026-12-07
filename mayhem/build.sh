#!/usr/bin/env bash
#
# mayhem/build.sh — build this repo's fuzz harness(es). EDIT per repo.
#
# Runs inside the commit image (mayhem/Dockerfile) as `mayhem` in /mayhem. The base image
# (ghcr.io/savantenvs/base) already exports the build contract — use these, don't redefine:
#   CC, CXX             stock clang / clang++
#   LIB_FUZZING_ENGINE  -fsanitize=fuzzer   (link into each harness that has a LLVMFuzzer entry)
#   SANITIZER_FLAGS     -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer
#                       (ASan + UBSan, both set to HALT — so Mayhem catches memory AND UB defects)
#   DEBUG_FLAGS         -g -gdwarf-3   (DWARF debug info — always on for fuzz/standalone builds,
#                       independent of the sanitizer off-switch; DWARF version must be < 4)
#   RUST_DEBUG_FLAGS    -C debuginfo=2 -C force-frame-pointers=yes -C llvm-args=-gdwarf-3
#                       (thread through RUSTFLAGS on every cargo-fuzz build)
#   GO_DEBUG_FLAGS      -gcflags=all=-N -l
#                       (thread through go build / go-fuzz-build so the linked ELF keeps symbols)
#   SRC                 /mayhem (the repo source)
#
# Contract: build EVERYTHING here — one runnable binary per fuzz harness, AND the project's test
# suite (so mayhem/test.sh only has to RUN it, never compile). Keep it ADDITIVE (build upstream as
# upstream documents; don't edit upstream files). IMPORTANT: build the PROJECT ITSELF with
# $SANITIZER_FLAGS and $DEBUG_FLAGS (not just the harness) so the fuzzed code is instrumented
# AND carries DWARF < 4 symbols — otherwise ASan/UBSan only see the harness, not the library
# you're trying to find bugs in, and backtraces won't resolve project source lines. Build the TEST
# suite with the project's NORMAL flags (a clean, independent build) so test.sh stays an honest
# functional oracle and won't false-fail on benign UB. Leave the test binary/runner where test.sh
# expects it.
set -euo pipefail

# clang rejects SOURCE_DATE_EPOCH='' (empty) — it must be unset or a valid integer.
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH

# Build knobs come from the ENVIRONMENT (overridable), with sane defaults — no if-statements,
# just parameter-expansion fallbacks. Default sanitizers are the base's ASan+UBSan (halting); override
# per build via the Dockerfile's `--build-arg SANITIZER_FLAGS="..."`.
# NB: SANITIZER_FLAGS uses `=` (no colon) on purpose — `=` only fills when the var is UNSET, so an
# explicit EMPTY value (`--build-arg SANITIZER_FLAGS=`) is honored and builds with NO sanitizers
# (useful when you want the program's natural crash / full backtrace, not an ASan report). The other
# knobs use `:=` (default on empty too). MAYHEM_JOBS sets build parallelism (falls back to nproc).
: "${SANITIZER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer}"
# DEBUG_FLAGS carries DWARF debug info INDEPENDENTLY of the sanitizer off-switch (so an empty
# SANITIZER_FLAGS still yields DWARF symbols). DWARF MUST be < 4 (Mayhem triage can't read >=4); clang-19's
# plain `-g` emits DWARF-5, so `-gdwarf-3` is explicit. Apply $DEBUG_FLAGS to the fuzz/harness/standalone
# builds (NOT the test/oracle build). Rust/Go carry the same intent via their language flags below.
: "${DEBUG_FLAGS:=-g -gdwarf-3}"
: "${RUST_DEBUG_FLAGS:=-C debuginfo=2 -C force-frame-pointers=yes -C llvm-args=-gdwarf-3}"
: "${GO_DEBUG_FLAGS:=-gcflags=all=-N -l}"
: "${CC:=clang}" ; : "${CXX:=clang++}" ; : "${LIB_FUZZING_ENGINE:=-fsanitize=fuzzer}"
: "${MAYHEM_JOBS:=$(nproc)}"
# COVERAGE_FLAGS: empty by default → no effect on the normal oracle build. Set it via the Dockerfile's
# `--build-arg COVERAGE_FLAGS="-fprofile-instr-generate -fcoverage-mapping"` to instrument the TEST
# build for source-coverage measurement (how much of the project the test suite actually exercises —
# a quality signal for the oracle; complements the anti-reward-hack sabotage check). APPEND it to the
# test build's compile+link flags in step 3 (NOT the fuzz build); after `test.sh` runs, merge with
# `llvm-profdata` and report with `llvm-cov`. Empty value is honored (`=`, not `:=`).
: "${COVERAGE_FLAGS=}"
export SANITIZER_FLAGS DEBUG_FLAGS RUST_DEBUG_FLAGS GO_DEBUG_FLAGS CC CXX LIB_FUZZING_ENGINE MAYHEM_JOBS COVERAGE_FLAGS

cd "$SRC"

HARNESSES="fuzz_uci fuzz_weights fuzz_pgn fuzz_trainingdata fuzz_syzygy fuzz_config fuzz_onnx2leela fuzz_leela2onnx fuzz_onnx2hlo"
# Coverage instrumentation for the project objects; the libFuzzer runtime is linked only into
# the harness binaries. Keep it when sanitizers are switched off so the objects still link.
FUZZ_NOLINK="${LIB_FUZZING_ENGINE/-fsanitize=fuzzer/-fsanitize=fuzzer-no-link}"
# lc0's own meson options: no NN backends (GPU/BLAS SDKs are not in the image; the built-in
# trivial/random backends remain), system abseil/zlib/gtest instead of downloading wraps
# (wrap_mode=nofallback keeps the configure offline), asserts ON (no b_ndebug), and no LTO
# (upstream defaults b_lto=true, which leaves bitcode objects the harness link cannot reuse).
MESON_OPTS=(-Dbuild_backends=false -Drescorer=false -Dnative_arch=false -Dwrap_mode=nofallback
            -Db_ndebug=false -Db_lto=false -Dpython_bindings=false)

# 1) Sanitized, coverage-instrumented project build (all lc0 objects). Configure once; a re-run
#    reuses the configured dir (idempotent) and ninja rebuilds only what changed.
FUZZ_DIR="$SRC/mayhem/build-fuzz"
if [ ! -f "$FUZZ_DIR/build.ninja" ]; then
  CXXFLAGS="-O1 $SANITIZER_FLAGS $DEBUG_FLAGS $FUZZ_NOLINK" CFLAGS="-O1 $SANITIZER_FLAGS $DEBUG_FLAGS $FUZZ_NOLINK" \
    meson setup "$FUZZ_DIR" "$SRC" --buildtype=plain "${MESON_OPTS[@]}" -Dlc0=true -Dgtest=false
fi
mapfile -t OBJ_TARGETS < <(ninja -C "$FUZZ_DIR" -t targets all | sed -n 's#^\(lc0\.p/[^:]*\.o\): .*#\1#p')
ninja -C "$FUZZ_DIR" -j"$MAYHEM_JOBS" "${OBJ_TARGETS[@]}"
# UBSan relaxation, syzygy.cc ONLY: -fno-sanitize=alignment. The Syzygy format stores 32-bit fields
# at unaligned offsets and read_le_u32/read_le_u16 dereference them as uint32_t*/uint16_t*, so every
# real DTZ table aborts in setup_pairs (syzygy.cc:741) and nothing past the header is fuzzed. Benign
# on x86; ASan and every other UBSan check stay halting. Recompiled with ninja's own command for that
# object plus the flag (on every run, so a ninja rebuild of syzygy.cc can't drop it).
SYZ_OBJ=lc0.p/src_syzygy_syzygy.cc.o
SYZ_CMD=$(ninja -C "$FUZZ_DIR" -t commands "$SYZ_OBJ" | tail -n 1)
(cd "$FUZZ_DIR" && eval "$SYZ_CMD -fno-sanitize=alignment")
OBJS=()
for o in "${OBJ_TARGETS[@]}"; do
  case "$o" in *src_main.cc.o) ;; *) OBJS+=("$FUZZ_DIR/$o") ;; esac
done
INC=(-I"$SRC/src" -I"$SRC/third_party" -I"$FUZZ_DIR" -I"$FUZZ_DIR/lc0.p")
LIBS=($(pkg-config --libs absl_flat_hash_map) -lz -lpthread)

# 2) Harnesses: libFuzzer binary + run-once standalone reproducer each.
$CC $SANITIZER_FLAGS $DEBUG_FLAGS -c "$STANDALONE_FUZZ_MAIN" -o "$FUZZ_DIR/standalone_main.o"
$CXX $SANITIZER_FLAGS $DEBUG_FLAGS -c "$SRC/mayhem/lsan_off.cc" -o "$FUZZ_DIR/lsan_off.o"
for h in $HARNESSES; do
  $CXX -std=c++20 -O1 $SANITIZER_FLAGS $DEBUG_FLAGS $FUZZ_NOLINK "${INC[@]}" \
    -c "$SRC/mayhem/harnesses/$h.cc" -o "$FUZZ_DIR/$h.o"
  $CXX $SANITIZER_FLAGS $DEBUG_FLAGS $LIB_FUZZING_ENGINE "$FUZZ_DIR/$h.o" "${OBJS[@]}" \
    "$FUZZ_DIR/lsan_off.o" "${LIBS[@]}" -o "$SRC/$h"
  $CXX $SANITIZER_FLAGS $DEBUG_FLAGS $FUZZ_NOLINK "$FUZZ_DIR/$h.o" "$FUZZ_DIR/standalone_main.o" "${OBJS[@]}" \
    "$FUZZ_DIR/lsan_off.o" "${LIBS[@]}" -o "$SRC/$h-standalone"
done

# 3) Upstream's gtest suite with the project's NORMAL flags (separate build dir); test.sh runs it.
TEST_DIR="$SRC/mayhem/build-test"
if [ ! -f "$TEST_DIR/build.ninja" ]; then
  env -u CFLAGS -u CXXFLAGS -u LDFLAGS CXXFLAGS="$COVERAGE_FLAGS" LDFLAGS="$COVERAGE_FLAGS" \
    meson setup "$TEST_DIR" "$SRC" --buildtype=debugoptimized "${MESON_OPTS[@]}" -Dlc0=false -Dgtest=true
fi
# Every gtest executable upstream's meson.build defines, except syzygy_test: its cases return early
# when no tablebase files are present (syzygy_test.cc:97-100) and lc0 ships none, so it asserts nothing.
ninja -C "$TEST_DIR" -j"$MAYHEM_JOBS" chessboard_test position_test optionsparser_test hashcat_test \
  fp16_test encoder_test network_demux_test engine_test
