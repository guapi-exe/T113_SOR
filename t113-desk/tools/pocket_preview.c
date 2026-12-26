/* Windows host for the actual headless DSC/LVGL scene, without board services. */
#include <windows.h>
#include <windowsx.h>
#include <mmsystem.h>
#include <stdio.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include "../device/src/pocket_internal.h"
static Desk d;
static char why[DESK_ERR];
static int captured,has_timer;
static int touch_registered;
static HWAVEOUT audio;
static WAVEHDR headers[6];
static int16_t buffers[6][2*PK_AUDIO_FRAMES];
static int dc[2];
static unsigned buffer;
static void push(void *ud,const uint8_t *samples,size_t frames){
    (void)ud;if(!audio||frames>PK_AUDIO_FRAMES)return;
    WAVEHDR *h=headers+buffer;
    if(h->dwFlags&WHDR_INQUEUE)return;
    if(h->dwFlags&WHDR_PREPARED)waveOutUnprepareHeader(audio,h,sizeof *h);
    for(size_t i=0;i<frames*2;i++){
        int v=samples[i]*80;dc[i&1]+=(v-dc[i&1])/128;buffers[buffer][i]=(int16_t)((v-dc[i&1])*dj_num(d.settings,"speakerVolume",50)/100);
    }
    *h=(WAVEHDR){0};h->lpData=(LPSTR)buffers[buffer];h->dwBufferLength=(DWORD)(frames*4);
    if(waveOutPrepareHeader(audio,h,sizeof *h)==MMSYSERR_NOERROR)waveOutWrite(audio,h,sizeof *h);
    buffer=(buffer+1)%6;
}
static void silence(void){
    if(!audio)return;waveOutReset(audio);
    for(int i=0;i<6;i++)if(headers[i].dwFlags&WHDR_PREPARED)waveOutUnprepareHeader(audio,&headers[i],sizeof(WAVEHDR));
    waveOutClose(audio);audio=NULL;
}
/* Use the current monitor, without switching its mode or taking exclusive focus.
 * Keep the pause menu on that monitor until the user leaves fullscreen. */
