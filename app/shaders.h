// GLSL for scene.cpp. kHead, the measures of the room (see measures() there) and kCommon go
// in front of everything.
#pragma once

namespace cabin {

inline const char* kHead = R"(#version 310 es
precision highp float; precision highp int;
precision highp sampler2D;  // the default is low, which turns depth into steps
precision highp sampler2DShadow; precision highp sampler2DArrayShadow; precision highp sampler3D;
)";
inline const char* kCommon = R"(
layout(std140,binding=0) uniform Frame{
  mat4 vp,sunM; mat4 lampM[8]; vec4 lampPos[8],lampDir[8],lampCol[8];
  vec4 eye,right,up,fwd,sunDir,sunCol,sky,misc,tv,tvSize;
  mat4 was;
};
float h1(uint n){n=(n^(n>>15u))*2654435761u;n^=n>>13u;return float(n>>8)*(1./16777216.);}
float h2(vec2 p){ivec2 i=ivec2(floor(p));return h1(uint(i.x)*1597334673u^uint(i.y)*3812015801u);}
float noise(vec2 p){vec2 i=floor(p),f=p-i;f=f*f*(3.-2.*f);
  return mix(mix(h2(i),h2(i+vec2(1,0)),f.x),mix(h2(i+vec2(0,1)),h2(i+vec2(1,1)),f.x),f.y);}
float fbm(vec2 p){float s=0.,a=.5;for(int i=0;i<4;i++){s+=a*noise(p);p=p*2.03+17.;a*=.5;}return s;}
// Sky without sun disc, clouds or hills: also what the bounced light sees.
vec3 skyBase(vec3 d){
  float y=max(d.y,0.),toSun=max(dot(d,sunDir.xyz),0.);
  vec3 day=mix(vec3(.68,.80,.95),vec3(.16,.34,.74),pow(y,.55))*1.7;
  vec3 dusk=mix(mix(vec3(1.2,.52,.22),vec3(.62,.36,.42),smoothstep(0.,.22,y)),vec3(.12,.17,.38),smoothstep(.12,.75,y));
  dusk+=vec3(1.6,.6,.18)*pow(toSun,6.)*(1.-y);
  vec3 night=mix(vec3(.020,.030,.060),vec3(.006,.010,.026),y);
  return day*sky.x+dusk*sky.y+night*sky.z;
}
vec3 ground(){return vec3(.16,.21,.09)*(sunCol.rgb*max(sunDir.y,0.)*.5+skyBase(vec3(0,1,0))*.8);}
vec3 indoors(vec3 p){return clamp(p,vec3(X0,-.6,Z0),vec3(X1,CEIL,Z1));}
bool inside(vec3 p){return p.z>Z0-.02&&p.z<Z1+.02&&abs(p.x)<X1+.02&&p.y<CEIL+.02;}
)";

// Light arriving at a point. Needs sun, lamp and bounced-light textures.
inline const char* kLight = R"(
layout(binding=2) uniform sampler2DShadow sunMap;
layout(binding=3) uniform sampler2DArrayShadow lampMap;
layout(binding=4) uniform sampler3D giR; layout(binding=5) uniform sampler3D giG; layout(binding=6) uniform sampler3D giB;
const vec3 GI0=vec3(X0,-.45,Z0),GIS=vec3(X1-X0,3.3,Z1-Z0);
vec3 around(vec3 p,vec3 n){  // bounced light on a surface facing n
  if(!inside(p)){vec3 u=skyBase(vec3(0,1,0)),s=skyBase(normalize(vec3(n.x,.15,n.z+1e-3)));
    return n.y>0.?mix(s*.75,u,n.y):mix(s*.75,ground(),-n.y);}
  vec3 g=clamp((p+n*.16-GI0)/GIS,0.,1.); vec4 k=vec4(1.,n*1.7);
  return max(vec3(dot(textureLod(giR,g,0.),k),dot(textureLod(giG,g,0.),k),dot(textureLod(giB,g,0.),k)),vec3(0));
}
float sunAt(vec3 p,int r){
  vec3 q=(sunM*vec4(p,1)).xyz*.5+.5;
  if(any(lessThan(q,vec3(0)))||any(greaterThan(q,vec3(1)))) return 1.;
  if(r==0) return textureLod(sunMap,q,0.);
  float s=0.; for(int x=-1;x<=1;x++)for(int y=-1;y<=1;y++) s+=textureLod(sunMap,q+vec3(vec2(x,y)*(1.5/2048.),0),0.); return s/9.;
}
// Light of lamp i at p, before the surface angle. l: direction to it.
vec3 lampAt(int i,vec3 p,vec3 n,out vec3 l,bool soft){
  vec3 d=lampPos[i].xyz-p; float r=dot(d,d); l=d/sqrt(r);
  float c=dot(-l,lampDir[i].xyz),k=smoothstep(lampDir[i].w,mix(lampDir[i].w,1.,.55),c);
  if(k<=0.||lampCol[i].r<=0.) return vec3(0);
  vec4 q=lampM[i]*vec4(p+n*(.012+.013*sqrt(r)),1); vec3 s=q.xyz/q.w*.5+.5; float v=0.;
  if(soft) for(int j=0;j<5;j++){vec2 o=j==4?vec2(0):vec2(j&1,j>>1)*2.-1.; v+=texture(lampMap,vec4(s.xy+o*(1.6/1024.),float(i),s.z-.0012))*.2;}
  else v=texture(lampMap,vec4(s.xy,float(i),s.z-.0012));
  return lampCol[i].rgb*k*v/(r+.06);
}
)";

