// Inspect the native USB Precision Touchpad exposed by the FA401 firmware.
// Prints each HID collection's caps and reads the PTP feature reports through
// the Windows HID driver (this is exactly what the PTP stack uses).
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <setupapi.h>
extern "C" {
#include <hidsdi.h>
}
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static std::string lower(std::string s) {
    for (char &c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

static bool getFeature(HANDLE h, uint8_t id, std::vector<uint8_t> &buf) {
    buf.assign(buf.size(), 0);
    buf[0] = id;
    if (!HidD_GetFeature(h, buf.data(), ULONG(buf.size()))) {
        std::printf("  GetFeature(%u): error %lu\n", unsigned(id), GetLastError());
        return false;
    }
    return true;
}

int main(int argc, char **argv) {
    const char *needle = argc > 1 ? argv[1] : "vid_303a&pid_1001";
    GUID guid;
    HidD_GetHidGuid(&guid);
    HDEVINFO list = SetupDiGetClassDevs(&guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (list == INVALID_HANDLE_VALUE) return 1;

    for (DWORD i = 0;; ++i) {
        SP_DEVICE_INTERFACE_DATA itf{};
        itf.cbSize = sizeof(itf);
        if (!SetupDiEnumDeviceInterfaces(list, nullptr, &guid, i, &itf)) break;
        DWORD needed = 0;
        SetupDiGetDeviceInterfaceDetailA(list, &itf, nullptr, 0, &needed, nullptr);
        if (!needed) continue;
        std::vector<BYTE> storage(needed);
        auto *detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_A *>(storage.data());
        detail->cbSize = sizeof(*detail);
        if (!SetupDiGetDeviceInterfaceDetailA(list, &itf, detail, needed, nullptr, nullptr)) continue;
        if (lower(detail->DevicePath).find(needle) == std::string::npos) continue;

        HANDLE h = CreateFileA(detail->DevicePath, GENERIC_READ,
                               FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            h = CreateFileA(detail->DevicePath, 0, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            nullptr, OPEN_EXISTING, 0, nullptr);
        }
        if (h == INVALID_HANDLE_VALUE) {
            std::printf("%s\n  open failed: %lu\n", detail->DevicePath, GetLastError());
            continue;
        }
        PHIDP_PREPARSED_DATA prep = nullptr;
        HIDP_CAPS caps{};
        if (HidD_GetPreparsedData(h, &prep)) {
            HidP_GetCaps(prep, &caps);
        }
        std::printf("%s\n  UsagePage=0x%04X Usage=0x%04X Input=%u Feature=%u\n",
                    detail->DevicePath, caps.UsagePage, caps.Usage,
                    caps.InputReportByteLength, caps.FeatureReportByteLength);

        if (prep && caps.UsagePage == 0x01 && caps.Usage == 0x02) {
            USHORT count = caps.NumberInputValueCaps;
            std::vector<HIDP_VALUE_CAPS> values(count);
            if (count && HidP_GetValueCaps(HidP_Input, values.data(), &count, prep) == HIDP_STATUS_SUCCESS) {
                for (USHORT n = 0; n < count; ++n) {
                    const HIDP_VALUE_CAPS &v = values[n];
                    std::printf("  mouse in id=%u usage=%04X:%04X size=%u count=%u logical=%ld..%ld abs=%u null=%u\n",
                                v.ReportID, v.UsagePage, v.NotRange.Usage, v.BitSize, v.ReportCount,
                                v.LogicalMin, v.LogicalMax, v.IsAbsolute, v.HasNull);
                }
            }
        }

        if (prep && caps.UsagePage == 0x0D && caps.Usage == 0x05) {
            USHORT count = caps.NumberInputValueCaps;
            std::vector<HIDP_VALUE_CAPS> values(count);
            if (count && HidP_GetValueCaps(HidP_Input, values.data(), &count, prep) == HIDP_STATUS_SUCCESS) {
                std::vector<unsigned> bits(256, 0);
                for (USHORT n = 0; n < count; ++n) {
                    const HIDP_VALUE_CAPS &v = values[n];
                    const unsigned bit = bits[v.ReportID & 0xFF];
                    std::printf("  in id=%u usage=%04X:%04X bit=%u size=%u count=%u logical=%ld..%ld physical=%ld..%ld\n",
                                v.ReportID, v.UsagePage, v.NotRange.Usage, bit, v.BitSize, v.ReportCount,
                                v.LogicalMin, v.LogicalMax, v.PhysicalMin, v.PhysicalMax);
                    bits[v.ReportID & 0xFF] += v.BitSize * v.ReportCount;
                }
            } else {
                std::printf("  HidP_GetValueCaps failed\n");
            }
        }

        if (caps.UsagePage == 0x0D && caps.Usage == 0x0E) {
            std::vector<uint8_t> f(caps.FeatureReportByteLength ? caps.FeatureReportByteLength : 2);
            if (getFeature(h, 4, f)) std::printf("  Input Mode = %u\n", f[1]);
            if (getFeature(h, 6, f)) std::printf("  Function Switch = 0x%02X\n", f[1]);
        } else if (caps.UsagePage == 0x0D && caps.Usage == 0x05) {
            std::vector<uint8_t> f(caps.FeatureReportByteLength ? caps.FeatureReportByteLength : 3);
            if (getFeature(h, 7, f)) {
                std::printf("  Contact Count Maximum = %u, Pad Type = %u\n", f[1] & 0x0F, f[2] & 0x0F);
            }
            if (getFeature(h, 8, f)) {
                std::printf("  PTPHQA first 8 bytes:");
                for (int n = 1; n <= 8 && n < int(f.size()); ++n) std::printf(" %02X", f[n]);
                std::printf("\n");
            }
        }
        if (prep) HidD_FreePreparsedData(prep);
        CloseHandle(h);
    }
    SetupDiDestroyDeviceInfoList(list);
    return 0;
}
