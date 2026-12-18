"""Sample Windows' view of FA401 without opening the COM port or the OTA service."""
import argparse
import asyncio
import csv
import ctypes as ct
from ctypes import wintypes as wt
from datetime import datetime
from pathlib import Path
from time import monotonic
import winreg

from winrt.windows.devices.bluetooth import BluetoothLEDevice, BluetoothConnectionStatus


class RawDevice(ct.Structure):
    _fields_ = [("handle", wt.HANDLE), ("kind", wt.DWORD)]


class RawTouch:
    """Check whether Windows exposes the selected HOGP Col01 to Raw Input."""
    def __init__(self, addr):
        self.suffix = f"_{addr:012x}&col01#"
        user = ct.WinDLL("user32", use_last_error=True)
        self.devices = user.GetRawInputDeviceList
        self.devices.argtypes = [ct.POINTER(RawDevice), ct.POINTER(wt.UINT), wt.UINT]
        self.devices.restype = ct.c_int
        self.info = user.GetRawInputDeviceInfoW
        self.info.argtypes = [wt.HANDLE, wt.UINT, wt.LPVOID, ct.POINTER(wt.UINT)]
        self.info.restype = ct.c_int

    def present(self):
        # Device count and handles may change during enumeration. Retry,
        # then flag uncertainty (-1) instead of reporting a false absence.
        for _ in range(2):
            n = wt.UINT()
            if self.devices(None, ct.byref(n), ct.sizeof(RawDevice)) < 0:
                continue
            devices = (RawDevice * n.value)()
            count = self.devices(devices, ct.byref(n), ct.sizeof(RawDevice))
            if count < 0:
                continue
            name = ct.create_unicode_buffer(2048)
            failed = False
            for item in devices[:count]:
                if item.kind != 2:  # RIM_TYPEHID
                    continue
                size = wt.UINT(len(name))
                if self.info(item.handle, 0x20000007, name, ct.byref(size)) <= 0:
                    failed = True
                    continue
                path = name.value.lower()
                if "{00001812-" in path and self.suffix in path:
                    return 1
            if not failed:
                return 0
        return -1


def port_present(port):
    try:
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"HARDWARE\DEVICEMAP\SERIALCOMM") as key:
            return any(winreg.EnumValue(key, i)[1].upper() == port
                       for i in range(winreg.QueryInfoKey(key)[1]))
    except FileNotFoundError:
        return False


async def watch(args):
    addr = int(args.address.replace(":", ""), 16)
    raw = RawTouch(addr) if args.raw else None
    device = await BluetoothLEDevice.from_bluetooth_address_async(addr)
    if device is None:
        raise RuntimeError("FA401 is not known to Windows")
    try:
        with args.csv.open("x", newline="", encoding="utf-8") as stream:
            out = csv.writer(stream)
            out.writerow(["local_time", "elapsed_s", "ble_online", "port_present"]
                         + (["raw_col01"] if raw else []))
            start = monotonic()
            last = None
            while monotonic() - start < args.seconds:
                state = (int(device.connection_status == BluetoothConnectionStatus.CONNECTED),
                         int(port_present(args.port.upper())))
                if raw:
                    state += (raw.present(),)
                row = [datetime.now().isoformat(timespec="milliseconds"),
                       round(monotonic() - start, 3), *state]
                out.writerow(row)
                stream.flush()
                if state != last:
                    print(*row, flush=True)
                    last = state
                await asyncio.sleep(0.1)
    finally:
        device.close()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("address")
    parser.add_argument("port")
    parser.add_argument("seconds", type=int)
    parser.add_argument("csv", type=Path)
    parser.add_argument("--raw", action="store_true", help="Also enumerate FA401 Raw Input Col01")
    asyncio.run(watch(parser.parse_args()))
