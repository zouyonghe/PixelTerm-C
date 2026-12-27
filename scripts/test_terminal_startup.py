#!/usr/bin/env python3
"""Exercise SSH graphics detection and early keystrokes through a real PTY."""

import argparse
import fcntl
import os
from pathlib import Path
import pty
import re
import select
import struct
import subprocess
import sys
import tempfile
import termios
import time
import unittest


ROOT = Path(__file__).resolve().parent.parent
BINARY = ROOT / "bin/pixelterm"
QUERY = re.compile(
    rb"\x1b_Gi=31,s=1,v=1,a=q,t=d,f=24;AAAA\x1b\\|\x1b\[>q|\x1b\[5n|\x1b\[c"
)
IMAGE = {
    "sixel": rb"\x1bP[0-9;]*q",
    "iterm2": rb"\x1b\]1337;File=",
    "kitty": rb"\x1b_G[^;]*a=[Tt][^;]*;",
    "warp": rb"\x1b_G[^;]*a=[Tt][^;]*;",
}
HINT_KEYS = """
TERM_PROGRAM LC_TERMINAL TMUX STY WEZTERM_EXECUTABLE WEZTERM_EXECUTABLE_DIR
WEZTERM_PANE WEZTERM_UNIX_SOCKET KITTY_WINDOW_ID KITTY_PID KITTY_INSTALLATION_DIR
ITERM_SESSION_ID GHOSTTY_RESOURCES_DIR GHOSTTY_BIN_DIR TERMINAL_NAME
EAT_SHELL_INTEGRATION_DIR MLTERM KONSOLE_VERSION CTX_BACKEND VTE_VERSION
ComSpec COMSPEC XTERM_VERSION
""".split()


