metaldir = $(VICE_DATADIR)/Metal
metal_DATA = nearest.metal
generateddir = $(metaldir)/generated
generated_DATA = generated/vs_main.metal generated/ps_afterglow.metal \
    generated/ps_glow_h.metal generated/ps_glow_v.metal generated/ps_screen.metal
if MACOS_COMPILE
metal_DATA += $(abs_builddir)/vice.metallib
$(abs_builddir)/vice.metallib: $(srcdir)/nearest.metal $(addprefix $(srcdir)/,$(generated_DATA)) $(srcdir)/generated/manifest.json $(srcdir)/crt.hlsl $(srcdir)/build.py $(srcdir)/verify.py
	PYTHONDONTWRITEBYTECODE=1 python3 $(srcdir)/build.py $@ .metal-objects
CLEANFILES = vice.metallib .metal-objects/*.air
endif

all-local:
	PYTHONDONTWRITEBYTECODE=1 python3 $(srcdir)/verify.py
EXTRA_DIST = nearest.metal $(generated_DATA) crt.hlsl generated/crt_sources.h generated/manifest.json build.py verify.py \
    generated/vs_main.glsl generated/ps_afterglow.glsl generated/ps_glow_h.glsl \
    generated/ps_glow_v.glsl generated/ps_screen.glsl \
    generated/vs_main.es.glsl generated/ps_afterglow.es.glsl generated/ps_glow_h.es.glsl \
    generated/ps_glow_v.es.glsl generated/ps_screen.es.glsl
