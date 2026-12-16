// Draws the room: sun and lamp shadows, bounced light, sky by time of day, and the
// final image. The TV picture skips every colour change, so text on it stays exact.
#pragma once
#include <epoxy/gl.h>

#include <string>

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
    float fov;
    GLuint tv;
    float hour;     // 0 to 24, decides sun and sky
    float seconds;  // for clouds and leaves
  };
  void begin(const View& v);
  enum Look { Lit, Glow, Screen };
  // right/up are half extents; texture row 0 is the top edge.
  void picture(GLuint tex, V3 center, V3 right, V3 up, Look look, V3 gain = {1, 1, 1});  // gain tints; for Glow it is the brightness on screen
  void end();  // into the default framebuffer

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
  GLuint mesh_ = 0, depth_ = 0, sky_ = 0, pic_ = 0, bounce_ = 0, ao_ = 0, blur_ = 0, down_ = 0, up_ = 0, post_ = 0;
  GLuint empty_ = 0, frameUbo_ = 0, boxUbo_ = 0;
  GLuint sunTex_ = 0, lampTex_ = 0, shadowFbo_ = 0, gi_[2][3] = {};
  int giNow_ = 0, giRound_ = 0, boxes_ = 0;
  bool dirty_ = true;
  float litHour_ = -99;
  int w_ = 0, h_ = 0, samples_ = 0;
  static constexpr int kGlowLevels = 6;
  GLuint msFbo_ = 0, msColor_ = 0, msDepth_ = 0, fbo_ = 0, color_ = 0, depthTex_ = 0;
  GLuint half_[2] = {}, halfFbo_[2] = {}, glow_[kGlowLevels] = {}, glowFbo_[kGlowLevels] = {};
  GLuint mirror_ = 0, soft_ = 0, mirTex_[2] = {}, mirFbo_[2] = {};
  GLint uSoftStep_ = 0;
  V3 fire_;  // its light without the flicker
  int levels_ = 1;
  GLint uPic_[6], uDepthVp_, uBounce_[3], uBlurStep_, uDown_[2], uUp_, uAo_;
  View view_{};

  struct alignas(16) Frame {  // std140, mirrored in the shaders
    float vp[16], sunM[16], lampM[kLamps][16];
    float lampPos[kLamps][4], lampDir[kLamps][4], lampCol[kLamps][4];  // dir.w: cosine of the spread
    float eye[4], right[4], up[4], fwd[4];              // right and up are scaled to the view edges
    float sunDir[4], sunCol[4];
    float sky[4];   // day, dusk, night, exposure
    float misc[4];  // seconds, simple, width, height
    float tv[4], tvSize[4];
    float was[16];  // vp of the frame before, all zero if there is none
  } f_{};
};

}  // namespace cabin
