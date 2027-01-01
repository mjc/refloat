# use `make VESC_TOOL=path/to/your/vesc_tool` to specify custom vesc_tool path
VESC_TOOL ?= vesc_tool
# use `make MINIFY_QML=0` to skip qml minification and pack the qml verbatim
MINIFY_QML ?= 1
# use `make OLDVT=1` to build with old vesc_tool which doesn't support pkgdesc.qml
OLDVT ?= 0

all: refloat.vescpkg

refloat.vescpkg: src lisp/package.lisp package_README-gen.md ui.qml
ifeq ($(OLDVT), 1)
	"$(VESC_TOOL)" --buildPkg "refloat.vescpkg:lisp/package.lisp:ui.qml:0:package_README-gen.md:Refloat"
else
	"$(VESC_TOOL)" --buildPkgFromDesc pkgdesc.qml
endif

src:
	$(MAKE) -C $@

VERSION=`cat version`
PACKAGE_NAME=`cat package_name | cut -c-20`

ifeq ($(strip $(MINIFY_QML)),1)
    MINIFY_CMD="./rjsmin.py"
else
    MINIFY_CMD="cat"
endif

package_README-gen.md: package_README.md version
	cp $< $@
	echo "" >> $@
	echo "### Build Info" >> $@
	echo "- Version: ${VERSION}" >> $@
	echo "- Build Date: `date --rfc-3339=seconds`" >> $@
	echo "- Git Commit: #`git rev-parse --short HEAD`" >> $@

ui.qml: ui.qml.in package_name version
	cat $< | \
	sed "s/{{PACKAGE_NAME}}/${PACKAGE_NAME}/g" | \
	sed "s/{{VERSION}}/${VERSION}/g" | \
	${MINIFY_CMD} > $@

clean:
	rm -f refloat.vescpkg package_README-gen.md ui.qml
	$(MAKE) -C src clean

.PHONY: all clean src

HOST_CC ?= cc

.PHONY: test-lcm
test-lcm:
	@set -e; test_dir=$$(mktemp -d); trap 'rm -rf "$$test_dir"' EXIT; \
	$(HOST_CC) -std=gnu99 -DIS_VESC_LIB -Wall -Wextra -Werror $(HOST_CFLAGS) \
		-include tests/mock_vesc_if.h -Isrc -Ivesc_pkg_lib \
		-isystem vesc_pkg_lib/stdperiph_stm32f4/CMSIS/ST \
		-isystem vesc_pkg_lib/stdperiph_stm32f4/CMSIS/include \
		-isystem vesc_pkg_lib/stdperiph_stm32f4/inc \
		tests/lcm_pixels.c src/lcm.c src/leds.c src/led_strip.c src/state.c \
		src/lib/utils.c src/conf/buffer.c -pthread -lm -o "$$test_dir/lcm_pixels"; \
	"$$test_dir/lcm_pixels"
