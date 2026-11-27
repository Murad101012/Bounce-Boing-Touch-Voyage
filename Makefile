# Bounce Boing Voyage (N-Gage 2.0) - reverse engineering pipeline
#
#   make            run the whole pipeline
#   make extract    unpack the .ngage MIME package into SIS installers
#   make sis        extract the game files from the SISX container
#   make elf        convert E32Image binaries to ELF for analysis
#   make rtti       recover C++ class/vtable structure from RTTI
#   make decompile  decompile every function with Ghidra
#   make clean      remove build/ (keeps downloads)
#
# Everything is derived from game.n-gage; nothing is downloaded except the
# pinned Ghidra release (see tools/bootstrap-ghidra.sh).

SHELL      := /bin/bash
ROOT       := $(CURDIR)
BUILD      := $(ROOT)/build
TOOLS      := $(ROOT)/tools
Ghidra_VER := 12.1.4
GHIDRA     := $(ROOT)/vendor/ghidra_$(Ghidra_VER)_PUBLIC
JAVA_HOME  ?= $(shell dirname $$(dirname $$(readlink -f $$(which java))))

NGAGE      := $(ROOT)/game.n-gage
PARTS      := $(BUILD)/ngage-parts
SISGAME    := $(BUILD)/sis-game
ELFDIR     := $(BUILD)/elf
DECOMPILED := $(BUILD)/decompiled
RTTI       := $(ELFDIR)/rtti.json

# Every E32Image binary shipped in the game package.
E32_BASES  := Bounce3D NRenderer16_2000afc0 ngifilemanagerfactory_2000afc0 \
              BounceBVCrack BBVdl AS_2000AFC0
E32_NAMES  := $(E32_BASES:%=%.exe) $(E32_BASES:%=%.dll)
ELFS       := $(addprefix $(ELFDIR)/,$(E32_BASES:=.elf))
RTTIS      := $(addprefix $(ELFDIR)/,$(E32_BASES:=.rtti.json))
DEC_DIRS   := $(addprefix $(DECOMPILED)/,$(E32_BASES:=))

export JAVA_HOME
export GHIDRA_INSTALL_DIR := $(GHIDRA)

.PHONY: all extract sis elf rtti decompile legacy legacy-link port-link harness boot port reference ghidra clean distclean check

all: decompile

# ---------------------------------------------------------------- extract --
# The .ngage file is a MIME multipart/mixed package: retailer XML plus one
# or more SIS (Symbian OS 9.x SISX) installers.
extract: $(PARTS)/part3_Game.sis

$(PARTS)/part3_Game.sis: $(NGAGE) $(TOOLS)/ngage_extract.py
	@mkdir -p $(PARTS)
	python3 $(TOOLS)/ngage_extract.py $(NGAGE) $(PARTS)

# -------------------------------------------------------------------- sis --
# Parse the SISX container and write out the embedded game files.
sis: $(SISGAME)/Bounce3D.exe

$(SISGAME)/Bounce3D.exe: $(PARTS)/part3_Game.sis $(TOOLS)/sisparse.py $(TOOLS)/repair_hgr.py
	@mkdir -p $(SISGAME)
	python3 $(TOOLS)/sisparse.py $(PARTS)/part3_Game.sis $(SISGAME)
	python3 $(TOOLS)/repair_hgr.py --sis $(PARTS)/part3_Game.sis --write $(SISGAME)

.PHONY: repair-hgr
repair-hgr: $(PARTS)/part3_Game.sis $(TOOLS)/repair_hgr.py
	python3 $(TOOLS)/repair_hgr.py --sis $(PARTS)/part3_Game.sis --write $(SISGAME)

# -------------------------------------------------------------------- elf --
# E32Image -> ELF32 ARM so Ghidra can analyse it, with import stubs and
# RTTI-derived names attached.
elf: $(ELFS)

# The code section's range, so the generators know which DAT_ names
# point into it.
$(BUILD)/code-range.txt: $(SISGAME)/Bounce3D.exe $(TOOLS)/e32parse.py
	@mkdir -p $(BUILD)
	@python3 -c "import sys; sys.path.insert(0, '$(TOOLS)'); \
	    import e32parse as E; h = E.parse('$(SISGAME)/Bounce3D.exe'); \
	    print('%08x:%x' % (h['code_base'], h['code_size']))" > $@

$(ELFDIR)/%.elf: $(SISGAME)/%.exe $(TOOLS)/e32toelf.py $(TOOLS)/e32parse.py
	@mkdir -p $(ELFDIR)
	python3 $(TOOLS)/e32toelf.py $< $@

