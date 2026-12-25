"""Exercise a real spdlog process/worker lifecycle without SDL or ROMs.

Compile diagnostic_log_probe.cpp + src/Platform/Diagnostics.cpp with C++20,
-I src, -I third_party/spdlog/include, -pthread (Linux/macOS), optionally
-DNDEBUG for Release. Pass the resulting executable here.
"""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile
import sys
import time


class Process:
    def __init__(self, exe, cwd, *args, env=None, prepare=None):
        self.process = subprocess.Popen([str(exe), *map(str, args)], cwd=cwd, env=env, stdin=subprocess.PIPE,
                                        stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                                        text=True, encoding="utf-8")
        if prepare is not None:
            assert self.process.stdout.readline().strip()=="WAIT"
            try:prepare(self.process.pid)
            except BaseException:
                self.process.kill();self.process.wait();raise
            self.process.stdin.write("go\n");self.process.stdin.flush()
        start = self.process.stdout.readline().rstrip("\n")
        assert start.startswith("SESSION "), start
        raw = start.removeprefix("SESSION ")
        self.directory = Path(raw) if raw else None

    def command(self, command, expected="OK"):
        self.process.stdin.write(command + "\n")
        self.process.stdin.flush()
        assert self.process.stdout.readline().strip() == expected, command

    def stop(self):
        if self.process.poll() is None:
            self.process.stdin.write("stop\n")
            self.process.stdin.flush()
            assert self.process.wait(10) == 0

    def kill(self):
        self.process.kill()
        self.process.wait(10)


def sessions(root):
    return set((root / "logs").glob("session-*"))


def worker_groups(directory):
    return set(directory.glob("worker-*.active"))


