# steam-nvtfp: GPU-only GLX_EXT_texture_from_pixmap emulation for Steam on NVIDIA + Xwayland.
# Everything installs into the user's home. Nothing here needs root.

PREFIX  ?= $(HOME)/.local
LIBDIR  ?= $(PREFIX)/lib
BINDIR  ?= $(PREFIX)/bin
UNITDIR ?= $(HOME)/.config/systemd/user/steam-launcher.service.d

CC      ?= gcc
CFLAGS  ?= -O2 -Wall
BUILD   := build

SHIM    := $(BUILD)/steamwebhelper-nv-tfp-vk.so
HELPER  := $(BUILD)/nvtfp-helper
HARNESS := $(BUILD)/test/steamwebhelper
BENCH   := $(BUILD)/bench/steamwebhelper

.PHONY: all install uninstall test test-games bench clean

all: $(SHIM) $(HELPER)

$(SHIM): src/steamwebhelper-nv-tfp-vk.c src/nvtfp-proto.h | $(BUILD)
	$(CC) $(CFLAGS) -shared -fPIC $< -ldl -lpthread -o $@

$(HELPER): src/nvtfp-helper.c src/nvtfp-proto.h | $(BUILD)
	$(CC) $(CFLAGS) $< -o $@ -lEGL -lGL -lvulkan

$(BUILD) $(BUILD)/test $(BUILD)/bench:
	mkdir -p $@

# The test binary must be named "steamwebhelper": the shim only activates in a
# process with that name and no --type= argument. Needs a running X server
# (Xwayland) on an NVIDIA GPU.
$(HARNESS): tests/test-harness.c | $(BUILD)/test
	$(CC) $(CFLAGS) $< -o $@ -lX11 -lGL

$(BENCH): tests/bench.c | $(BUILD)/bench
	$(CC) $(CFLAGS) $< -o $@ -lX11 -lGL

test: all $(HARNESS)
	cd $(BUILD)/test && NVTFP_STATS=1 NVTFP_NO_CPU=1 NVTFP_HELPER=$(abspath $(HELPER)) \
		LD_PRELOAD=$(abspath $(SHIM)) ./steamwebhelper

# Checks that games are not affected by the shim. No GPU or X server needed.
PROBE := $(BUILD)/test/libprobe-next.so
GAMES := $(BUILD)/test/test-games

$(PROBE): tests/probe-next.c | $(BUILD)/test
	$(CC) $(CFLAGS) -shared -fPIC $< -ldl -o $@

$(GAMES): tests/test-games.c | $(BUILD)/test
	$(CC) $(CFLAGS) $< -o $@

test-games: $(SHIM) $(PROBE) $(GAMES)
	LD_PRELOAD="$(abspath $(SHIM)):$(abspath $(PROBE))" $(GAMES)
	SteamAppId=440 LD_PRELOAD="$(abspath $(SHIM)):$(abspath $(PROBE))" $(GAMES) --check-scrub

# 5120x1440 full-pixmap updates, GPU path vs CPU fallback.
bench: all $(BENCH)
	@echo "== GPU path"
	cd $(BUILD)/bench && NVTFP_NO_CPU=1 NVTFP_HELPER=$(abspath $(HELPER)) \
		LD_PRELOAD=$(abspath $(SHIM)) ./steamwebhelper
	@echo "== CPU fallback"
	cd $(BUILD)/bench && NVTFP_NO_GPU=1 LD_PRELOAD=$(abspath $(SHIM)) ./steamwebhelper

install: all
	PREFIX="$(PREFIX)" LIBDIR="$(LIBDIR)" BINDIR="$(BINDIR)" UNITDIR="$(UNITDIR)" ./install.sh --no-build

uninstall:
	PREFIX="$(PREFIX)" LIBDIR="$(LIBDIR)" BINDIR="$(BINDIR)" UNITDIR="$(UNITDIR)" ./uninstall.sh

clean:
	rm -rf $(BUILD)
