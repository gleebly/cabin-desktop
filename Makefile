CXX ?= g++
CXXFLAGS ?= -O2 -g
PKGS = wayland-server xkbcommon epoxy egl
APP_PKGS = sdl3 pangocairo libpng
WARN = -Wall -Wextra -Wno-missing-field-initializers -Wno-maybe-uninitialized
B = build
PROTO = xdg-shell linux-dmabuf-v1 viewporter xdg-decoration-unstable-v1
PH = $(PROTO:%=$(B)/%-server.h)
PO = $(PROTO:%=$(B)/%.o)
CORE = $(B)/compositor.o $(PO)
FLAGS = -std=c++20 $(WARN) -Icore -Iapp -I$(B) $(shell pkg-config --cflags $(PKGS) $(APP_PKGS))
LIBS = $(shell pkg-config --libs $(PKGS) $(APP_PKGS)) -lm

all: $(B)/cabin
$(B):
	mkdir -p $@
$(B)/%-server.h: protocols/%.xml | $(B)
	wayland-scanner server-header $< $@
$(B)/%.c: protocols/%.xml | $(B)
	wayland-scanner private-code $< $@
$(PO): $(B)/%.o: $(B)/%.c
	$(CC) -O2 -c $< -o $@
$(B)/compositor.o: core/compositor.cpp $(PH)
	$(CXX) $(CXXFLAGS) $(FLAGS) -MMD -c $< -o $@
$(B)/%.o: app/%.cpp | $(B)
	$(CXX) $(CXXFLAGS) $(FLAGS) -MMD -c $< -o $@
$(B)/cabin: $(B)/main.o $(B)/render.o $(B)/desktop.o $(CORE)
	$(CXX) $(CXXFLAGS) $^ -o $@ $(LIBS)
$(B)/test_logic: tests/test_logic.cpp app/desktop.cpp app/*.h | $(B)
	$(CXX) $(CXXFLAGS) $(FLAGS) tests/test_logic.cpp app/desktop.cpp -o $@

test: $(B)/test_logic
	$(B)/test_logic
e2e: $(B)/cabin
	scripts/e2e.sh
clean:
	rm -rf $(B)
.PHONY: all test e2e clean
-include $(B)/*.d
