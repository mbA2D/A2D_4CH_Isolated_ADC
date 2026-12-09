"""Single-controller, ID-free RS485 client for V5.3.0 and later.

The caller owns a pyserial-compatible connection configured for 230400 8N1,
without flow control. Setters return None only after their completion ACK.
Requests are never retried automatically. Do not share the connection.
"""
import time
import re
from scpi_errors import parse_error

TIMEOUT = 0.400
QUIET = 0.100


class RS485Error(RuntimeError):
    def __init__(self, code, message):
        self.code, self.message = code, message
        super().__init__(f"RS485 error {code}: {message}")


class RS485Client:
    def __init__(self, connection):
        self.connection = connection
        self.connection.write_timeout = TIMEOUT
        self.recovering = True
        self.ready_after = time.monotonic() + TIMEOUT

    def _write(self, data):
        if self.connection.write(data) != len(data):
            raise OSError("Incomplete RS485 transmission; command outcome is unknown")
        self.connection.flush()

    def _recover(self):
        connection = self.connection
        quiet_since = None
        give_up = max(time.monotonic(), self.ready_after) + 1.0
        previous_timeout = connection.timeout
        try:
            while time.monotonic() < give_up:
                connection.timeout = 0.020
                data = connection.read(min(max(connection.in_waiting, 1), 200))
                now = time.monotonic()
                if data or now < self.ready_after:
                    quiet_since = None
                elif quiet_since is None:
                    quiet_since = now
                elif now - quiet_since >= QUIET:
                    connection.reset_input_buffer()
                    self._write(b"\0\n")
                    self.recovering = False
                    return
            raise RuntimeError("RS485 bus did not become quiet; recovery remains active")
        except BaseException:
            self.ready_after = time.monotonic() + TIMEOUT
            raise
        finally:
            connection.timeout = previous_timeout

    def request(self, address, command):
        """Return query data, None for an acknowledged setter, or raise.

        After a timeout/cancellation, the next call performs recovery first.
        It does not repeat the failed command.
        """
        if type(address) is not int or not 1 <= address <= 32:
            raise ValueError("Board address must be 1..32")
        if not isinstance(command, str) or not command.strip() or any(c in command for c in "\0\r\n"):
            raise ValueError("Send exactly one nonempty SCPI command")
        data = f"{address} {command}\n".encode("ascii")
        if len(data) > 200:
            raise ValueError("RS485 request exceeds 200 bytes")
        query = command.split(None, 1)[0].endswith("?")
        if self.recovering:
            self._recover()
        connection = self.connection
        previous_timeout = connection.timeout
        complete = False
        try:
            self.recovering = True
            self.ready_after = time.monotonic() + TIMEOUT
            try:
                self._write(data)
            except BaseException:
                self.ready_after = time.monotonic() + TIMEOUT
                raise
            deadline = self.ready_after = time.monotonic() + TIMEOUT
            pending = bytearray()
            discarding = False
            while time.monotonic() < deadline:
                connection.timeout = max(0, min(0.020, deadline - time.monotonic()))
                part = connection.read(min(max(connection.in_waiting, 1), 200))
                if time.monotonic() >= deadline:
                    break
                if discarding:
                    _, separator, part = part.partition(b"\n")
                    if not separator:
                        continue
                    discarding = False
                pending.extend(part)
                while b"\n" in pending:
                    line, _, rest = pending.partition(b"\n")
                    pending[:] = rest
                    if len(line) > 199:
                        continue
                    try:
                        text = line.removesuffix(b"\r").decode("ascii")
                    except UnicodeDecodeError:
                        continue
                    prefix = f"{address} "
                    if not text.startswith(prefix):
                        continue
                    payload = text[len(prefix):]
                    if payload.startswith("ERR "):
                        try:
                            code, message = parse_error(payload[4:])
                        except RuntimeError:
                            continue
                        if not code or not -32768 <= code <= 32767:
                            continue
                        complete = True
                        raise RS485Error(code, message)
                    if query and payload.startswith("OK ") and payload[3:]:
                        complete = True
                        return payload[3:]
                    if not query and payload == "OK":
                        complete = True
                        return None
                if len(pending) > 199:
                    # A malformed response cannot grow an unbounded host buffer.
                    pending.clear()
                    discarding = True
            raise TimeoutError(f"No complete RS485 reply within 400 ms: {address} {command}")
        finally:
            connection.timeout = previous_timeout
            self.recovering = not complete

    def broadcast(self, command):
        """Send address 0 without a reply wait. No board success is implied."""
        if not isinstance(command, str) or not command.strip() or any(c in command for c in "\0\r\n"):
            raise ValueError("Send exactly one nonempty SCPI command")
        data = f"0 {command}\n".encode('ascii')
        if len(data) > 200:
            raise ValueError("RS485 request exceeds 200 bytes")
        parts = command.strip().split(None, 1)
        header, arguments = parts[0], parts[1] if len(parts) == 2 else ''
        if header == '*TRG':
            if arguments:
                raise ValueError("Broadcast trigger takes no arguments")
        else:
            allowed = {'INSTR:GAIN': (1, 2, 4, 8), 'INSTR:DR': (15, 60, 240), 'INSTR:MODE': (0, 1)}
            match = re.fullmatch(r'\+?([0-9]+)[ \t]*,[ \t]*\+?([0-9]+)[ \t]*', arguments)
            if header not in allowed or not match or int(match[1]) not in allowed[header] or not 0 <= int(match[2]) <= 4:
                raise ValueError("Broadcast supports only *TRG and valid gain/rate/mode setters on channels 0..4")
        if self.recovering:
            self._recover()
        complete = False
        self.recovering = True
        self.ready_after = time.monotonic() + TIMEOUT
        try:
            self._write(data)
            self.ready_after = time.monotonic() + TIMEOUT
            complete = True
        except BaseException:
            self.ready_after = time.monotonic() + TIMEOUT
            raise
        finally:
            self.recovering = not complete