static WINDOWPLACEMENT placement;
static LONG_PTR normal_style;
static int borderless,game_only;
static void sync_window(HWND w){
    int full=d.pocket&&d.pocket->core&&d.pocket->zoom;
    int playing=full&&desk_pocket_playing(&d);
    if(full!=borderless){
        if(full){
            MONITORINFO monitor={sizeof(MONITORINFO)};
            placement.length=sizeof placement;
            if(!GetWindowPlacement(w,&placement)||
               !GetMonitorInfo(MonitorFromWindow(w,MONITOR_DEFAULTTONEAREST),&monitor))return;
            normal_style=GetWindowLongPtr(w,GWL_STYLE);
            RECT r=monitor.rcMonitor;
            borderless=1;
            SetWindowLongPtr(w,GWL_STYLE,(normal_style&~(WS_OVERLAPPEDWINDOW|WS_MAXIMIZE))|WS_POPUP);
            SetWindowPos(w,HWND_TOP,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_FRAMECHANGED|SWP_NOACTIVATE);
        }else{
            borderless=0;
            SetWindowLongPtr(w,GWL_STYLE,normal_style&~WS_MAXIMIZE);
            SetWindowPlacement(w,&placement);
            SetWindowPos(w,NULL,0,0,0,0,SWP_FRAMECHANGED|SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
        }
    }
    if(playing!=game_only){
        game_only=playing;
        POINT point;
        if(GetCursorPos(&point)&&WindowFromPoint(point)==w)SetCursor(playing?NULL:LoadCursor(NULL,IDC_ARROW));
        InvalidateRect(w,NULL,TRUE);
    }
}
/* The DSC framebuffer is 4:3. Scale just the LCD region in fullscreen so
 * wider games don't carry a second set of black bars onto wide monitors. */
static RECT source_rect(void){
    RECT src={0,0,1024,768};
    if(!game_only||!d.frame)return src;
    cJSON *lcd=cJSON_GetArrayItem(dj_get(d.frame,"nodes"),0);
    if(!lcd||strcmp(dj_str(lcd,"id",""),"pocket-lcd"))return src;
    int x=dj_num(lcd,"x",0),y=dj_num(lcd,"y",0),w=dj_num(lcd,"width",0),h=dj_num(lcd,"height",0);
    if(x>=0&&y>=0&&w>0&&h>0&&x+w<=1024&&y+h<=768)src=(RECT){x,y,x+w,y+h};
    return src;
}
static RECT viewport(HWND w){
    RECT b;GetClientRect(w,&b);
    if(game_only&&d.pocket&&d.pocket->aspect==2)return b;
    RECT src=source_rect();int sw=src.right-src.left,sh=src.bottom-src.top;
    int width=min(b.right,MulDiv(b.bottom,sw,sh)),height=min(b.bottom,MulDiv(b.right,sh,sw));
    int x=(b.right-width)/2,y=(b.bottom-height)/2;return (RECT){x,y,x+width,y+height};
}
static void paint(HWND w){
    PAINTSTRUCT paint;HDC dc=BeginPaint(w,&paint);RECT b=viewport(w),src=source_rect();
    struct {BITMAPINFOHEADER h;DWORD masks[3];} bmp={0};
    bmp.h.biSize=sizeof bmp.h;bmp.h.biWidth=1024;bmp.h.biHeight=-768;bmp.h.biPlanes=1;
    bmp.h.biBitCount=16;bmp.h.biCompression=BI_BITFIELDS;
    bmp.masks[0]=0xf800;bmp.masks[1]=0x7e0;bmp.masks[2]=31;
    SetStretchBltMode(dc,COLORONCOLOR);
    StretchDIBits(dc,b.left,b.top,b.right-b.left,b.bottom-b.top,
                  src.left,src.top,src.right-src.left,src.bottom-src.top,
                  desk_pocket_preview_pixels(&d),(const BITMAPINFO*)&bmp,DIB_RGB_COLORS,SRCCOPY);
    EndPaint(w,&paint);
}
static void dispatch(const char *json){cJSON *e=dj_parse(json);desk_event(&d,e,why);cJSON_Delete(e);}
static void pointer(HWND w,const char *phase,int x,int y){
    RECT b=viewport(w);if(b.right==b.left||b.bottom==b.top)return;
    double u=(double)(x-b.left)/(b.right-b.left),v=(double)(y-b.top)/(b.bottom-b.top);
    char json[180];snprintf(json,sizeof json,"{\"type\":\"touch\",\"phase\":\"%s\",\"x\":%.9f,\"y\":%.9f}",phase,u,v);
    dispatch(json);

}
/* WM_TOUCH contains only the contacts that changed. Screen coordinates are
 * hundredths of a pixel and include the window's position and letterboxing. */
static void touch_packet(HWND w,RECT b,const TOUCHINPUT *points,UINT count){
    if(!d.pocket||b.right<=b.left||b.bottom<=b.top||!count||count>64){
        if(d.pocket)dispatch("{\"type\":\"touch\",\"phase\":\"cancel\"}");
        return;
    }
    PocketContactChange edits[64];int n=0;
    for(UINT j=0;j<count;j++){
        const TOUCHINPUT *input=points+j;DWORD flags=input->dwFlags;
        if(!(flags&(TOUCHEVENTF_DOWN|TOUCHEVENTF_MOVE|TOUCHEVENTF_UP)))continue;
        POINT pos={TOUCH_COORD_TO_PIXEL(input->x),TOUCH_COORD_TO_PIXEL(input->y)};
        if(w)ScreenToClient(w,&pos);
        enum PocketPhase phase=(flags&TOUCHEVENTF_UP)?PK_UP_EVENT:
            (flags&TOUCHEVENTF_DOWN)?PK_DOWN_EVENT:PK_MOVE_EVENT;
        if(!desk_pocket_playing(&d)){
            /* Keep menu gestures single-owner; do not carry a second finger
             * into a new game started by the primary up in this batch. */
            if(flags&TOUCHEVENTF_PRIMARY){
                pointer(w,phase==PK_UP_EVENT?"up":phase==PK_DOWN_EVENT?"down":"move",pos.x,pos.y);
                return;
            }
            continue;
        }
        edits[n++]=(PocketContactChange){{input->dwID,(double)(pos.x-b.left)/(b.right-b.left),
                                        (double)(pos.y-b.top)/(b.bottom-b.top)},phase};
    }
    if(n)pocket_contact_changes(&d,edits,n);
}
static int promoted_touch(void){
    return touch_registered&&((DWORD)GetMessageExtraInfo()&0xffffff80u)==0xff515780u;
}
static unsigned keybit(WPARAM k){
    switch(k){
        case VK_LEFT:return PK_LEFT;case VK_RIGHT:return PK_RIGHT;case VK_DOWN:return PK_DOWN;case VK_UP:return PK_UP;
        case 'Q':return PK_L;case 'W':return PK_R;
        case 'Z':return PK_A;case 'X':return PK_B;case VK_RETURN:return PK_START;case VK_SHIFT:return PK_SELECT;
        default:return 0;
    }
}
static void key(WPARAM k,int down,int repeat){
    if(k==VK_F11||k==VK_TAB){
        if(down&&!repeat&&d.pocket&&!d.pocket->paused&&((k==VK_F11)==!!d.pocket->core)){
            dispatch("{\"type\":\"pocket-view\"}");
        }
        return;
    }
    if(k==VK_ESCAPE){if(down&&!repeat)dispatch("{\"type\":\"back\"}");return;}
    if(desk_pocket_playing(&d)){
        unsigned bit=keybit(k);if(!bit)return;
        if(down){if(!repeat){d.pocket->keyboard|=bit;d.pocket->latched|=bit;}}
        else d.pocket->keyboard&=~bit;
    }else if(down){
        if(!repeat&&d.pocket&&!d.pocket->core){
            if(k=='F')dispatch("{\"type\":\"pocket-favorite\"}");
            if(k=='I')dispatch("{\"type\":\"pocket-details\"}");
            if(k=='P')dispatch("{\"type\":\"pocket-filter\"}");
            if(k=='R')dispatch("{\"type\":\"pocket-shuffle\"}");
        }
        if(k==VK_UP||k==VK_DOWN||k==VK_RIGHT||k==VK_LEFT){
            if(d.pocket&&!desk_display_input_at(&d,desk_millis(),time(NULL)))pocket_navigate_direction(&d,keybit(k),why);
            return;
        }
        if((k==VK_RETURN||k=='Z')&&!repeat)dispatch("{\"type\":\"click\"}");
    }
}
static void refresh(HWND w){
    if(!d.pocket){DestroyWindow(w);return;}
    sync_window(w);
    int active=desk_pocket_playing(&d);
    if(desk_renderer_animating(&d))SetTimer(w,2,15,NULL);
    if(!active&&audio&&has_timer)waveOutReset(audio);
    if(active!=has_timer){
        if(active){timeBeginPeriod(1);SetTimer(w,1,10,NULL);}else{KillTimer(w,1);timeEndPeriod(1);}
        has_timer=active;
    }
    InvalidateRect(w,NULL,FALSE);
}
static LRESULT CALLBACK window(HWND w,UINT msg,WPARAM wp,LPARAM lp){
    switch(msg){
    case WM_SETCURSOR:
        if(game_only&&LOWORD(lp)==HTCLIENT){SetCursor(NULL);return TRUE;}
        break;
    case WM_PAINT:paint(w);return 0;
    case WM_ERASEBKGND:{RECT r,b=viewport(w);GetClientRect(w,&r);HDC dc=(HDC)wp;int old=SaveDC(dc);
        ExcludeClipRect(dc,b.left,b.top,b.right,b.bottom);FillRect(dc,&r,(HBRUSH)GetStockObject(BLACK_BRUSH));RestoreDC(dc,old);return 1;}
    case WM_SIZE:InvalidateRect(w,NULL,TRUE);return 0;
    case WM_TIMER:
        if(wp==3){
            if(GetForegroundWindow()==w && desk_pocket_poll_pad(&d,desk_millis()))refresh(w);
            return 0;
        }
        if(wp==2){
            desk_renderer_poll(&d);InvalidateRect(w,NULL,FALSE);
            if(!desk_renderer_animating(&d))KillTimer(w,2);return 0;
        }
        if(desk_pocket_playing(&d)){
            uint64_t before=d.pocket->frames;
            if(desk_pocket_update(&d,desk_millis()))desk_render(&d,why);
            if(!desk_pocket_playing(&d)||d.pocket->frames!=before)refresh(w);
        }return 0;
    case WM_TOUCH:{
        UINT n=LOWORD(wp);TOUCHINPUT inputs[64];
        int ok=n&&n<=64&&GetTouchInputInfo((HTOUCHINPUT)lp,n,inputs,sizeof(TOUCHINPUT));
        CloseTouchInputHandle((HTOUCHINPUT)lp);
        touch_packet(w,viewport(w),inputs,ok?n:0);refresh(w);return 0;
    }
    case WM_CANCELMODE:
        if(captured){captured=0;ReleaseCapture();}
        touch_packet(w,viewport(w),NULL,0);return 0;
    case WM_LBUTTONDOWN:if(promoted_touch())return 0;SetCapture(w);captured=1;pointer(w,"down",GET_X_LPARAM(lp),GET_Y_LPARAM(lp));refresh(w);return 0;
    case WM_MOUSEMOVE:if(captured&&!promoted_touch())pointer(w,"move",GET_X_LPARAM(lp),GET_Y_LPARAM(lp));return 0;
    case WM_LBUTTONUP:if(captured&&!promoted_touch()){captured=0;ReleaseCapture();pointer(w,"up",GET_X_LPARAM(lp),GET_Y_LPARAM(lp));refresh(w);}return 0;
    case WM_CAPTURECHANGED:if(captured){captured=0;pointer(w,"cancel",0,0);}return 0;
    case WM_MOUSEWHEEL:if(!desk_pocket_playing(&d)){key(GET_WHEEL_DELTA_WPARAM(wp)>0?VK_LEFT:VK_RIGHT,1,0);refresh(w);}return 0;
    case WM_KEYDOWN:case WM_KEYUP:key(wp,msg==WM_KEYDOWN,!!(lp&(1L<<30)));refresh(w);return 0;
    case WM_KILLFOCUS:
        if(captured){captured=0;ReleaseCapture();}
        touch_packet(w,viewport(w),NULL,0);
        if(d.pocket){d.pocket->pad.neutral=0;d.pocket->pad.buttons=0;}
        if(desk_pocket_playing(&d)){desk_pocket_suspend(&d);desk_render(&d,why);refresh(w);}return 0;
    case WM_CLOSE:
        if(!desk_pocket_close(&d,0,why)){desk_render(&d,why);refresh(w);return 0;}DestroyWindow(w);return 0;
    case WM_DESTROY:KillTimer(w,3);KillTimer(w,2);if(has_timer){KillTimer(w,1);timeEndPeriod(1);has_timer=0;}PostQuitMessage(0);return 0;
    }
    return DefWindowProc(w,msg,wp,lp);
}
static int start(int check){
    wchar_t path[2048];DWORD n=GetModuleFileName(NULL,path,2048);if(!n||n>=2048)return 0;
    wchar_t *end=wcsrchr(path,L'\\');if(!end)return 0;*end=0;
    if(!SetCurrentDirectoryW(path)||GetFileAttributesW(L"font.otf")==INVALID_FILE_ATTRIBUTES)return 0;
    _putenv_s("DSC_ROM_DIR","roms");_putenv_s("DSC_CLOCK_STATE","");_putenv_s("DSC_CLOCK_SOUND","0");
    if(!desk_mkdir("roms")||!desk_init(&d,"empty-cards",check?"check-state":"state",why))return 0;
    d.home.enabled=1;d.width=1024;d.height=768;d.orientation.applied=0;strcpy(d.font_path,"font.otf");
    if(!desk_renderer_init(&d,NULL,why)||!desk_pocket_open(&d,why))return 0;
    d.pocket->preview_motion=1;
    if(!check){
        WAVEFORMATEX format={WAVE_FORMAT_PCM,2,POCKET_RATE,POCKET_RATE*4,4,16,0};
        if(waveOutOpen(&audio,WAVE_MAPPER,&format,0,0,CALLBACK_NULL)==MMSYSERR_NOERROR)d.pocket->preview_audio=push;
    }
    return 1;
}
static int check_preview(void){
    if(!desk_pocket_preview_pixels(&d)||!d.pocket||d.pocket->count<2)return 1;
    if(!desk_renderer_ppm(&d,"check-state/home.ppm",why))return 2;
    key(VK_TAB,1,0);if(!d.pocket->list)return 9;
    key(VK_TAB,1,0);if(d.pocket->list)return 10;
    key(VK_RIGHT,1,0);
    if(!desk_renderer_animating(&d))return 11;
    uint64_t until=desk_millis()+1500;
    while(desk_renderer_animating(&d)&&desk_millis()<until){Sleep(10);desk_renderer_poll(&d);}
    if(desk_renderer_animating(&d)||d.pocket->selected!=1)return 12;
    key(VK_RETURN,1,0);key(VK_RETURN,0,0);
    if(!desk_pocket_playing(&d)||!pocket_color(d.pocket->core))return 3;
    RECT view={20,50,1044,818};TOUCHINPUT packet[2]={0};
    packet[0].x=19000;packet[0].y=41900;packet[0].dwID=65000;packet[0].dwFlags=TOUCHEVENTF_DOWN;
    packet[1].x=96800;packet[1].y=38400;packet[1].dwID=7;packet[1].dwFlags=TOUCHEVENTF_DOWN;
    touch_packet(NULL,view,packet,2);if(pocket_pressed(d.pocket)!=(PK_RIGHT|PK_A))return 15;
    packet[1].dwFlags=TOUCHEVENTF_UP;touch_packet(NULL,view,packet+1,1);
    if(pocket_pressed(d.pocket)!=PK_RIGHT||!d.orientation_contact)return 16;
    key('X',1,0);packet[0].dwFlags=TOUCHEVENTF_UP;touch_packet(NULL,view,packet,1);
    if(pocket_pressed(d.pocket)!=PK_B||d.orientation_contact)return 17;
    key('X',0,0);if(pocket_pressed(d.pocket))return 18;
    key(VK_F11,1,0);if(!d.pocket->zoom)return 13;
    key(VK_F11,1,0);if(d.pocket->zoom)return 14;
    for(unsigned t=0;t<84;t++){
        if(t==12||t==71){key('Z',1,0);key('Z',0,0);}
        if(desk_pocket_update(&d,1000+((uint64_t)t*16743+999)/1000))return 4;
    }
    size_t len;uint8_t *ram=pocket_battery(d.pocket->core,&len);if(!ram||ram[0]!=1)return 5;
    key(VK_ESCAPE,1,0);if(!d.pocket->paused||d.pocket->save_error)return 6;
    key(VK_DOWN,1,0);key(VK_RETURN,1,0);if(d.pocket->core)return 7;
    key('I',1,0);if(!d.pocket->details)return 31;
    key('F',1,0);if(!pocket_stats(d.pocket,1)||!pocket_stats(d.pocket,1)->favorite)return 32;
    key('F',1,0);key(VK_ESCAPE,1,0);if(!d.pocket||d.pocket->details)return 33;
    key('P',1,0);if(!d.pocket->filter_open)return 34;
    key(VK_ESCAPE,1,0);key('R',1,0);if(!d.pocket||d.pocket->selected==1||d.pocket->core)return 35;
    key(VK_ESCAPE,1,0);return d.pocket?8:0;
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE old,LPWSTR args,int show){
    (void)old;int check=!wcscmp(args,L"--check");
    if(!start(check)){
        if(!check)MessageBoxW(NULL,L"请解压完整目录，确认 font.otf 存在且当前文件夹可写。",L"DSC 掌机",MB_ICONERROR);return 20;
    }
    if(check){int rc=check_preview();desk_close(&d);return rc;}
    SetProcessDPIAware();WNDCLASS wc={0};wc.lpfnWndProc=window;wc.lpszClassName=L"DscPocketPreview";
    wc.hInstance=instance;wc.hCursor=LoadCursor(NULL,IDC_ARROW);wc.style=CS_HREDRAW|CS_VREDRAW;
    if(!RegisterClass(&wc))return 21;
    RECT work;SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
    int unit=min(256,min((work.right-work.left-60)/4,(work.bottom-work.top-100)/3));
    RECT r={0,0,unit*4,unit*3};AdjustWindowRect(&r,WS_OVERLAPPEDWINDOW,FALSE);
    HWND w=CreateWindow(wc.lpszClassName,L"DSC Pocket   ·   掌机游戏",WS_OVERLAPPEDWINDOW,
                        CW_USEDEFAULT,CW_USEDEFAULT,r.right-r.left,r.bottom-r.top,NULL,NULL,instance,NULL);
    if(!w)return 22;
    touch_registered=RegisterTouchWindow(w,TWF_FINETOUCH);
    SetTimer(w,3,12,NULL);ShowWindow(w,show);UpdateWindow(w);MSG msg;
    while(GetMessage(&msg,NULL,0,0)>0){TranslateMessage(&msg);DispatchMessage(&msg);}
    silence();desk_close(&d);return 0;
}
