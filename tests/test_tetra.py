#!/usr/bin/env python3
"""Tetra terminal/config integration test. Run: python3 tests/test_tetra.py PATH_TO_TETRA."""

import fcntl
import json
import os
import pty
import re
import select
import signal
import shutil
import stat
import struct
import sys
import tempfile
import termios
import time
import unittest

if len(sys.argv) < 2:
    raise RuntimeError("pass the tetra executable path")
TETRA_BINARY = os.path.abspath(sys.argv.pop(1))


class TetraTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.binary = TETRA_BINARY

    def test_run_saves_private_profile_without_passing_password_as_argument(self):
        with tempfile.TemporaryDirectory() as directory:
            config = os.path.join(directory, "nntp2sql.conf")
            args_path = os.path.join(directory, "backend-args.json")
            backend = os.path.join(directory, "nntp2sql")
            frontend = os.path.join(directory, "tetra")
            with open(config, "w", encoding="utf-8") as profile:
                profile.write(
                    "host=news.example.test\n"
                    "ssl=1\n"
                    "starttls=0\n"
                    "user=test-user\n"
                    "pass=test-password\n"
                    "db_type=sqlite\n"
                    f"db_name={directory}/articles.db\n"
                    "group=alt.test\n"
                    "headers_only=1\n"
                    "progress_mode=compact\n"
                    "threads=1\n"
                )
            os.chmod(config, 0o644)
            with open(backend, "w", encoding="utf-8") as script:
                script.write(
                    "#!/usr/bin/env python3\n"
                    "import json, os, shutil, sys\n"
                    "args = sys.argv[1:]\n"
                    "if '--write-conf' in args:\n"
                    "    source = args[args.index('--conf') + 1]\n"
                    "    target = args[args.index('--write-conf') + 1]\n"
                    "    shutil.copyfile(source, target)\n"
                    "    os.chmod(target, 0o600)\n"
                    "with open(os.environ['TETRA_TEST_ARGS'], 'w') as f:\n"
                    "    json.dump(args, f)\n"
                )
            os.chmod(backend, 0o700)
            shutil.copyfile(self.binary, frontend)
            os.chmod(frontend, 0o700)

            pid, master = pty.fork()
            if pid == 0:
                env = os.environ.copy()
                env.update({"TERM": "xterm", "TETRA_TEST_ARGS": args_path})
                os.execve(
                    frontend,
                    [frontend, "--config", config, "--backend", backend],
                    env,
                )

            try:
                fcntl.ioctl(master, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 100, 0, 0))
                time.sleep(0.1)
                fcntl.ioctl(master, termios.TIOCSWINSZ, struct.pack("HHHH", 10, 40, 0, 0))
                time.sleep(0.05)
                fcntl.ioctl(master, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 100, 0, 0))
                os.write(master, b"r")
                deadline = time.monotonic() + 8
                output = bytearray()
                while time.monotonic() < deadline and not os.path.exists(args_path):
                    ready, _, _ = select.select([master], [], [], 0.1)
                    if ready:
                        try:
                            chunk = os.read(master, 4096)
                        except OSError:
                            break
                        if not chunk:
                            break
                        output.extend(chunk)
                self.assertTrue(os.path.exists(args_path), output.decode(errors="replace"))
                os.write(master, b"q")

                deadline = time.monotonic() + 5
                while time.monotonic() < deadline:
                    waited, status = os.waitpid(pid, os.WNOHANG)
                    if waited == pid:
                        pid = 0
                        break
                    time.sleep(0.05)
                self.assertEqual(pid, 0, "tetra did not exit after q")
                self.assertTrue(os.WIFEXITED(status))
                self.assertEqual(os.WEXITSTATUS(status), 0)

                with open(args_path, encoding="utf-8") as args_file:
                    args = json.load(args_file)
                self.assertIn("--conf", args)
                self.assertNotIn("test-password", args)
                self.assertEqual(stat.S_IMODE(os.stat(config).st_mode), 0o600)
                with open(config, encoding="utf-8") as profile:
                    saved_profile = profile.read()
                self.assertIn("pass=test-password\n", saved_profile)
                self.assertIn("port=563\n", saved_profile)
                self.assertIn("progress_mode=compact\n", saved_profile)
            finally:
                if pid:
                    try:
                        os.kill(pid, signal.SIGTERM)
                    except ProcessLookupError:
                        pass
                    try:
                        os.waitpid(pid, 0)
                    except ChildProcessError:
                        pass
                os.close(master)

    def test_ctrl_c_stops_backend_and_exits_frontend(self):
        with tempfile.TemporaryDirectory() as directory:
            config = os.path.join(directory, "nntp2sql.conf")
            args_path = os.path.join(directory, "backend-args.json")
            backend = os.path.join(directory, "fake-nntp2sql")
            with open(config, "w", encoding="utf-8") as profile:
                profile.write(
                    "host=news.example.test\n"
                    "group=alt.test\n"
                    "db_type=sqlite\n"
                    f"db_name={directory}/articles.db\n"
                )
            with open(backend, "w", encoding="utf-8") as script:
                script.write(
                    "#!/usr/bin/env python3\n"
                    "import json, os, sys, time\n"
                    "with open(os.environ['TETRA_TEST_ARGS'], 'w') as f:\n"
                    "    json.dump(sys.argv[1:], f)\n"
                    "time.sleep(30)\n"
                )
            os.chmod(backend, 0o700)

            pid, master = pty.fork()
            if pid == 0:
                env = os.environ.copy()
                env.update({"TERM": "xterm", "TETRA_TEST_ARGS": args_path})
                os.execve(
                    self.binary,
                    [self.binary, "--config", config, "--backend", backend],
                    env,
                )

            try:
                fcntl.ioctl(master, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 100, 0, 0))
                time.sleep(0.1)
                os.write(master, b"\x1b[15~")
                deadline = time.monotonic() + 8
                while time.monotonic() < deadline and not os.path.exists(args_path):
                    ready, _, _ = select.select([master], [], [], 0.1)
                    if ready:
                        try:
                            if not os.read(master, 4096):
                                break
                        except OSError:
                            break
                self.assertTrue(os.path.exists(args_path), "backend was not launched")
                os.write(master, b"\x03")

                deadline = time.monotonic() + 5
                while time.monotonic() < deadline:
                    waited, status = os.waitpid(pid, os.WNOHANG)
                    if waited == pid:
                        pid = 0
                        break
                    time.sleep(0.05)
                self.assertEqual(pid, 0, "Ctrl+C did not exit tetra")
                self.assertTrue(os.WIFEXITED(status))
                self.assertEqual(os.WEXITSTATUS(status), 128 + signal.SIGINT)
            finally:
                if pid:
                    try:
                        os.kill(pid, signal.SIGTERM)
                    except ProcessLookupError:
                        pass
                    try:
                        os.waitpid(pid, 0)
                    except ChildProcessError:
                        pass
                os.close(master)

    def test_colors_are_disabled_by_default_and_can_be_enabled(self):
        color_sgr = re.compile(rb"\x1b\[([0-9;]*)m")
        for option, expected in ((None, False), ("--no-color", False), ("--color", True)):
            with self.subTest(option=option):
                with tempfile.TemporaryDirectory() as home:
                    pid, master = pty.fork()
                    if pid == 0:
                        env = os.environ.copy()
                        env.update({"TERM": "xterm", "HOME": home})
                        args = [self.binary]
                        if option:
                            args.append(option)
                        os.execve(self.binary, args, env)

                    output = bytearray()
                    try:
                        fcntl.ioctl(master, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 100, 0, 0))
                        deadline = time.monotonic() + 2
                        while time.monotonic() < deadline:
                            ready, _, _ = select.select([master], [], [], 0.1)
                            if ready:
                                try:
                                    output.extend(os.read(master, 8192))
                                except OSError:
                                    break
                            if b"TETRA" in output:
                                break
                        os.write(master, b"q")
                        _, status = os.waitpid(pid, 0)
                        pid = 0
                        self.assertTrue(os.WIFEXITED(status))
                        self.assertEqual(os.WEXITSTATUS(status), 0)
                        color_codes = [
                            int(code)
                            for sequence in color_sgr.findall(output)
                            for code in sequence.split(b";")
                            if code.isdigit() and 30 <= int(code) <= 37
                        ]
                        self.assertEqual(bool(color_codes), expected, output.decode(errors="replace"))
                    finally:
                        if pid:
                            try:
                                os.kill(pid, signal.SIGTERM)
                            except ProcessLookupError:
                                pass
                            try:
                                os.waitpid(pid, 0)
                            except ChildProcessError:
                                pass
                        os.close(master)


if __name__ == "__main__":
    unittest.main()
