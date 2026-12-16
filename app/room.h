// The cabin itself: measurements in metres, what you bump into, furniture and lamps.
// x points right, y up, and -z towards the TV wall.
#pragma once
#include <vector>

#include "mesh.h"

namespace cabin {

constexpr float kX0 = -6.5f, kX1 = 6.5f, kZ0 = -4, kZ1 = 4.2f, kCeil = 2.9f;
constexpr float kTvW = 2.8f, kTvH = kTvW * 9 / 16;
constexpr V3 kTv{0, 1.72f, kZ0 + 0.16f};
constexpr float kBayW = 1.06f, kShelfZ = -2.95f, kShelfX = kX0 + 0.36f;
constexpr int kBays = 6, kCols = 6, kRows = 5;
constexpr V3 kOak{0.84f, 0.67f, 0.49f}, kDark{0.62f, 0.45f, 0.32f}, kGreen{0.25f, 0.95f, 0.5f}, kBlack{0.10f, 0.10f, 0.11f};

struct Solid { float x0, z0, x1, z1; };
const std::vector<Solid>& solids();
float floorAt(float x, float z);

// The sliding door to the patio: the left panel stays, the right one moves in front of it.
// slid: 0 closed, 1 open.
constexpr V3 kPatio{-4.2f, 1.15f, kZ0 - .115f};  // middle of the opening
constexpr float kLeafW = 1.10f, kLeafH = 2.2f;
V3 leafAt(float slid);
Solid leafSolid(float slid);
void patioLeaf(Mesh& m, V3 middle);

// The record player on the cabinet in the front wall, and the ledges for records above it.
constexpr V3 kPlatter{1.21f, .627f, kZ1 - .25f};
constexpr int kRecords = 10;
constexpr float kSleeve = .30f;
V3 recordAt(int i);
// The workbench has three curved screens on one circle around the seat: 0 left, 1 middle, 2 right.
constexpr float kScreenBend = 2.0f, kScreenW = .96f, kScreenH = .56f;  // radius, size
struct Screen { V3 mid, right; float yaw; };
Screen screenAt(int i);
constexpr V3 kComputer{4.28f, .765f, 3.80f};  // its foot; .25 wide, .53 high and deep  // middle of a sleeve

struct Lamp {
  V3 pos, dir, color;  // linear, at one metre
  float spread;        // half angle in radians
  bool outside = false;
};
constexpr int kLamps = 8, kFireLamp = 7;
const Lamp* lamps();

void buildRoom(Mesh& m);

// A row of books to fill shelf space that no app uses.
void books(Mesh& m, int bay, int row, uint32_t seed);

}  // namespace cabin