$(ELFDIR)/%.elf: $(SISGAME)/%.dll $(TOOLS)/e32toelf.py $(TOOLS)/e32parse.py
	@mkdir -p $(ELFDIR)
	python3 $(TOOLS)/e32toelf.py $< $@

# ------------------------------------------------------------------- rtti --
# Recover C++ classes and vtables from the Itanium/ARM RTTI structures.
rtti: $(RTTIS)

$(ELFDIR)/%.rtti.json: $(SISGAME)/%.exe $(TOOLS)/rtti.py
	@mkdir -p $(ELFDIR)
	python3 $(TOOLS)/rtti.py $< $@

$(ELFDIR)/%.rtti.json: $(SISGAME)/%.dll $(TOOLS)/rtti.py
	@mkdir -p $(ELFDIR)
	python3 $(TOOLS)/rtti.py $< $@

# -------------------------------------------------------------- decompile --
# Headless Ghidra: decompile every function of every binary to its own C file.
decompile: $(addsuffix /INDEX.tsv,$(DEC_DIRS))

$(DECOMPILED)/%/INDEX.tsv: $(ELFDIR)/%.elf $(ELFDIR)/%.rtti.json $(ROOT)/ghidra-scripts/DecompileAllFunctions.java
	rm -rf $(BUILD)/ghidra_proj
	@mkdir -p $(BUILD)/ghidra_proj
	rm -rf $(DECOMPILED)/$*
	@mkdir -p $(DECOMPILED)/$*
	$(GHIDRA)/support/analyzeHeadless $(BUILD)/ghidra_proj $* \
	    -import $(ELFDIR)/$*.elf \
	    -scriptPath $(ROOT)/ghidra-scripts \
	    -postScript DecompileAllFunctions $(DECOMPILED)/$* $(ELFDIR)/$*.rtti.json \
	    -deleteProject

# ------------------------------------------------------------------ legacy --
# Turn the decompiled corpus into a compilable C translation-unit set.
# Built 32-bit so pointers stay 32-bit, exactly like the original ARM
# image; the x86-64 SysV ABI and ARM AAPCS agree for integer-class
# arguments, and the corpus contains no floating point literals.
LEGACY     := $(BUILD)/legacy
LEGACY_OBJ := $(BUILD)/legacy-obj
CCFLAGS    := -std=gnu17 -m32 -funsigned-char -fno-strict-aliasing -O0 \
              -fno-stack-protector -w \
              -Wno-int-conversion -Wno-incompatible-pointer-types \
              -Wno-int-to-pointer-cast -Wno-pointer-to-int-cast

legacy: $(LEGACY_OBJ)/Bounce3D.stamp

$(LEGACY)/legacy.h: $(ELFDIR)/Bounce3D.elf $(ELFDIR)/Bounce3D.symbols.h \
                                  $(ELFDIR)/Bounce3D.datatypes.h $(TOOLS)/mklegacy.py \
                                  $(TOOLS)/mkglobals.py $(TOOLS)/mkaddrmap.py \
                                  $(BUILD)/code-range.txt
	@mkdir -p $(LEGACY)
	@# The vtables and the game's own globals have to exist before the
	@# corpus can be compiled against them.
	@python3 $(TOOLS)/mkforwarders.py $(SISGAME)/Bounce3D.exe \
	    $(BUILD)/forwarders $(DECOMPILED)/Bounce3D
	@# Repair the SDK's object constructors, which the decompiler
	@# read as allocating rather than initialising.

	@python3 $(TOOLS)/mkaddrmap.py $(SISGAME)/Bounce3D.exe \
	    $(DECOMPILED)/Bounce3D $(BUILD)/addrmap.tsv $(BUILD)/forwarders
	@python3 $(TOOLS)/mkglobals.py $(SISGAME)/Bounce3D.exe $(LEGACY) \
	    $(BUILD)/globals.c $(LEGACY)/port_globals.h $(BUILD)/addrmap.tsv \
	    $(ELFDIR)/Bounce3D.datatypes.h $(BUILD)/dat-types.txt \
	    $(DECOMPILED)/Bounce3D
	python3 $(TOOLS)/mklegacy.py $(DECOMPILED)/Bounce3D $(ELFDIR)/Bounce3D.symbols.h \
	    $(LEGACY) $(ELFDIR)/Bounce3D.datatypes.h $(BUILD)/code-range.txt \
	    $(LEGACY)/port_globals.h $(BUILD)/dat-types.txt $(BUILD)/forwarders