inline const char* kMeshVS = R"(
layout(location=0) in vec3 p; layout(location=1) in vec3 n; layout(location=2) in vec3 c; layout(location=3) in vec3 m;
out vec3 wp,col; centroid out vec3 wn; out vec2 uv; flat out int mat;
invariant gl_Position;  // drawn twice, first for depth alone
uniform vec4 pose[4];  // KeeperPose
vec3 rx(vec3 v,float a){float s=sin(a),o=cos(a);return vec3(v.x,v.y*o+v.z*s,v.z*o-v.y*s);}  // what hangs comes forward
vec3 ry(vec3 v,float a){float s=sin(a),o=cos(a);return vec3(v.x*o+v.z*s,v.y,v.z*o-v.x*s);}
vec3 rz(vec3 v,float a){float s=sin(a),o=cos(a);return vec3(v.x*o-v.y*s,v.x*s+v.y*o,v.z);}
// The shopkeeper's joints. f tells how much a corner follows the head, m.z which part of an arm it is on, see keeper.cpp.
void keeper(float f){
  vec3 k=KEEPER+vec3(0,.07,0),q=p-k,u=n; float h=q.y,w=(min(f,.9)-.1)*1.25;
  if(f>.95) q.y-=m.y*pose[0].w*.9;
  if(w>.01){
    vec3 c=vec3(0,1.47,-.02),a=pose[0].xyz*w; q=c+ry(rx(rz(q-c,a.z),-a.y),a.x); u=ry(rx(rz(u,a.z),-a.y),a.x);
  }else if(m.z!=0.){
    float s=sign(m.z); vec4 a=s<0.?pose[2]:pose[3]; vec3 c=vec3(.309*s,1.058,.002);
    if(abs(m.z)>1.5) q=c+rx(q-c,a.w),u=rx(u,a.w);
    c=vec3(.17*s,1.36,-.005); q=c+ry(rx(rz(q-c,-a.y*s),a.x),-a.z*s); u=ry(rx(rz(u,-a.y*s),a.x),-a.z*s); h=1.3;
  }
  float t=pose[1].y*smoothstep(.80,1.25,h); q=ry(q,t); u=ry(u,t);
  q.x+=pose[1].x*smoothstep(.05,.95,h); q.y+=(.0025*pose[1].z+pose[1].w)*smoothstep(1.,1.35,h)*(1.-w); q.y+=.0025*pose[1].z*w; q.z+=.0035*pose[1].z*smoothstep(.95,1.2,h);
  wp=k+q; wn=u;
}
void main(){
  wp=p;wn=n;col=c;mat=int(m.x);uv=m.yz;
  float f=fract(m.x);
  if(f>.02){
    if(f<.04){float a=misc.x*6.,s=sin(a),o=cos(a); wp.xy+=vec2(m.y*o-m.z*s,m.y*s+m.z*o)-m.yz; wn.xy=mat2(o,s,-s,o)*n.xy;}  // a fan in the computer, m.yz from its axle
    else keeper(f);
  }
  if((mat==6||mat==8)&&p.z<-4.3&&abs(p.x)<15.&&p.z>-18.){  // a light breeze in the garden
    float k=clamp(p.y+.36,0.,1.5); wp.xz+=vec2(sin(misc.x*1.3+p.x*1.7+p.z),cos(misc.x*1.1+p.z*1.5))*.018*k*k;}
  gl_Position=vp*vec4(wp,1);
})";

inline const char* kDepthVS = R"(#version 310 es
layout(location=0) in vec3 p; uniform mat4 m; void main(){gl_Position=m*vec4(p,1);})";
inline const char* kDepthFS = R"(#version 310 es
void main(){})";

