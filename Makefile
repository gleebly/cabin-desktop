CXX ?= g++
CFLAGS ?= -O2 -g
CXXFLAGS ?= -O2 -g
PKGS = wayland-server xkbcommon epoxy egl xcb xcb-composite xcb-res xcb-icccm xcb-xfixes
APP_PKGS = sdl3 libjxl pangocairo libpng librsvg-2.0 wayland-client libsystemd
WARN = -Wall -Wextra -Wno-missing-field-initializers -Wno-maybe-uninitialized
B = build
PROTO = xdg-shell linux-dmabuf-v1 viewporter xdg-decoration-unstable-v1 \
        xwayland-shell-v1 pointer-constraints-unstable-v1 relative-pointer-unstable-v1 \
        primary-selection-unstable-v1 idle-inhibit-unstable-v1
HOSTPROTO = kde-output-order-v1  # spoken to KWin only
PH = $(PROTO:%=$(B)/%-server.h)
PO = $(PROTO:%=$(B)/%.o) $(HOSTPROTO:%=$(B)/%.o)
CORE = $(B)/compositor.o $(B)/xwm.o $(PO)
FLAGS = -std=c++20 $(WARN) -Icore -Iapp -I$(B) $(shell pkg-config --cflags $(PKGS) $(APP_PKGS))
LIBS = $(shell pkg-config --libs $(PKGS) $(APP_PKGS)) -lm -pthread

all: $(B)/cabin
$(B):
	mkdir -p $@
$(B)/%-server.h: protocols/%.xml | $(B)
	wayland-scanner server-header $< $@
$(B)/%-client.h: protocols/%.xml | $(B)
	wayland-scanner client-header $< $@
$(B)/hostkeys.o: $(B)/relative-pointer-unstable-v1-client.h
$(B)/monitors.o: $(B)/kde-output-order-v1-client.h
$(B)/%.c: protocols/%.xml | $(B)
	wayland-scanner private-code $< $@
$(PO): $(B)/%.o: $(B)/%.c
	$(CC) $(CFLAGS) -c $< -o $@
$(B)/compositor.o $(B)/xwm.o: $(B)/%.o: core/%.cpp $(PH)
	$(CXX) $(CXXFLAGS) $(FLAGS) -MMD -c $< -o $@
$(B)/%.o: app/%.cpp | $(B)
	$(CXX) $(CXXFLAGS) $(FLAGS) -MMD -c $< -o $@
$(B)/cabin: $(B)/main.o $(B)/render.o $(B)/scene.o $(B)/mesh.o $(B)/room.o $(B)/keeper.o $(B)/desktop.o $(B)/hostkeys.o $(B)/monitors.o $(B)/icons.o $(B)/notify.o $(B)/tray.o $(B)/panel.o $(B)/bazaar.o $(B)/music.o $(B)/workbench.o $(CORE)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $^ -o $@ $(LIBS)
$(B)/test_logic: tests/test_logic.cpp app/desktop.cpp app/keeper.cpp app/mesh.cpp app/*.h | $(B)
	$(CXX) $(CXXFLAGS) $(LDFLAGS) $(FLAGS) tests/test_logic.cpp app/desktop.cpp app/keeper.cpp app/mesh.cpp -o $@

test: $(B)/test_logic
	$(B)/test_logic
$(B)/testclient: tests/testclient.c | $(B)
	$(CC) -O1 -g -Wall -Wextra $< -o $@ $(shell pkg-config --cflags --libs sdl3)
$(B)/fakeservices: tests/fakeservices.c | $(B)
	$(CC) -O1 -g -Wall -Wextra $< -o $@ $(shell pkg-config --cflags --libs libsystemd)
$(B)/fakemouse: tests/fakemouse.c tests/fake-input.xml | $(B)
	wayland-scanner client-header tests/fake-input.xml $(B)/fake-input-client.h
	wayland-scanner private-code tests/fake-input.xml $(B)/fake-input.c
	$(CC) -O1 -g -Wall -Wextra -I$(B) $< $(B)/fake-input.c -o $@ $(shell pkg-config --cflags --libs wayland-client)
e2e: $(B)/cabin $(B)/testclient $(B)/fakeservices $(B)/fakemouse
	scripts/e2e.sh
	scripts/e2e-x11.sh
	scripts/e2e-session.sh
	scripts/e2e-mouse.sh
	scripts/e2e-monitors.sh
	scripts/e2e-desktop.sh
	scripts/e2e-music.sh
clean:
	rm -rf $(B)

# Adds "Cabin" to the login screen. Other desktops are left alone.
DESTDIR ?=
PREFIX ?= /usr/local
LIB = $(DESTDIR)$(PREFIX)/lib/cabin
install: $(B)/cabin
	install -Dm755 $(B)/cabin $(LIB)/bin/cabin
	install -Dm755 scripts/bazaar.sh $(LIB)/scripts/bazaar.sh
	install -Dm755 scripts/music.sh $(LIB)/scripts/music.sh
	install -Dm755 session/cabin-session $(DESTDIR)$(PREFIX)/bin/cabin-session
	install -Dm644 session/cabin-session.target $(DESTDIR)$(PREFIX)/lib/systemd/user/cabin-session.target
	install -d $(DESTDIR)/usr/share/wayland-sessions
	sed 's|/usr/local|$(PREFIX)|' session/cabin.desktop > $(DESTDIR)/usr/share/wayland-sessions/cabin.desktop
	chmod 644 $(DESTDIR)/usr/share/wayland-sessions/cabin.desktop
	install -Dm644 session/cabin-portals.conf $(DESTDIR)/usr/share/xdg-desktop-portal/cabin-portals.conf
uninstall:
	rm -f $(LIB)/bin/cabin $(LIB)/scripts/bazaar.sh $(LIB)/scripts/music.sh $(DESTDIR)$(PREFIX)/bin/cabin-session \
	  $(DESTDIR)$(PREFIX)/lib/systemd/user/cabin-session.target $(DESTDIR)/usr/share/wayland-sessions/cabin.desktop \
	  $(DESTDIR)/usr/share/xdg-desktop-portal/cabin-portals.conf
	-rmdir $(LIB)/bin $(LIB)/scripts $(LIB)
.PHONY: all test e2e clean install uninstall
-include $(B)/*.d
