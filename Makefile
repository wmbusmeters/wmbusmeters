# Copyright (C) 2017-2026 Fredrik Öhrström (gpl-3.0-or-later)
#
# This program is free software: you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation, either version 3 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <http://www.gnu.org/licenses/>.

# Configure first, the compiler is picked up by configure:
#   ./configure                         (or CXX=clang++ ./configure, CXX=/opt/fil/bin/fil++ ./configure)
#
# Then build one of the build types:
#   make  or  make release   build/<conf>/release/wmbusmeters
#   make debug               build/<conf>/debug/wmbusmeters, -O0 with gcov coverage
#   make DEBUG=true          the same as make debug
#   make asan                build/<conf>/asan/wmbusmeters, AddressSanitizer + UBSan
#   make profile             build/<conf>/profile/wmbusmeters, gprof (also PROFILE=true)
#
# <conf> is the configured host, eg x86_64-pc-linux-gnu. The latest build links
# build/wmbusmeters, build/wmbusmetersd and build/testinternals to its binaries.
#
# To compile for Raspberry PI ARM, configure for it and select it with HOST=arm (or CONF=<conf>):
#   ./configure --host=arm-linux-gnueabihf
#   make HOST=arm
#
# Collect telegrams and other data for perf testing.
# make COLLECT=true

DESTDIR?=/

DEFAULT_CONF_DIR?=/etc
DEFAULT_DEAMON_DRIVER_DOWNLOAD_DIR?=/var/lib/wmbusmeters/wmbusmeters.drivers.d/downloaded
DEFAULT_USER_DRIVER_DOWNLOAD_DIR?=.local/share/wmbusmeters/wmbusmeters.drivers.d

