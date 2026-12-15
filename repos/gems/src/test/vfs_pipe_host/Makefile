#
# Host test: the VFS pipe plugin (repos/gems/src/lib/vfs/pipe) on the host
#
#   make -C repos/gems/src/test/vfs_pipe_host            # unit tests, replay of seeds,
#                                                        # regressions and corpus
#   make -C repos/gems/src/test/vfs_pipe_host fuzz [SECONDS=60] [CORPUS=<dir>]
#   make -C repos/gems/src/test/vfs_pipe_host merge      # minimize the corpus into seeds/
#
# The POSIX tests run against the fifos of the host first
# (test_vfs_pipe_linux): what fails there is a wrong test, not a wrong plugin.
#
# The plugin and the sources it needs of the base library are built
# unmodified, with a shim of the rest (shim.cc). hid.cc, which only parses
# the configuration, is built with g++, which accepts a construct there that
# clang rejects, and without sanitizers. Everything else is built twice:
# with ASan and UBSan for the unit tests and the replay (plain), with
# libFuzzer in addition for the fuzzer. seeds/ (minimized corpus) and
# regressions/ (inputs of fixed failures) are committed, the working corpus
# is CORPUS, outside the repo. A failing input is left in O: reproduce with
# $(O)/fuzz_vfs_pipe <file>, add it to regressions/ with the fix.
#
# O=<dir> puts the build there (default: <genode>/build/host/<path>).
#

G   := $(abspath $(CURDIR)/../../../../..)
O   ?= $(G)/build/host/$(patsubst $(G)/%,%,$(CURDIR))
B   := $(G)/repos/base/src/lib/base
P   := $(G)/repos/gems/src/lib/vfs/pipe

SECONDS ?= 60
CORPUS  ?= $(O)/corpus
TIMEOUT ?= 300

CXX      = clang++
SAN      = -fsanitize=address,undefined -fno-sanitize-recover=undefined
FUZZ_SAN = -fsanitize=fuzzer,address,undefined -fno-sanitize-recover=undefined

GENODE_INC = -nostdinc++ -I$(G)/repos/os/include \
             -I$(G)/repos/base/include/spec/arm_64 -I$(G)/repos/base/include/spec/64bit \
             -I$(G)/repos/base/include -I$(G)/repos/base/src/include
GENODE_FLAGS = -std=c++20 -O1 -g -Wno-unused-command-line-argument
TEST_FLAGS   = -std=c++20 -O1 -g -Wall -Wextra -I$(CURDIR) \
               -I$(shell clang -print-resource-dir)/include/fuzzer

GENODE_SRC = $(P)/plugin.cc $(CURDIR)/shim.cc $(CURDIR)/pipe_host.cc \
             $(B)/avl_tree.cc $(B)/registry.cc $(B)/output.cc
GENODE_HDR = $(wildcard $(CURDIR)/*.h)

obj = $(addprefix $(O)/$(1)/,$(notdir $(GENODE_SRC:.cc=.o)))

all: $(O)/test_vfs_pipe_linux $(O)/test_vfs_pipe $(O)/replay_vfs_pipe
	timeout $(TIMEOUT) $(O)/test_vfs_pipe_linux
	timeout $(TIMEOUT) $(O)/test_vfs_pipe
	timeout $(TIMEOUT) $(O)/replay_vfs_pipe $(CURDIR)/seeds $(CURDIR)/regressions $(CORPUS)

$(O)/hid.o: $(B)/hid.cc
	@mkdir -p $(dir $@)
	g++ $(GENODE_FLAGS) $(GENODE_INC) -c -o $@ $<

define genode_objs
$(O)/$(1)/%.o: $(P)/%.cc $(GENODE_HDR)
	@mkdir -p $$(dir $$@)
	$(CXX) $(GENODE_FLAGS) $(2) $(GENODE_INC) -c -o $$@ $$<
$(O)/$(1)/%.o: $(CURDIR)/%.cc $(GENODE_HDR)
	@mkdir -p $$(dir $$@)
	$(CXX) $(GENODE_FLAGS) $(2) $(GENODE_INC) -c -o $$@ $$<
$(O)/$(1)/%.o: $(B)/%.cc
	@mkdir -p $$(dir $$@)
	$(CXX) $(GENODE_FLAGS) $(2) $(GENODE_INC) -c -o $$@ $$<
endef

$(eval $(call genode_objs,plain,$(SAN)))
$(eval $(call genode_objs,fuzz,$(SAN) -fsanitize=fuzzer-no-link))

$(O)/test_vfs_pipe: $(CURDIR)/test_vfs_pipe.cc $(call obj,plain) $(O)/hid.o $(GENODE_HDR)
	$(CXX) $(TEST_FLAGS) $(SAN) -o $@ $< $(call obj,plain) $(O)/hid.o

# the POSIX tests against the fifos of the host: checks the tests themselves
$(O)/test_vfs_pipe_linux: $(CURDIR)/test_vfs_pipe.cc $(CURDIR)/pipe_linux.cc $(GENODE_HDR)
	@mkdir -p $(dir $@)
	$(CXX) $(TEST_FLAGS) $(SAN) -o $@ $< $(CURDIR)/pipe_linux.cc

$(O)/replay_vfs_pipe: $(CURDIR)/fuzz_vfs_pipe.cc $(CURDIR)/replay_main.cc $(call obj,plain) $(O)/hid.o $(GENODE_HDR)
	$(CXX) $(TEST_FLAGS) $(SAN) -o $@ $(CURDIR)/fuzz_vfs_pipe.cc $(CURDIR)/replay_main.cc \
	       $(call obj,plain) $(O)/hid.o

$(O)/fuzz_vfs_pipe: $(CURDIR)/fuzz_vfs_pipe.cc $(call obj,fuzz) $(O)/hid.o $(GENODE_HDR)
	$(CXX) $(TEST_FLAGS) $(FUZZ_SAN) -o $@ $< $(call obj,fuzz) $(O)/hid.o

fuzz: $(O)/fuzz_vfs_pipe
	mkdir -p $(CORPUS) $(CURDIR)/seeds
	$(O)/fuzz_vfs_pipe -max_total_time=$(SECONDS) -print_final_stats=1 \
	    -artifact_prefix=$(O)/ $(CORPUS) $(CURDIR)/seeds

merge: $(O)/fuzz_vfs_pipe
	mkdir -p $(CURDIR)/seeds.new
	$(O)/fuzz_vfs_pipe -merge=1 $(CURDIR)/seeds.new $(CURDIR)/seeds $(CORPUS)
	rm -rf $(CURDIR)/seeds && mv $(CURDIR)/seeds.new $(CURDIR)/seeds

clean:
	rm -rf $(O)

.PHONY: all fuzz merge clean
