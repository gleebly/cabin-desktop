// Draws the room: sun and lamp shadows, bounced light, sky by time of day, and the
// final image. The TV picture skips every colour change, so text on it stays exact.
#pragma once
#include <epoxy/gl.h>

#include <string>

#include "keeper.h"
#include "mesh.h"
#include "room.h"

namespace cabin {

class Scene {
 public:
  bool init(const Mesh& room, std::string* err);
  bool simple = false;  // software GL: no bounced light, contact shadows or sunbeams

  // Things that change: cases, books. `shape` also refreshes the shadows.
  void setMoving(const Mesh& m, bool shape);

  struct View {
    Camera cam;
    int w, h;
    float left, right, bottom, top;  // edges of the picture one metre ahead
    GLuint tv;
    float hour;     // 0 to 24, decides sun and sky
    float seconds;  // for clouds and leaves
    bool wide = false;  // the picture for all monitors, kept apart from the one for the middle monitor only
    KeeperPose keeper{};
  };
  void begin(const View& v);
  enum Look { Lit, Glow, Screen, Glass };  // Glass: no texture, and last, as it lies over the rest
  // right/up are half extents; texture row 0 is the top edge.
  void picture(GLuint tex, V3 center, V3 right, V3 up, Look look, V3 gain = {1, 1, 1}, float bend = 0);  // bend: half the angle of a curved screen; gain tints; for Glow it is the brightness on screen
  void end();
  // Puts a part of a finished picture on the current window, w x h pixels in size. x and y
  // are from the picture's lower left corner; whole is where this window sits among all
  // monitors (x, y, width, height from 0 to 1), for the darkening towards the outer corners.
  void show(bool wide, int x, int y, int partW, int partH, int w, int h, const float whole[4]);

  bool settling() const { return settling_; }  // the light is still finding its level, and wants more pictures

  static V3 sunDirection(float hour);

 private:
  struct Buffer { GLuint vao = 0, vbo = 0, ibo = 0; GLsizei n = 0; };
  void upload(Buffer& b, const Mesh& m, GLenum usage);
  void resize(int w, int h);
  void light(float hour);
  void shadows();
  void bounce(int rounds);
  void pass(GLuint prog, GLuint fbo, int w, int h);

  Buffer room_, moving_;
  GLuint mesh_ = 0, hull_ = 0, depth_ = 0, sky_ = 0, pic_ = 0, bounce_ = 0, ao_ = 0, blur_ = 0, down_ = 0, up_ = 0, post_ = 0;
  GLuint empty_ = 0, frameUbo_ = 0, boxUbo_ = 0;
  GLuint sunTex_ = 0, lampTex_ = 0, shadowFbo_ = 0, gi_[2][3] = {};
  int giNow_ = 0, giRound_ = 0, boxes_ = 0;
  bool dirty_ = true, settling_ = true;
  float litHour_ = -99, lastSeconds_ = 0;
  static constexpr int kGlowLevels = 6;
  struct Target {  // what a picture is drawn into
    int w = 0, h = 0, samples = 0, levels = 1;
    GLuint msFbo = 0, msColor = 0, msDepth = 0, fbo = 0, color = 0, depth = 0;
    GLuint half[2] = {}, halfFbo[2] = {}, glow[kGlowLevels] = {}, glowFbo[kGlowLevels] = {}, mir[2] = {}, mirFbo[2] = {};
    float was[16] = {};  // vp of its last frame, all zero if there is none
  } targets_[2];
  Target* t_ = targets_;
  GLuint mirror_ = 0, soft_ = 0;
  GLint uSoftStep_ = 0;
  V3 fire_;  // its light without the flicker
  GLint uPic_[6], uPose_[2], uDepthVp_, uBounce_[3], uBlurStep_, uDown_[2], uUp_, uPart_, uWhole_;

  struct alignas(16) Frame {  // std140, mirrored in the shaders
    float vp[16], sunM[16], lampM[kLamps][16];
    float lampPos[kLamps][4], lampDir[kLamps][4], lampCol[kLamps][4];  // dir.w: cosine of the spread
    float eye[4], right[4], up[4], fwd[4];              // right and up are scaled to the view edges
    float sunDir[4], sunCol[4];
    float sky[4];   // day, dusk, night, exposure
    float misc[4];  // seconds, simple, width, height
    float tv[4], tvSize[4];
    float was[16];  // Target::was
  } f_{};
};

}  // namespace cabin