def verify(exe, debug):
    with tempfile.TemporaryDirectory(prefix="casioemu-log-test-") as temporary:
        root = Path(temporary)
        app = root / "app with spaces"
        app.mkdir()
        running = []
        fallback = root / "user data"
        fallback.mkdir()
        env = {**os.environ,"HOME":str(fallback),"XDG_STATE_HOME":str(fallback),"LOCALAPPDATA":str(fallback)}
        def start(*args, cwd=app, environment=env, prepare=None):
            p = Process(exe, cwd, *args, env=environment,prepare=prepare)
            running.append(p)
            return p
        try:
            first = start("desktop")
            first.command("mark CURRENT_HOST_MARKER")
            first.command("debug")
            other = start("desktop")
            other.command("mark OTHER_ACTIVE_HOST_MARKER")
            assert first.directory != other.directory
            assert first.directory.is_absolute()
            # A live worker prevents retention from removing its whole session.
            active = start("worker", first.directory, 101)
            active.command("mark ACTIVE_WORKER_MARKER")
            for i in range(5):
                worker = start("worker", first.directory, 200 + i)
                worker.command("mark EXITED_WORKER_" + str(i))
                worker.stop()
            groups = worker_groups(first.directory)
            assert len(groups) == 4, groups
            assert any("worker-101-" in p.name for p in groups)
            assert not any("worker-200-" in p.name or "worker-201-" in p.name for p in groups)
            for i in range(5):
                host = start("desktop")
                host.command("mark COMPLETED_HOST_" + str(i))
                host.stop()
            assert len(sessions(app)) == 5, sessions(app)  # two live + three completed
            assert first.directory in sessions(app) and other.directory in sessions(app)

            # Public diagnostics do not accept paths; only managed records,
            # not unrelated files or even a symlink/hardlink with a log name.
            secret = root / "secret.txt"
            secret.write_text("PRIVATE_SENTINEL_DO_NOT_EXPORT\n")
            (first.directory / "config.json").write_text("PRIVATE_CONFIG_SENTINEL")
            for n, linker in ((999, os.symlink), (998, os.link)):
                stem = f"worker-{n}-100"
                (first.directory / (stem + ".lck")).touch()
                (first.directory / (stem + ".active")).touch()
                try:
                    linker(secret, first.directory / (stem + ".log"))
                except OSError:  # e.g. Windows without symlink privilege
                    pass
            saved = root / "small-export.txt"
            first.command("export " + str(saved))
            text = saved.read_text()
            assert "Version:" in text and "CURRENT_HOST_MARKER" in text
            assert "ACTIVE_WORKER_MARKER" in text
            assert "OTHER_ACTIVE_HOST_MARKER" not in text
            assert "PRIVATE_SENTINEL" not in text and "PRIVATE_CONFIG_SENTINEL" not in text
            for i in (2, 3, 4):
                assert f"COMPLETED_HOST_{i}" in text and f"EXITED_WORKER_{i}" in text
            assert ("DEBUG_MARKER" in text) == debug
            # The host log rolls over at 5 MiB; there are exactly three histories.
            first.command("write 14000")
            logs = sorted(first.directory.glob("host*.log"))
            assert len(logs) == 4, logs
            assert all(p.stat().st_size<=5*1024*1024 for p in logs)
            large = root / "large-export.txt"
            first.command("parallel " + str(large))
            assert 1 < large.stat().st_size <= 8*1024*1024
            body = large.read_text()
            assert "Some diagnostic records were omitted" in body
            # All captured records are complete, with the normal app marker.
            for line in body.splitlines():
                if "[casioemu]" in line:
                    assert line.count("[casioemu]") == 1 and len(line)<4096
            # No stale in-flight snapshot files on normal success.
            assert not list(first.directory.glob(".export-*"))
            if sys.platform.startswith("linux"):
                first.command("hold")
                assert list(first.directory.glob(".export-*"))
                # Real posix_spawn while the host log and snapshot are both
                # open. Neither application file may survive child exec.
                first.command("child-fds")
                first.command("release")
                assert not list(first.directory.glob(".export-*"))

            # Headless defaults to terminal-only host output.
            terminal = start("headless")
            assert terminal.directory and not (terminal.directory / "host.log").exists()
            terminal.stop()
            optin = start("headless-file")
            assert (optin.directory / "host.log").exists()
            optin.stop()
            # Even if a parent dies, its active worker still holds the session.
            first.kill()
            for i in range(4):
                p = start("desktop")
                p.stop()
            assert first.directory.exists()
            active.stop()
            other.stop()
            assert len(sessions(app)) == 3
            # The primary working-directory logs path may be unwritable;
            # an absolute platform user-data directory is the safe fallback.
            bad = root / "bad"
            bad.mkdir()
            (bad / "logs").write_text("not a directory")
            recovered = start("desktop",cwd=bad)
            assert recovered.directory and fallback in recovered.directory.parents
            recovered.command("mark FALLBACK_MARKER")
            child=start("worker",recovered.directory,300,cwd=bad)
            child.command("mark FALLBACK_WORKER_MARKER")
            exported=root/"fallback-export.txt"
            recovered.command("export "+str(exported))
            assert "FALLBACK_MARKER" in exported.read_text() and "FALLBACK_WORKER_MARKER" in exported.read_text()
            child.stop()
            recovered.stop()
            # If both paths are unavailable, emulation must still start.
            invalid=root/"not-a-user-directory"
            invalid.write_text("not a directory")
            no_fallback={**env,"HOME":str(invalid),"XDG_STATE_HOME":str(invalid),"LOCALAPPDATA":str(invalid)}
            degraded = start("desktop",cwd=bad,environment=no_fallback)
            assert degraded.directory is None
            degraded.command("export " + str(root / "must-not-exist.txt"),"UNAVAILABLE")
            degraded.stop()
            assert not (root / "must-not-exist.txt").exists()

            # Deterministic existing-name collisions: predict the actual PID
            # only after the fixture has created the waiting worker process.
            secure_root=root/"secure";secure_root.mkdir()
            secure=start("desktop",cwd=secure_root)
            sentinel=root/"outside-sentinel.txt"
            sentinel.write_text("SYNTHETIC_DO_NOT_MODIFY\n")
            original=sentinel.read_bytes()
            for i,kind in enumerate(("symlink","hardlink","dangling-history","ordinary-history")):
                instance=400+i
                collision=[]
                def place(pid):
                    base=secure.directory/f"worker-{instance}-{pid}"
                    path=Path(str(base)+(".1.log" if kind.endswith("history") else ".log"))
                    collision.append(path)
                    try:
                        if kind=="symlink":os.symlink(sentinel,path)
                        elif kind=="hardlink":os.link(sentinel,path)
                        elif kind=="dangling-history":os.symlink(root/"not-created",path)
                        else:path.write_bytes(b"existing synthetic history")
                    except OSError:
                        if os.name!="nt":raise
                        collision.clear() # Windows symlinks can require privilege.
                child=start("worker-wait",secure.directory,instance,cwd=secure_root,prepare=place)
                child.command("mark RESERVED_WRITER_MARKER")
                assert sentinel.read_bytes()==original
                if collision:
                    assert (secure.directory/f"worker-{instance}-{child.process.pid}-1.log").is_file()
                    if kind=="ordinary-history":assert collision[0].read_bytes()==b"existing synthetic history"
                    if kind=="dangling-history":assert collision[0].is_symlink() and not (root/"not-created").exists()
                child.stop()

            # A newly introduced linked rotation path must neither be
            # truncated nor receive an append as the current log rolls.
            for kind in ("symlink","hardlink"):
                victim=start("desktop",cwd=secure_root)
                path=victim.directory/"host.1.log"
                try:
                    (os.symlink if kind=="symlink" else os.link)(sentinel,path)
                except OSError:
                    if os.name!="nt":raise
                    victim.stop();continue
                victim.command("write 3000")
                assert sentinel.read_bytes()==original and path.exists()
                assert (victim.directory/"host.log").stat().st_size<=5*1024*1024
                victim.command("mark PROCESS_STILL_RUNNING")
                victim.stop()
            secure.stop()

            # The oldest-started, most recently crashed process must not
            # be pruned before earlier normally completed processes.
            crash_root=root/"crash-order";crash_root.mkdir()
            old=start("desktop",cwd=crash_root)
            for i in range(3):
                completed=start("desktop",cwd=crash_root);completed.stop()
            old.kill()
            current=start("desktop",cwd=crash_root)
            assert old.directory.exists() and (old.directory/".completed").exists()
            assert len(sessions(crash_root))==4
            long_worker=start("worker",current.directory,501,cwd=crash_root)
            for i in range(3):
                completed=start("worker",current.directory,502+i,cwd=crash_root);completed.stop()
            long_worker.kill()
            newcomer=start("worker",current.directory,505,cwd=crash_root)
            assert list(current.directory.glob("worker-501-*.completed"))
            assert len(worker_groups(current.directory))==4
            newcomer.stop();current.stop()

            # If the entire session vanished without a surviving waiter,
            # the next host must trim its newly inactive orphan groups too.
            orphan_root=root/"orphan-order";orphan_root.mkdir()
            orphan_host=start("desktop",cwd=orphan_root)
            orphans=[start("worker",orphan_host.directory,600+i,cwd=orphan_root) for i in range(5)]
            assert len(worker_groups(orphan_host.directory))==5
            orphan_host.kill()
            for orphan in orphans:orphan.kill()
            trigger=start("desktop",cwd=orphan_root)
            assert orphan_host.directory.exists() and len(worker_groups(orphan_host.directory))==3
            trigger.stop()

            if sys.platform.startswith("linux"):
                opener=root/"opener";opener.mkdir()
                program=opener/"xdg-open"
                program.write_text("#!/bin/sh\nexit 7\n");program.chmod(0o700)
                open_env={**env,"PATH":str(opener)+os.pathsep+env["PATH"]}
                host=start("desktop",cwd=secure_root,environment=open_env)
                host.command("open","UNAVAILABLE")
                program.write_text("#!/bin/sh\nexit 0\n")
                host.command("open")
                program.write_text("#!/bin/sh\nsleep 1\n")
                started=time.monotonic();host.command("open")
                assert time.monotonic()-started<0.9,"directory opener blocked on a long-lived process"
                time.sleep(1)
                host.stop()
        finally:
            for p in reversed(running):
                if p.process.poll() is None:
                    p.kill()
    print("PASS rotation and link collisions, crash-order retention, live leases, non-inherited snapshots, opener result, level and log failure")


if __name__ == "__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable",type=Path)
    parser.add_argument("--debug",action="store_true")
    args=parser.parse_args()
    verify(args.executable.resolve(),args.debug)
