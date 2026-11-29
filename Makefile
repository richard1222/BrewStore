PS3DEV ?= /opt/ps3sdk
PSL1GHT ?= $(PS3DEV)
export PS3DEV PSL1GHT
include $(PSL1GHT)/ppu_rules
TARGET := brewstore
TITLE := BrewStore
APPID := STOR00001
CONTENTID := UP0001-$(APPID)_00-BREWSTORE0000001
BUILDDIR := $(CURDIR)/build
PKGFILES := $(CURDIR)/local/package
ICON0 := $(CURDIR)/local/ICON0.PNG
SFOXML := $(BUILDDIR)/bs-sfo.xml
CPPFLAGS += -Isrc -I$(PORTLIBS)/include/SDL2 -I$(PORTLIBS)/include -I$(PORTLIBS)/include/freetype2 $(LIBPSL1GHT_INC)
CFLAGS += -std=gnu99 -O2 -Wall -Wextra -ffunction-sections -fdata-sections $(MACHDEP)
CPPFLAGS += -MMD -MP
CPPFLAGS += -DBS_PS3 -DNL_NATIVE_DISPLAY
LDFLAGS += $(LIBPSL1GHT_LIB) -L$(PORTLIBS)/lib -Wl,--gc-sections
LDLIBS := -lSDL2 -lfreetype -lz -lgcm_sys -lrsx -lsysutil -lio -laudio -lrt -llv2 -lm -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lnet -lnetctl -lsysmodule
OBJECTS := $(addprefix $(BUILDDIR)/,main.o store.o net.o sha256.o osk.o log.o runtime.o ui.o display.o sfo.o scan.o vercmp.o match.o queue.o favs.o ports.o pkglist.o fileio.o shots.o gh.o hist.o)
.PHONY: all pkg host-test
all: $(TARGET).self
pkg: $(TARGET).pkg
$(TARGET).elf: $(OBJECTS) Makefile
	$(CC) $(LDFLAGS) $(OBJECTS) $(LDLIBS) -o $@
PACKAGE_ASSETS := $(shell find $(PKGFILES) -type f 2>/dev/null)
$(TARGET).pkg: $(TARGET).self Makefile $(ICON0) $(PACKAGE_ASSETS) $(SFOXML)
$(SFOXML): src/version.h tools/make_sfo_xml.py $(PS3DEV)/bin/sfo.xml
	python3 tools/make_sfo_xml.py src/version.h $(PS3DEV)/bin/sfo.xml $@
# Assets are data, so do not search SDK executable/%.o implicit rules for them.
$(PACKAGE_ASSETS): ;
$(BUILDDIR)/%.o: src/%.c Makefile
	mkdir -p $(BUILDDIR)
	$(CC) $(CPPFLAGS) $(CFLAGS) -c $< -o $@
host-test:
	mkdir -p build
	gcc -std=c99 -Wall -Wextra -Werror -Isrc tests/test_store.c src/store.c -o build/test_store
	./build/test_store
	gcc -std=c99 -Wall -Wextra -Werror -Isrc tests/test_v102.c src/store.c src/vercmp.c src/sfo.c src/scan.c src/match.c src/queue.c src/favs.c src/ports.c src/pkglist.c src/fileio.c -o build/test_v102
	./build/test_v102
	gcc -std=c99 -Wall -Wextra -Werror -Isrc tests/test_v103.c src/gh.c src/hist.c src/fileio.c -o build/test_v103
	./build/test_v103
-include $(OBJECTS:.o=.d)
