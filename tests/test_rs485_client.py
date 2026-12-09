import sys
from pathlib import Path
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'tools'))
from rs485_client import RS485Client, RS485Error


class Clock:
    now = 0.0
    def monotonic(self): return self.now


class Port:
    timeout = 2.0
    write_timeout = 2.0
    def __init__(self, clock):
        self.clock = clock
        self.writes = []
        self.incoming = bytearray()
        self.answer = b''
        self.late = []
        self.limit = None
    @property
    def in_waiting(self): return len(self.incoming)
    def write(self, data):
        self.writes.append((self.clock.now, data))
        if data != b'\0\n': self.incoming.extend(self.answer)
        return len(data) if self.limit is None else self.limit
    def flush(self): pass
    def reset_input_buffer(self): self.incoming.clear()
    def read(self, size):
        if not self.incoming:
            self.clock.now += self.timeout
            while self.late and self.late[0][0] <= self.clock.now:
                _, data = self.late.pop(0)
                self.incoming.extend(data)
        result = bytes(self.incoming[:size]);del self.incoming[:size]
        return result


class ClientTests(unittest.TestCase):
    def setUp(self):
        self.clock = Clock();self.clock.now = 0.0
        self.patch = patch('rs485_client.time.monotonic', self.clock.monotonic)
        self.patch.start();self.addCleanup(self.patch.stop)
        self.port = Port(self.clock);self.client = RS485Client(self.port)

    def test_startup_waits_for_old_window_and_quiet_then_synchronizes(self):
        self.port.answer = b'2 OK 1.2345\r\n'
        self.assertEqual(self.client.request(2,'MEAS:VOLT? 1'),'1.2345')
        self.assertGreaterEqual(self.port.writes[0][0], .5)
        self.assertEqual([data for _,data in self.port.writes],[b'\0\n',b'2 MEAS:VOLT? 1\n'])
        self.assertEqual(self.port.timeout, 2.0)

    def test_setter_ack_and_query_have_no_added_success_delay(self):
        self.port.answer=b'2 OK\r\n';self.assertIsNone(self.client.request(2,'INSTR:GAIN 4,1'))
        before=self.clock.now
        self.port.answer=b'2 OK 4\r\n';self.assertEqual(self.client.request(2,'INSTR:GAIN? 1'),'4')
        self.assertEqual(self.clock.now,before)

    def test_remote_error_is_complete_and_does_not_require_recovery(self):
        self.port.answer=b'2 ERR -222,"Data out of range"\r\n'
        with self.assertRaises(RS485Error) as error:self.client.request(2,'INSTR:GAIN 3,1')
        self.assertEqual(error.exception.code,-222);self.assertFalse(self.client.recovering)

    def test_timeout_is_400ms_and_never_retries_the_request(self):
        self.client.recovering=False
        with self.assertRaises(TimeoutError):self.client.request(2,'MEAS:VOLT? 1')
        self.assertAlmostEqual(self.clock.now,.4,places=6)
        self.assertEqual(len(self.port.writes),1);self.assertTrue(self.client.recovering)

    def test_late_reply_is_discarded_before_next_transaction(self):
        self.client.recovering=False
        with self.assertRaises(TimeoutError):self.client.request(2,'MEAS:VOLT? 1')
        self.port.late=[(.45,b'2 OK 99.0000\r\n')]
        self.port.answer=b'2 OK 1.0000\r\n'
        self.assertEqual(self.client.request(2,'MEAS:VOLT? 2'),'1.0000')
        self.assertGreaterEqual(self.port.writes[-1][0],.55)

    def test_foreign_and_malformed_replies_do_not_complete_request(self):
        self.port.answer=b'3 OK 99\n2 BAD\n2 ERR 0,"bad"\n2 OK\n2 OK 1.0000\n'
        self.assertEqual(self.client.request(2,'MEAS:VOLT? 1'),'1.0000')

    def test_incomplete_write_is_not_retried(self):
        self.client.recovering=False;self.port.limit=1
        with self.assertRaises(OSError):self.client.request(2,'INSTR:LED 1')
        self.assertEqual(len(self.port.writes),1);self.assertTrue(self.client.recovering)

    def test_oversized_line_cannot_turn_its_suffix_into_a_reply(self):
        self.port.answer=b'X'*250+b'2 OK 99.0000\n2 OK 1.0000\n'
        self.assertEqual(self.client.request(2,'MEAS:VOLT? 1'),'1.0000')

    def test_reply_at_or_after_deadline_is_rejected(self):
        self.client.recovering=False;self.port.late=[(.4,b'2 OK 1.0000\n')]
        with self.assertRaises(TimeoutError):self.client.request(2,'MEAS:VOLT? 1')
        self.assertTrue(self.client.recovering)

    def test_cancellation_keeps_the_old_response_window(self):
        self.client.recovering=False
        with patch.object(self.port,'read',side_effect=KeyboardInterrupt):
            with self.assertRaises(KeyboardInterrupt):self.client.request(2,'MEAS:VOLT? 1')
        self.assertTrue(self.client.recovering)
        self.port.answer=b'2 OK 2.0000\n'
        self.assertEqual(self.client.request(2,'MEAS:VOLT? 2'),'2.0000')
        self.assertGreaterEqual(self.port.writes[-1][0],.5)

    def test_invalid_requests_do_not_touch_the_port(self):
        for address,command in ((0,'*IDN?'),(33,'*IDN?'),(True,'*IDN?'),(2,''),(2,'*IDN?\n*RST'),(2,'X'*200)):
            with self.assertRaises(ValueError):self.client.request(address,command)
        self.assertFalse(self.port.writes)

    def test_broadcast_has_no_read_or_success_delay(self):
        self.client.recovering=False
        with patch.object(self.port,'read',side_effect=AssertionError('Broadcast must not wait for a reply')):
            for command in ('*TRG','INSTR:GAIN 8,0','INSTR:DR 240,4','INSTR:MODE 1,0'):
                self.assertIsNone(self.client.broadcast(command))
        self.assertEqual(self.clock.now,0)
        self.assertEqual([d for _,d in self.port.writes],
                         [b'0 *TRG\n',b'0 INSTR:GAIN 8,0\n',b'0 INSTR:DR 240,4\n',b'0 INSTR:MODE 1,0\n'])
        self.assertFalse(self.client.recovering)

    def test_unicast_can_follow_broadcast_immediately(self):
        self.client.recovering=False
        self.client.broadcast('*TRG')
        self.port.answer=b'2 OK 1.234567\r\n'
        self.assertEqual(self.client.request(2,'MEAS:VOLT? 1'),'1.234567')
        self.assertEqual([t for t,_ in self.port.writes],[0,0])

    def test_invalid_broadcasts_do_not_touch_port(self):
        for command in ('*IDN?','*RST','*CLS','SYST:BOOT','SYST:SER:LOCK','INSTR:RS485:SET 1',
                        'CAL:SAVE 0','BROAD:TRIG','*TRG 1','*TRG;*RST','*TRG\n','*TRG\0',
                        'INSTR:GAIN 3,0','INSTR:GAIN 8,5','INSTR:GAIN 8 0',
                        'INSTR:DR 100,0','INSTR:MODE 2,0','INSTR:MODE 1,-1','X'*200,'',None):
            with self.subTest(command=command):
                with self.assertRaises(ValueError):self.client.broadcast(command)
        self.assertFalse(self.port.writes)

    def test_broadcast_startup_recovery_precedes_transmission(self):
        self.client.broadcast('*TRG')
        self.assertGreaterEqual(self.port.writes[0][0],.5)
        self.assertEqual([d for _,d in self.port.writes],[b'\0\n',b'0 *TRG\n'])
        self.assertEqual(self.clock.now,self.port.writes[-1][0])

    def test_failed_broadcast_requires_recovery_and_is_not_retried(self):
        self.client.recovering=False;self.port.limit=1
        with self.assertRaises(OSError):self.client.broadcast('*TRG')
        self.assertEqual(len(self.port.writes),1);self.assertTrue(self.client.recovering)
        self.port.limit=None;self.port.late=[(.2,b'2 OK old\n')]
        self.client.broadcast('INSTR:GAIN 8,0')
        self.assertGreaterEqual(self.port.writes[-1][0],.5)
        self.assertEqual([d for _,d in self.port.writes],[b'0 *TRG\n',b'\0\n',b'0 INSTR:GAIN 8,0\n'])

    def test_cancelled_broadcast_keeps_recovery_window_from_failure(self):
        self.client.recovering=False
        def fail():
            self.clock.now+=1
            raise KeyboardInterrupt
        with patch.object(self.port,'flush',side_effect=fail):
            with self.assertRaises(KeyboardInterrupt):self.client.broadcast('*TRG')
        self.assertTrue(self.client.recovering)
        self.assertAlmostEqual(self.client.ready_after,1.4)


if __name__=='__main__':unittest.main()
