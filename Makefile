# gloriousctl - GNU make is required (use gmake on the BSDs).

PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
UDEVRULESDIR ?= /etc/udev/rules.d

# HIDAPI backend: hidapi-hidraw (Linux, default) or hidapi-libusb.
# The libusb backend detaches the kernel driver while the tool runs.
HIDAPI ?= hidapi-hidraw
PKG_CONFIG ?= pkg-config

CFLAGS ?= -O2 -g
WARNINGS ?= -Wall -Wextra

HIDAPI_INCLUDEDIR := $(shell $(PKG_CONFIG) --variable=includedir $(HIDAPI) 2>/dev/null)
HIDAPI_LIBS := $(shell $(PKG_CONFIG) --libs $(HIDAPI) 2>/dev/null || echo -l$(HIDAPI))
HIDAPI_CPPFLAGS := $(if $(HIDAPI_INCLUDEDIR),-I$(HIDAPI_INCLUDEDIR))

MOCK_BIN := tests/gloriousctl-mock

.PHONY: all check install install-udev uninstall clean

all: gloriousctl

gloriousctl: gloriousctl.c
	$(CC) $(CPPFLAGS) $(HIDAPI_CPPFLAGS) $(CFLAGS) $(WARNINGS) gloriousctl.c -o $@ $(LDFLAGS) $(HIDAPI_LIBS) $(LDLIBS)

# The test binary is linked against an in-memory mouse; it never touches USB.
$(MOCK_BIN): gloriousctl.c tests/mock/mock_hidapi.c tests/mock/hidapi/hidapi.h
	$(CC) $(CPPFLAGS) -Itests/mock $(CFLAGS) $(WARNINGS) gloriousctl.c tests/mock/mock_hidapi.c -o $@ $(LDFLAGS)

check: $(MOCK_BIN)
	sh tests/run-tests.sh ./$(MOCK_BIN)

install: gloriousctl
	install -d $(DESTDIR)$(BINDIR)
	install -m 0755 gloriousctl $(DESTDIR)$(BINDIR)/gloriousctl

install-udev:
	install -d $(DESTDIR)$(UDEVRULESDIR)
	install -m 0644 udev/69-gloriousctl.rules $(DESTDIR)$(UDEVRULESDIR)/69-gloriousctl.rules

uninstall:
	rm -f $(DESTDIR)$(BINDIR)/gloriousctl
	rm -f $(DESTDIR)$(UDEVRULESDIR)/69-gloriousctl.rules

clean:
	rm -f gloriousctl $(MOCK_BIN) *.gcda *.gcno *.gcov tests/*.gcda tests/*.gcno
