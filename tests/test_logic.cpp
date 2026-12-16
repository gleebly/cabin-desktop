#include <cstdio>

#include "desktop.h"
#include "keeper.h"
#include "link.h"
#include "modes.h"
#include "search.h"
#include "slots.h"
#include "words.h"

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
  constexpr int P = SlotTable::kPile;
  auto at = [&](int i) { return t.slots[size_t(i)] ? t.slots[size_t(i)]->name : "-"; };
  const char* names[] = {"1", "2", "3", "4", "5", "6", "7", "8", "9"};
  for (int i = 0; i < 9; ++i) CHECK(t.place(app(names[i])) == i);
  CHECK(t.active == 0 && !t.showPile());
  for (auto* n : {"a", "b", "c"}) CHECK(t.place(app(n)) == P);  // the latest lies on top
  CHECK(t.piled() == 3 && at(P) == "c" && at(P + 2) == "a" && t.active == 0);
  CHECK(t.showPile() && at(t.active) == "c" && t.showPile() && at(t.active) == "b" && t.showPile() && at(t.active) == "a" && t.showPile() && at(t.active) == "c");
  t.showPile(), t.put(t.active, 2);  // swap: the TV keeps its app
  CHECK(at(2) == "b" && t.active == 2 && at(P + 1) == "3" && t.piled() == 3);
  t.put(0, 1);
  CHECK(at(0) == "2" && at(1) == "1" && t.active == 2);
  t.put(P + 2, P);
  CHECK(at(P) == "a" && at(P + 1) == "c" && at(P + 2) == "3");
  t.put(1, P);  // off its place and onto the pile
  CHECK(at(P) == "1" && t.piled() == 4 && at(1) == "-");
  t.put(P + 1, 1);  // and one from the middle takes it
  CHECK(at(1) == "a" && t.piled() == 3 && at(P + 1) == "c" && at(P + 2) == "3");
  t.remove(2);  // closed: the top of the pile moves up, also on the TV
  CHECK(at(2) == "1" && t.active == 2 && t.piled() == 2 && at(P) == "c");
  t.show(P), t.remove(P);
  CHECK(at(P) == "3" && t.active == P && t.piled() == 1);
  t.remove(P);
  CHECK(t.piled() == 0 && t.active == 8 && !t.show(P));
  for (int i = 8; i >= 0; --i) t.remove(i);
  CHECK(t.active == -1 && t.activeWindow() == 0);
  for (int i = 0; i < SlotTable::kSlots; ++i) CHECK(t.place(app("x")) >= 0);
  CHECK(t.place(app("x")) == -1);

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
    SlotTable st;
    auto appWin = [](const char* n, uint32_t w) { AppCase c; c.name = n; c.window = w; return c; };
    for (uint32_t i = 0; i < 3; ++i) st.place(appWin("a", i + 1)), st.show(int(i));
    CHECK(!st.move(-1) && st.active == 2);  // no side monitors: nowhere to go
    st.sides = {true, true};
    CHECK(st.move(-1) && st.on(-1) == 2 && st.at == -1 && st.typing() == 2);  // the keyboard goes along
    CHECK(st.active == 1);                                                    // and the TV shows the next app
    CHECK(!st.move(-1));                                                      // there is nothing further left
    CHECK(st.move(1) && st.active == 2 && st.on(-1) < 0 && st.at == 0);       // back to the TV
    CHECK(st.move(1) && st.on(1) == 2 && st.active == 1);
    CHECK(st.show(0) && st.active == 0 && st.at == 0 && st.on(1) == 2);       // switching leaves the sides alone
    CHECK(st.move(1) && st.on(1) == 0 && st.active == 2);                     // onto a taken side: they swap
    CHECK(st.show(0) && st.at == 1 && st.active == 2);                        // picking an app on a side goes to it there
    CHECK(st.screenOf(0) == 1 && st.screenOf(2) == 0 && st.screenOf(1) == SlotTable::kHidden);
    st.remove(0);
    CHECK(st.on(1) < 0 && st.at == 0 && st.active == 2);                      // closed: that side shows the room again
    st.show(1), st.move(-1), st.remove(2);
    CHECK(st.active < 0 && st.on(-1) == 1 && st.at == -1 && st.typing() == 1);  // the TV may be empty while a side is not
    st.setSides({false, true});
    CHECK(st.on(-1) < 0 && st.active == 1 && st.at == 0);                     // monitor unplugged: its app comes back
    st.remove(1);
    CHECK(st.typing() < 0 && st.at == 0);
    for (uint32_t i = 0; i < SlotTable::kPlaces + 1; ++i) st.place(appWin("b", i + 1));
    st.show(0), st.move(1), st.remove(0);
    CHECK(st.slots[0] && st.on(1) < 0);  // the one from the pile moves into the place, not onto the monitor
  }

  // Links to YouTube
  {
    auto song = [](const char* s) { return youtubeLink(s).song; };
    for (const char* s : {"https://www.youtube.com/watch?v=aqz-KE-bpKQ", "http://youtube.com/watch?app=desktop&v=aqz-KE-bpKQ&t=3s", "youtu.be/aqz-KE-bpKQ?si=x", " https://music.youtube.com/watch?v=aqz-KE-bpKQ\n",
                          "https://m.youtube.com/shorts/aqz-KE-bpKQ", "https://www.YouTube.com/live/aqz-KE-bpKQ?feature=share"}) CHECK(song(s) == "aqz-KE-bpKQ");
    Link l = youtubeLink("https://www.youtube.com/watch?v=aqz-KE-bpKQ&list=PLabc_-1&index=2");
    CHECK(l.song == "aqz-KE-bpKQ" && l.list == "PLabc_-1" && l.url == "https://www.youtube.com/watch?v=aqz-KE-bpKQ&list=PLabc_-1&index=2");
    CHECK(youtubeLink("music.youtube.com/playlist?list=OLAK5uy").list == "OLAK5uy" && youtubeLink("https://www.youtube.com/@somebody"));
    CHECK(isLiked(youtubeLink(kLikedSongs).list) && isLiked(youtubeLink("https://music.youtube.com/watch?v=aqz-KE-bpKQ&list=LM").list) && !isLiked(l.list) && !isLiked(""));
    for (const char* s : {"", "lofi beats", "youtube", "https://www.youtube.com/", "https://www.youtube.com/feed/subscriptions", "https://youtu.be/short", "https://evil.example/watch?v=aqz-KE-bpKQ", "https://youtube.com.evil.example/watch?v=aqz-KE-bpKQ",
                          "--exec=x youtu.be/aqz-KE-bpKQ", "file:///youtu.be/aqz-KE-bpKQ"}) CHECK(!youtubeLink(s));
  }

  {  // the shopkeeper: waves at who walks up, has something to do now and then, and never jumps
    KeeperIdle k;
    KeeperPose was = k.at(100, {0, 1.65f, 0});
    float most = 0, waved = 0;
    int gestures = 0;
    bool busy = false;
    for (int i = 1; i < 60 * 600; ++i) {
      double sec = 100 + i / 60.;
      bool near = i / 300 % 4 == 1;  // comes for five seconds out of twenty, also in the middle of a gesture
      const KeeperPose& p = k.at(sec, near ? V3{4.8f, 1.65f, -1} : V3{-1, 1.65f, 1});
      for (int j = 0; j < 16; ++j) if (j != 3) most = std::max(most, std::fabs((&p.yaw)[j] - (&was.yaw)[j]));  // 3: blinking is quick
      if (near && i % 300 > 100 && i % 300 < 140) waved = std::max(waved, p.right.raise);
      gestures += k.busy() && !busy, busy = k.busy(), was = p;
    }
    CHECK(most < .14f && waved > 1 && gestures > 60);
  }

  {  // what other programs send us
    CHECK(plainText("<b>Hi</b> you<br/>there") == "Hi youthere");
    CHECK(plainText("a &lt; b &gt; c") == "a < b > c" && plainText("I <3 you, 1 < 2 > 0") == "I <3 you, 1 < 2 > 0" && plainText("a <b") == "a <b");
    CHECK(plainText("Tom &amp; Jerry &amp; co &amp;lt; &nbsp; &;") == "Tom & Jerry & co &lt; &nbsp; &;");
    CHECK(plainText("&#39;x&#x27; &#8364; &#0; &#xZ; &#99999999;") == "'x' € &#0; &#xZ;  ");
    CHECK(plainText("a\nb\tc") == "a b c" && plainText("") == "" && plainText("&") == "&");
    CHECK(shorten("short", 140) == "short" && shorten(std::string(100, 'a') + std::string("é") + std::string(60, 'b'), 104) == std::string(100, 'a') + "...");

    std::string msg = R"({"data":{"playlist_entry_id":7},"request_id":3,"error":"success"})";
    CHECK(jsonField(msg, "playlist_entry_id") == "7" && jsonField(msg, "request_id") == "3" && jsonField(msg, "error") == "success" && jsonField(msg, "data") == "" && jsonField(msg, "event") == "");
    msg = R"({"name":"x\",\"event\":\"end-file", "event" : "property-change","data":null,"t":-1.5e3})";
    CHECK(jsonField(msg, "event") == "property-change" && jsonField(msg, "name") == "x\",\"event\":\"end-file" && jsonField(msg, "data") == "null" && jsonField(msg, "t") == "-1.5e3");
    CHECK(jsonField(R"({"a":"event","event":"b"})", "event") == "b" && jsonField(R"({"a":"caf\u00e9"})", "a") == "café");
    for (const char* s : {"", "{", "\"", "\"a", "\"a\"", "\"a\":", "{\"a\":\"", "{\"a\":\"\\", "{\"a\":\"\\u", "{\"a\":\"\\u12"}) jsonField(s, "a");  // cut off anywhere

    CHECK(songId("aqz-KE-bpKQ") && songId("___________") && !songId("") && !songId("aqz-KE-bpK") && !songId("aqz-KE-bpKQx") && !songId("../../../ab") && !songId("aqz\"KE-bpKQ"));
    CHECK(errorText("error:") == "" && errorText("error: no space") == "no space" && errorText("error:x") == "x" && errorText("warning: x") == "");

    auto show = [](const char* s) { std::string o; for (auto& p : keyPieces(s)) o += p.key ? "{" + p.s + "}" : p.s + "|"; return o; };
    CHECK(show("[E]  Use TV     [F]  Full") == "{E}  Use TV     |{F}  Full|" && show("Click") == "Click|" && show("") == "");
    CHECK(show("[E]  Show a [very long name of a window] here") == "{E}  Show a [very long name of a window] here|" && show("[E] Show a [b") == "{E} Show a [b|" && show("[X]") == "{X}" && show("[]a]") == "[]a]|");
    CHECK(letterOf('q', 4) == 'q' && letterOf(0x444, 15) == 'l' && letterOf(0x444, 40) == 0x444 && letterOf('/', 56) == '/');
  }

  std::printf("%d checks, %d failed\n", checks, fails);
  return fails != 0;
}
