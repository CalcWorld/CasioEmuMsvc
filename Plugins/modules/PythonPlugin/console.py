"""Private JSON Lines transport for one emulator interpreter."""
import json
import os
import queue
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


# The script may be sleeping or waiting on a host request when a synchronous
# CPU event arrives. Keep the callback and script reply channels independent.
jobs = queue.Queue()
events = queue.Queue()
replies = [queue.Queue(), queue.Queue()]
callbacks = {}
filters = {}


def dispatch():
    while True:
        packet = receive()
        if "event" in packet:
            events.put(packet)
        elif "source" in packet:
            jobs.put(packet)
        else:
            replies[packet["channel"]].put(packet)


def request(method, args=None):
    thread = threading.current_thread()
    if thread not in (threading.main_thread(), event_thread):
        raise RuntimeError("Use emulator on the script or callback thread")
    channel = int(thread is event_thread)
    send(method=method, args=args, channel=channel)
    reply = replies[channel].get()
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
    if type(value) is not int or not 0 <= value < limit:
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


SIGNATURES = {
    "instruction": "pc_before, pc_after",
    "call": "pc, lr",
    "return": "pc, lr",
    "memory_read": "offset, value",
    "memory_write": "offset, value",
    "brk": "index",
    "interrupt": "index",
    "reset": "",
}


def setter(name):
    def register(callback, *, pc=None, start=None, end=None):
        spec = name
        if pc is not None:
            if name != "instruction" or start is not None or end is not None:
                raise ValueError("pc requires an instruction hook without a range")
            start = bounded(pc, 1 << 24)
            end = start + 1
        if start is not None or end is not None:
            if name not in ("instruction", "memory_read", "memory_write"):
                raise ValueError("Range requires an instruction or memory hook")
            start = bounded(start, 1 << 24)
            end = bounded(end, (1 << 24) + 1)
            if end <= start:
                raise ValueError("Expected start < end")
            spec = dict(name=name, start=start, end=end)
        if callback is not None and not callable(callback):
            raise TypeError("Expected callable or None")
        if callback is None:
            callbacks.pop(name, None)
            filters.pop(name, None)
        else:
            callbacks[name] = callback
            filters[name] = spec
        request("hooks", list(filters.values()))
    register.__name__ = "set_" + name + "_callback"
    register.__doc__ = f"Register cb({SIGNATURES[name]}) or pass None to unsubscribe."
    return register


for name in SIGNATURES:
    setattr(emu, "set_" + name + "_callback", setter(name))


def response(name, result):
    if result is None or name in ("call", "return", "reset"):
        return {}
    key = "should_break" if name == "instruction" else "handled"
    field = result.get if isinstance(result, dict) else lambda k: getattr(result, k, None)
    flag = result if isinstance(result, bool) else field(key)
    reply = {key: flag is True}
    if name == "memory_read" and reply[key] and field("value") is not None:
        reply["value"] = bounded(field("value"), 256)
    return reply


def handle_events():
    while True:
        packet = events.get()
        name = packet["event"]
        callback = callbacks.get(name)
        answer = {}
        if callback is not None:
            try:
                answer = response(name, callback(*packet["args"]))
            except BaseException:
                traceback.print_exc()
                # Avoid flooding the console on every instruction after a failure.
                if callbacks.get(name) is callback:
                    setter(name)(None)
        send(answer=answer)


def show_help():
    import inspect
    print("import emulator as emu")
    for name in sorted(vars(emu)):
        if not name.startswith("_"):
            fn = getattr(emu, name)
            print(f"emu.{name}{inspect.signature(fn)}", fn.__doc__ or "")
    print("Instruction: pc=address. Memory or instruction: start=first, end=exclusive.")
    print("Return True or {'should_break': True} to pause after an instruction.")
    print("Return {'handled': True} to intercept memory, BRK or IRQ events.")
    print("For reads include 'value' (0..255). clear clears output.")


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
scope = {"__name__": "__main__", "emulator": emu, "emu": emu}
event_thread = threading.Thread(target=handle_events, daemon=True)
event_thread.start()
threading.Thread(target=dispatch, daemon=True).start()
while True:
    job = jobs.get()
    try:
        if job["mode"] == "single" and job["source"] == "help":
            show_help()
        else:
            exec(compile(job["source"], "<console>", job["mode"]), scope)
    except BaseException:
        traceback.print_exc()
        send(done=True, failed=True)
    else:
        send(done=True)
