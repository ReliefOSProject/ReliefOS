// Read actual X11 properties; compare every ARGB pixel with the installed
// application's source artwork rather than trusting a screenshot alone.
#include <FL/Fl.H>
#include <FL/Fl_PNG_Image.H>
#include <FL/x.H>
#include <X11/Xatom.h>
#include <X11/Xutil.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static bool property(Window window,Atom atom,Atom type,unsigned long limit,
                     unsigned char *&data,unsigned long &count) {
    Atom actual; int format=0; unsigned long remaining=0;
    data=nullptr; count=0;
    return XGetWindowProperty(fl_display,window,atom,0,limit,False,type,&actual,&format,
                              &count,&remaining,&data)==Success && actual==type && format==32 && !remaining && data;
}
static int verify(Window window,const char *app) {
    char path[512],identity[128];
    snprintf(identity,sizeof(identity),"reliefos-%s",app);
    XClassHint hint{};
    bool matches=XGetClassHint(fl_display,window,&hint) &&
        ((hint.res_name && !strcmp(hint.res_name,identity)) || (hint.res_class && !strcmp(hint.res_class,identity)));
    if(hint.res_name) XFree(hint.res_name);
    if(hint.res_class) XFree(hint.res_class);
    if(!matches) { fprintf(stderr,"APP_ICON_FAIL app=%s WM_CLASS\n",app); return 3; }
    unsigned char *data=nullptr; unsigned long count=0;
    if(!property(window,XInternAtom(fl_display,"_NET_WM_ICON",False),XA_CARDINAL,100000,data,count)) {
        if(data) XFree(data);
        fprintf(stderr,"APP_ICON_FAIL app=%s missing _NET_WM_ICON\n",app); return 4;
    }
    unsigned long *values=reinterpret_cast<unsigned long *>(data),at=0;
    unsigned seen=0;
    constexpr unsigned sizes[] = {16, 32, 48, 64, 128};
    while(at+2<=count) {
        unsigned long w=values[at++],h=values[at++];
        unsigned bit = 0;
        for (unsigned i = 0; i < sizeof(sizes)/sizeof(sizes[0]); ++i) {
            if (sizes[i] == w) bit = 1u << i;
        }
        if (!bit || h != w || (seen & bit) || w*h > count-at) { XFree(data); return 5; }
        seen |= bit;
        snprintf(path, sizeof(path), "/usr/share/icons/hicolor/%lux%lu/apps/%s.png", w, h, identity);
        Fl_PNG_Image image(path);
        if (image.fail() || image.w() != int(w) || image.h() != int(h) || image.d() != 4) {
            XFree(data);
            return 2;
        }
        const auto *pixels = reinterpret_cast<const unsigned char *>(image.data()[0]);
        for (unsigned source = 0; source < w*h*4; source += 4) {
            uint32_t expected=uint32_t(pixels[source+3])<<24 | uint32_t(pixels[source])<<16 |
                              uint32_t(pixels[source+1])<<8 | pixels[source+2];
            if(uint32_t(values[at++])!=expected) { XFree(data); return 6; }
        }
    }
    XFree(data);
    if (at != count || seen != (1u << (sizeof(sizes)/sizeof(sizes[0]))) - 1) return 7;
    printf("APP_ICON_PASS app=%s sizes=16,32,48,64,128 alpha=preserved wm_class=%s\n",app,identity);
    return 0;
}
int main(int argc,char **argv) {
    if(argc!=3) return 64;
    unsigned long pid=strtoul(argv[1],nullptr,10);
    fl_open_display();
    Atom clients=XInternAtom(fl_display,"_NET_CLIENT_LIST",False),owner=XInternAtom(fl_display,"_NET_WM_PID",False);
    for(int attempt=0;attempt<100;++attempt) {
        unsigned char *list=nullptr; unsigned long count=0;
        if(property(DefaultRootWindow(fl_display),clients,XA_WINDOW,4096,list,count)) {
            Window *windows=reinterpret_cast<Window *>(list);
            for(unsigned long i=0;i<count;++i) {
                unsigned char *data=nullptr; unsigned long owners=0;
                bool found=property(windows[i],owner,XA_CARDINAL,1,data,owners) && owners==1 &&
                           *reinterpret_cast<unsigned long *>(data)==pid;
                if(data) XFree(data);
                if(found) { Window window=windows[i]; XFree(list); return verify(window,argv[2]); }
            }
        }
        if(list) XFree(list);
        usleep(100000);
    }
    fprintf(stderr,"APP_ICON_FAIL app=%s no window for pid=%lu\n",argv[2],pid);
    return 8;
}
