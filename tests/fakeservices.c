// A tray app and a music player for the desktop test. Logs what is asked of them.
#include <stdio.h>
#include <string.h>
#include <systemd/sd-bus.h>

static FILE* f;
static int quit;

static int str(sd_bus* b, const char* p, const char* i, const char* prop, sd_bus_message* r, void* d, sd_bus_error* e) {
  (void)b, (void)p, (void)i, (void)d, (void)e;
  const char* v = !strcmp(prop, "Title") ? "Chatterbox" : !strcmp(prop, "IconName") ? "firefox" : !strcmp(prop, "PlaybackStatus") ? "Playing" : !strcmp(prop, "Status") ? "Active" : "chat";
  return sd_bus_message_append(r, "s", v);
}
static int menuPath(sd_bus* b, const char* p, const char* i, const char* prop, sd_bus_message* r, void* d, sd_bus_error* e) {
  (void)b, (void)p, (void)i, (void)prop, (void)d, (void)e;
  return sd_bus_message_append(r, "o", "/Menu");
}
static int plain(sd_bus_message* m, void* d, sd_bus_error* e) {
  (void)d, (void)e;
  fprintf(f, "%s\n", sd_bus_message_get_member(m));
  return !strcmp(sd_bus_message_get_member(m), "AboutToShow") ? sd_bus_reply_method_return(m, "b", 0) : sd_bus_reply_method_return(m, "");
}
static int event(sd_bus_message* m, void* d, sd_bus_error* e) {
  (void)d, (void)e;
  int id = 0;
  const char* what;
  sd_bus_message_read(m, "is", &id, &what);
  fprintf(f, "Event %d\n", id);
  quit = id == 7;
  return sd_bus_reply_method_return(m, "");
}
static int layout(sd_bus_message* m, void* d, sd_bus_error* e) {
  (void)d, (void)e;
  sd_bus_message* r = NULL;
  sd_bus_message_new_method_return(m, &r);
  int n = sd_bus_message_append(r, "u(ia{sv}av)", 1, 0, 0, 5,
      "(ia{sv}av)", 1, 1, "label", "s", "_Open", 0,
      "(ia{sv}av)", 2, 1, "label", "s", "Status", 2,
          "(ia{sv}av)", 3, 1, "label", "s", "Away", 0,
          "(ia{sv}av)", 4, 1, "label", "s", "Busy", 0,
      "(ia{sv}av)", 5, 1, "type", "s", "separator", 0,
      "(ia{sv}av)", 6, 2, "label", "s", "Secret", "enabled", "b", 0, 0,
      "(ia{sv}av)", 7, 1, "label", "s", "_Quit", 0);
  if (n >= 0) n = sd_bus_send(NULL, r, NULL);
  sd_bus_message_unref(r);
  return n;
}

static const sd_bus_vtable item[] = {SD_BUS_VTABLE_START(0), SD_BUS_PROPERTY("Id", "s", str, 0, 0), SD_BUS_PROPERTY("Title", "s", str, 0, 0),
    SD_BUS_PROPERTY("Status", "s", str, 0, 0), SD_BUS_PROPERTY("IconName", "s", str, 0, 0), SD_BUS_PROPERTY("Menu", "o", menuPath, 0, 0),
    SD_BUS_METHOD("Activate", "ii", "", plain, SD_BUS_VTABLE_UNPRIVILEGED), SD_BUS_VTABLE_END};
static const sd_bus_vtable menu[] = {SD_BUS_VTABLE_START(0), SD_BUS_METHOD("AboutToShow", "i", "b", plain, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetLayout", "iias", "u(ia{sv}av)", layout, SD_BUS_VTABLE_UNPRIVILEGED), SD_BUS_METHOD("Event", "isvu", "", event, SD_BUS_VTABLE_UNPRIVILEGED), SD_BUS_VTABLE_END};
static const sd_bus_vtable player[] = {SD_BUS_VTABLE_START(0), SD_BUS_PROPERTY("PlaybackStatus", "s", str, 0, 0),
    SD_BUS_METHOD("PlayPause", "", "", plain, SD_BUS_VTABLE_UNPRIVILEGED), SD_BUS_METHOD("Next", "", "", plain, SD_BUS_VTABLE_UNPRIVILEGED), SD_BUS_VTABLE_END};

int main(int argc, char** argv) {
  sd_bus* b = NULL;
  if (argc < 2 || !(f = fopen(argv[1], "w")) || sd_bus_open_user(&b) < 0) return 1;
  setvbuf(f, NULL, _IOLBF, 0);
  sd_bus_add_object_vtable(b, NULL, "/StatusNotifierItem", "org.kde.StatusNotifierItem", item, NULL);
  sd_bus_add_object_vtable(b, NULL, "/Menu", "com.canonical.dbusmenu", menu, NULL);
  sd_bus_add_object_vtable(b, NULL, "/org/mpris/MediaPlayer2", "org.mpris.MediaPlayer2.Player", player, NULL);
  const char* me = NULL;
  sd_bus_get_unique_name(b, &me);
  if (sd_bus_request_name(b, "org.mpris.MediaPlayer2.fake", 0) < 0) return 1;
  if (sd_bus_call_method(b, "org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher", "org.kde.StatusNotifierWatcher", "RegisterStatusNotifierItem", NULL, NULL, "s", me) < 0) return 1;
  while (!quit) {
    int r = sd_bus_process(b, NULL);
    if (r < 0) return 1;
    if (!r) sd_bus_wait(b, (uint64_t)-1);
  }
  fprintf(f, "bye\n");
  sd_bus_flush_close_unref(b);
  return 0;
}