// Shared by meshes and pictures: the whole reflected light for one surface.
inline const char* kShade = R"(
layout(binding=1) uniform sampler2D tvTex;
layout(binding=8) uniform sampler2D mirrored;  // of the frame before, see kMirrorFS
vec4 mirror(vec3 p){
  vec4 q=was*vec4(p,1); if(misc.y>.5||q.w<.05||was[3][3]==0.) return vec4(0);
  vec2 u=q.xy/q.w*.5+.5; return any(lessThan(u,vec2(0)))||any(greaterThan(u,vec2(1)))?vec4(0):textureLod(mirrored,u,0.);
}
vec3 shade(vec3 p,vec3 n,vec3 gn,vec3 alb,float rough,float f0,float through){
  vec3 v=normalize(eye.xyz-p),r=reflect(-v,n); float nv=max(dot(n,v),.02);
  float pw=2./(rough*rough*rough*rough+.0005),norm=(pw+2.)*.125;
  float fr=f0+(max(1.-rough,f0)-f0)*pow(1.-max(nv,.10),5.);
  fr*=smoothstep(.0,.13,dot(gn,v));  // the last sliver of a rounded edge would mirror what is behind it
  vec3 dif=around(p,n),spec=vec3(0);
  // sun or moon
  float nl=dot(n,sunDir.xyz);
  float s=0.;
  if(max(nl,through*-nl)>0.&&sunCol.r+sunCol.b>0.) s=sunAt(p+gn*.025*sign(dot(gn,sunDir.xyz)),1);
  dif+=sunCol.rgb*s*(max(nl,0.)+through*max(-nl,0.));
  vec3 h=normalize(sunDir.xyz+v);
  if(nl>0.) spec+=sunCol.rgb*s*nl*norm*pow(max(dot(n,h),0.),pw)*f0;
  bool in_=inside(p);
  for(int i=0;i<8;i++){
    if((i==5)==in_) continue;
    vec3 l,c=lampAt(i,p,gn,l,true); float k=dot(n,l);
    dif+=c*(max(k,0.)+through*max(-k,0.)*.6);
    if(k>0.&&i!=7) spec+=c*k*norm*pow(max(dot(n,normalize(l+v)),0.),pw)*f0;
  }
  if(in_){
    if(p.x<SHELF.x+.12&&p.z>SHELF.y-.02&&p.z<SHELF.z+.04&&p.y>.55&&p.y<2.2){  // the light strip above each shelf row
      vec3 d=vec3(SHELF.x-.06,.55+.33*(floor((p.y-.55)/.33)+1.)-.02,p.z)-p; float r=length(d.xy)+.02;
      dif+=vec3(1.,.74,.46)*(.10+.14*max(dot(n,d/r),0.))*min(.16/r,2.5);
    }
    // the picture on the TV lights the room
    for(int i=0;i<4;i++){
      vec2 q=vec2(i&1,i>>1)*.5+.25; vec3 c=tv.xyz+vec3((q.x-.5)*tvSize.x*2.,(.5-q.y)*tvSize.y*2.,.02),d=c-p; float rr=dot(d,d); d/=sqrt(rr);
      float k=max(-d.z,0.)*max(dot(n,d),0.); if(k>0.){vec3 t=textureLod(tvTex,q,9.).rgb; dif+=t*t*k*.75/(rr+.35);}
    }
    // what a polished surface reflects: the TV, the doorway, the skylight, else the room
    vec3 ref=around(indoors(p+r*.8),r);
    float blur=rough*rough*2.2;
    if(r.z<-.02){
      float t=(tv.z+.07-p.z)/r.z; vec3 q=p+r*t;
      if(t>0.){
        vec2 e=(q.xy-tv.xy)/tvSize.xy; float b=blur*t*.35+.01; vec2 a=1.-smoothstep(1.-b/tvSize.xy,1.+b/tvSize.xy,abs(e));
        if(a.x*a.y>0.){vec3 c=textureLod(tvTex,clamp(vec2(e.x,-e.y)*.5+.5,0.,1.),clamp(log2(b*700.),0.,9.)).rgb; ref=mix(ref,c*c*1.6,a.x*a.y);}
      }
      t=(Z0-.1-p.z)/r.z; q=p+r*t; float b=blur*t*.35+.02;
      float a=smoothstep(PATIO.x-1.05-b,PATIO.x-1.05+b,q.x)*(1.-smoothstep(PATIO.x+1.05-b,PATIO.x+1.05+b,q.x))*(1.-smoothstep(2.25-b,2.25+b,q.y));
      ref=mix(ref,skyBase(normalize(vec3(r.x,max(r.y,.03),r.z)))*tvSize.z,a);
    }
    if(r.y>.02){
      float t=(CEIL+.05-p.y)/r.y; vec3 q=p+r*t; float b=blur*t*.35+.02;
      float a=smoothstep(-1.-b,-1.+b,q.x)*(1.-smoothstep(1.-b,1.+b,q.x))*smoothstep(-1.75-b,-1.75+b,q.z)*(1.-smoothstep(-.35-b,-.35+b,q.z));
      ref=mix(ref,skyBase(r)*tvSize.z,a);
    }
    if(rough<.6&&gn.y>.9){vec4 m=mirror(p); ref=ref*(1.-m.a)+m.rgb;}
    spec+=ref*fr;
  } else spec+=skyBase(vec3(r.x,abs(r.y),r.z))*fr*.6;
  return alb*dif+spec;
}
)";

