"""Private JSON Lines transport for one emulator interpreter."""
import json
import os
import sys
import threading
import time
import traceback
import types

reader, writer = sys.stdin, sys.stdout
lock = threading.RLock()


def send(**packet):
    with lock:
        writer.write(json.dumps(packet) + "\n")
        writer.flush()


def receive():
    line = reader.readline()
    if not line:
        os._exit(0)
    return json.loads(line)


def request(method, args=None):
    if threading.current_thread() is not threading.main_thread():
        raise RuntimeError("Use emulator on the script thread")
    send(method=method, args=args)
    reply = receive()
    if "error" in reply:
        raise ValueError(reply["error"])
    return reply["result"]


class Output:
    encoding = "utf-8"

    def write(self, text):
        for i in range(0, len(text), 2048):
            send(output=text[i:i + 2048])
        return len(text)

    def flush(self):
        pass

    def isatty(self):
        return False


def read_register(name):
    for reg, value, mask in request("cpu")["registers"]:
        if reg.upper() == name.upper():
            return value
    raise ValueError("Unknown register: " + name)


def bounded(value, limit):
    if not isinstance(value, int) or not 0 <= value < limit:
        raise ValueError("Expected integer in range 0.." + str(limit - 1))
    return value


def read_memory(address):
    return request("memory", dict(address=bounded(address, 1 << 20)))


def write_memory(address, value):
    request("memory", dict(address=bounded(address, 1 << 20), value=bounded(value, 256)))


emu = sys.modules["emulator"] = types.ModuleType("emulator")
emu.read_register = read_register
emu.read_memory = read_memory
emu.write_memory = write_memory
emu.pause = lambda: request("pause", True)
emu.resume = lambda: request("pause", False)
emu.is_paused = lambda: request("cpu")["paused"]
emu.raise_interrupt = lambda index: request("irq", bounded(index, 256))
emu.get_battery_voltage = lambda: request("hardware")["battery_voltage"]
emu.get_solar_voltage = lambda: request("hardware")["solar_voltage"]
emu.key_press = lambda ki, ko: request("key", dict(ki=ki, ko=ko, down=True))
emu.key_release = lambda ki, ko: request("key", dict(ki=ki, ko=ko, down=False))
emu.key_press_code = lambda code: request("key", dict(code=code, down=True))
emu.key_release_code = lambda code: request("key", dict(code=code, down=False))
emu.key_release_all = lambda: request("release")


def watch_parent(pid):
    if os.name == "nt":
        import ctypes
        kernel = ctypes.windll.kernel32
        kernel.OpenProcess.restype = ctypes.c_void_p
        handle = kernel.OpenProcess(0x100000, False, pid)
        if handle:
            kernel.WaitForSingleObject(ctypes.c_void_p(handle), -1)
        os._exit(0)
    while os.getppid() == pid:
        time.sleep(1)
    os._exit(0)


threading.Thread(target=watch_parent, args=(os.getppid(),), daemon=True).start()
sys.stdout = sys.stderr = Output()
sys.stdin = None
scope = {"__name__": "__main__", "emulator": emu}
while True:
    job = receive()
    try:
        exec(compile(job["source"], "<console>", job["mode"]), scope)
    except BaseException:
        traceback.print_exc()
        send(done=True, failed=True)
    else:
        send(done=True)
