EVIDENCE ?= $(CURDIR)/vice/out/$@-evidence
X64SC ?= vice/out/macos/src/x64sc
.DEFAULT_GOAL := render-check

.PHONY: sanitize-test render-check render-check-window vice/out/macos/src/x64sc

sanitize-test:
	tools/sanitize-test.sh $(EVIDENCE)

render-check:
	tools/render-check.sh headless $(EVIDENCE)

render-check-window: $(filter vice/out/macos/src/x64sc,$(X64SC))
	tools/render-check.sh window $(EVIDENCE) $(X64SC)

vice/out/macos/src/x64sc:
	[ -f vice/out/macos/Makefile ] || (mkdir -p vice/out/macos && cd vice/out/macos && ../../configure --enable-gtk3ui --with-fastsid)
	$(MAKE) -C vice/out/macos
