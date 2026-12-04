CC ?= cc
CPPFLAGS += -Iinclude
CFLAGS ?= -O3
WARN = -std=c17 -Wall -Wextra -Wpedantic -Werror
FREE = -ffreestanding -fno-builtin -fno-stack-protector
CORE = $(wildcard src/runtime/runtime.c src/arithmetic/*.c src/core/*.c)
BUILD = build

.PHONY: all test audit clean
all: $(BUILD)/occu-core.o

$(BUILD):
	mkdir -p $@

$(BUILD)/occu-core.o: $(CORE) src/runtime/compiler.c include/occu/occu.h include/occu/pack.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(FREE) -nostdlib -static -r $(CORE) src/runtime/compiler.c -o $@

$(BUILD)/test: tests/test.c $(CORE) include/occu/occu.h include/occu/pack.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) -fno-builtin $(CORE) tests/test.c -o $@

test: $(BUILD)/test
	./$(BUILD)/test

audit: $(BUILD)/occu-core.o
	test -z "$$(nm -u $<)"

clean:
	rm -rf $(BUILD)

.PHONY: freestanding portable release debug native sanitize benchmark
all: $(BUILD)/occu
freestanding: $(BUILD)/occu-core.o
portable: freestanding
release: all

$(BUILD)/occu: $(BUILD)/occu-core.o src/platform/linux.c src/frontend/cli.c src/frontend/pack_cli.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(FREE) -nostdlib -static src/platform/linux.c src/frontend/cli.c src/frontend/pack_cli.c $< -o $@

debug:
	$(MAKE) BUILD=build/debug CFLAGS='-O0 -g' all test audit
native:
	$(MAKE) BUILD=build/native CFLAGS='-O3 -march=native' all test audit
sanitize:
	$(MAKE) BUILD=build/sanitize CFLAGS='-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer' test
benchmark: $(BUILD)/occu
	$(BUILD)/occu --benchmark

WASM_CC ?= clang
.PHONY: wasm ncurses
wasm: | $(BUILD)
	$(WASM_CC) --target=wasm32 $(CPPFLAGS) $(CFLAGS) $(WARN) $(FREE) -nostdlib -Wl,--no-entry -Wl,--export=__heap_base -Wl,--export-memory $(CORE) src/runtime/compiler.c src/platform/wasm.c src/frontend/cli.c src/frontend/pack_cli.c -o $(BUILD)/occu.wasm
ncurses:
	cmake -S . -B $(BUILD)/ncurses -DOCCU_NCURSES=ON -DOCCU_CLI=OFF
	cmake --build $(BUILD)/ncurses --target occu_tui

.PHONY: differential audit-native lto
differential: $(BUILD)/occu
	python3 tests/differential.py $(BUILD)/occu
audit-native: $(BUILD)/occu
	nm -u $(BUILD)/occu > $(BUILD)/undefined-native.txt
	test ! -s $(BUILD)/undefined-native.txt
	readelf -l $(BUILD)/occu > $(BUILD)/program-headers.txt
	! grep -q 'INTERP' $(BUILD)/program-headers.txt
	readelf -d $(BUILD)/occu > $(BUILD)/dynamic-section.txt
	! grep -q 'NEEDED' $(BUILD)/dynamic-section.txt
lto:
	$(MAKE) BUILD=build/lto CFLAGS='-O3 -flto' all test audit audit-native

.PHONY: pack-generator test-packs
pack-generator: $(BUILD)/occu-pack
$(BUILD)/occu-pack: $(BUILD)/occu-core.o src/platform/linux.c src/frontend/cli.c src/frontend/pack_cli.c
	$(CC) $(CPPFLAGS) $(CFLAGS) $(WARN) $(FREE) -DOCCU_PACK_GENERATOR -nostdlib -static src/platform/linux.c src/frontend/cli.c src/frontend/pack_cli.c $< -o $@
test-packs: $(BUILD)/occu
	python3 tests/packs.py $(BUILD)/occu
