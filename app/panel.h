// What the panels over the room (the Bazaar, the record player) have in common: drawing
// text, and asking a script something in the background.
#pragma once
#include <sys/types.h>

#include <functional>
#include <string>
#include <vector>

#include "render.h"

namespace cabin {

std::vector<std::string> split(const std::string& s, char by);
void chop(std::string& s);  // the last character, however many bytes
void wipe(std::string& s);  // clears it for good: the memory it had holds nothing of it

void ink(cairo_t* c, double a = 1);
void amber(cairo_t* c, double a = 1);
// Draws text with its top at y and returns its height. lines > 1 wraps. align: 0 left, 1 centre, 2 right.
double put(cairo_t* c, const std::string& t, double px, bool bold, double x, double y, double wide, int lines = 1, int align = 0);
void spinner(cairo_t* c, double x, double y, int step);

// Where a panel of kPanelW x kPanelH units sits on the screen, and what can be clicked.
constexpr double kPanelW = 1120, kPanelH = 700;
struct Spot { double x, y, w, h; std::function<void()> act; int row = -1; };
// look: 0 quiet, 1 main, 2 warning
void panelButton(cairo_t* c, double x, double y, double w, const std::string& label, const std::string& key, int look, bool hot);

// A program that answers on its standard output, read without waiting for it.
struct Query { pid_t pid = 0; int fd = -1; std::string out; };
void ask(Query& q, const std::vector<std::string>& argv);
void drop(Query& q);
bool read(Query& q);  // true once, when the answer is complete

}  // namespace cabin