class TerminalStartupTests(unittest.TestCase):
    def run_terminal(self, mode, early_escape, fragmented=None, queued_reply=None,
                     response_delay_ms=0, da_reply=None, preview=False, zoom=False,
                     rapid_delete=False, version_reply=None):
        preview = preview or zoom
        with tempfile.TemporaryDirectory(prefix="pixelterm-terminal-") as directory:
            config = Path(directory) / "config.ini"
            config.write_text("[default]\nprotocol=auto\n", encoding="utf-8")
            image = Path(directory) / "image.png"
            image.write_bytes((ROOT / "tests/fixtures/terminal-startup.png").read_bytes())
            images = [image]
            if rapid_delete:
                for index in range(3):
                    sibling = Path(directory) / f"image-{index + 2}.png"
                    sibling.write_bytes(image.read_bytes())
                    images.append(sibling)
            env = os.environ.copy()
            for key in HINT_KEYS:
                env.pop(key, None)
            env.update(TERM="xterm-256color", SSH_TTY="/dev/pts/1")
            if mode == "warp":
                env["TERM_PROGRAM"] = "WarpTerminal"
            master, slave = pty.openpty()
            original = termios.tcgetattr(slave)
            fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 80, 800, 480))
            process = None
            try:
                if queued_reply:
                    os.write(master, queued_reply)
                arguments = [str(BINARY), "--config", str(config), "--preload", "false"]
                if rapid_delete:
                    arguments.extend(("--protocol", "text"))
                arguments.append(str(image))
                process = subprocess.Popen(
                    arguments,
                    stdin=slave, stdout=slave, stderr=slave, env=env, cwd=ROOT,
                )
                output = bytearray()
                pending = b""
                injected = False
                rendered = False
                preview_start = None
                preview_ready = False
                zoom_start = None
                next_escape = 0.0
                delayed = []
                sent_fragmented = False
                exit_after = time.monotonic() + 1 if queued_reply else 0.0
                delete_started = False
                delete_repeats_sent = False
                delete_escape_sent = False
                delete_escape_after = 0.0
                deadline = time.monotonic() + 10
                while time.monotonic() < deadline:
                    while delayed and delayed[0][0] <= time.monotonic():
                        os.write(master, delayed.pop(0)[1])
                    ready, _, _ = select.select([master], [], [], 0.05)
                    if ready:
                        chunk = os.read(master, 65536)
                        output.extend(chunk)
                        pending += chunk
                        while (match := QUERY.search(pending)) is not None:
                            request = match.group()
                            pending = pending[match.end():]
                            if early_escape and not injected:
                                os.write(master, b"\x1b")
                                injected = True
                            if request == b"\x1b[c":
                                reply = da_reply if da_reply is not None else (
                                    b"\x1b[?62;4;22c" if mode == "sixel" else b"\x1b[?62;22c")
                            elif request == b"\x1b[>q":
                                reply = b"\x1bP>|iTerm2 3.5.0\x1b\\" if mode == "iterm2" else b"\x1bP>|unknown\x1b\\"
                                if version_reply is not None:
                                    reply = version_reply
                                if fragmented and not sent_fragmented:
                                    reply = b"\x1bP" if fragmented == "prefix" else b"\x1bP>|"
                                    chunks = [b">", b"|", b"iTerm2 3.5.0", b"\x1b\\"] if fragmented == "prefix" else [b"iTerm2 3.5.0", b"\x1b\\"]
                                    if fragmented in ("truncated_dcs", "truncated_csi"):
                                        reply = b"\x1bP>|iTerm2" if fragmented == "truncated_dcs" else b"\x1b[?62;"
                                        chunks = []
                                    now = time.monotonic()
                                    delayed = [(now + 0.18 + 0.07 * i, chunk) for i, chunk in enumerate(chunks)]
                                    exit_after = delayed[-1][0] + 0.1 if delayed else now + 0.5
                                    sent_fragmented = True
                            elif request == b"\x1b[5n":
                                if delayed:
                                    delayed.append((delayed[-1][0] + 0.01, b"\x1b[0n"))
                                    reply = b""
                                elif fragmented in ("truncated_dcs", "truncated_csi"):
                                    # Fault injection: the broken stream has neither a tail nor a sentinel.
                                    reply = b""
                                else:
                                    reply = b"\x1b[0n"
                            else:
                                reply = b"\x1b_Gi=31;OK\x1b\\" if mode == "kitty" else b""
                            if reply:
                                if response_delay_ms:
                                    delayed.append((time.monotonic() + response_delay_ms / 1000, reply))
                                else:
                                    os.write(master, reply)
                        pending = pending[-100:]
                        if mode in IMAGE:
                            rendered = rendered or re.search(IMAGE[mode], output) is not None
                        elif rapid_delete:
                            rendered = rendered or b"Image View" in output
                    if process.poll() is not None:
                        break
                    if preview and rendered and preview_start is None:
                        preview_start = len(output)
                        os.write(master, b"\r")
                    if preview_start is not None:
                        frame = output[preview_start if zoom_start is None else zoom_start:]
                        title = frame.find(b"Preview Grid")
                        preview_ready = title >= 0 and re.search(IMAGE["kitty"], frame[title:]) is not None
                    if rapid_delete and rendered and not delete_started:
                        os.write(master, b"r")
                        delete_started = True
                    if (delete_started and not delete_repeats_sent and
                            (b"Press y to delete" in output or b"Press r again to delete" in output)):
                        os.write(master, b"rrrrrrr")
                        delete_repeats_sent = True
                        delete_escape_after = time.monotonic() + 0.25
                    if (delete_repeats_sent and not delete_escape_sent and
                            time.monotonic() >= delete_escape_after):
                        os.write(master, b"\x1b")
                        delete_escape_sent = True
                    if zoom and preview_ready and zoom_start is None:
                        zoom_start = len(output)
                        preview_ready = False
                        os.write(master, b"-")
                    if (not early_escape and not rapid_delete and
                            (preview_ready if preview else rendered or queued_reply) and
                            time.monotonic() >= max(next_escape, exit_after)):
                        os.write(master, b"\x1b")
                        next_escape = time.monotonic() + 0.3
                self.assertIsNotNone(process.poll(), "pixelterm did not exit within the 10 s test deadline")
                self.assertEqual(process.returncode, 0)
                if mode in IMAGE:
                    self.assertTrue(rendered, "Expected image protocol was not emitted")
                if early_escape:
                    self.assertTrue(injected)
                if fragmented:
                    self.assertTrue(sent_fragmented)
                    self.assertFalse(delayed)
                    self.assertFalse(b"File Info" in output, "Identity payload triggered a shortcut")
                if queued_reply:
                    for pattern in IMAGE.values():
                        self.assertIsNone(re.search(pattern, output), "A stale reply selected graphics")
                if preview:
                    self.assertTrue(preview_ready, "Enter did not open the preview grid")
                    if zoom:
                        self.assertIsNotNone(zoom_start, "Did not send the grid zoom shortcut")
                    transition = output[zoom_start if zoom else preview_start:]
                    delete = transition.find(b"\x1b_Ga=d,q=2\x1b\\")
                    clear = transition.find(b"\x1b[2J")
                    title = transition.find(b"Preview Grid")
                    self.assertGreaterEqual(delete, 0, "Old Kitty image placements were not deleted")
                    self.assertLess(delete, clear)
                    self.assertLess(clear, title)
                    self.assertIsNotNone(re.search(IMAGE["kitty"], transition[title:]),
                                         "Preview graphics were not drawn after cleanup")
                if rapid_delete:
                    self.assertTrue(delete_repeats_sent, "Delete confirmation prompt was not shown")
                    self.assertTrue(delete_escape_sent, "Did not send the exit key after repeated input")
                    self.assertTrue(all(path.is_file() for path in images),
                                    "Repeated r input deleted an image without y confirmation")
                restored = termios.tcgetattr(slave)
                # Kernels may mark buffered canonical input for reprocessing.
                restored[3] &= ~getattr(termios, "PENDIN", 0)
                original[3] &= ~getattr(termios, "PENDIN", 0)
                self.assertEqual(restored, original)
            finally:
                if process is not None and process.poll() is None:
                    process.kill()
                    process.wait()
                os.close(master)
                os.close(slave)

    def test_protocol_output(self):
        for mode in IMAGE:
            with self.subTest(mode=mode):
                self.run_terminal(mode, early_escape=False)

    def test_warp_ssh_preview_deletes_single_image(self):
        self.run_terminal("warp", early_escape=False, preview=True)

    def test_repeated_delete_key_does_not_delete_files(self):
        self.run_terminal("unknown", early_escape=False, rapid_delete=True)

    def test_warp_ssh_grid_zoom_deletes_old_thumbnails(self):
        self.run_terminal("warp", early_escape=False, zoom=True)

    def test_escape_during_probe_is_replayed(self):
        for mode in (*IMAGE, "unknown"):
            with self.subTest(mode=mode):
                self.run_terminal(mode, early_escape=True)

    def test_fragmented_replies_do_not_trigger_shortcuts(self):
        for split in ("prefix", "payload"):
            with self.subTest(split=split):
                self.run_terminal("warp", early_escape=False, fragmented=split)

    def test_truncated_replies_do_not_block_escape(self):
        for reply in ("truncated_dcs", "truncated_csi"):
            with self.subTest(reply=reply):
                self.run_terminal("warp", early_escape=False, fragmented=reply)

    def test_stale_reply_does_not_select_protocol(self):
        self.run_terminal("unknown", early_escape=False, queued_reply=b"\x1b[?62;4;22c")

    def test_kitty_wins_over_iterm2_and_sixel(self):
        self.run_terminal("kitty", early_escape=False, da_reply=b"\x1b[?64;1;2;4;6;17;18;21;22;52c",
                          version_reply=b"\x1bP>|iTerm2 3.7.11\x1b\\")

    def test_measured_ssh_latency(self):
        cases = [
            ("sixel", 165, b"\x1b[?62;4;6;22c"),
            ("iterm2", 178, b"\x1b[?64;1;2;4;6;17;18;21;22;52c"),
            ("iterm2", 167, None),
            ("kitty", 180, None),
        ]
        for mode, delay_ms, da in cases:
            with self.subTest(mode=mode, delay_ms=delay_ms):
                self.run_terminal(mode, early_escape=False, response_delay_ms=delay_ms, da_reply=da)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(add_help=False)
    parser.add_argument("--binary", type=Path, default=BINARY)
    options, test_args = parser.parse_known_args()
    BINARY = options.binary.resolve()
    unittest.main(argv=[sys.argv[0], *test_args])
