/* Look of the camera tile. Shared by cam_present.c and preview/make.py.
 * v_p: pixels from the tile centre, y down. Output is premultiplied. */
#define TILE_MARGIN 44.0f       /* room around the tile for shadow and grips */
#define TILE_FS_BODY \
"precision highp float;\n" \
"uniform vec2 u_sz; uniform vec2 u_st; varying vec2 v_p;\n" /* u_st: opacity, edit 0..1 */ \
"vec3 row(vec2 c,float y,vec2 d){ c.y+=y*d.y;\n" \
" return texture2D(u_tex,c+vec2(-0.375*d.x,0.0)).rgb+texture2D(u_tex,c+vec2(-0.125*d.x,0.0)).rgb\n" \
"  +texture2D(u_tex,c+vec2(0.125*d.x,0.0)).rgb+texture2D(u_tex,c+vec2(0.375*d.x,0.0)).rgb; }\n" \
"float box(vec2 p,vec2 h,float r){ vec2 q=abs(p)-h+r; return length(max(q,0.0))+min(max(q.x,q.y),0.0)-r; }\n" \
"float on(float d){ return clamp(0.5-d,0.0,1.0); }\n" \
"void main(){\n" \
" vec2 h=u_sz*0.5; float e=u_st.y, b=8.0+4.0*e;\n" \
" float d=box(v_p,h,22.0), c=on(d), o=box(v_p,h+b,22.0+b), g=on(o);\n" \
/* surface direction, for bending and light from the upper left */ \
" vec2 m=max(abs(v_p)-h+22.0,0.0); float l=length(m);\n" \
" vec2 q=abs(v_p)-h, n=l>0.01?m/l:(q.x>q.y?vec2(1.0,0.0):vec2(0.0,1.0));\n" \
" n*=vec2(v_p.x<0.0?-1.0:1.0,v_p.y<0.0?-1.0:1.0);\n" \
" float k=dot(n,vec2(-0.6,-0.8)), lit=k*k*k*k;\n" \
/* move badge: a glass bead that magnifies what is under it */ \
" float r=length(v_p), bd=e*on(r-31.0), z=r/31.0;\n" \
" vec3 v=vec3(0.0);\n" \
" if(c>0.0){ vec2 px=1.0/u_sz; float t=clamp(1.0+d/26.0,0.0,1.0);\n" \
"  vec2 p=v_p-n*(t*t*t*24.0); p=mix(p,v_p*(0.55+0.45*z*z*z*z),bd);\n" \
"  vec2 uv=clamp(p*px+0.5,0.0,1.0);\n" \
"  v=(row(uv,-0.375,px)+row(uv,-0.125,px)+row(uv,0.125,px)+row(uv,0.375,px))*0.0625;\n" \
"  v+=t*t*(0.05+0.17*lit);\n"                                              /* light inside the edge */ \
"  v=mix(v,vec3(1.0),(0.10+0.50*lit)*on(abs(d+1.0)-0.5)); }\n" \
" v=mix(v,v*0.72+0.10,bd); float bl=dot(v_p/max(r,1.0),vec2(-0.6,-0.8));\n" \
" v=mix(v,vec3(1.0),e*(0.25+0.65*bl*bl*bl*bl)*on(abs(r-30.0)-0.8));\n" \
" vec2 a=abs(v_p); a=a.x>a.y?a:a.yx;\n" \
" float i=min(max(a.y-1.1,a.x-13.0),max(11.0-a.x,(a.y+a.x-17.0)*0.7071)); v=mix(v,vec3(1.0),e*on(i));\n" \
/* clear rim: a little white, a bright outer line, stronger while moving */ \
" float w=0.17+0.10*e+0.16*lit; w=max(w,(0.34+0.62*lit+0.25*e)*on(abs(o+1.1)-0.6));\n" \
" vec4 f=mix(vec4(w),vec4(v,1.0),c)*g;\n" \
" float s=0.38*(1.0-smoothstep(-10.0,26.0,box(v_p-vec2(0.0,6.0),h+b,30.0)));\n" \
" f.a+=(1.0-g)*s;\n" \
" gl_FragColor=f*u_st.x; }\n"

/* Simple look: rounded picture and a thin outline. Few operations, few features. */
#define TILE_FS_PLAIN \
"uniform vec2 u_sz; uniform vec2 u_st; varying vec2 v_p;\n" \
"vec3 row(vec2 c,float y,vec2 d){ c.y+=y*d.y;\n" \
" return texture2D(u_tex,c+vec2(-0.375*d.x,0.0)).rgb+texture2D(u_tex,c+vec2(-0.125*d.x,0.0)).rgb\n" \
"  +texture2D(u_tex,c+vec2(0.125*d.x,0.0)).rgb+texture2D(u_tex,c+vec2(0.375*d.x,0.0)).rgb; }\n" \
"void main(){ vec2 q=abs(v_p)-u_sz*0.5+18.0, p=1.0/u_sz, c=clamp(v_p*p+0.5,0.0,1.0);\n" \
" float d=length(max(q,0.0))+min(max(q.x,q.y),0.0)-18.0;\n" \
" vec3 v=(row(c,-0.375,p)+row(c,-0.125,p)+row(c,0.125,p)+row(c,0.375,p))*0.0625;\n" \
" v=mix(v,vec3(1.0),(0.3+0.7*u_st.y)*clamp(d+1.5+2.5*u_st.y,0.0,1.0));\n" \
" gl_FragColor=vec4(v,1.0)*(clamp(0.5-d,0.0,1.0)*u_st.x); }\n"