inline const char* kMeshFS = R"(
in vec3 wp,col; centroid in vec3 wn; in vec2 uv; flat in int mat; layout(location=0) out vec4 o;
float grain(vec2 u){  // wood: rings pulled along the length, and fine pores
  float w=noise(u*vec2(7.,.9))*2.6+noise(u*vec2(22.,2.2))*.6;
  float ring=abs(fract(u.x*9.+w)-.5)*2.;
  return smoothstep(.05,.95,ring);
}
vec3 tilt(vec3 n,float h,float k){  // bumps from a height
  vec3 dx=dFdx(wp),dy=dFdy(wp),a=cross(dy,n),b=cross(n,dx); float det=dot(dx,a);
  vec3 r=normalize(abs(det)*n-sign(det)*k*(dFdx(h)*a+dFdy(h)*b)+n*1e-12); float c=dot(r,n);
  return c>.6?r:n;  // false, also for not-a-number: an edge, where heights jump
}
void main(){
  if(mat==7){o=vec4(col*2.4*(inside(wp)?1.:mix(1.5,.3,sky.x))/sky.w,1);return;}
  if(mat==12){  // the fire in the stove
    vec2 q=vec2(uv.x/.2,(uv.y-.44)/.36); float t=misc.x;
    float big=fbm(vec2(q.x*2.+3.,q.y*1.5-t*1.3)),fine=fbm(vec2(q.x*5.,q.y*3.2-t*2.7));
    float tall=(.45+.75*noise(vec2(q.x*2.6+t*.25,t*1.1)))*(1.-q.x*q.x*.75);
    float f=clamp((tall*(.45+1.0*big)-q.y+(fine-.45)*.55)*2.2,0.,1.)*smoothstep(1.02,.75,abs(q.x));
    vec3 c=mix(vec3(.55,.05,.005),vec3(1.,.28,.03),smoothstep(.0,.45,f)); c=mix(c,vec3(1.,.66,.22),smoothstep(.45,1.,f));
    float ember=smoothstep(.22,.0,q.y)*(.5+.5*noise(vec2(q.x*14.,q.y*9.+t*.6)));
    o=vec4((c*f*3.2+vec3(.9,.13,.01)*ember+vec3(.012,.008,.006))/sky.w,1); return;
  }
  vec3 gn=normalize(wn); bool thin=mat==6||mat==8;
  if(thin&&!gl_FrontFacing&&mat==6) gn=dot(gn,eye.xyz-wp)<0.?-gn:gn;
  vec3 n=gn,c=col; float rough=.85,f0=.03,through=0.;
  float px=max(length(dFdx(uv)),length(dFdy(uv))),dist=length(eye.xyz-wp);
  if(mat==1||mat==9){  // boards
    float W=mat==9?.12:.145,L=mat==9?9.:1.9;
    float row=floor(uv.x/W),off=h2(vec2(row,3.))*L; float b=floor((uv.y+off)/L); float id=h2(vec2(row*3.+7.,b));
    vec2 e=vec2(fract(uv.x/W)*W,fract((uv.y+off)/L)*L); e=min(e,vec2(W,L)-e);
    float near=clamp(.0035/max(px,1e-5),0.,1.);
    float g=grain(uv*vec2(1.,1.)+vec2(id*31.,id*57.)),fine=noise(uv*vec2(420.,14.)+id*90.);
    c*=mix(.82,1.12,id)*mix(vec3(1),vec3(1.03,.98,.92),h2(vec2(b,row)));
    c*=mix(1.,mix(.86,1.05,g),.35+.65*near)*mix(1.,mix(.88,1.06,fine),near);
    float w=mat==9?.004:.0018,seam=smoothstep(0.,max(w,px*1.6),min(e.x,e.y)); float far=clamp(w*1.7/max(px,1e-5),0.,1.);
    c*=mix(1.,mix(.28,1.,seam),far);
    rough=mix(.27,.42,g*.5+fine*.5); if(mat==9||gn.y<.5||!inside(wp)) rough=.68; f0=.04;
    n=tilt(gn,(smoothstep(0.,.006,min(e.x,e.y))*.0012*smoothstep(.35,1.,near)+g*.00010*near),1.);
  }else if(mat==2){
    float near=clamp(.003/max(px,1e-5),0.,1.),g=grain(uv),fine=noise(uv*vec2(420.,14.));
    c*=mix(1.,mix(.76,1.08,g),.4+.6*near)*mix(1.,mix(.88,1.06,fine),near)*mix(.9,1.08,noise(uv*vec2(3.,.5)));
    rough=.52; f0=.04; n=tilt(gn,g*.00012*near,1.);
  }else if(mat==3){  // woven cloth
    vec2 q=uv*520.; float near=clamp(.0010/max(px,1e-5),0.,1.); float t=sin(q.x)*sin(q.y)*.5+.5;
    c*=mix(1.,mix(.80,1.07,t),near)*mix(.93,1.05,fbm(uv*9.)); n=tilt(gn,t*.0006*near+fbm(uv*14.)*.003,1.); rough=.95; f0=.02;
    c+=col*.16*pow(1.-max(dot(gn,normalize(eye.xyz-wp)),0.),3.);
  }else if(mat==4){  // looped wool
    vec2 q=wp.xz*vec2(46.,30.)+(abs(gn.y)<.5?wp.yy*40.:vec2(0)); q.x+=.5*mod(floor(q.y),2.); vec2 f=fract(q)-.5; float near=clamp(.012/max(length(fwidth(wp.xz)),1e-5),0.,1.);
    float loop=1.-smoothstep(.12,.62,length(f)),id=h2(q);
    c*=mix(1.,mix(.52,1.12,loop)*mix(.86,1.10,id),near)*mix(.92,1.06,fbm(wp.xz*3.)); n=tilt(gn,loop*.006*near,1.); rough=1.; f0=.01;
  }else if(mat==5){rough=.42;f0=mix(.04,.45,smoothstep(.25,.6,col.g));}
  else if(mat==6){c*=mix(.78,1.12,noise(uv*vec2(160.,60.)))*(1.-.22*smoothstep(.0035,0.,abs(uv.x))); rough=.62; f0=.04; through=.45; if(!inside(wp)&&dist>9.){c*=mix(.55,1.35,noise(vec2(atan(wn.x,wn.z)*9.,wp.y*7.)))*mix(.8,1.1,noise(wp.xy*2.3+wp.z)); rough=.95; f0=.01;}}
  else if(mat==8){c*=mix(.72,1.2,fbm(wp.xz*.45))*mix(.86,1.08,noise(wp.xz*5.)); if(dist<30.) c*=mix(1.,mix(.72,1.18,noise(wp.xz*vec2(46.,38.))),clamp(1.6-dist*.08,0.,1.)); c*=mix(vec3(1),vec3(1.16,1.04,.66),smoothstep(.45,.75,fbm(wp.xz*.17+9.))); through=.5; rough=1.; f0=.0;}
  else if(mat==10){rough=.22;f0=.045;}
  else if(mat==13){rough=.72;f0=.03;}  // the shopkeeper's flat facets
  else if(mat==11){c*=mix(.94,1.04,noise(uv*vec2(260.,30.)));rough=.8;}
  else if(mat==0&&!inside(wp)&&abs(gn.y)<.5&&abs(wp.x)<X1+.25&&wp.z>Z0-.25&&wp.z<Z1+.25&&(abs(gn.x)>.9?abs(wp.x)>X1+.15:wp.z<Z0-.15||wp.z>Z1+.15)){  // the house has timber siding
    float s=fract(wp.y/.17),al=abs(gn.x)>.5?wp.z:wp.x,row=floor(wp.y/.17),b=floor((al+h2(vec2(row,1.))*3.)/3.2),id=h2(vec2(row,b)); vec2 w=vec2(wp.y*.8+id*9.,al*.4+id*31.);
    float g=grain(w),near=clamp(.004/max(length(fwidth(wp)),1e-5),0.,1.);
    c=vec3(.235,.122,.062)*mix(.78,1.18,id)*mix(1.,mix(.74,1.1,g),.35+.65*near)*mix(.35,1.,smoothstep(0.,.07,s)); n=normalize(gn+vec3(0,-.16,0)); rough=.8; f0=.03;
  }else {float near=clamp(.004/max(length(fwidth(wp)),1e-5),0.,1.); float t=fbm((abs(gn.y)>.5?wp.xz:abs(gn.x)>.5?wp.zy:wp.xy)*38.); n=tilt(gn,t*.0016*near,1.); rough=.9;}
  vec3 x=shade(wp,n,gn,c,rough,f0,through);
  vec3 pc=wp-COMPUTER-vec3(0,.275,0);
  if(all(lessThan(abs(pc),vec3(.1165,.245,.258)))){  // the computer is lit from within: a strip in its roof and the rings of its fans
    vec2 l=vec2(.09,.235)-pc.xy; float r=dot(l,l)+.004,k=max(dot(n.xy,l/sqrt(r)),0.); float w=max(-n.z,0.)*smoothstep(.1,-.25,pc.z);
    x+=c*(vec3(.80,1.,.90)*(.10+k)*.030/(r+.035)+vec3(.10,.9,.45)*(.06+w*.5));
  }
  if(!inside(wp)){float k=1.-exp(-max(dist-14.,0.)*.007); x=mix(x,skyBase(normalize(vec3(wp.x-eye.x,1.5,wp.z-eye.z))),k*.7); x*=tvSize.z;}
  o=vec4(min(x,vec3(9)),1);  // brighter specks would survive edge smoothing as dots
})";

