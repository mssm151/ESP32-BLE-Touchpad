"""Provision and update a FA401-C over Windows Bluetooth LE (Python 3.11+)."""

import argparse
import asyncio
from contextlib import asynccontextmanager
import hashlib
import json
from pathlib import Path
import re
import sys
import time
from uuid import UUID


DEFAULT_KEY_FILE = Path(__file__).resolve().parent.parent / ".credentials" / "fa401-ota.json"


def uuid(number, generation=0):
    return UUID(f"3fac{generation}00{number}-ae7e-4c66-8f23-1d084a015401")


def provision(port, path):
    import serial

    with serial.Serial(port=None, baudrate=115200, timeout=0.3) as uart:
        uart.port, uart.dtr, uart.rts = port, False, False
        uart.open()
        deadline = time.monotonic() + 12
        while time.monotonic() < deadline:
            uart.write(b"o")
            for _ in range(8):
                line = uart.readline()
                match = re.search(rb"FA401-OTA ([\da-fA-F:]{17}) (\w+) ([\da-fA-F]{32})", line)
                if match:
                    address, slot, key = (s.decode() for s in match.groups())
                    credentials = {"address": address.upper(), "key": key}
                    if path.exists() and json.loads(path.read_text()) != credentials:
                        raise ValueError("Key file belongs to another board or provisioning; use a new file")
                    path.parent.mkdir(parents=True, exist_ok=True)
                    path.write_text(json.dumps(credentials) + "\n", encoding="ascii")
                    print(f"{credentials['address']} running {slot}; credentials saved in {path}")
                    return
    raise RuntimeError("No OTA credential response from the wired firmware")


def application(path):
    image = path.read_bytes()
    if not (256 <= len(image) <= 0x140000 and image[0] == 0xE9
            and int.from_bytes(image[12:14], "little") == 9 and image[23] == 1
            and b"FA401-OTA %s %s %s trial-v2" in image):
        raise ValueError("Expected FA401-C ESP32-S3 application .ino.bin with OTA trial confirmation")
    if hashlib.sha256(image[:-32]).digest() != image[-32:]:
        raise ValueError("Application SHA-256 mismatch")
    return image


def checked(result, operation):
    if int(result.status) != 0:
        raise RuntimeError(f"{operation}: {result.status.name} (ATT {result.protocol_error})")
    return result


@asynccontextmanager
async def connect(address, pair):
    from winrt.windows.devices.bluetooth import BluetoothCacheMode, BluetoothLEDevice
    from winrt.windows.devices.enumeration import DevicePairingResultStatus

    uncached = BluetoothCacheMode.UNCACHED
    device = await BluetoothLEDevice.from_bluetooth_address_async(int(address.replace(":", ""), 16))
    if not device:
        raise RuntimeError("Windows has not discovered this device; pair FA401 Touchpad in Bluetooth settings")
    service = None
    try:
        pairing = device.device_information.pairing
        if pair and not pairing.is_paired:
            result = await pairing.pair_async()
            if result.status not in (DevicePairingResultStatus.PAIRED, DevicePairingResultStatus.ALREADY_PAIRED):
                raise RuntimeError(f"Pair FA401 Touchpad in Windows Bluetooth settings: {result.status.name}")
        # Windows can return SUCCESS with an empty list for a few seconds
        # after an existing paired HID device acquires a new GATT service.
        for attempt in range(8):
            found = checked(await device.get_gatt_services_async(uncached), "discover OTA")
            handles = {}
            supported = {uuid(1, generation): generation for generation in (0, 1, 2)}
            for candidate in sorted(found.services, key=lambda s: -supported.get(s.uuid, -1)):
                if candidate.uuid not in supported or service:
                    candidate.close()
                    continue
                generation = supported[candidate.uuid]
                try:
                    chars = checked(await candidate.get_characteristics_async(uncached), "discover characteristics")
                    by_uuid = {ch.uuid: ch for ch in chars.characteristics}
                    handles = {n: by_uuid[uuid(n, generation)] for n in (2, 3, 4)}
                    if uuid(5, generation) in by_uuid:
                        handles[5] = by_uuid[uuid(5, generation)]
                    # PnP may expose both generations during a schema migration.
                    # Verify the live status before retaining a cached service path.
                    await Link(handles, 23).state()
                    service = candidate
                except (OSError, KeyError, RuntimeError):
                    candidate.close()
            if service:
                break
            if attempt < 7:
                await asyncio.sleep(1)
        if not service:
            raise RuntimeError("OTA service absent on target")
        yield Link(handles, max(23, service.session.max_pdu_size))
    finally:
        if service:
            service.close()
        device.close()


class Link:
    def __init__(self, handles, mtu):
        self.handles, self.mtu = handles, mtu

    async def state(self, expected=None):
        from winrt.windows.devices.bluetooth import BluetoothCacheMode

        result = checked(await self.handles[4].read_value_async(BluetoothCacheMode.UNCACHED), "read OTA status")
        raw = bytes(result.value)
        if len(raw) != 40 or raw[0] not in (1, 2):
            raise RuntimeError("Unexpected OTA protocol/version")
        phase, offset = chr(raw[1]), int.from_bytes(raw[4:8], "little")
        if expected and phase != expected:
            raise RuntimeError(f"OTA state {phase}, error {chr(raw[2]) if raw[2] else '-'}, bytes {offset}")
        return phase, offset, raw[3], raw[8:]

    async def write(self, number, payload, response=True):
        from winrt.windows.devices.bluetooth.genericattributeprofile import GattWriteOption
        from winrt.windows.storage.streams import Buffer

        buf = Buffer(len(payload))
        buf.length = len(payload)
        memoryview(buf)[:] = payload
        option = GattWriteOption.WRITE_WITH_RESPONSE if response else GattWriteOption.WRITE_WITHOUT_RESPONSE
        checked(await self.handles[number].write_value_with_result_async(buf, option), "write OTA")


