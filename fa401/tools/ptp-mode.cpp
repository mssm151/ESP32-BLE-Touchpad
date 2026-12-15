// Read the configuration TLC through the Windows HID driver. An explicit
// "touch" or "mouse" argument issues the matching standard Input Mode SET.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <setupapi.h>
extern "C" {
#include <hidsdi.h>
}
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
int main(int argc,char **argv) {
    if (argc<2 || argc>4) return 2;
    int requested=-1;
    const bool sensitivity=argc>=3 && std::strcmp(argv[2],"gain")==0;
    if (sensitivity && argc==4) {
        char *end=nullptr;
        long value=std::strtol(argv[3],&end,10);
        if (*end || value<25 || value>250 || value%5) return 2;
        requested=int(value);
    } else if (!sensitivity && argc>=3) {
        if (argc!=3) return 2;
        if (std::strcmp(argv[2],"touch")==0) requested=3;
        else if (std::strcmp(argv[2],"mouse")==0) requested=0;
        else return 2;
    }
    std::string address;
    for(char c:std::string(argv[1])) {
        if(c==':' || c=='-') continue;
        if(!std::isxdigit(static_cast<unsigned char>(c))) return 2;
        address+=char(std::tolower(static_cast<unsigned char>(c)));
    }
    if(address.size()!=12) return 2;
    GUID guid; HidD_GetHidGuid(&guid);
    HDEVINFO list=SetupDiGetClassDevs(&guid,nullptr,nullptr,DIGCF_PRESENT|DIGCF_DEVICEINTERFACE);
    if(list==INVALID_HANDLE_VALUE) return 1;
    int result=3;
    for(DWORD i=0;;++i) {
        SP_DEVICE_INTERFACE_DATA interfaceData{}; interfaceData.cbSize=sizeof(interfaceData);
        if(!SetupDiEnumDeviceInterfaces(list,nullptr,&guid,i,&interfaceData)) break;
        DWORD needed=0;
        SetupDiGetDeviceInterfaceDetailA(list,&interfaceData,nullptr,0,&needed,nullptr);
        if(!needed) continue;
        std::vector<BYTE> storage(needed);
        auto *detail=reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_A*>(storage.data());
        detail->cbSize=sizeof(*detail);
        if(!SetupDiGetDeviceInterfaceDetailA(list,&interfaceData,detail,needed,nullptr,nullptr)) continue;
        std::string path=detail->DevicePath;
        std::transform(path.begin(),path.end(),path.begin(),[](unsigned char c){ return std::tolower(c); });
        if(path.find(address)==std::string::npos || path.find("00001812-")==std::string::npos) continue;
        DWORD access=sensitivity ? GENERIC_READ|(requested>=0 ? GENERIC_WRITE : 0) : 0;
        HANDLE h=CreateFileA(detail->DevicePath,access,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,0,nullptr);
        if(h==INVALID_HANDLE_VALUE) continue;
        PHIDP_PREPARSED_DATA data=nullptr; HIDP_CAPS caps{};
        if(HidD_GetPreparsedData(h,&data)) { HidP_GetCaps(data,&caps); HidD_FreePreparsedData(data); }
        const bool matched=sensitivity ? caps.UsagePage==0xff31 && caps.Usage==0x41 : caps.UsagePage==13 && caps.Usage==14;
        const unsigned valueIndex=1;
        if (matched && caps.FeatureReportByteLength<=valueIndex)
            std::fprintf(stderr,"Windows cached a shorter feature report (%u bytes)\n",unsigned(caps.FeatureReportByteLength));
        if(matched && caps.FeatureReportByteLength>valueIndex) {
            std::vector<BYTE> f(caps.FeatureReportByteLength); f[0]=sensitivity?9:3;
            if(requested>=0) {
                f[valueIndex]=BYTE(requested);
                if(!HidD_SetFeature(h,f.data(),ULONG(f.size()))) {
                    std::fprintf(stderr,"SetFeature: %lu\n",GetLastError());CloseHandle(h);result=1;break;
                }
            }
            f[valueIndex]=255;
            if(HidD_GetFeature(h,f.data(),ULONG(f.size()))) {
                int value=f[valueIndex];
                const bool valid=!sensitivity || (value>=25 && value<=250 && value%5==0);
                if (!valid) std::fprintf(stderr,"Device does not report a valid sensitivity: %d\n",value);
                if(sensitivity && valid) std::printf("gain=%d\n",value);
                if(!sensitivity) std::printf("Input Mode=%d (feature 3, length %u)\n",value,unsigned(f.size()));
                result=valid && (requested<0 || value==requested)?0:1;
            } else { std::fprintf(stderr,"GetFeature: %lu\n",GetLastError());result=1; }
            CloseHandle(h);break;
        }
        CloseHandle(h);
    }
    SetupDiDestroyDeviceInfoList(list);
    return result;
}