inline const char* kSkyVS = R"(
out vec3 ray; void main(){vec2 q=vec2(gl_VertexID&1,gl_VertexID>>1)*4.-1.;ray=fwd.xyz+right.xyz*q.x+up.xyz*q.y;gl_Position=vec4(q,1,1);})";
inline const char* kSkyFS = R"(
in vec3 ray; layout(location=0) out vec4 o;
void main(){
  vec3 d=normalize(ray),c=skyBase(d); float a=atan(d.x,-d.z),e=d.y;
  float day=sky.x+sky.y,up=smoothstep(0.,.05,sunDir.y);
  if(e>0.){
    float s=dot(d,sunDir.xyz);
    if(sky.z<.5) c+=sunCol.rgb*(smoothstep(.9994,.9998,s)*14.+pow(max(s,0.),260.)*.35)*up;
    else c+=vec3(.9,.95,1.)*smoothstep(.99972,.99986,s)*1.4+vec3(.10,.13,.2)*pow(max(s,0.),500.);
    vec3 q=d*170.; vec2 g=vec2(a*130.,e*170.); float st=h2(g); vec2 f=fract(g)-.5;
    c+=sky.z*smoothstep(.985,1.,st)*smoothstep(.35,.0,length(f))*smoothstep(.02,.25,e)*vec3(.9,.95,1.1)*(.5+.5*h2(g+9.));
    vec2 w=d.xz/(e+.13)*1.1+misc.x*vec2(.004,.002); float cl=fbm(w),k=smoothstep(.50,.80,cl)*smoothstep(.02,.18,e)*.85;
    vec3 lit=skyBase(vec3(0,1,0))*.9+sunCol.rgb*.16+skyBase(normalize(vec3(sunDir.x,.06,sunDir.z)))*.35; c=mix(c,lit*mix(1.,.72,smoothstep(.6,1.,cl)),k);
  }
  if(e<.35) for(int i=0;i<3;i++){  // mountains, far to near; never that high, and straight up there is no direction to them
    float fi=float(i); float r=(.215-.055*fi)*(fbm(normalize(d.xz)*(2.2+fi*1.7)+fi*9.+3.)*1.35)+.012;
    if(e<r){vec3 m=mix(vec3(.30,.38,.40),vec3(.20,.30,.22),fi*.5)*(skyBase(vec3(0,1,0))*.8+sunCol.rgb*.12); c=mix(m,skyBase(vec3(d.x,.05,d.z)),.62-.17*fi);}
  }
  o=vec4(min(c,vec3(60))*tvSize.z,1);
})";

