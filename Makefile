# Builds out/hitman3_move.prx, a GoldHEN plugin.
#
# NOT RUN: the sandbox this was written in has no OpenOrbis toolchain release (libc++ headers, link.x, the stub
# libraries, create-fself). The compiler flags and the link/sign steps follow the build recipe of the GoldHEN
# plugin template (plugin_src/plugin_template/Makefile in the GoldHEN plugin repository) and the OpenOrbis sample
# Makefiles, which is what I could read. If a step fails, the first thing to compare is that template Makefile.
#
# Needs:
#   OO_PS4_TOOLCHAIN  the OpenOrbis PS4 toolchain release directory
#   GOLDHEN_SDK       a GoldHEN_Plugins_SDK checkout in which `make` has already been run (it produces
#                     build/crtprx.o and libGoldHEN_Hook.a)
# And clang, ld.lld on PATH (LLVM 10 or newer, as the SDK README asks).

TOOLCHAIN := $(OO_PS4_TOOLCHAIN)
GH_SDK    := $(GOLDHEN_SDK)

ifeq ($(TOOLCHAIN),)
$(error Set OO_PS4_TOOLCHAIN to your OpenOrbis toolchain directory)
endif
ifeq ($(GH_SDK),)
$(error Set GOLDHEN_SDK to a GoldHEN_Plugins_SDK checkout where `make` has been run)
endif

NAME   := hitman3_move
OUT    := out
OBJDIR := $(OUT)/obj

# -lScePad provides the import used to find scePadReadState / scePadRead (gamepad_helper links it the same way).
# -lSceUserService is for sceUserServiceGetInitialUser (frame_logger links it the same way). libSceMove is not linked:
# its exports are resolved by name at run time (src/orbis/move_source_orbis.cpp).
LIBS := -lSceLibcInternal -lGoldHEN_Hook -lkernel -lSceSysmodule -lScePad -lSceUserService

SRCS := $(wildcard src/core/*.cpp) $(wildcard src/orbis/*.cpp)
OBJS := $(patsubst src/%.cpp,$(OBJDIR)/%.o,$(SRCS))

# The probe plugin: the smallest possible plugin (src/probe/probe_main.cpp), same toolchain and link recipe.
PROBE_OBJS := $(OBJDIR)/probe/probe_main.o $(OBJDIR)/orbis/notify.o

# No exceptions, no RTTI, no thread-safe statics, no errno-setting math: the plugin links no C++ runtime library
# (checked: the objects import only libc and libm names plus the kernel, pad, Detour and HDE64 symbols).
# gnu++20, not c++20: the first CI run failed in the OpenOrbis libc++ with "use of undeclared identifier 'nanosleep'"
# under -std=c++20. Strict ISO mode hiding the declaration is the likely cause (GoldHEN's template builds in clang's
# default gnu mode); gnu++20 is the fix being tried.
CXXFLAGS := --target=x86_64-pc-freebsd12-elf -fPIC -funwind-tables -c -std=gnu++20 -O2 -Wall -Wextra \
            -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-math-errno \
            -isysroot $(TOOLCHAIN) -isystem $(TOOLCHAIN)/include -isystem $(TOOLCHAIN)/include/c++/v1 \
            -I$(GH_SDK)/include -Isrc/core -Isrc/orbis

LDFLAGS := -m elf_x86_64 -pie --script $(TOOLCHAIN)/link.x -e _init --eh-frame-hdr \
           -L$(TOOLCHAIN)/lib -L$(GH_SDK) $(LIBS)

UNAME_S := $(shell uname -s)
ifeq ($(UNAME_S),Linux)
    CXX := clang++
    LD  := ld.lld
    CDIR := linux
endif
ifeq ($(UNAME_S),Darwin)
    CXX := /usr/local/opt/llvm/bin/clang++
    LD  := /usr/local/opt/llvm/bin/ld.lld
    CDIR := macos
endif

ELF  := $(OUT)/$(NAME).elf
OELF := $(OUT)/$(NAME).oelf
PRX  := $(OUT)/$(NAME).prx

PROBE_ELF  := $(OUT)/hitman3_probe.elf
PROBE_OELF := $(OUT)/hitman3_probe.oelf
PROBE_PRX  := $(OUT)/hitman3_probe.prx

.PHONY: all clean
.DEFAULT_GOAL := all

all: $(PRX) $(PROBE_PRX)

$(PRX): $(OBJS)
	$(LD) $(GH_SDK)/build/crtprx.o $(OBJS) -o $(ELF) $(LDFLAGS)
	$(TOOLCHAIN)/bin/$(CDIR)/create-fself -in=$(ELF) -out=$(OELF) --lib=$(PRX) --paid 0x3800000000000011

$(PROBE_PRX): $(PROBE_OBJS)
	$(LD) $(GH_SDK)/build/crtprx.o $(PROBE_OBJS) -o $(PROBE_ELF) $(LDFLAGS)
	$(TOOLCHAIN)/bin/$(CDIR)/create-fself -in=$(PROBE_ELF) -out=$(PROBE_OELF) --lib=$(PROBE_PRX) --paid 0x3800000000000011

$(OBJDIR)/%.o: src/%.cpp
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) -o $@ $<

clean:
	rm -rf $(OUT)