# Pick the configuration: CONF=<conf>, HOST=arm, or else the native one (or the only one).
CONF_SPECS:=$(wildcard build/*/spec.gmk)
ifneq ($(CONF),)
    SPEC:=$(wildcard build/$(CONF)/spec.gmk)
else ifeq "$(HOST)" "arm"
    SPEC:=$(firstword $(filter build/arm%,$(CONF_SPECS)))
else
    NATIVE_CONF:=$(shell sh autoconf/config.guess 2>/dev/null)
    SPEC:=$(firstword $(filter build/$(NATIVE_CONF)/spec.gmk,$(CONF_SPECS)) $(CONF_SPECS))
endif

ifneq (,$(SPEC))
    include $(SPEC)
endif

NO_CONF_GOALS:=clean clean_executables distclean clean_cc
ifeq (,$(CONF_NAME))
    ifeq (,$(MAKECMDGOALS))
        $(error Run configure first!)
    endif
    ifneq (,$(filter-out $(NO_CONF_GOALS),$(MAKECMDGOALS)))
        $(error Run configure first!)
    endif
endif

# The build type comes from the goal (make debug), then DEBUG=true/PROFILE=true,
# or TYPE=<type> (used by the fuzz builds), else release.
TYPE_GOALS:=$(filter release debug asan profile,$(MAKECMDGOALS))
ifneq (1,$(words $(TYPE_GOALS)))
    ifneq (0,$(words $(TYPE_GOALS)))
        $(error Build one type at a time, not: $(TYPE_GOALS))
    endif
endif

ifeq ($(TYPE),)
    ifneq (,$(TYPE_GOALS))
        TYPE:=$(TYPE_GOALS)
    else ifneq (,$(filter testa,$(MAKECMDGOALS)))
        TYPE:=asan
    else ifneq (,$(filter testd testdriverd gcov lcov,$(MAKECMDGOALS)))
        TYPE:=debug
    else ifeq "$(DEBUG)" "true"
        TYPE:=debug
    else ifeq "$(PROFILE)" "true"
        TYPE:=profile
    else
        TYPE:=release
    endif
endif

ifeq ($(TYPE),asan)
    ifneq ($(ENABLE_ASAN),yes)
        $(error The asan build is not available with $(CXX), see the asan line printed by configure)
    endif
endif

CXXFLAGS_profile?=-O0 -ggdb -fno-omit-frame-pointer -fprofile-arcs -pg
LDFLAGS_profile?=-pg --coverage
CXXFLAGS_fuzz?=-O2 -g
LDFLAGS_fuzz?=

# DEBUG_FLAGS and DEBUG_LDFLAGS can be overridden on the command line (see build_fuzz_clang).
DEBUG_FLAGS?=$(CXXFLAGS_$(TYPE))
DEBUG_LDFLAGS?=$(LDFLAGS_$(TYPE))

BUILD:=build/$(CONF_NAME)/$(TYPE)

ifeq ($(TYPE),release)
    STRIP_BINARY=$(STRIP) $(BUILD)/wmbusmeters
else
    STRIP_BINARY=
endif

ifeq "$(COLLECT)" "true"
    COLLECT_FLAGS=-DCOLLECT_FILE=\"$(CURDIR)/$(BUILD)/difvifexamples\"
else
    COLLECT_FLAGS=
endif

ifneq (,$(CONF_NAME))
$(shell mkdir -p $(BUILD))
endif

define DQUOTE
"
endef

#' make editor quote matching happy.

SUPRE=
SUPOST=
ifneq ($(SUDO_USER),)
# Git has a security check to prevent the wrong user from running inside the git repository.
# When we run "sudo make install" this will create problems since git is running as root instead.
# Use SUPRE/SUPOST to use su to switch back to the user for the git commands.
SUPRE=su -c $(DQUOTE)
SUPOST=$(DQUOTE) $(SUDO_USER)
endif

COMMIT_HASH?=$(shell $(SUPRE) git log --pretty=format:'%H' -n 1 $(SUPOST))
TAG?=$(shell $(SUPRE) git describe --tags $(SUPOST))
BRANCH?=$(shell $(SUPRE) git rev-parse --abbrev-ref HEAD $(SUPOST))
CHANGES?=$(shell $(SUPRE) git status -s | grep -v '?? ' $(SUPOST))

ifeq ($(BRANCH),master)
  BRANCH:=
else
  BRANCH:=$(BRANCH)_
endif

VERSION:=$(BRANCH)$(TAG)
LOCALDEBVERSION:=$(BRANCH)$(TAG)
LOCALCHANGES:=

ifneq ($(strip $(CHANGES)),)
  # There are local un-committed changes.
  VERSION:=$(VERSION) with local changes
  COMMIT_HASH:=$(COMMIT_HASH)+
  LOCALCHANGES:=true
endif

$(shell echo "#define VERSION \"$(VERSION)\"" > $(BUILD)/version.h.tmp)
$(shell echo "#define COMMIT \"$(COMMIT_HASH)\"" >> $(BUILD)/version.h.tmp)

PREV_VERSION:=$(shell cat -n $(BUILD)/version.h 2> /dev/null)
CURR_VERSION:=$(shell cat -n $(BUILD)/version.h.tmp 2>/dev/null)

ifneq ($(PREV_VERSION),$(CURR_VERSION))
$(shell mv $(BUILD)/version.h.tmp $(BUILD)/version.h)
$(info New version number generates new $(BUILD)/version.h)
else
$(shell rm $(BUILD)/version.h.tmp)
endif

$(info Building $(VERSION))

FUZZFLAGS ?= -DFUZZING=false
CXXFLAGS ?= $(DEBUG_FLAGS) $(EXTRA_CXXFLAGS) $(FUZZFLAGS) -fPIC -Wall -Werror=format-security -Wno-unused-function

# Inject default paths
CXXFLAGS +=\
	   -DDEFAULT_CONF_DIR=\"$(DEFAULT_CONF_DIR)\" \
	   -DDEFAULT_DEAMON_DRIVER_DOWNLOAD_DIR=\"$(DEFAULT_DEAMON_DRIVER_DOWNLOAD_DIR)\" \
	   -DDEFAULT_USER_DRIVER_DOWNLOAD_DIR=\"$(DEFAULT_USER_DRIVER_DOWNLOAD_DIR)\"

# Additional fedora rpm package build flags
# -O2 -flto=auto -ffat-lto-objects -fexceptions -g -grecord-gcc-switches -pipe -Wall -Werror=format-security -Wp,-D_FORTIFY_SOURCE=2 -Wp,-D_GLIBCXX_ASSERTIONS -fstack-protector-strong -mtune=generic -fasynchronous-unwind-tables -fstack-clash-protection -fcf-protection
CXXFLAGS += -I$(BUILD) -Isrc $(LIBRTLSDR_CFLAGS) $(LIBUSB_CFLAGS) $(COLLECT_FLAGS)
LDFLAGS  ?= $(DEBUG_LDFLAGS) $(EXTRA_LDFLAGS)
LDFLAGS  += $(LIBRTLSDR_LIBS) $(LIBUSB_LIBS)

#ifeq ($(shell uname -s),Darwin)
#   CXXFLAGS += -I$(shell brew --prefix)/include
#    LDFLAGS  += -L$(shell brew --prefix)/lib
#endif

$(BUILD)/%.o: src/%.cc $(wildcard src/%.h) $(SPEC)
	$(CXX) $(CXXFLAGS) $< -MMD -c -o $@

# The parts of libxmq that wmbusmeters does not use are left out.
XMQ_DEFINES:=-DXMQ_NO_YAML -DXMQ_NO_LIBXSLT -DXMQ_NO_XSD -DXMQ_NO_HTML -DXMQ_NO_XPATH31 -DXMQ_NO_XSLT30

$(BUILD)/%.o: src/%.c $(wildcard src/%.h) $(SPEC)
	$(CXX) -fpermissive $(CXXFLAGS) $(XMQ_DEFINES) $< -MMD -c -o $@

$(BUILD)/%.o: src/utils/%.cc $(wildcard src/utils/%.h) $(SPEC)
	$(CXX) $(CXXFLAGS) $< -MMD -c -o $@

$(BUILD)/%.o: src/wmbus/%.cc $(wildcard src/wmbus/%.h) $(SPEC)
	$(CXX) $(CXXFLAGS) $< -MMD -c -o $@

$(BUILD)/%.o: src/crypto/%.cc $(wildcard src/crypto/%.h) $(SPEC)
	$(CXX) $(CXXFLAGS) $< -MMD -c -o $@

PROG_OBJS:=\
	$(BUILD)/access_check.o \
	$(BUILD)/address.o \
	$(BUILD)/aes.o \
	$(BUILD)/aescmac.o \
	$(BUILD)/des.o \
	$(BUILD)/alarm.o \
	$(BUILD)/bus.o \
	$(BUILD)/cmdline.o \
	$(BUILD)/config.o \
	$(BUILD)/crc16.o \
	$(BUILD)/doc.o \
	$(BUILD)/download.o \
	$(BUILD)/drivers.o \
	$(BUILD)/dvparser.o \
	$(BUILD)/formula.o \
	$(BUILD)/log.o \
	$(BUILD)/mbus_rawtty.o \
	$(BUILD)/metermanager.o \
	$(BUILD)/meters.o \
	$(BUILD)/generated_library.o \
	$(BUILD)/manufacturer_specificities.o \
	$(BUILD)/printer.o \
	$(BUILD)/rtlsdr.o \
	$(BUILD)/serial.o \
	$(BUILD)/shell.o \
	$(BUILD)/sha256.o \
	$(BUILD)/threads.o \
	$(BUILD)/translatebits.o \
	$(BUILD)/util.o \
	$(BUILD)/units.o \
	$(BUILD)/wmbus.o \
	$(BUILD)/wmbus_amb8465.o \
	$(BUILD)/wmbus_im871a.o \
	$(BUILD)/wmbus_iu891a.o \
	$(BUILD)/wmbus_metise.o \
	$(BUILD)/wmbus_cul.o \
	$(BUILD)/wmbus_efr32.o \
	$(BUILD)/wmbus_rtlwmbus.o \
	$(BUILD)/wmbus_rtl433.o \
	$(BUILD)/wmbus_simulator.o \
	$(BUILD)/wmbus_rawtty.o \
	$(BUILD)/wmbus_xmqtty.o \
	$(BUILD)/wmbus_rc1180.o \
	$(BUILD)/wmbus_socket.o \
	$(BUILD)/wmbus_utils.o \
	$(BUILD)/xmq.o \
	$(BUILD)/lora_iu880b.o \
	$(BUILD)/link_mode.o \
	$(BUILD)/signal_handling.o \
	$(BUILD)/slip.o \
	$(BUILD)/fs.o \
	$(BUILD)/command_handler.o

# If you run: "make DRIVER=minomess" then only driver_minomess.cc will be compiled into wmbusmeters.

ifeq ($(DRIVER),)
	DRIVER_OBJS:=$(wildcard src/driver_*.cc)
else ifeq ($(DRIVER),none)
    $(info Building without deprecated c++ drivers)
	DRIVER_OBJS:=src/driver_auto.cc src/driver_unknown.cc src/driver_dynamic.cc
else
    $(info Building a single driver $(DRIVER))
	DRIVER_OBJS:=src/driver_auto.cc src/driver_unknown.cc src/driver_dynamic.cc src/driver_$(DRIVER).cc
endif
DRIVER_OBJS:=$(patsubst src/%.cc,$(BUILD)/%.o,$(DRIVER_OBJS))

all: $(TYPE)

BINARIES:=$(BUILD)/wmbusmeters $(BUILD)/wmbusmetersd $(BUILD)/wmbusmeters.g $(BUILD)/testinternals

# Build the type and link build/wmbusmeters, build/wmbusmetersd and build/testinternals to it.
release debug asan profile: $(BINARIES)
	@for b in wmbusmeters wmbusmetersd testinternals; do ln -sfn $(CONF_NAME)/$(TYPE)/$$b build/$$b; done
	@echo "build/wmbusmeters -> $(BUILD)/wmbusmeters"

# Create a local binary only package.
deb_local:
	@rm -rf packaging
	@mkdir -p packaging
	@echo "Using latest commit..."
	@(cd packaging ; git clone $(PWD) wmbusmeters-$(LOCALDEBVERSION) ; cd wmbusmeters-$(LOCALDEBVERSION) )
	@echo "Applying local changes..."
	@(git diff > packaging/local_patch_$(LOCALDEBVERSION) ; \
	  cd packaging/wmbusmeters-$(LOCALDEBVERSION) ; \
	  patch -p 1 < ../local_patch_$(LOCALDEBVERSION) )
	@(cd packaging/wmbusmeters-$(LOCALDEBVERSION) ; git show -s --format=%ct > ../release_date )
	@echo "Removing git history..."
	@(cd packaging ; rm -rf wmbusmeters-$(LOCALDEBVERSION)/.git )
	@echo "Setting file timestamps to commit date..."
	@(cd packaging ; export UT=$$(cat ./release_date) ; find . -exec touch -d "@$$UT" \{\} \; )
	@echo "Creating orig archive..."
	@(cd packaging ; tar czf ./wmbusmeters_$(LOCALDEBVERSION).orig.tar.gz wmbusmeters-$(LOCALDEBVERSION) )
	@echo "Installing debian directory..."
	@(cd packaging/wmbusmeters-$(LOCALDEBVERSION) ; cp -a deb debian )
	@echo "Creating local dummy changelog..."
	@echo "wmbusmeters ($(LOCALDEBVERSION)-99) unstable; urgency=low\n\n" \
          "  * Local build of deb current sources $(VERSION) $(COMMIT_HASH)\n\n" \
          " -- No User <nouser@nowhere> $(shell LANG=C date -R)\n" > packaging/wmbusmeters-$(LOCALDEBVERSION)/debian/changelog
	@echo "Running debbuild..."
	@(cd packaging/wmbusmeters-$(LOCALDEBVERSION) ; debuild -i -us -uc -b )

# Check docs verifies that all options in the source have been mentioned in the README and in the man page.
# Also any option not in the source but mentioned in the docs is warned for as well.
check_docs:
	@rm -rf $(BUILD)/check_docs
	@mkdir -p $(BUILD)/check_docs
	@cat src/cmdline.cc  | grep -o -- '--[a-z][a-z]*' | sort | uniq | grep -v internaltesting > $(BUILD)/check_docs/options_in_code
	@cat wmbusmeters.1   | grep -o -- '--[a-z][a-z]*' | sort | uniq | grep -v internaltesting > $(BUILD)/check_docs/options_in_man
	@cat README.md | grep -o -- '--[a-z][a-z]*' | sort | uniq | grep -v internaltesting > $(BUILD)/check_docs/options_in_readme
	@$(BUILD)/wmbusmeters --help | grep -o -- '--[a-z][a-z]*' | sort | uniq | grep -v internaltesting > $(BUILD)/check_docs/options_in_binary
	@diff $(BUILD)/check_docs/options_in_code $(BUILD)/check_docs/options_in_man || echo CODE_VS_MAN
	@diff $(BUILD)/check_docs/options_in_code $(BUILD)/check_docs/options_in_readme || echo CODE_VS_README
	@diff $(BUILD)/check_docs/options_in_code $(BUILD)/check_docs/options_in_binary || echo CODE_VS_BINARY
	@rm -rf $(BUILD)/check_docs
	@echo "OK docs"

install:
	@if [ ! -f $(BUILD)/wmbusmeters ] ; then echo "Cannot find the binary to install! You have to run just \"make\" first!" ; exit 1 ; fi
	@echo "Installing $(BUILD)/wmbusmeters"
	@./install.sh $(BUILD)/wmbusmeters $(DESTDIR) $(EXTRA_INSTALL_OPTIONS)

# Uninstall binaries and manpages. But keep configuration data and wmbusmeters user/group.
uninstall:
	@./uninstall.sh /

# Uninstall everything including configuration and wmbusmeters user/group.
uninstall_purge:
	@./uninstall.sh / --purge

snapcraft:
	snapcraft

$(BUILD)/main.o: $(BUILD)/short_manual.h $(BUILD)/version.h $(BUILD)/authors.h

$(BUILD)/authors.h:
	@./scripts/generate_authors.sh $(BUILD)/authors.h

# Build binary with debug information. ~15M size binary.
$(BUILD)/wmbusmeters.g: $(PROG_OBJS) $(DRIVER_OBJS) $(BUILD)/main.o $(BUILD)/short_manual.h
	$(CXX) $(DEBUG_FLAGS) -o $(BUILD)/wmbusmeters.g $(PROG_OBJS) $(DRIVER_OBJS) $(BUILD)/main.o $(LDFLAGS) -lpthread

# The release build will have debug information stripped. ~1.5M size binary.
# The debug, asan and profile builds always keep the debug information.
$(BUILD)/wmbusmeters: $(BUILD)/wmbusmeters.g
	cp $(BUILD)/wmbusmeters.g $(BUILD)/wmbusmeters
	$(STRIP_BINARY)

$(BUILD)/wmbusmetersd: $(BUILD)/wmbusmeters
	cp $(BUILD)/wmbusmeters $(BUILD)/wmbusmetersd

$(BUILD)/short_manual.h: README.md
	@./scripts/generate_short_manual.sh $(BUILD)/short_manual.h

testinternals: $(BUILD)/testinternals

$(BUILD)/testinternals.o: $(PROG_OBJS) $(DRIVER_OBJS) $(wildcard src/*.h)

$(BUILD)/testinternals: $(BUILD)/testinternals.o
	$(CXX) $(DEBUG_FLAGS) -o $(BUILD)/testinternals $(PROG_OBJS) $(DRIVER_OBJS) $(BUILD)/testinternals.o $(LDFLAGS)  -lpthread

$(BUILD)/fuzz: $(PROG_OBJS) $(DRIVER_OBJS) $(BUILD)/fuzz.o
	$(CXX) $(DEBUG_FLAGS) -o $(BUILD)/fuzz $(PROG_OBJS) $(DRIVER_OBJS) $(BUILD)/fuzz.o $(LDFLAGS) -lpthread

# Clang + libFuzzer harness over Telegram::parse (see src/fuzz_telegram.cc).
# libFuzzer supplies main, so this does not link $(BUILD)/main.o. Built via
# "make build_fuzz_clang", which sets the clang + libFuzzer DEBUG_FLAGS.
$(BUILD)/fuzztelegram: $(PROG_OBJS) $(DRIVER_OBJS) $(BUILD)/fuzz_telegram.o
	$(CXX) $(DEBUG_FLAGS) -o $(BUILD)/fuzztelegram $(PROG_OBJS) $(DRIVER_OBJS) $(BUILD)/fuzz_telegram.o $(LDFLAGS) -lpthread

# Clang + libFuzzer harness over the meter decode path (see src/fuzz_meter.cc).
$(BUILD)/fuzzmeter: $(PROG_OBJS) $(DRIVER_OBJS) $(BUILD)/fuzz_meter.o
	$(CXX) $(DEBUG_FLAGS) -o $(BUILD)/fuzzmeter $(PROG_OBJS) $(DRIVER_OBJS) $(BUILD)/fuzz_meter.o $(LDFLAGS) -lpthread

# Micro benchmarks for individual functions, one case per benchmarks/<name>.benchmark.cc
# Usage: make benchmark <name>     e.g. make benchmark char2int
#        make benchmark            lists the available cases
BENCHMARK_SRCS  := $(wildcard benchmarks/*.benchmark.cc)
BENCHMARK_NAMES := $(patsubst benchmarks/%.benchmark.cc,%,$(BENCHMARK_SRCS))

# "make benchmark char2int" passes char2int (and any further args, e.g. an
# iteration count) as extra goals; capture them and define do-nothing rules so
# make does not error on them. The name is the 2nd word, anything after is
# forwarded to the benchmark binary. Scoped to only when benchmark is the first
# goal, so the no-op rules cannot leak into other builds.
ifeq (benchmark,$(firstword $(MAKECMDGOALS)))
  BENCH_NAME := $(word 2,$(MAKECMDGOALS))
  BENCH_ARGS := $(wordlist 3,$(words $(MAKECMDGOALS)),$(MAKECMDGOALS))
  ifneq ($(BENCH_NAME),)
    $(eval $(wordlist 2,$(words $(MAKECMDGOALS)),$(MAKECMDGOALS)):;@:)
  endif
endif

.PHONY: benchmark
benchmark:
ifeq ($(BENCH_NAME),)
	@echo "Usage: make benchmark <name> [iterations]"
	@echo "Available benchmarks:"
	@for n in $(BENCHMARK_NAMES); do echo "  $$n"; done
else
	@$(MAKE) --no-print-directory $(BUILD)/$(BENCH_NAME).benchmark
	@./$(BUILD)/$(BENCH_NAME).benchmark $(BENCH_ARGS)
endif

$(BUILD)/%.benchmark.o: benchmarks/%.benchmark.cc benchmarks/benchmark.h
	$(CXX) $(CXXFLAGS) -Ibenchmarks $< -MMD -c -o $@

$(BUILD)/%.benchmark: $(PROG_OBJS) $(DRIVER_OBJS) $(BUILD)/%.benchmark.o
	$(CXX) $(DEBUG_FLAGS) -o $@ $(PROG_OBJS) $(DRIVER_OBJS) $(BUILD)/$*.benchmark.o $(LDFLAGS) -lpthread

clean_executables:
	rm -rf build/wmbusmeters* build/*/*/wmbusmeters* build_arm/wmbusmeters* build_debug/wmbusmeters* build_arm_debug/wmbusmeters* *~
	rm -rf build/testinternal* build/*/*/testinternal* build_arm/testinternal* build_debug/testinternal* build_arm_debug/testinternal*
	$(RM) testaes/test_input.txt testaes/test_stderr.txt
	$(RM) testoutput/test_expected.txt testoutput/test_input.txt \
          testoutput/test_response.txt testoutput/test_responses.txt \
          testoutput/test_stderr.txt

# Remove all builds but keep the configurations (build/*/spec.gmk).
clean:
	rm -rf build/*/release build/*/debug build/*/asan build/*/profile build/*/fuzz build/*/fuzz_clang
	rm -f build/wmbusmeters build/wmbusmetersd build/testinternals build/xmq build/simulation*.txt
	rm -f build/*.o build/*.d build/*.optimized build/*.gcno build/*.gcda build/*.h build/wmbusmeters.g
	rm -rf build_arm/* build_debug/* build_arm_debug/* build_profile/* *~
	$(RM) testaes/test_input.txt testaes/test_stderr.txt
	$(RM) testoutput/test_expected.txt testoutput/test_input.txt \
          testoutput/test_response.txt testoutput/test_responses.txt \
          testoutput/test_stderr.txt

# Remove the configurations too.
distclean: clean
	rm -rf build/*
	$(RM) config.log

clean_cc:
	find . -name "*.gcov" -delete
	find . -name "*.gcda" -delete

# This generates annotated source files ending in .gcov inside build/<conf>/debug
# where non-executed source lines are marked #####. Run make debug and testd first.
gcov:
	$(GCOV) -o $(BUILD) $(PROG_OBJS) $(DRIVER_OBJS)
	mv *.gcov $(BUILD)

lcov:
	lcov --directory $(BUILD) -c --no-external --output-file $(BUILD)/lcov.info
	(cd $(BUILD); genhtml lcov.info)
	xdg-open $(BUILD)/src/index.html

# Test the latest build (build/wmbusmeters).
test: build/xmq
	@./test.sh build/wmbusmeters


# To run the debug build with asan we need to disable security address randomization
# or we will get AddressSanitizer:DEADLYSIGNAL
disable_address_randomization:
	echo 0 | sudo tee /proc/sys/kernel/randomize_va_space

enable_address_randomization:
	echo 2 | sudo tee /proc/sys/kernel/randomize_va_space

testd: build/xmq
	@./test.sh $(BUILD)/wmbusmeters

testa: build/xmq
	@./test.sh $(BUILD)/wmbusmeters

testdriver: build/xmq
	@./tests/test_drivers.sh build/wmbusmeters driver_${DRIVER}.cc

testdriverd: build/xmq
	@./tests/test_drivers.sh $(BUILD)/wmbusmeters driver_${DRIVER}.cc

update_manufacturers:
	@./scripts/download_dlms.sh

GCC_MAJOR_VERSION:=$(shell cc --version | head -n 1 | sed 's/.* \([0-9][0-9]*\)\.[0-9][0-9]*\.[0-9][0-9]*$$/\1/')
AFL_HOME:=AFLplusplus

$(AFL_HOME)/src/afl-cc.c:
	mkdir -p AFLplusplus
	@if ! dpkg -s gcc-$(GCC_MAJOR_VERSION)-plugin-dev 2>/dev/null >/dev/null ; then echo "Please run: sudo apt install gcc-$(GCC_MAJOR_VERSION)-plugin-dev"; exit 1; fi
	git clone https://github.com/AFLplusplus/AFLplusplus.git

afl_prepared:  AFLplusplus/src/afl-cc.c
	(cd AFLplusplus; make)
	touch afl_prepared

FUZZ_BUILD:=build/$(CONF_NAME)/fuzz
FUZZ_CLANG_BUILD:=build/$(CONF_NAME)/fuzz_clang

build_fuzz: afl_prepared
	$(MAKE) TYPE=fuzz AFL_HARDEN=1 CXX=$(AFL_HOME)/afl-g++-fast FUZZFLAGS=-DFUZZING=true $(FUZZ_BUILD)/fuzz
	$(MAKE) TYPE=fuzz AFL_HARDEN=1 CXX=$(AFL_HOME)/afl-g++-fast FUZZFLAGS=-DFUZZING=true $(FUZZ_BUILD)/wmbusmeters

# In-process libFuzzer harness over Telegram::parse, built with clang +
# AddressSanitizer + UndefinedBehaviorSanitizer. Complements the AFL targets
# above (AFL_HARDEN is not a sanitizer and counts exit() as a clean exit).
#   make build_fuzz_clang
#   build/<conf>/fuzz_clang/fuzztelegram fuzz_testcases/telegrams_clang
#   build/<conf>/fuzz_clang/fuzzmeter fuzz_testcases/telegrams_clang
build_fuzz_clang:
	$(MAKE) TYPE=fuzz_clang CXX=clang++ FUZZFLAGS=-DFUZZING=true EXTRA_CXXFLAGS="-g" \
	  DEBUG_FLAGS="-O1 -g -fno-omit-frame-pointer -fno-pie -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined" \
	  DEBUG_LDFLAGS="-fsanitize=fuzzer,address,undefined -no-pie" \
	  $(FUZZ_CLANG_BUILD)/fuzztelegram $(FUZZ_CLANG_BUILD)/fuzzmeter

run_fuzz_difvifparser:
	${AFL_HOME}/afl-fuzz -i fuzz_testcases/difvifparser -o fuzz_findings_difvifparser/ $(FUZZ_BUILD)/fuzz

run_fuzz_telegrams: extract_fuzz_telegram_seeds
	${AFL_HOME}/afl-fuzz -i fuzz_testcases/telegrams -o fuzz_findings_telegrams/ $(FUZZ_BUILD)/wmbusmeters --listento=any stdin

extract_fuzz_telegram_seeds:
	@cat drivers/src/*.xmq | grep ".*telegram.*=" | tr -d '_' | sed 's|.*telegram = ||' > $(BUILD)/seeds
	@mkdir -p fuzz_testcases/telegrams
	@rm -f fuzz_testcases/telegrams/seed_*
	@SEED=1; while read -r line; do echo "$${line}" | xxd -r -p - > "fuzz_testcases/telegrams/seed_$${SEED}"; SEED=$$((SEED + 1)); done < $(BUILD)/seeds; echo "Extracted $${SEED} seeds from simulations."

relay: utils/relay.c
	gcc -g utils/relay.c -o relay -O0 -ggdb -fsanitize=address -fno-omit-frame-pointer -fprofile-arcs -ftest-coverage

# Bump major number
release_major:
	@./scripts/release.sh major

# Bump minor number
release_minor:
	@./scripts/release.sh minor

# Bump patch number
release_patch:
	@./scripts/release.sh patch

# Bump release candidate number, ie a bug in the previous RC was found!
release_rc:
	@./scripts/release.sh rc

deploy:
	@./scripts/deploy.sh

collect_copyrights:
	./scripts/collect_copyrights.sh deb/copyright

3rdparty/xmq/build/default/release/xmq: $(wildcard 3rdparty/xmq/src/main/c/* 3rdparty/xmq/src/main/c/parts/*)
	@mkdir -p 3rdparty
	@(cd 3rdparty && git clone --depth 1 --branch 4.2.0 https://github.com/libxmq/xmq.git && cd xmq && ./configure)
	@cat 3rdparty/xmq/build/default/spec.mk
	@if [ "$$(cat 3rdparty/xmq/build/default/spec.mk | grep CC)" = "CC:=gcc" ]; then (cd 3rdparty/xmq; make VERBOSE=) ; else rm -f $@ ; mkdir -p $$(dirname $@); touch $@ ; echo "Could not build xmq." ; fi

build/xmq: 3rdparty/xmq/build/default/release/xmq
	@cp $< $@
	@./scripts/check_xmq.sh $@

# Include dependency information generated by gcc in a previous compile.
include $(wildcard $(patsubst %.o,%.d,$(PROG_OBJS) $(DRIVER_OBJS) $(BUILD)/main.o))

# The dependency information from a previous compile can mention a header that has been removed since then.
# This empty rule makes such a header trigger a recompile instead of stopping the build.
src/%.h: ;

.PHONY: all release debug asan profile deb test testd testa deploy release_major release_minor release_rc collect_copyrights