inline const char* kPicVS = R"(
uniform vec3 pc,pr,pu; uniform vec2 bend; out vec2 uv; out vec3 wp,wn;  // bend: half the angle of a curved screen, and its pieces
void main(){
  vec2 q=vec2(float(gl_VertexID>>1)/bend.y,gl_VertexID&1); uv=vec2(q.x,1.-q.y); q=q*2.-1.; wn=normalize(cross(pr,pu)); wp=pc+pu*q.y;
  if(bend.x==0.) wp+=pr*q.x; else {float a=q.x*bend.x; vec3 r=pr/bend.x; wp+=r*sin(a)+wn*length(r)*(1.-cos(a)); wn=wn*cos(a)-normalize(pr)*sin(a);}
  gl_Position=vp*vec4(wp,1);
})";
inline const char* kPicFS = R"(
uniform sampler2D t; uniform int look; uniform vec3 gain; in vec2 uv; in vec3 wp,wn; layout(location=0) out vec4 o;
void main(){
  if(look==3){  // a sheet of glass: a hint of grey, and the room or the sky mirrored in it, most at a slant
    vec3 v=normalize(eye.xyz-wp),n=dot(wn,v)<0.?-wn:wn,r=reflect(-v,n); float f=min(.07+.93*pow(1.-max(dot(n,v),0.),5.),.85);
    vec3 c=n.z>0.||abs(n.x)>.5?around(indoors(wp+r*2.),r):skyBase(normalize(vec3(r.x,abs(r.y)+.02,r.z)))*tvSize.z;
    o=vec4(c*f,f+.04); return;
  }
  vec4 x=texture(t,uv);
  if(look==2){o=vec4(x.rgb,0);return;}  // alpha 0: shown as it is
  vec3 c=pow(x.rgb/max(x.a,.004),vec3(2.2));
  c=look==1?c*gain/sky.w:shade(wp,wn,wn,c*gain,.30,.04,0.)+c*gain*.16/sky.w;
  o=vec4(c*x.a,x.a);
})";

// Bounced light: every probe looks along a set of rays at the boxes of the room.
inline const char* kBounceCS = R"(
layout(local_size_x=4,local_size_y=4,local_size_z=4) in;
layout(rgba16f,binding=0) writeonly uniform highp image3D oR; layout(rgba16f,binding=1) writeonly uniform highp image3D oG; layout(rgba16f,binding=2) writeonly uniform highp image3D oB;
layout(std140,binding=1) uniform Boxes{vec4 bc[320];vec4 bs[320];vec4 bk[320];};
uniform int count,round_; uniform float keep;
const ivec3 N=ivec3(26,8,17); const int RAYS=80;
vec3 seen(vec3 o,vec3 d){
  float t=1e9; int hit=-1; vec3 n=vec3(0),inv=1./(d+vec3(equal(d,vec3(0)))*1e-6);
  for(int i=0;i<count;i++){
    vec3 m=(bc[i].xyz-o)*inv,k=abs(inv)*bs[i].xyz*.5,a=m-k,b=m+k; float n0=max(max(a.x,a.y),a.z),f=min(min(b.x,b.y),b.z);
    if(n0<f&&n0>1e-3&&n0<t){t=n0;hit=i;n=-sign(d)*vec3(equal(a,vec3(n0)));}
  }
  if(hit<0) return d.y>0.?skyBase(d):ground();
  if(bc[hit].w>0.) return bk[hit].rgb*3.;
  vec3 p=o+d*t+n*.01; float nl=dot(n,sunDir.xyz); vec3 e=around(p,n);
  if(nl>0.) e+=sunCol.rgb*nl*sunAt(p+n*.03,0);
  for(int i=0;i<8;i++){if((i==5)==inside(p))continue; vec3 l,c=lampAt(i,p,n,l,false); e+=c*max(dot(n,l),0.);}
  vec3 k=bk[hit].rgb; return mix(vec3(dot(k,vec3(.3,.59,.11))),k,.42)*1.12*e;  // full colour would paint the white walls orange
}
void main(){
  ivec3 id=ivec3(gl_GlobalInvocationID); if(any(greaterThanEqual(id,N))) return;
  vec3 p=GI0+(vec3(id)+.5)/vec3(N)*GIS; vec4 r=vec4(0),g=vec4(0),b=vec4(0); bool buried=false;
  for(int i=0;i<count;i++) if(all(lessThan(abs(p-bc[i].xyz),bs[i].xyz*.5+.01))) buried=true;
  if(buried){  // inside furniture: take over what the neighbours have
    float k=0.; for(int i=0;i<6;i++){ivec3 q=id; q[i>>1]+=(i&1)*2-1; if(any(lessThan(q,ivec3(0)))||any(greaterThanEqual(q,N)))continue;
      vec4 x=texelFetch(giR,q,0); if(x.x<=0.)continue; r+=x;g+=texelFetch(giG,q,0);b+=texelFetch(giB,q,0);k+=1.;}
    if(k>0.) r/=k,g/=k,b/=k;
    imageStore(oR,id,r);imageStore(oG,id,g);imageStore(oB,id,b);return;
  }
  float sp=h1(uint(id.x*73+id.y*911+id.z*3571+round_*7919)),sq=h1(uint(id.x*31+id.y*577+id.z*1291+round_*104729));
  for(int i=0;i<RAYS;i++){
    float y=1.-2.*(float(i)+sp)/float(RAYS),a=float(i)*2.3999632+sq*6.2831853,s=sqrt(max(1.-y*y,0.)); vec3 d=vec3(cos(a)*s,y,sin(a)*s);
    vec3 c=min(seen(p,d),vec3(12)); vec4 k=vec4(1,d); r+=k*c.r;g+=k*c.g;b+=k*c.b;
  }
  float w=1./float(RAYS); r*=w;g*=w;b*=w;
  imageStore(oR,id,mix(r,texelFetch(giR,id,0),keep));imageStore(oG,id,mix(g,texelFetch(giG,id,0),keep));imageStore(oB,id,mix(b,texelFetch(giB,id,0),keep));
})";

