/*
 * Benchmark: 300 full updates of a 5120x1440 pixmap through the emulated
 * GLX_EXT_texture_from_pixmap (see "make bench").
 */
#include <X11/Xlib.h>
#include <GL/gl.h>
#include <GL/glx.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <sys/resource.h>
typedef GLXPixmap (*CreateFn)(Display*, GLXFBConfig, Pixmap, const int*);
typedef void (*BindFn)(Display*, GLXDrawable, int, const int*);
static double now(void){struct timespec t;clock_gettime(CLOCK_MONOTONIC,&t);return t.tv_sec+t.tv_nsec/1e9;}
static double cpu(void){struct rusage r;getrusage(RUSAGE_SELF,&r);return r.ru_utime.tv_sec+r.ru_utime.tv_usec/1e6+r.ru_stime.tv_sec+r.ru_stime.tv_usec/1e6;}
int main(void){
  Display*d=XOpenDisplay(NULL); int att[]={GLX_RGBA,GLX_DOUBLEBUFFER,None}; XVisualInfo*vi=glXChooseVisual(d,0,att);
  XSetWindowAttributes swa={0}; swa.colormap=XCreateColormap(d,RootWindow(d,0),vi->visual,AllocNone);
  Window win=XCreateWindow(d,RootWindow(d,0),0,0,64,64,0,vi->depth,InputOutput,vi->visual,CWColormap,&swa);
  GLXContext ctx=glXCreateContext(d,vi,NULL,True); glXMakeCurrent(d,win,ctx);
  int W=5120,H=1440; Pixmap pm=XCreatePixmap(d,RootWindow(d,0),W,H,24); GC gc=XCreateGC(d,pm,0,NULL);
  CreateFn create=(CreateFn)glXGetProcAddressARB((const GLubyte*)"glXCreatePixmap");
  BindFn bind=(BindFn)glXGetProcAddressARB((const GLubyte*)"glXBindTexImageEXT");
  GLuint tex; glGenTextures(1,&tex); glBindTexture(GL_TEXTURE_2D,tex);
  glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,GL_LINEAR);
  GLXPixmap gp=create(d,NULL,pm,NULL); bind(d,gp,0,NULL); glFinish();
  int N=300; double t0=now(),c0=cpu();
  for(int i=0;i<N;i++){ XSetForeground(d,gc,0x010101*(i&255)); XFillRectangle(d,pm,gc,0,0,W,H); XSync(d,False); bind(d,gp,0,NULL); glFlush(); }
  glFinish(); double t=now()-t0,c=cpu()-c0;
  unsigned char px[4]; glGetTexImage(GL_TEXTURE_2D,0,GL_BGRA,GL_UNSIGNED_BYTE,NULL==NULL?malloc((size_t)W*H*4):0);
  (void)px; printf("%dx%d, %d full updates: %.2f ms per update, CPU of this process %.0f%% of one core\n",W,H,N,t/N*1000,c/t*100);
  return 0;}
