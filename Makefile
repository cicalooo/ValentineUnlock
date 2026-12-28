# make            -> build/ValentineUnlock.elf (needs PS5_PAYLOAD_SDK, clang, lld)
# make test       -> tests on this PC, no console needed
# make send PS5_HOST=192.168.x.x  -> load it through elfldr (port 9021)
B := build
PS5_HOST ?= ps5
PS5_PORT ?= 9021
LLVM_CC ?= clang
OBJCOPY ?= llvm-objcopy
NM ?= llvm-nm
SDKBIN := $(PS5_PAYLOAD_SDK)/bin

WARN := -Wall -Wextra -Werror
CFLAGS := $(WARN) -O2 -ffunction-sections -fdata-sections -Isrc -I$(B)
CXXFLAGS := -Wall -Wextra -std=c++20 -O2 -march=znver2 -ffunction-sections -fdata-sections \
  -DPS5 -DCOMMON_FPS_V121=1 -DCOMMON_FPS_DIAGNOSTIC_SYSCTL_ONLY=1 \
  -Ioverlay/include -Ioverlay -Ioverlay/shsrv -Isrc -I$(B)

C_SRC := main mem ptwalk sensors frames config menu patch gate script hz import_slots shellcore
CXX_SRC := glue shellui_injector shellui_hook_controller stable_shellui_injector remote_call \
  stable_sampler/proc_rw_v960
OBJS := $(C_SRC:%=$(B)/src/%.o) $(CXX_SRC:%=$(B)/overlay/%.o) \
  $(B)/overlay/stable_elfldr_bridge.o $(B)/overlay/shsrv/pt.o $(B)/renderer_blob.o

$(B)/ValentineUnlock.elf: $(OBJS)
	$(SDKBIN)/prospero-clang++ -Wl,--gc-sections -o $@ $^ -lkernel_sys -lSceLibcInternal \
	  -lSceSystemService -lSceNet -lSceUserService

$(B)/src/%.o: src/%.c $(wildcard src/*.h) $(B)/gate_blob.h $(B)/hz_blob.h $(B)/script_blob.h | sdk
	@mkdir -p $(@D)
	$(SDKBIN)/prospero-clang $(CFLAGS) -c -o $@ $<
$(B)/overlay/%.o: overlay/%.cpp src/menu_wire.h | sdk
	@mkdir -p $(@D)
	$(SDKBIN)/prospero-clang++ $(CXXFLAGS) -fPIE -c -o $@ $<
$(B)/overlay/%.o: overlay/%.c | sdk
	@mkdir -p $(@D)
	$(SDKBIN)/prospero-clang -O2 -Ioverlay/shsrv -c -o $@ $<

# the renderer is a separate ELF, loaded into SceShellUI; Mono and libScePad
# are already there, so its imports stay unresolved here
$(B)/renderer.elf: overlay/renderer/renderer.cpp overlay/renderer/entry.cpp \
    overlay/renderer/renderer.hpp src/menu_wire.h $(B)/panel_png.h | sdk
	$(SDKBIN)/prospero-clang++ $(CXXFLAGS) -fPIC -fvisibility=hidden -shared \
	  -Wl,--gc-sections -Wl,-Bsymbolic -Wl,-e,elf_main -Wl,-soname,libValentineUnlock_UI.so \
	  -Wl,-z,now -Wl,-z,undefs -Wl,--hash-style=sysv -o $@ \
	  overlay/renderer/renderer.cpp overlay/renderer/entry.cpp \
	  -lkernel_sys -lSceLibcInternal -lSceNet
$(B)/renderer_blob.cpp: $(B)/renderer.elf tools/gen.py
	python3 tools/gen.py elf $< $@
$(B)/renderer_blob.o: $(B)/renderer_blob.cpp
	$(SDKBIN)/prospero-clang++ $(CXXFLAGS) -fPIE -c -o $@ $<
$(B)/panel_png.h: tools/gen.py src/menu_wire.h
	@mkdir -p $(@D)
	python3 $< panel $@

# the code gate.c, hz.c and script.c put in the game
$(B)/%_blob.h: src/%_blob.c src/%_ctl.h src/blob.ld tools/gen.py
	@mkdir -p $(@D)
	$(LLVM_CC) -target x86_64-unknown-none-elf $(WARN) -Os -ffreestanding -fpic \
	  -fvisibility=hidden -fno-stack-protector -fno-builtin -mno-red-zone \
	  -mgeneral-regs-only -fno-jump-tables -fcf-protection=none -c -o $(B)/$*_blob.o $<
	ld.lld -T src/blob.ld -o $(B)/$*_blob.elf $(B)/$*_blob.o
	$(OBJCOPY) -O binary $(B)/$*_blob.elf $(B)/$*_blob.bin
	$(NM) $(B)/$*_blob.elf > $(B)/$*_blob.nm
	python3 tools/gen.py blob $* $(B)/$*_blob.bin $(B)/$*_blob.nm $@

$(B)/script_blob.h: src/trigger_data.h

test: $(B)/gate_blob.h $(B)/hz_blob.h $(B)/script_blob.h $(B)/panel_png.h
	cc $(WARN) -g -fsanitize=undefined -Itests/include -Isrc -I$(B) \
	  -DSHELLCORE_ELF='"$(B)/fake_shellcore.elf"' -o $(B)/tests tests/tests.c \
	  src/gate.c src/config.c src/menu.c src/frames.c src/hz.c src/import_slots.c src/shellcore.c
	$(B)/tests
	cc $(WARN) -g -pthread -Itests/include -Isrc -o $(B)/mem_test tests/mem_test.c
	$(B)/mem_test
	cc $(CFLAGS) -c -o $(B)/ui_menu.o src/menu.c
	cc $(CFLAGS) -c -o $(B)/ui_config.o src/config.c
	c++ -std=c++20 -g -w -fsanitize=address,undefined -Ioverlay/include -Ioverlay -Isrc -I$(B) \
	  -DPS5 -DCOMMON_FPS_V121=1 -o $(B)/ui_test tests/ui_test.cpp $(B)/ui_menu.o $(B)/ui_config.o
	ASAN_OPTIONS=detect_leaks=0 $(B)/ui_test

send: $(B)/ValentineUnlock.elf
	$(SDKBIN)/prospero-deploy -h $(PS5_HOST) -p $(PS5_PORT) $<

sdk:
	@test -n "$(PS5_PAYLOAD_SDK)" || { echo "set PS5_PAYLOAD_SDK"; exit 1; }
clean:
	rm -rf $(B)
.PHONY: test send sdk clean