inline const char* kFullVS = R"(
out vec2 uv; void main(){vec2 q=vec2(gl_VertexID&1,gl_VertexID>>1)*2.;uv=q;gl_Position=vec4(q*2.-1.,0,1);})";

// Half size: r = contact shadow, g = sunlight in the air along the view, b = depth.
inline const char* kAoFS = R"(
layout(binding=0) uniform sampler2D dep; layout(binding=2) uniform sampler2DShadow sunMap;
in vec2 uv; layout(location=0) out vec4 o;
// Position of the pixel that u falls in, taken at its centre: anything else gives stripes.
vec3 at(vec2 u){ivec2 t=clamp(ivec2(u*misc.zw),ivec2(0),ivec2(misc.zw)-1); float z=texelFetch(dep,t,0).r*2.-1.; z=2.*90.*.03/(90.+.03-z*(90.-.03));
  vec2 q=(vec2(t)+.5)/misc.zw*2.-1.;return (fwd.xyz+right.xyz*q.x+up.xyz*q.y)*z;}
void main(){
  vec2 px=2./misc.zw; vec3 p=at(uv); float z=dot(p,normalize(cross(up.xyz,right.xyz)));  // fwd points at the centre of the picture, not always straight ahead
  vec3 a=at(uv+vec2(px.x,0))-p,b=p-at(uv-vec2(px.x,0)),c=at(uv+vec2(0,px.y))-p,d=p-at(uv-vec2(0,px.y));
  vec3 n=normalize(cross(dot(a,a)<dot(b,b)?a:b,dot(c,c)<dot(d,d)?c:d));
  ivec2 ip=ivec2(gl_FragCoord.xy)&3; float r0=(float((ip.x*5+ip.y*11+ip.x*ip.y*3)&15)+.5)/16.;
  float ao=0.;
  if(z<30.){
    float R=.42,sc=min(R/(z*length(up.xyz))*.5,.22); vec2 asp=vec2(length(up.xyz)/length(right.xyz),1);
    for(int i=0;i<8;i++){float k=(float(i)+r0)/8.,t=(float(i)+r0)*2.3999632; vec3 v=at(uv+vec2(cos(t),sin(t))*k*sc*asp)-p; float q=dot(v,v);
      ao+=max(dot(v,n)-.012*z*.4,0.)/(q+.02)*max(1.-q/(R*R),0.)*R;}
    ao/=8.;
  }
  float beam=0.;
  if(sunCol.r+sunCol.b>0.){
    vec3 ray=p,e=eye.xyz; float len=min(length(ray),12.); ray=normalize(ray);
    for(int i=0;i<8;i++){vec3 q=e+ray*len*(float(i)+r0)/8.; if(!inside(q))continue; vec3 s=(sunM*vec4(q,1)).xyz*.5+.5; beam+=textureLod(sunMap,vec3(s.xy,s.z-.001),0.);}
    beam*=len/8.;
  }
  o=vec4(1./(1.+ao*2.6),beam,z,1);
})";

// Half size: what lies in the reflection of floors, tables and other level surfaces,
// found by following the ray across this picture. Each pixel of a 4 x 4 block bends its
// ray a little differently; the blur after it turns that into the softness of varnish.
inline const char* kMirrorFS = R"(
layout(binding=0) uniform sampler2D dep; layout(binding=8) uniform sampler2D pic;
in vec2 uv; layout(location=0) out vec4 o;
float zAt(vec2 u){return 5.4/(90.03-(textureLod(dep,u,0.).r*2.-1.)*89.97);}
vec3 at(vec2 u){ivec2 t=clamp(ivec2(u*misc.zw),ivec2(0),ivec2(misc.zw)-1); float z=texelFetch(dep,t,0).r*2.-1.; z=5.4/(90.03-z*89.97);
  vec2 q=(vec2(t)+.5)/misc.zw*2.-1.;return (fwd.xyz+right.xyz*q.x+up.xyz*q.y)*z;}