async def upload(link, image, key, response=False):
    _, _, old_slot, _ = await link.state()
    await link.write(2, b"S" + len(image).to_bytes(3, "little") + key)
    _, offset, _, _ = await link.state("W")
    if offset:
        raise RuntimeError("Transfer did not start at offset zero")
    started = time.monotonic()
    try:
        if response:
            chunk = min(link.mtu - 7, 240)
            print(f"MTU {link.mtu}, {len(image)} bytes, previous slot app{old_slot-16} (with response)", flush=True)
            progress = 0
            for i in range(0, len(image), chunk):
                block = image[i:i+chunk]
                await link.write(3, i.to_bytes(4, "little") + block, response=True)
                percent = (i + len(block)) * 100 // len(image)
                if percent >= progress + 10:
                    _, accepted, _, _ = await link.state("W")
                    if accepted != i + len(block):
                        raise RuntimeError(f"Device accepted only {accepted} bytes")
                    print(f"{percent}% ({time.monotonic()-started:.1f}s)", flush=True)
                    progress = percent
        else:
            chunk = min(link.mtu - 7, 508)
            window = 16384  # bytes sent per progress check; write-without-response pipelines
            print(f"MTU {link.mtu}, {len(image)} bytes, previous slot app{old_slot-16}", flush=True)
            pos = 0
            stalled = 0
            while pos < len(image):
                sent = pos
                end = min(pos + window, len(image))
                while sent < end:
                    block = image[sent:sent+chunk]
                    await link.write(3, sent.to_bytes(4, "little") + block, response=False)
                    sent += len(block)
                _, accepted, _, _ = await link.state("W")
                if accepted > sent:
                    raise RuntimeError(f"Device accepted {accepted} bytes after sending {sent}")
                if accepted <= pos:
                    stalled += 1
                    if stalled >= 8:
                        raise RuntimeError(f"Upload stalled at {accepted} bytes")
                    await asyncio.sleep(0.05)
                    continue
                stalled = 0
                pos = accepted
                percent = pos * 100 // len(image)
                print(f"{percent}% ({time.monotonic()-started:.1f}s)", flush=True)
        await link.write(2, b"V")
        _, count, _, digest = await link.state("V")
        if digest != image[-32:] or count != len(image):
            raise RuntimeError("On-device SHA-256 or image length mismatch")
    except BaseException:
        await link.write(2, b"A")
        raise
    await link.write(2, b"C")
    return old_slot


async def wireless(args):
    image = application(args.image) if args.command == "upload" else None
    credentials = json.loads(args.key_file.read_text())
    address = credentials["address"]
    async with connect(address, pair=image is not None) as link:
        if image is None:
            phase, count, slot, digest = await link.state()
            other = "fallback" if phase == "T" else "alternate"
            print(f"{address} phase={phase} slot=app{slot-16} {other}=app{(slot-16)^1} "
                  f"bytes={count} SHA256={digest.hex()} MTU={link.mtu}")
            if 5 in link.handles:
                from winrt.windows.devices.bluetooth import BluetoothCacheMode
                result = checked(await link.handles[5].read_value_async(BluetoothCacheMode.UNCACHED), "read diagnostics")
                print(bytes(result.value).decode("ascii"))
            return
        old_slot = await upload(link, image, bytes.fromhex(credentials["key"]),
                                response=getattr(args, "write_response", False))
    confirm_delay = getattr(args, "confirm_delay", 0.0)
    if confirm_delay > 0:
        print(f"Waiting {confirm_delay:g} s before trial verification connection", flush=True)
        await asyncio.sleep(confirm_delay)
    last = "no response"
    confirmation_sent = False
    deadline = time.monotonic() + 100
    while time.monotonic() < deadline:
        await asyncio.sleep(2)
        try:
            async with asyncio.timeout(10), connect(address, pair=False) as link:
                phase, _, slot, digest = await link.state()
                last = f"running app{slot-16}, phase={phase}, SHA256={digest.hex()}"
                if slot == old_slot or digest != image[-32:]:
                    continue
                if phase == "T":
                    confirmation_sent = True
                    await link.write(2, b"F" + bytes.fromhex(credentials["key"]))
                    phase, _, slot, digest = await link.state()
                if confirmation_sent and phase == "I" and slot != old_slot and digest == image[-32:]:
                    print(f"Reboot verified over BLE: app{slot-16}, trial confirmed, SHA256={digest.hex()}")
                    return
        except (OSError, RuntimeError, TimeoutError) as exc:
            last = str(exc)
    raise RuntimeError(f"Image committed; reboot unconfirmed: {last}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--key-file", type=Path, default=DEFAULT_KEY_FILE,
                        help=f"OTA credentials (default: {DEFAULT_KEY_FILE})")
    commands = parser.add_subparsers(dest="command", required=True)
    commands.add_parser("key").add_argument("port")
    commands.add_parser("status")
    upload_cmd = commands.add_parser("upload")
    upload_cmd.add_argument("image", type=Path)
    upload_cmd.add_argument("--confirm-delay", type=float, default=0.0, metavar="SECONDS")
    upload_cmd.add_argument("--write-response", action="store_true",
                            help="legacy paced mode for firmware without Write Without Response")
    args = parser.parse_args()
    if args.command == "key":
        provision(args.port, args.key_file)
    else:
        asyncio.run(wireless(args))


if __name__ == "__main__":
    try:
        main()
    except (OSError, RuntimeError, ValueError, KeyError) as exc:
        sys.exit(str(exc))
