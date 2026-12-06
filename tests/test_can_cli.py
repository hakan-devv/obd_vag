import contextlib
import io
import unittest
from unittest import mock

import can_cli


class FakeSerial:
    def __init__(self, replies, clock):
        self.replies = replies
        self.clock = clock
        self.lines = []
        self.writes = []
        self.closed = False

    def reset_input_buffer(self):
        self.lines.clear()

    def write(self, data):
        command = data.decode("ascii").strip()
        self.writes.append(command)
        self.lines.extend(self.replies.get(command, []))

    def readline(self):
        self.clock[0] += 0.1
        return self.lines.pop(0) if self.lines else b""

    def close(self):
        self.closed = True


class CanCliTests(unittest.TestCase):
    def setUp(self):
        self.clock = [0.0]
        self.output = io.StringIO()
        self.time_patch = mock.patch.object(
            can_cli.time, "monotonic", side_effect=lambda: self.clock[0]
        )
        self.sleep_patch = mock.patch.object(
            can_cli.time, "sleep", side_effect=lambda seconds: self.clock.__setitem__(
                0, self.clock[0] + seconds
            )
        )
        self.time_patch.start()
        self.sleep_patch.start()
        self.addCleanup(self.time_patch.stop)
        self.addCleanup(self.sleep_patch.stop)

    def test_waits_for_terminal_status_after_frames(self):
        ser = FakeSerial({"S 7E0 08 02 01 0C": [
            b"R 7E8 08 04 41 0C 1A F8 00 00 00\n",
            b"",
            b"OK\n",
        ]}, self.clock)
        with contextlib.redirect_stdout(self.output):
            status = can_cli.send(ser, "S 7E0 08 02 01 0C")
        self.assertEqual(status, "OK")
        self.assertIn("R 7E8", self.output.getvalue())

    def test_release_ignores_unrelated_terminal_status(self):
        ser = FakeSerial({"M 0": [b"OK\n", b"OK AUTO\n"]}, self.clock)
        self.assertEqual(can_cli.send(ser, "M 0", expected={"OK AUTO"}), "OK AUTO")

    def test_manual_waits_for_actual_ownership(self):
        ser = FakeSerial({"M 1": [b"OK PENDING\n"], "M ?": [b"OK MANUAL\n"]}, self.clock)
        self.assertTrue(can_cli.enter_manual(ser))
        self.assertEqual(ser.writes, ["M 1", "M ?"])

    def test_exit_confirms_release_and_closes(self):
        ser = FakeSerial({
            "M 1": [b"OK PENDING\n"], "M ?": [b"OK MANUAL\n"], "M 0": [b"OK AUTO\n"]
        }, self.clock)
        with mock.patch.object(can_cli, "open_port", return_value=ser), \
             mock.patch.object(can_cli.sys, "argv", ["can_cli.py"]), \
             mock.patch("builtins.input", return_value="Q"), \
             contextlib.redirect_stdout(self.output):
            self.assertEqual(can_cli.main(), 0)
        self.assertEqual(ser.writes, ["M 1", "M ?", "M 0"])
        self.assertTrue(ser.closed)
        self.assertIn("Otomatik moda donuldu.", self.output.getvalue())

    def test_idle_release_reenters_manual_before_retry(self):
        ser = FakeSerial({
            "M 1": [b"OK PENDING\n"], "M ?": [b"OK MANUAL\n"], "M 0": [b"OK AUTO\n"]
        }, self.clock)
        responses = iter([b"ERR NOT_MANUAL\n", b"OK\n"])
        original_write = ser.write

        def write(data):
            original_write(data)
            if data.startswith(b"S "):
                ser.lines.append(next(responses))

        ser.write = write
        with mock.patch.object(can_cli, "open_port", return_value=ser), \
             mock.patch.object(can_cli.sys, "argv", ["can_cli.py"]), \
             mock.patch("builtins.input", side_effect=["S 7E0 08 02 01 0C", "Q"]), \
             contextlib.redirect_stdout(self.output):
            self.assertEqual(can_cli.main(), 0)
        self.assertEqual(ser.writes, [
            "M 1", "M ?", "S 7E0 08 02 01 0C", "M 1", "M ?",
            "S 7E0 08 02 01 0C", "M 0",
        ])

    def test_command_timeout_stops_queries_and_warns_on_failed_release(self):
        ser = FakeSerial({
            "M 1": [b"OK PENDING\n"], "M ?": [b"OK MANUAL\n"],
            "M 0": [b"ERR RELEASE_TIMEOUT\n"]
        }, self.clock)
        with mock.patch.object(can_cli, "open_port", return_value=ser), \
             mock.patch.object(can_cli.sys, "argv", ["can_cli.py"]), \
             mock.patch("builtins.input", return_value="S 7E0 08 02 01 0C"), \
             contextlib.redirect_stdout(self.output):
            self.assertEqual(can_cli.main(), 1)
        self.assertEqual(ser.writes, ["M 1", "M ?", "S 7E0 08 02 01 0C", "M 0"])
        self.assertTrue(ser.closed)
        self.assertIn("otomatik moda donus onaylanmadi", self.output.getvalue())


if __name__ == "__main__":
    unittest.main()