vec4 color(vec2 u,float l){vec4 c=textureLod(pic,u,l); vec2 e=min(u,1.-u); return vec4(min(mix(c.rgb*c.rgb*1.6,c.rgb,c.a),vec3(6)),smoothstep(0.,.08,e.x)*smoothstep(0.,.08,e.y));}
void main(){
  o=vec4(0); vec2 px=2./misc.zw; vec3 p=at(uv);
  vec3 a=at(uv+vec2(px.x,0))-p,b=p-at(uv-vec2(px.x,0)),c=at(uv+vec2(0,px.y))-p,d=p-at(uv-vec2(0,px.y));
  vec3 n=normalize(cross(dot(a,a)<dot(b,b)?a:b,dot(c,c)<dot(d,d)?c:d)); vec3 w=eye.xyz+p;
  if(n.y<.96||!inside(w)) return;
  ivec2 ip=ivec2(gl_FragCoord.xy)&3; float k=float((ip.x*5+ip.y*11+ip.x*ip.y*3)&15); float t=k*2.3999632,m=sqrt((k+.5)/16.)*.075;
  vec3 v=normalize(p),r=normalize(vec3(v.x,-v.y,v.z)+vec3(cos(t),0,sin(t))*m+vec3(0,sin(t*1.7)*m*.5,0)); r.y=max(r.y,.01); w.y+=.004;
  float lo=0.,hi=.04; vec4 q; vec2 u; bool hit=false;
  for(int i=0;i<28;i++){
    q=vp*vec4(w+r*hi,1); if(q.w<.06) return; u=q.xy/q.w*.5+.5; if(any(lessThan(u,vec2(0)))||any(greaterThan(u,vec2(1)))) return;
    float e=q.w-zAt(u); if(e>.004*q.w&&e<.10+(hi-lo)*1.1){hit=true;break;}
    lo=hi; hi=hi*1.16+.03;
  }
  if(hit){
    for(int i=0;i<5;i++){float h=(lo+hi)*.5; q=vp*vec4(w+r*h,1); u=q.xy/q.w*.5+.5; if(q.w>zAt(u)) hi=h; else lo=h;}
    if(abs(q.w-zAt(u))>.05+.02*q.w) return;
    o=color(u,2.); 
  }else{  // out through a window: the garden and the sky lie where the ray points
    q=vp*vec4(w+r*70.,1); if(q.w<1.) return; u=q.xy/q.w*.5+.5; if(any(lessThan(u,vec2(0)))||any(greaterThan(u,vec2(1)))||zAt(u)<9.) return;
    o=color(u,3.);
  }
  o.rgb*=o.a;
})";
inline const char* kSoftFS = R"(
uniform sampler2D t; layout(binding=7) uniform sampler2D half_; uniform vec2 step_; in vec2 uv; layout(location=0) out vec4 o;
void main(){float z=texture(half_,uv).b; vec4 s=vec4(0); float n=0.;
  for(int i=-5;i<=5;i++){vec2 u=uv+step_*float(i); float w=max(1.-abs(texture(half_,u).b-z)/(z*.12+.02),0.)*(1.-abs(float(i))/7.); s+=texture(t,u)*w; n+=w;}
  o=s/max(n,1e-4);})";
inline const char* kBlurFS = R"(
uniform sampler2D t; uniform vec2 step_; in vec2 uv; layout(location=0) out vec4 o;
void main(){vec4 c=texture(t,uv);vec3 s=vec3(c.rg,1.);
  for(int i=-3;i<=3;i++){if(i==0)continue;vec3 x=texture(t,uv+step_*float(i)).rgb;float w=max(1.-abs(x.b-c.b)/(c.b*.04+.01),0.);s+=vec3(x.r*w,0,w);}
  float g=0.;for(int i=-3;i<=3;i++)g+=texture(t,uv+step_*float(i)*1.5).g;
  o=vec4(s.r/s.b,g/7.,c.b,1);})";

// Glow around bright things: shrink step by step, then widen again.
inline const char* kDownFS = R"(
uniform sampler2D t; uniform int first; in vec2 uv; layout(location=0) out vec4 o;
vec3 g(vec2 u){vec4 x=textureLod(t,u,0.);vec3 c=x.rgb;if(first==1){c=x.a<.5?c*c*.22:min(c*sky.w,vec3(9));c*=smoothstep(.0,1.6,max(c.r,max(c.g,c.b)));}return c;}
void main(){vec2 p=1./vec2(textureSize(t,0));o=vec4((g(uv)*4.+g(uv+p)+g(uv-p)+g(uv+vec2(p.x,-p.y))+g(uv+vec2(-p.x,p.y)))/8.,1);})";
inline const char* kUpFS = R"(
uniform sampler2D t; uniform float k; in vec2 uv; layout(location=0) out vec4 o;
void main(){vec2 p=1./vec2(textureSize(t,0));vec3 s=texture(t,uv).rgb*4.;
  for(int i=0;i<4;i++){vec2 d=vec2(i&1,i>>1)*2.-1.;s+=texture(t,uv+p*d).rgb+texture(t,uv+p*(i<2?vec2(d.x,0):vec2(0,d.x))).rgb*2.;}
  o=vec4(s/16.*k,1);})";

inline const char* kPostFS = R"(
uniform sampler2D t; layout(binding=7) uniform sampler2D half_; layout(binding=1) uniform sampler2D glow;
uniform vec4 part,whole;  // of the picture that this monitor shows, and how that sits in the view of all monitors
in vec2 uv; layout(location=0) out vec4 o;
vec3 film(vec3 c){  // Khronos PBR Neutral: true colours, only highlights are compressed
  float x=min(c.r,min(c.g,c.b)),off=x<.08?x-6.25*x*x:.04; c-=off; float p=max(c.r,max(c.g,c.b)); const float S=.76; if(p<S) return c;
  float d=1.-S,q=1.-d*d/(p+d-S); c*=q/p; float g=1.-1./(.15*(p-q)+1.); return mix(c,vec3(q),g);
}
void main(){
  vec2 at=part.xy+uv*part.zw; vec4 c=textureLod(t,at,0.); vec3 x=c.rgb;
  if(misc.y<.5){vec2 a=texture(half_,at).rg; float lum=dot(x,vec3(.3,.6,.1))*sky.w; x*=mix(a.r,1.,clamp(lum*.35,0.,.6)); x+=sunCol.rgb*a.g*.0055;}
  x=x*sky.w*mix(vec3(.90,1.,1.24),vec3(.93,1.,1.16),sky.x)+texture(glow,at).rgb*.085;  // white balance between lamps and daylight
  vec2 q=whole.xy+uv*whole.zw-.5; x*=1.-dot(q,q)*.38;
  x=pow(film(x),vec3(1./2.2));
  x+=(h2(gl_FragCoord.xy)-.5)/255.;
  o=vec4(mix(c.rgb,x,c.a),1);
})";

}  // namespace cabin
