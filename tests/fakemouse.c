// Moves the pointer of a test KWin from outside, as hardware would:
//   fakemouse abs X Y | rel DX DY | click | down | up | wait MS ...
// "abs" is what a virtual machine's tablet sends, "rel" an ordinary mouse.
// KWin must run with KWIN_WAYLAND_NO_PERMISSION_CHECKS=1.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wayland-client.h>

#include "fake-input-client.h"

static struct org_kde_kwin_fake_input* in;
static void global(void* d, struct wl_registry* r, uint32_t name, const char* iface, uint32_t v) {
  (void)d, (void)v;
  if (!strcmp(iface, "org_kde_kwin_fake_input")) in = wl_registry_bind(r, name, &org_kde_kwin_fake_input_interface, 3);
}
static void gone(void* d, struct wl_registry* r, uint32_t name) { (void)d, (void)r, (void)name; }

int main(int argc, char** argv) {
  struct wl_display* dpy = wl_display_connect(NULL);
  if (!dpy) return fprintf(stderr, "fakemouse: no display\n"), 1;
  static const struct wl_registry_listener l = {global, gone};
  wl_registry_add_listener(wl_display_get_registry(dpy), &l, NULL);
  wl_display_roundtrip(dpy);
  if (!in) return fprintf(stderr, "fakemouse: KWin offers no fake input\n"), 1;
  org_kde_kwin_fake_input_authenticate(in, "test", "test");
  for (int i = 1; i < argc;) {
    if (!strcmp(argv[i], "wait") && i + 1 < argc) {
      usleep((useconds_t)atoi(argv[i + 1]) * 1000);
      i += 2;
      continue;
    }
    int click = !strcmp(argv[i], "click");
    if (click || !strcmp(argv[i], "down") || !strcmp(argv[i], "up")) {
      if (strcmp(argv[i], "up")) org_kde_kwin_fake_input_button(in, 0x110, 1);
      if (strcmp(argv[i], "down")) org_kde_kwin_fake_input_button(in, 0x110, 0);
      wl_display_roundtrip(dpy);
      usleep(15000);
      ++i;
      continue;
    }
    if (i + 2 >= argc) return 1;
    wl_fixed_t x = wl_fixed_from_double(atof(argv[i + 1])), y = wl_fixed_from_double(atof(argv[i + 2]));
    if (!strcmp(argv[i], "abs")) org_kde_kwin_fake_input_pointer_motion_absolute(in, x, y);
    else org_kde_kwin_fake_input_pointer_motion(in, x, y);
    wl_display_roundtrip(dpy);
    usleep(15000);
    i += 3;
  }
  return 0;
}
