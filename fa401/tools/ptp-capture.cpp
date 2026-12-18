// Observe the requested FA401 only. Store contact frames and summarize its mouse and gesture keys.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
extern "C" {
#include <hidsdi.h>
}
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <vector>

using Clock=std::chrono::steady_clock;
static Clock::time_point began;
static std::string address;
static std::unordered_map<HANDLE,bool> devices;
static FILE *record;
static unsigned reports=0, starts=0, errors=0, maxContacts=0, secondaryDown=0;
static unsigned moves=0, rightDown=0, rightUp=0, scrolls=0, taskView=0, showDesktop=0;
static bool winDown=false;
static bool right=false;
static HANDLE diagnostic=INVALID_HANDLE_VALUE;
static USHORT featureBytes=0;
static void lease() {
    if (diagnostic!=INVALID_HANDLE_VALUE && featureBytes>=2) {
        std::vector<BYTE> request(featureBytes);
        request[0]=9;
        HidD_GetFeature(diagnostic,request.data(),featureBytes);
    }
}

static bool target(HANDLE handle) {
    auto cached=devices.find(handle);
    if (cached!=devices.end()) return cached->second;
    UINT size=0;
    if (GetRawInputDeviceInfoA(handle,RIDI_DEVICENAME,nullptr,&size)==UINT(-1) || !size) return false;
    std::vector<char> name(size+1);
    if (GetRawInputDeviceInfoA(handle,RIDI_DEVICENAME,name.data(),&size)==UINT(-1)) return false;
    std::string path=name.data();
    std::transform(path.begin(),path.end(),path.begin(),[](unsigned char c){return std::tolower(c);});
    const bool found=path.find("00001812-")!=std::string::npos && path.find(address)!=std::string::npos;
    devices[handle]=found;
    if (found) {
        RID_DEVICE_INFO info{};info.cbSize=sizeof(info);UINT length=sizeof(info);
        if (GetRawInputDeviceInfoA(handle,RIDI_DEVICEINFO,&info,&length)!=UINT(-1) &&
            info.dwType==RIM_TYPEHID && info.hid.usUsagePage==0xff31 && info.hid.usUsage==0x41 &&
            diagnostic==INVALID_HANDLE_VALUE) {
            diagnostic=CreateFileA(name.data(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr);
            PHIDP_PREPARSED_DATA data=nullptr;
            if (diagnostic!=INVALID_HANDLE_VALUE && HidD_GetPreparsedData(diagnostic,&data)) {
                HIDP_CAPS caps{};
                if (HidP_GetCaps(data,&caps)==HIDP_STATUS_SUCCESS) featureBytes=caps.FeatureReportByteLength;
                HidD_FreePreparsedData(data);
            }
            lease();
        }
        std::printf("HID %s\n",name.data()); std::fflush(stdout);
    }
    return found;
}
static LRESULT CALLBACK receive(HWND window,UINT message,WPARAM w,LPARAM l) {
    if (message==WM_TIMER && record) { std::fflush(record);lease(); }
    if (message==WM_INPUT_DEVICE_CHANGE) devices.erase(reinterpret_cast<HANDLE>(l));
    if (message==WM_INPUT) {
        UINT bytes=0;
        auto handle=reinterpret_cast<HRAWINPUT>(l);
        if (GetRawInputData(handle,RID_INPUT,nullptr,&bytes,sizeof(RAWINPUTHEADER))!=0) { ++errors; return 0; }
        std::vector<BYTE> storage(bytes);
        if (GetRawInputData(handle,RID_INPUT,storage.data(),&bytes,sizeof(RAWINPUTHEADER))==UINT(-1)) { ++errors; return 0; }
        auto *input=reinterpret_cast<const RAWINPUT*>(storage.data());
        if (!target(input->header.hDevice)) return DefWindowProc(window,message,w,l);
        if (input->header.dwType==RIM_TYPEMOUSE) {
            const auto &mouse=input->data.mouse;
            moves+=mouse.lLastX!=0 || mouse.lLastY!=0;
            rightDown+=(mouse.usButtonFlags&RI_MOUSE_RIGHT_BUTTON_DOWN)!=0;
            rightUp+=(mouse.usButtonFlags&RI_MOUSE_RIGHT_BUTTON_UP)!=0;
            scrolls+=(mouse.usButtonFlags&(RI_MOUSE_WHEEL|RI_MOUSE_HWHEEL))!=0;
        } else if (input->header.dwType==RIM_TYPEKEYBOARD) {
            const auto &key=input->data.keyboard;
            const bool down=(key.Flags&RI_KEY_BREAK)==0;
            if (key.VKey==VK_LWIN || key.VKey==VK_RWIN) winDown=down;
            if (down && winDown && key.VKey==VK_TAB) ++taskView;
            if (down && winDown && key.VKey=='D') ++showDesktop;
        } else if (input->header.dwType==RIM_TYPEHID) {
            auto &hid=input->data.hid;
            double ms=std::chrono::duration<double,std::milli>(Clock::now()-began).count();
            for (DWORD i=0;i<hid.dwCount;++i) {
                const BYTE *p=hid.bRawData+i*hid.dwSizeHid;
                // Current 5-contact PTP: ID 5 + 49 bytes (scan time 46..47, count 48, button 49).
                // Legacy 2-contact layout: ID 4/10, 20 bytes (scan time 16..17, count 18, buttons 19).
                const bool ptp5=hid.dwSizeHid>=50 && p[0]==5;
                const bool legacy=hid.dwSizeHid>=20 && (p[0]==4 || p[0]==10);
                const unsigned at=ptp5 ? 46 : 16, size=ptp5 ? 50 : 20;
                if ((!ptp5 && !legacy) || p[at+2]>5) { ++errors; continue; }
                ++reports; starts+=p[at+2]!=0; maxContacts=std::max(maxContacts,unsigned(p[at+2]));
                bool next=(p[at+3]&2)!=0; secondaryDown+=next && !right; right=next;
                std::fprintf(record,"%.3f,%u,%u,%u,",ms,p[at]+256*p[at+1],p[at+2],p[at+3]);
                for (unsigned j=0;j<size;++j) std::fprintf(record,"%02X",p[j]);
                std::fputc('\n',record);
            }
        }
    }
    return DefWindowProc(window,message,w,l);
}
int main(int argc,char **argv) {
    if (argc!=4) { std::fprintf(stderr,"usage: ptp-capture MAC seconds new.csv\n");return 2; }
    for (char c:std::string(argv[1])) {
        if (c==':' || c=='-') continue;
        if (!std::isxdigit(static_cast<unsigned char>(c))) return 2;
        address+=char(std::tolower(static_cast<unsigned char>(c)));
    }
    const int seconds=std::atoi(argv[2]);
    if (address.size()!=12 || seconds<1 || seconds>600) return 2;
    WNDCLASSA cls{};cls.lpfnWndProc=receive;cls.hInstance=GetModuleHandle(nullptr);cls.lpszClassName="FA401PtpCapture";
    if (!RegisterClassA(&cls)) return 1;
    HWND window=CreateWindowExA(0,cls.lpszClassName,"",0,0,0,0,0,HWND_MESSAGE,nullptr,cls.hInstance,nullptr);
    RAWINPUTDEVICE devicesToWatch[]={{0x0d,5,RIDEV_INPUTSINK|RIDEV_DEVNOTIFY,window},
        {0xff31,0x41,RIDEV_INPUTSINK|RIDEV_DEVNOTIFY,window},
        {1,2,RIDEV_INPUTSINK|RIDEV_DEVNOTIFY,window},{1,6,RIDEV_INPUTSINK|RIDEV_DEVNOTIFY,window}};
    if (!window || !RegisterRawInputDevices(devicesToWatch,4,sizeof(RAWINPUTDEVICE))) return 1;
    UINT length=0;
    GetRawInputDeviceList(nullptr,&length,sizeof(RAWINPUTDEVICELIST));
    std::vector<RAWINPUTDEVICELIST> available(length);
    UINT count=GetRawInputDeviceList(available.data(),&length,sizeof(RAWINPUTDEVICELIST));
    if (count!=UINT(-1)) for (UINT i=0;i<count;++i)
        if (available[i].dwType==RIM_TYPEHID) target(available[i].hDevice);
    const int fd=_open(argv[3],_O_CREAT|_O_EXCL|_O_WRONLY|_O_BINARY,_S_IREAD|_S_IWRITE);
    if (fd<0 || !(record=_fdopen(fd,"wb"))) { std::perror("new CSV");return 1; }
    std::fprintf(record,"host_ms,panel_scan_time,contact_count,button_bits,report_hex\n");
    began=Clock::now();
    std::puts("READY");std::fflush(stdout);
    SetTimer(window,1,1000,nullptr);
    MSG msg{};
    while (Clock::now()-began<std::chrono::seconds(seconds) && GetMessage(&msg,nullptr,0,0)>0) {
        TranslateMessage(&msg);DispatchMessage(&msg);
    }
    std::fclose(record);
    if (diagnostic!=INVALID_HANDLE_VALUE) CloseHandle(diagnostic);
    std::printf("packets=%u nonempty_scans=%u max_contacts=%u secondary_down=%u errors=%u\n",reports,starts,maxContacts,secondaryDown,errors);
    std::printf("mouse_moves=%u right_down=%u right_up=%u scroll=%u win_tab=%u win_d=%u\n",
                moves,rightDown,rightUp,scrolls,taskView,showDesktop);
    return reports ? 0 : 3;
}
