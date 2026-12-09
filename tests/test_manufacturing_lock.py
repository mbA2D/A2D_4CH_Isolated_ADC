import sys
import tempfile
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import MagicMock, patch
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from provision_identity import provision
from usb_upload import update

EMPTY = 'A2D Electronics,4CH Isolated ADC,UNASSIGNED,FW:V5.6.0 HW:UNASSIGNED'
IDENTITY = 'A2D Electronics,4CH Isolated ADC,2649001,FW:V5.6.0 HW:1.0'
OK = '0,"No error"'


class ManufacturingLockTests(unittest.TestCase):
    def execute(self, replies, *, lock=False, number='2649001'):
        connection = MagicMock()
        self.connection = connection
        connection.__enter__.return_value = connection
        connection.readline.side_effect = [(value+'\r\n').encode() for value in replies]
        descriptor = SimpleNamespace(device='COM10', serial_number='UID', location='1-X')
        with patch('provision_identity.list_ports.comports', return_value=[descriptor]), \
             patch('provision_identity.serial.Serial', return_value=connection):
            result = provision('COM10', number, 'UID', '1-X', hardware_revision='1.0', lock=lock)
        return result, [call.args[0] for call in connection.write.call_args_list]

    def test_program_and_correct_unlocked_identity_without_finalizing(self):
        old = IDENTITY.replace('2649001', '2649009').replace('HW:1.0', 'HW:2.3')
        for before in (EMPTY, old):
            result, commands = self.execute([before, '0', OK, IDENTITY, IDENTITY, OK, '0'])
            self.assertTrue(result['passed'])
            self.assertFalse(result['locked'])
            self.assertIn(b'SYST:SER:SET 2649001,1.0\n', commands)
            self.assertNotIn(b'SYST:SER:LOCK\n', commands)

    def test_explicit_final_lock_is_checked_after_reload(self):
        result, commands = self.execute([EMPTY, '0', OK, IDENTITY, OK, IDENTITY, OK, '1'], lock=True)
        self.assertTrue(result['locked'])
        self.assertLess(commands.index(b'SYST:SER:SET 2649001,1.0\n'), commands.index(b'SYST:SER:LOCK\n'))
        self.assertGreater(commands.index(b'*RST\n'), commands.index(b'SYST:SER:LOCK\n'))
        self.assertEqual(commands[-1], b'SYST:SER:LOCK?\n')

    def test_retry_locked_identity_never_reissues_identity_setter(self):
        for lock in (False, True):
            replies = [IDENTITY, '1', IDENTITY] + ([OK] if lock else []) + [IDENTITY, OK, '1']
            result, commands = self.execute(replies, lock=lock)
            self.assertTrue(result['locked'])
            self.assertFalse(any(command.startswith(b'SYST:SER:SET ') for command in commands))
            self.assertEqual(commands.count(b'SYST:SER:LOCK\n'), int(lock))

    def test_locked_mismatch_does_not_write_identity(self):
        for wrong in (IDENTITY.replace('2649001', '2649002'), IDENTITY.replace('HW:1.0', 'HW:1.1')):
            with self.assertRaisesRegex(RuntimeError, 'Identity locked'):
                self.execute([wrong, '1'])
            self.assertEqual([call.args[0] for call in self.connection.write.call_args_list],
                             [b'*IDN?\n', b'SYST:SER:LOCK?\n'])

    def test_legacy_locked_identity_can_be_verified_without_renumbering(self):
        identity = IDENTITY.replace('2649001', '0003')
        result, commands = self.execute([identity, '1', identity, identity, OK, '1'], number='0003')
        self.assertTrue(result['locked'])
        self.assertFalse(any(command.startswith(b'SYST:SER:SET ') for command in commands))

    def test_failed_or_nonpersistent_lock_is_not_success(self):
        with self.assertRaisesRegex(RuntimeError, 'lock failed'):
            self.execute([EMPTY, '0', OK, IDENTITY, '-320,"Storage fault"'], lock=True)
        with self.assertRaisesRegex(RuntimeError, 'lock did not survive'):
            self.execute([EMPTY, '0', OK, IDENTITY, OK, IDENTITY, OK, '0'], lock=True)
        with self.assertRaisesRegex(RuntimeError, 'Invalid identity lock status'):
            self.execute([EMPTY, 'invalid'])
        with self.assertRaisesRegex(RuntimeError, 'V5.6.0'):
            self.execute([EMPTY.replace('V5.6.0', 'V5.5.0')], lock=True)

    def test_downgrade_guard_precedes_reload_and_bootloader(self):
        with tempfile.TemporaryDirectory() as directory:
            args=SimpleNamespace(binary=Path(directory)/'firmware.bin',serial='2649001',version='V5.5.0',port='COM10',usb_serial='UID')
            state={'identity':IDENTITY,'usb_serial':'UID','usb_location':'1-X','queries':{'CAL? 0':'saved','INSTR:RS485?':'1'}}
            descriptor=SimpleNamespace(device='COM10',serial_number='UID',location='1-X');connection=MagicMock()
            with patch('usb_upload.check_image'), patch('usb_upload.snapshot',return_value=state), \
                 patch('usb_upload.identify',return_value=(connection,descriptor,IDENTITY)), \
                 patch('usb_upload.read_snapshot') as reload, patch('usb_upload.reset_to_bootloader') as reset, \
                 patch('usb_upload.subprocess.run') as process:
                with self.assertRaisesRegex(RuntimeError,'manufacturing identity lock'):update(args)
            reload.assert_not_called();reset.assert_not_called();process.assert_not_called()


if __name__ == '__main__':
    unittest.main()
