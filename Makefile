# Hydrogen (H) compiler — build with GNU make and a C++20 compiler.
CXX ?= g++
CXXFLAGS ?= -std=gnu++20 -O2 -Wall -Wextra -Wno-unused-parameter -fwrapv
LDFLAGS ?=

BUILD_DIR := build
BIN := $(BUILD_DIR)/hydrogen
SRCS := src/lexer.cpp src/parser.cpp src/types.cpp src/sema.cpp src/common.cpp \
	src/manifest.cpp src/settings.cpp src/arm64.cpp src/native_runtime.cpp src/native_rt_str.cpp \
	src/native_rt_float.cpp src/native_rt_map.cpp src/native_rt_io.cpp src/native_rt_json.cpp src/native_rt_net.cpp src/native_rt_math.cpp src/native_rt_thread.cpp src/native_codegen.cpp src/fmt.cpp \
	src/native_ffi.cpp src/native_rt_ffi.cpp \
	src/x64.cpp src/x64_win.cpp src/x64_runtime.cpp src/x64_codegen.cpp src/pe64.cpp \
	src/lsp.cpp src/main.cpp
OBJS := $(patsubst src/%.cpp,$(BUILD_DIR)/obj/%.o,$(SRCS))
HEADERS := $(wildcard src/*.hpp)

.PHONY: all clean test test-sanitize test-x64 test-x64-audit test-x64-math test-large-frame test-pe64 fuzz fuzz-campaign examples bench install

all: $(BIN)

$(BUILD_DIR)/obj/%.o: src/%.cpp $(HEADERS) | $(BUILD_DIR)/obj
	$(CXX) $(CXXFLAGS) -Isrc -c $< -o $@

$(BIN): $(OBJS) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) $(OBJS) -o $@ $(LDFLAGS)

$(BUILD_DIR)/obj:
	mkdir -p $@

$(BUILD_DIR):
	mkdir -p $@

clean:
	rm -rf $(BUILD_DIR) .hydrogen

test: $(BIN)
	python3 tests/run_tests.py

test-sanitize:
	bash tests/run_sanitizers.sh

fuzz:
	python3 tests/fuzz_smoke.py

fuzz-campaign:
	python3 tests/fuzz_campaign.py

test-x64: $(BIN)
	python3 tests/x64/run_x64_tests.py

test-x64-audit: $(BIN)
	python3 tests/x64_corpus_audit.py

test-large-frame: $(BIN)
	python3 tests/x64_large_frame_diff.py

test-x64-math:
	mkdir -p build
	g++ -std=gnu++20 -O1 -Isrc tests/tools/x64_math_test.cpp src/x64_runtime.cpp src/x64.cpp src/native_rt_math.cpp src/native_runtime.cpp src/arm64.cpp -o build/x64_math_test -lm
	./build/x64_math_test

test-pe64:
	mkdir -p build
	g++ -std=gnu++20 -O2 -Wall -Wextra -Isrc tests/tools/pe64_selftest.cpp src/pe64.cpp -o build/pe64_selftest
	./build/pe64_selftest
	python3 tests/tools/pe64_selftest.py

examples: $(BIN)
	@for f in examples/*.hydro; do \
		case "$$f" in *http_server.hydro|*http_client.hydro) continue;; esac; \
		echo "== $$f =="; \
		case "$$f" in *snake.hydro) $(BIN) run "$$f" --include stdlib/gfx/x11_min.h --include stdlib/gfx/alsa_min.h --link X11 --link asound -- --frames 120 || exit 1;; \
		*) $(BIN) run "$$f" || exit 1;; esac; \
	done

bench: $(BIN)
	python3 benchmarks/run_bench.py

install: $(BIN)
	install -d $(DESTDIR)/usr/local/bin
	install -m 755 $(BIN) $(DESTDIR)/usr/local/bin/hydrogen

# DWARF debug-info selftest (-g/--debug on the static AArch64 ELF target):
# builds tests/tools/dwarf_fixture.hydro with and without -g, checks the ELF
# sections/symbols, parses .debug_info/.debug_line, and (when installed)
# cross-checks with readelf and gdb. Does not change the run_tests count.
test-dwarf: $(BIN)
	python3 tests/tools/dwarf_selftest.py