$(LEGACY_OBJ)/Bounce3D.stamp: $(LEGACY)/legacy.h $(TOOLS)/fixctors.py
	@mkdir -p $(LEGACY_OBJ)
	@# Repair the SDK's object constructors, which the decompiler
	@# read as allocating rather than initialising.
	@python3 $(TOOLS)/fixctors.py $(SISGAME)/Bounce3D.exe \
	    $(LEGACY)/Bounce3D $(LEGACY)/Bounce3D
	@rm -f $(LEGACY_OBJ)/*.o $(LEGACY_OBJ)/errors.txt
	@for f in $(LEGACY)/Bounce3D/*.c; do \
	    $(CC) $(CCFLAGS) -I$(LEGACY) -c $$f \
	        -o $(LEGACY_OBJ)/`basename $$f .c`.o 2>>$(LEGACY_OBJ)/errors.txt; \
	 done
	@echo "legacy objects: `ls $(LEGACY_OBJ)/*.o 2>/dev/null | wc -l` / `ls $(LEGACY)/Bounce3D/*.c | wc -l`"
	@echo "remaining errors: `grep -c 'error:' $(LEGACY_OBJ)/errors.txt 2>/dev/null || echo 0`"
	@touch $@

# ------------------------------------------------------------- legacy link --
# Link the scaffold.  The linker's undefined symbols are the precise list
# of everything the game needs from the outside world: that list is the
# port surface.
LEGACY_BIN := $(BUILD)/legacy.elf

legacy-link: $(LEGACY_OBJ)/Bounce3D.stamp
	@echo "--- undefined symbols (the port surface) ---"
	@$(CC) -m32 -nostdlib -Wl,--unresolved-symbols=ignore-all \
	    -Wl,-e,entry $(LEGACY_OBJ)/*.o -o $(LEGACY_BIN) 2>$(LEGACY_OBJ)/link.txt || true
	@grep -oE "undefined reference to .[^']+" $(LEGACY_OBJ)/link.txt \
	    | cut -c 26- | sort -u > $(BUILD)/port-surface.txt || true
	@echo "port surface: `wc -l < $(BUILD)/port-surface.txt` symbols"

# ------------------------------------------------------- port link harness --
# Link the game's corpus together with the hand written organs.  The
# linker's unresolved symbols are the organs that are still missing, so
# the link is the work list.
#
# The corpus defines the platform imports as empty stubs; the real ones
# live in src/organs, so those stub files are left out of the link.
PORT_LEGACY := $(BUILD)/legacy
PORT_OBJ    := $(BUILD)/port-obj
NGA_STUBS   := runtime_ord ngiutil_ord ArenaEnv_ord BBVdl_ord

port-link: $(PORT_OBJ)/Bounce3D.stamp

$(PORT_OBJ)/Bounce3D.stamp: $(LEGACY_OBJ)/Bounce3D.stamp $(BUILD)/globals.c \
                                 $(TOOLS)/mkglobals.py $(TOOLS)/mkforwarders.py \
                                 $(TOOLS)/mkaddrmap.py $(TOOLS)/mkstubs.py \
                                 $(TOOLS)/mkabi.py \
                                 $(ROOT)/src/organs/ngage_platform.cpp \
                                 $(ROOT)/src/organs/nga_plugin.cpp \
                                 $(ROOT)/src/organs/nga_assets.cpp \
                                 $(ROOT)/src/organs/ngage_libc.cpp \
                                 $(ROOT)/src/organs/nga_runtime.cpp \
                                 $(ROOT)/src/organs/nga_assets.h \
                                 $(ROOT)/src/nga/nga.h
	@mkdir -p $(PORT_OBJ)
	@# Rebuild the ELF with the data words the decompiler named after
	@# their address, so the corpus' global references resolve.
	@python3 $(TOOLS)/mkdat.py $(DECOMPILED)/Bounce3D $(BUILD)/dat-symbols.tsv
	@python3 $(TOOLS)/e32toelf.py $(SISGAME)/Bounce3D.exe \
	    $(ELFDIR)/Bounce3D.port.elf $(BUILD)/ordinals.json \
	    $(BUILD)/dat-symbols.tsv >/dev/null
	@find $(PORT_OBJ) -maxdepth 1 -name '*.o' -delete
	@rm -f $(PORT_OBJ)/link.txt $(PORT_OBJ)/errors.txt
	@cp $(ELFDIR)/Bounce3D.port.elf $(ELFDIR)/Bounce3D.elf
	@rm -rf $(PORT_OBJ)/stubs $(PORT_OBJ)/forwarders
	@python3 $(TOOLS)/mkstubs.py $(LEGACY)/Bounce3D $(PORT_OBJ)/stubs
	@python3 $(TOOLS)/mkforwarders.py $(SISGAME)/Bounce3D.exe \
	    $(PORT_OBJ)/forwarders $(LEGACY)/Bounce3D
	@python3 $(TOOLS)/mkabi.py $(BUILD)/reference/epoc9.def $(PORT_OBJ)/abi_glue.c
	@# The vtables and the game's own globals.
	@cp $(BUILD)/globals.c $(PORT_OBJ)/globals.c
	@$(CC) $(CCFLAGS) -I$(LEGACY) -c $(PORT_OBJ)/globals.c \
	    -o $(PORT_OBJ)/globals.o 2>>$(PORT_OBJ)/errors.txt || true
	@$(CC) $(CCFLAGS) -c $(PORT_OBJ)/abi_glue.c -o $(PORT_OBJ)/abi_glue.o \
	    2>>$(PORT_OBJ)/errors.txt || true
	@for f in $(LEGACY)/Bounce3D/*.c; do \
	    case "$$f" in \
	      # The synthetic import stubs duplicate the corpus' own \
	      # thunks; the corpus' ones are rebuilt by mkstubs.py. \
	      */10000*_ord*.c) continue;; \
	      */000cc*_thunk_EXT_FUN_*) continue;; \
	      # The N-Gage platform functions are provided by the organ. \
	      *runtime_ord*|*ngiutil_ord*|*ArenaEnv_ord*|*BBVdl_ord*) continue;; \
	      # The SDK's allocator, which the organ provides for real. \
	      */000cc*_libpthread_ord1.c|*/000cc*_libpthread_ord12.c|*/000cc*_libpthread_ord21.c) continue;; \
	      # Thread creation, which the organ provides for the loader worker. \
	      */000cc*_euser_ord613.c) continue;; \
	      # The C library the organ provides for real. \
	      *libc_ord*) continue;; \
	      # The ARM soft-float conversions the game imports through \
	      # its C++ runtime. \
	      *libstdcpp_ord*) continue;; \
	      # The runtime factory and time services are provided by the \
	      # runtime organ. \
	      */000cc*_libm_ord*) continue;; \
	      # The ARM C++ ABI helpers are provided by the generated glue. \
	      *_dfpaeabi_ord*|*_drtaeabi_ord*) continue;; \
	      # The plugin loader and the protected SDK file system step \
	      # did not decompile; the organ provides them. \
	      */000bc7d6_*|*/000bc97e_*|*/000bd34e_*|*/000bd658_*) continue;; \
	      # The SDK's object constructors, which the organ provides. \
	      */00064d78_*|*/00064d8c_*|*/00064dc4_*) continue;; \
	    esac; \
	    $(CC) $(CCFLAGS) -I$(LEGACY) -c $$f -o $(PORT_OBJ)/`basename $$f .c`.o \
	        2>>$(PORT_OBJ)/errors.txt || true; \
	 done
	@for f in $(LEGACY)/*.c; do \
	    $(CC) $(CCFLAGS) -I$(LEGACY) -c $$f \
	        -o $(PORT_OBJ)/`basename $$f .c`.o 2>>$(PORT_OBJ)/errors.txt || true; \
	 done
	@for f in $(PORT_OBJ)/forwarders/*.c; do \
	    $(CC) $(CCFLAGS) -I$(LEGACY) -c $$f \
	        -o $(PORT_OBJ)/fw_`basename $$f .c`.o 2>>$(PORT_OBJ)/errors.txt || true; \
	 done
	@for f in $(PORT_OBJ)/stubs/*.c; do \
	    $(CC) $(CCFLAGS) -I$(LEGACY) -c $$f \
	        -o $(PORT_OBJ)/`basename $$f .c`.o 2>>$(PORT_OBJ)/errors.txt || true; \
	 done
	@$(CXX) -m32 $(PORT_CFLAGS) -c $(PORT_DIR)/organs/ngage_platform.cpp \
	    -o $(PORT_OBJ)/ngage_platform.o
	@$(CXX) -m32 $(PORT_CFLAGS) -c $(PORT_DIR)/organs/nga_plugin.cpp \
	    -o $(PORT_OBJ)/nga_plugin.o
	@$(CXX) -m32 $(PORT_CFLAGS) -c $(PORT_DIR)/organs/nga_assets.cpp \
	    -o $(PORT_OBJ)/nga_assets.o
	@$(CXX) -m32 $(PORT_CFLAGS) -c $(PORT_DIR)/organs/ngage_libc.cpp \
	    -o $(PORT_OBJ)/ngage_libc.o
	@$(CXX) -m32 $(PORT_CFLAGS) -c $(PORT_DIR)/organs/nga_runtime.cpp \
	    -o $(PORT_OBJ)/nga_runtime.o
	@# The corpus defines a few symbols twice (the same function emitted
	@# under two names by the decompiler); let the linker pick one.
	@$(CC) -m32 -no-pie -Wl,--unresolved-symbols=ignore-all \
	    -Wl,--allow-multiple-definition -Wl,-e,entry \
	    $(PORT_OBJ)/*.o -o $(BUILD)/port.elf -lstdc++ -lm \
	    2>$(PORT_OBJ)/link.txt || true
	@grep -oE "undefined reference to .[^']+" $(PORT_OBJ)/link.txt \
	    | cut -c 26- | sort -u > $(BUILD)/organs-missing.txt || true
	@echo "organs still missing: `wc -l < $(BUILD)/organs-missing.txt`"
	@head -20 $(BUILD)/organs-missing.txt
	@touch $@

# A harness for the port's plugin layer: it calls the game's own plugin
# bootstrap and asks the file system for one of the game's assets.
harness: $(BUILD)/harness

# A harness that boots the game's own GameMain through the runtime organ.
boot: $(BUILD)/boot-harness

$(BUILD)/boot-harness: $(PORT_OBJ)/Bounce3D.stamp $(TOOLS)/harness_boot.c
	@$(CC) $(CCFLAGS) -I$(LEGACY) -c $(TOOLS)/harness_boot.c \
	    -o $(PORT_OBJ)/harness_boot.o
	@$(CC) -m32 -no-pie -Wl,--unresolved-symbols=ignore-all \
	    -Wl,--allow-multiple-definition $(PORT_OBJ)/*.o -o $@ \
	    -lstdc++ -lm 2>/dev/null || true

$(BUILD)/harness: $(PORT_OBJ)/Bounce3D.stamp $(TOOLS)/harness_plugin.c
	@$(CC) $(CCFLAGS) -I$(LEGACY) -c $(TOOLS)/harness_plugin.c \
	    -o $(PORT_OBJ)/harness_plugin.o
	@$(CC) -m32 -no-pie -Wl,--unresolved-symbols=ignore-all \
	    -Wl,--allow-multiple-definition $(PORT_OBJ)/*.o -o $@ \
	    -lstdc++ -lm 2>/dev/null || true

# ----------------------------------------------------------------- port --
# The Linux port itself.  SDL2 provides the window, the keyboard and the
# audio device; the game only ever sees the N-Gage platform API in
# src/nga/nga.h.
PORT_DIR  := $(ROOT)/src
PORT_BIN  := $(BUILD)/bounce-boing-voyage
PORT_SRC  := $(PORT_DIR)/main.cpp \
             $(PORT_DIR)/nga/nga.cpp \
             $(PORT_DIR)/host/host_sdl2.cpp
SDL_CFLAGS := $(shell pkg-config --cflags sdl2 2>/dev/null)
SDL_LIBS   := $(shell pkg-config --libs sdl2 2>/dev/null || echo -lSDL2)
CXXFLAGS  ?= -std=gnu++17 -O2 -Wall
PORT_CFLAGS = $(CXXFLAGS) $(SDL_CFLAGS) -I$(PORT_DIR)

port: $(PORT_BIN)

$(PORT_BIN): $(PORT_SRC) $(PORT_DIR)/nga/nga.h $(PORT_DIR)/host/host.h
	@mkdir -p $(BUILD)
	$(CXX) $(PORT_CFLAGS) $(PORT_SRC) -o $@ $(SDL_LIBS)

# ---------------------------------------------------------------- reference --
# Public platform reference data: the N-Gage / Symbian ROM export names.
reference:
	bash $(TOOLS)/fetch-reference.sh

# ------------------------------------------------------------------ ghidra --
ghidra:
	bash $(TOOLS)/bootstrap-ghidra.sh

check:
	@echo "java       : $$(java -version 2>&1 | head -1)"
	@echo "ghidra     : $$([ -x $(GHIDRA)/ghidraRun ] && echo present || echo MISSING - run 'make ghidra')"
	@echo "node       : $$(node --version)"
	@echo "input      : $(NGAGE)"

clean:
	rm -rf $(BUILD)

distclean: clean
	rm -rf $(ROOT)/vendor
