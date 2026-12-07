CC ?= cc
PYTHON ?= python3
ifeq ($(OUT),)
$(error OUT must name an existing artifact directory)
endif

.PHONY: check metal threads crt crt-reference
check: threads
	$(CC) -DOPENGL_PACING_STANDALONE -Wall -Wextra -Werror pacing_sim.c ../opengl_pacing.c -lm -o "$(OUT)/pacing_sim"
	"$(OUT)/pacing_sim"
	$(PYTHON) pacing_drift.py
	PYTHONDONTWRITEBYTECODE=1 $(PYTHON) present_stats_test.py

metal: check
	$(CC) -fblocks -DVICE_METAL_TEST -Wall -Wextra -Werror -I.. metal_pixels.m ../metal_renderer_macos.m -framework Cocoa -framework Metal -framework QuartzCore -o "$(OUT)/metal_pixels"
	"$(OUT)/metal_pixels" ../../../../data/Metal/nearest.metal --visible

crt:
	$(CC) -fblocks -DVICE_METAL_TEST -DGL_SILENCE_DEPRECATION -Wall -Wextra -Werror -I.. metal_crt.m ../metal_renderer_macos.m -framework Cocoa -framework Metal -framework QuartzCore -framework OpenGL -o "$(OUT)/metal_crt"
	"$(OUT)/metal_crt" ../../../../data/Metal
	PYTHONDONTWRITEBYTECODE=1 $(PYTHON) ../../../../data/Metal/build.py "$(OUT)/vice.metallib" "$(OUT)/metal-objects"
	"$(OUT)/metal_crt" --library-only "$(OUT)/vice.metallib"
	VICE_CRT_PREBUILT="$(OUT)/vice.metallib" "$(OUT)/metal_crt" ../../../../data/Metal
	VICE_CRT_FIXTURE=c64-frame.png VICE_CRT_PREBUILT="$(OUT)/vice.metallib" "$(OUT)/metal_crt" ../../../../data/Metal

crt-reference: crt
	bun ../../../../../tools/check-crt-reference.ts "$(OUT)"
	"$(OUT)/metal_crt" ../../../../data/Metal "$(OUT)"
	VICE_CRT_PREBUILT="$(OUT)/vice.metallib" "$(OUT)/metal_crt" ../../../../data/Metal "$(OUT)"

threads:
	$(CC) -I../../.. -I../../shared -I.. $$(pkg-config --cflags glib-2.0) -Wall -Wextra -Werror -Wno-unused-parameter render_thread_test.c ../render_thread.c $$(pkg-config --libs glib-2.0) -o "$(OUT)/render_thread_test"
	"$(OUT)/render_thread_test"
