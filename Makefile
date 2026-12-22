# steam-nvtfp: GPU-only GLX_EXT_texture_from_pixmap emulation for Steam on NVIDIA + Xwayland.
# Everything installs into the user's home. Nothing here needs root.
# PREFIX, LIBDIR, BINDIR and UNITDIR are passed on to the scripts; their defaults are in paths.sh.

CFLAGS ?= -O2 -Wall -Wextra
BUILD  := build
T      := $(BUILD)/test

SHIM   := $(BUILD)/steamwebhelper-nv-tfp-vk.so
HELPER := $(BUILD)/nvtfp-helper
BENCH  := $(BUILD)/bench/steamwebhelper

.PHONY: all install uninstall test test-games test-install build-tests bench clean

all: $(SHIM) $(HELPER)

# No X11 or GL libraries here: the shim finds them at run time (see shim.h).
# No LTO: the dlsym() entry point is top-level assembly.
$(SHIM): $(wildcard src/shim-*.c) src/shim.h src/nvtfp-proto.h | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(LDFLAGS) -fno-lto -fvisibility=hidden -shared -fPIC $(filter %.c,$^) -ldl -lpthread -o $@

$(HELPER): src/nvtfp-helper.c src/nvtfp-proto.h | $(BUILD)
	$(CC) $(CFLAGS) $(CPPFLAGS) $(LDFLAGS) $< -o $@ -lEGL -lGL -lvulkan

$(BUILD) $(T) $(T)/gl $(T)/glx $(T)/games $(T)/fakegl $(BUILD)/bench:
	mkdir -p $@

# The shim only activates in a process named "steamwebhelper" with no --type=
# argument, so the test programs get that name.
$(T)/gl/steamwebhelper: tests/gl-tests.c tests/common.h | $(T)/gl
	$(CC) $(CFLAGS) $< -o $@ -lX11 -lGL -lpthread

$(BENCH): tests/bench.c tests/common.h | $(BUILD)/bench
	$(CC) $(CFLAGS) $< -o $@ -lX11 -lGL

# Needs a running X server (Xwayland) on an NVIDIA GPU.
$(T)/flaky-helper: tests/flaky-helper.c src/nvtfp-proto.h | $(T)
	$(CC) $(CFLAGS) $< -o $@

test: all $(T)/gl/steamwebhelper $(T)/flaky-helper
	tests/gl.sh

# Game safety and activation. No GPU or X server needed.
$(T)/test-games $(T)/test-glx: $(T)/%: tests/%.c | $(T)
	$(CC) $(CFLAGS) $< -ldl -o $@

$(T)/glx/steamwebhelper: $(T)/test-glx | $(T)/glx
	cp $< $@

$(T)/games/steamwebhelper: $(T)/test-games | $(T)/games
	cp $< $@

$(T)/libprobe-next.so $(T)/libfake-glx.so: $(T)/lib%.so: tests/%.c | $(T)
	$(CC) $(CFLAGS) -shared -fPIC $< -ldl -o $@

$(T)/fakegl/libGL.so.1: tests/fake-glx.c | $(T)/fakegl
	$(CC) $(CFLAGS) -shared -fPIC -Wl,-soname,libGL.so.1 $< -o $@

$(T)/libplugin.so: tests/plugin.c $(T)/fakegl/libGL.so.1
	$(CC) $(CFLAGS) -shared -fPIC $^ -o $@

GAME_TESTS := $(addprefix $(T)/,test-games test-glx games/steamwebhelper glx/steamwebhelper \
    libprobe-next.so libfake-glx.so libplugin.so)

# Everything the tests need, without running them: CI has no NVIDIA GPU.
build-tests: all $(GAME_TESTS) $(T)/gl/steamwebhelper $(T)/flaky-helper $(BENCH)

test-games: $(SHIM) $(GAME_TESTS)
	tests/no-gpu.sh

# install.sh and uninstall.sh, in a temporary home.
test-install: all
	tests/install.sh

# 5120x1440 full-pixmap updates, GPU path vs CPU fallback.
bench: all $(BENCH)
	@echo "== GPU path"
	@NVTFP_NO_CPU=1 LD_PRELOAD=$(abspath $(SHIM)) $(BENCH)
	@echo "== CPU fallback"
	@NVTFP_NO_GPU=1 LD_PRELOAD=$(abspath $(SHIM)) $(BENCH)

install: all
	./install.sh --no-build

uninstall:
	./uninstall.sh

clean:
	rm -rf $(BUILD)
