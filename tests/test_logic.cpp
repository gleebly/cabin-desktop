#include <cstdio>

#include "desktop.h"
#include "modes.h"
#include "search.h"
#include "slots.h"

using namespace cabin;
static int fails = 0, checks = 0;
#define CHECK(x) (++checks, (x) ? 0 : (++fails, std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #x)))

static std::vector<std::string> argv(const char* exec) {
  DesktopApp a;
  a.exec = exec;
  a.name = "My App";
  a.icon = "ico";
  return execToArgv(a);
}
using V = std::vector<std::string>;

int main() {
  // .desktop parsing
  DesktopApp a;
  CHECK(parseDesktopFile("[Desktop Entry]\nType=Application\nName=Web\nName[de]=Netz\nExec=web %U\nCategories=Network;WebBrowser;\n[Desktop Action x]\nName=Bad\nExec=bad\n", "de_DE.UTF-8", "Cabin", &a));
  CHECK(a.name == "Netz" && a.exec == "web %U" && a.shelf == kInternet);
  auto shown = [&](std::string extra) { DesktopApp t; return parseDesktopFile("[Desktop Entry]\nType=Application\nName=N\nExec=n\n" + extra, "C", "Cabin", &t); };
  CHECK(shown(""));
  CHECK(!shown("NoDisplay=true\n"));
  CHECK(!shown("Hidden=true\n"));
  CHECK(!shown("OnlyShowIn=KDE;\n"));
  CHECK(shown("OnlyShowIn=KDE;Cabin;\n"));
  CHECK(!shown("NotShowIn=Cabin;\n"));
  CHECK(!shown("TryExec=/no/such/program\n"));
  CHECK(!parseDesktopFile("[Desktop Entry]\nType=Link\nName=N\nExec=n\n", "C", "Cabin", &a));
  CHECK((argv("web --new %U") == V{"web", "--new"}));
  CHECK((argv("sh -c \"echo \\\"hi\\\" \\$x\"") == V{"sh", "-c", "echo \"hi\" $x"}));
  CHECK((argv("a %i %c 100%%") == V{"a", "--icon", "ico", "My App", "100%"}));
  CHECK((argv("a \"\" b; rm") == V{"a", "", "b;", "rm"}));
  CHECK(argv("a \"open").empty());

  // Coffee table
  SlotTable t;
  auto app = [](const char* n) { AppCase c; c.name = n; return c; };
  for (int i = 0; i < 5; ++i) CHECK(t.place(app("x")) == i);
  CHECK(t.active == 0);
  CHECK(t.place(app("six")) == -1 && t.place(app("seven")) == -1 && t.waiting.size() == 2);
  CHECK(t.remove(2) && t.slots[2]->name == "six" && t.waiting.size() == 1);
  CHECK(t.show(2) && t.remove(2) && t.slots[2]->name == "seven" && t.active == 2);
  CHECK(!t.remove(2) && t.active == 1);
  CHECK(!t.show(2) && !t.show(9) && t.active == 1);
  for (int i : {0, 1, 3, 4}) t.remove(i);
  CHECK(t.active == -1 && t.activeWindow() == 0);

  // Modes
  auto settle = [](ModeMachine& m) { for (int i = 0; i < 200; ++i) m.tick(0.016f); };
  KeyPress e{Key::E}, f{Key::F}, other{}, supF{Key::F, 0, false, true}, ctrlEsc{Key::Escape, 0, true}, esc{Key::Escape}, c3{Key::Digit, 3, true};
  ModeMachine m;
  CHECK(m.press(e, false) == Verdict::World && m.mode() == Mode::Walk);
  CHECK(m.press(c3, true) == Verdict::World);
  CHECK(m.press(e, true) == Verdict::Consumed && m.mode() == Mode::Focus);
  CHECK(!m.appHasInput() && m.press(other, true) == Verdict::Consumed);  // camera still moving
  settle(m);
  CHECK(m.appHasInput() && m.press(other, true) == Verdict::App);
  CHECK(m.press(e, true) == Verdict::App && m.press(f, true) == Verdict::App && m.press(esc, true) == Verdict::App);
  CHECK(m.press(c3, true) == Verdict::Slot && m.mode() == Mode::Focus);
  CHECK(m.press(supF, true) == Verdict::Consumed && m.mode() == Mode::Full);
  CHECK(m.appHasInput());  // no input gap between Focus and Fullscreen
  settle(m);
  CHECK(m.blend() == 2.f);
  CHECK(m.press(supF, true) == Verdict::Consumed && m.mode() == Mode::Focus);
  CHECK(m.press(ctrlEsc, true) == Verdict::Consumed && m.mode() == Mode::Walk && !m.appHasInput());
  settle(m);
  CHECK(m.press(f, true) == Verdict::Consumed && m.mode() == Mode::Full);
  CHECK(m.press(ctrlEsc, true) == Verdict::Consumed && m.mode() == Mode::Walk);
  ModeMachine lit(true);
  lit.press(e, true);
  settle(lit);
  CHECK(lit.press(f, true) == Verdict::Consumed && lit.mode() == Mode::Full);

  // Search
  CHECK(matchScore("fire", "Firefox", "") > matchScore("fire", "Campfire", ""));
  CHECK(matchScore("mon", "System Monitor", "") > matchScore("mon", "Lemonade", ""));
  CHECK(matchScore("sm", "System Monitor", "") > 0 && matchScore("sm", "Firefox", "") == 0);
  CHECK(matchScore("browse", "Firefox", "Browse the web") > 0 && matchScore("b", "Firefox", "Browse the web") == 0);
  CHECK(matchScore("firefox", "Firefox", "") > matchScore("firefox", "Firefox Nightly", ""));

  // Side monitors
  {
    SlotTable t;
    auto app = [](const char* n, uint32_t w) { AppCase c; c.name = n; c.window = w; return c; };
    for (uint32_t i = 0; i < 3; ++i) t.place(app("a", i + 1)), t.show(int(i));
    CHECK(!t.move(-1) && t.active == 2);  // no side monitors: nowhere to go
    t.sides = {true, true};
    CHECK(t.move(-1) && t.on(-1) == 2 && t.at == -1 && t.typing() == 2);  // the keyboard goes along
    CHECK(t.active == 1);                                                 // and the TV shows the next app
    CHECK(!t.move(-1));                                                   // there is nothing further left
    CHECK(t.move(1) && t.active == 2 && t.on(-1) < 0 && t.at == 0);       // back to the TV
    CHECK(t.move(1) && t.on(1) == 2 && t.active == 1);
    CHECK(t.show(0) && t.active == 0 && t.at == 0 && t.on(1) == 2);       // switching leaves the sides alone
    CHECK(t.move(1) && t.on(1) == 0 && t.active == 2);                    // onto a taken side: they swap
    CHECK(t.show(0) && t.at == 1 && t.active == 2);                       // picking an app on a side goes to it there
    CHECK(t.screenOf(0) == 1 && t.screenOf(2) == 0 && t.screenOf(1) == SlotTable::kHidden);
    t.remove(0);
    CHECK(t.on(1) < 0 && t.at == 0 && t.active == 2);                     // closed: that side shows the room again
    t.show(1), t.move(-1), t.remove(2);
    CHECK(t.active < 0 && t.on(-1) == 1 && t.at == -1 && t.typing() == 1);  // the TV may be empty while a side is not
    t.setSides({false, true});
    CHECK(t.on(-1) < 0 && t.active == 1 && t.at == 0);                    // monitor unplugged: its app comes back
    t.remove(1);
    CHECK(t.typing() < 0 && t.at == 0);
    for (uint32_t i = 0; i < 6; ++i) t.place(app("b", i + 1));
    t.show(0), t.move(1), t.remove(0);
    CHECK(t.slots[0] && t.on(1) < 0);  // a waiting app moves into the slot, not onto the monitor
  }

  std::printf("%d checks, %d failed\n", checks, fails);
  return fails != 0;
}
