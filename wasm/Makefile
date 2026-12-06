NODE = $(CURDIR)/.tools/node/bin/node
NPM = $(CURDIR)/.tools/node/bin/npm
export PATH := $(CURDIR)/.tools/node/bin:$(PATH)
export PLAYWRIGHT_BROWSERS_PATH := $(CURDIR)/.tools/browsers

.PHONY: setup build test test-pacing test-sc mutant serve clean
setup:
	sh bootstrap.sh
	$(NODE) setup.mjs
	$(NPM) ci
	$(NODE) node_modules/@playwright/test/cli.js install chromium
build:
	. ./.tools/emsdk/emsdk_env.sh && $(NODE) build.mjs
test: build test-pacing
	$(NODE) node_modules/@playwright/test/cli.js test
test-pacing:
	$(NODE) --test tests/pacing.mjs
test-sc: build
	VICE_WASM_EMULATOR=x64sc $(NODE) node_modules/@playwright/test/cli.js test
mutant: build
	$(NODE) mutant.mjs
serve:
	$(NODE) server.mjs
clean:
	$(NODE) build.mjs --clean
