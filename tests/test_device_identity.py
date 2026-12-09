import sys
from pathlib import Path
import unittest
from types import SimpleNamespace
from unittest.mock import MagicMock, patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from provision_identity import provision
from device_identity import revisions, firmware_version, validate_serial
from usb_upload import expected_saved_address
from usb_upload import update
from fnb58_logger import command, samples


class IdentityTests(unittest.TestCase):
    def test_iso_week_serial_range_and_leading_zeroes(self):
        from datetime import date
        for year in range(2000, 2100):
            maximum = date(year, 12, 28).isocalendar().week
            for week in range(55):
                serial=f'{year%100:02d}{week:02d}001'
                if 1 <= week <= maximum:
                    self.assertEqual(validate_serial(serial,allow_legacy=False),serial)
                else:
                    with self.assertRaises(RuntimeError):validate_serial(serial,allow_legacy=False)
        for serial in ('0001001','2649999','2653999','9953999'):
            self.assertEqual(validate_serial(serial,allow_legacy=False),serial)
        for serial in ('0003','2649000','2654001','2553001','+2649001','26490010','26A9001',2649001):
            with self.assertRaises(RuntimeError):validate_serial(serial,allow_legacy=False)
        self.assertEqual(validate_serial('0003'),'0003')

    def test_seven_digit_manufacturing_readback_and_old_firmware_guard(self):
        descriptor=SimpleNamespace(device='COM10',serial_number='UID',location='1-X')
        for number in ('2649001','0001001'):
            before='A2D Electronics,4CH Isolated ADC,UNASSIGNED,FW:V5.5.0 HW:UNASSIGNED'
            after=f'A2D Electronics,4CH Isolated ADC,{number},FW:V5.5.0 HW:1.0'
            connection=MagicMock();connection.__enter__.return_value=connection
            connection.readline.side_effect=[(v+'\r\n').encode() for v in (before,'0,"No error"',after,after,'0,"No error"')]
            with patch('provision_identity.list_ports.comports',return_value=[descriptor]),patch('provision_identity.serial.Serial',return_value=connection):
                self.assertTrue(provision('COM10',number,'UID',hardware_revision='1.0')['passed'])
            self.assertIn(unittest.mock.call(f'SYST:SER:SET {number},1.0\n'.encode()),connection.write.call_args_list)
        for version,number in (('V5.4.0','2649001'),('V5.5.0','0003')):
            connection=MagicMock();connection.__enter__.return_value=connection
            connection.readline.return_value=f'A2D Electronics,4CH Isolated ADC,UNASSIGNED,FW:{version} HW:UNASSIGNED\r\n'.encode()
            with patch('provision_identity.list_ports.comports',return_value=[descriptor]),patch('provision_identity.serial.Serial',return_value=connection):
                with self.assertRaises(RuntimeError):provision('COM10',number,'UID',hardware_revision='1.0')
            connection.write.assert_called_once_with(b'*IDN?\n')

    def test_legacy_and_composite_four_field_identity(self):
        prefix = 'A2D Electronics,4CH Isolated ADC,0001,'
        self.assertEqual(revisions(prefix+'V5.3.0'), ('V5.3.0', None))
        self.assertEqual(revisions(prefix+'FW:V5.4.0 HW:1.0'), ('V5.4.0', '1.0'))
        self.assertEqual(revisions(prefix+'FW:V5.4.0 HW:2.3'), ('V5.4.0', '2.3'))
        self.assertEqual(firmware_version(prefix+'FW:V5.4.0 HW:1.0'), 'V5.4.0')
        for revision in ('FW:V5.4.0 HW:0.1', 'FW:V5.4.0 HW:1.65536', 'FW:V5.4.0 HW:01.0',
                         'FW:V5.4.0 HW:1.0,extra', 'FW:V5.4.0', 'FW:V5.4.0 HW:1.0 garbage'):
            with self.assertRaises(RuntimeError):
                revisions(prefix+revision)

    def test_hardware_journal_downgrade_blocked(self):
        with self.assertRaisesRegex(RuntimeError, 'YYWWNNN'):
            expected_saved_address('V5.5.0', 'V5.4.0', '1')
        with self.assertRaisesRegex(RuntimeError, 'hardware-identity journal'):
            expected_saved_address('V5.4.0', 'V5.3.0', '1')
        self.assertEqual(expected_saved_address('V5.3.0', 'V5.4.0', '1'), '1')
        self.assertEqual(expected_saved_address('V5.4.0', 'V5.4.0', '32'), '32')

    def test_dated_serial_downgrade_stops_before_reload_or_reset(self):
        import tempfile
        with tempfile.TemporaryDirectory() as directory:
            args=SimpleNamespace(binary=Path(directory)/'firmware.bin',serial='2649001',version='V5.4.0',port='COM10',usb_serial='UID')
            identity='A2D Electronics,4CH Isolated ADC,2649001,FW:V5.5.0 HW:1.0'
            state={'identity':identity,'usb_serial':'UID','usb_location':'1-X','queries':{'CAL? 0':'saved','INSTR:RS485?':'1'}}
            descriptor=SimpleNamespace(device='COM10',serial_number='UID',location='1-X');connection=MagicMock()
            with patch('usb_upload.check_image'),patch('usb_upload.snapshot',return_value=state), \
                 patch('usb_upload.identify',return_value=(connection,descriptor,identity)), \
                 patch('usb_upload.read_snapshot') as reload,patch('usb_upload.reset_to_bootloader') as reset, \
                 patch('usb_upload.subprocess.run') as process:
                with self.assertRaisesRegex(RuntimeError,'YYWWNNN'):update(args)
            reload.assert_not_called();reset.assert_not_called();process.assert_not_called()

    def test_manufacturing_provisions_serial_and_hardware_then_reloads(self):
        before=b'A2D Electronics,4CH Isolated ADC,UNASSIGNED,FW:V5.4.0 HW:UNASSIGNED\r\n'
        after=b'A2D Electronics,4CH Isolated ADC,0123,FW:V5.4.0 HW:2.3\r\n'
        connection=MagicMock();connection.__enter__.return_value=connection
        connection.readline.side_effect=[before,b'0,"No error"\r\n',after,after,b'0,"No error"\r\n']
        descriptor=SimpleNamespace(device='COM10',serial_number='UID',location='1-X')
        with patch('provision_identity.list_ports.comports',return_value=[descriptor]),patch('provision_identity.serial.Serial',return_value=connection):
            result=provision('COM10','0123','UID','1-X',hardware_revision='2.3')
        self.assertTrue(result['passed'])
        self.assertIn(unittest.mock.call(b'SYST:SER:SET 0123,2.3\n'),connection.write.call_args_list)
        self.assertEqual(result['after'],after.decode().strip())

    def test_meter_capture_crc_and_scale(self):
        packet = bytes.fromhex('aa04b5cd0700c75e0000500c4500014901b5cd0700c75e0000510c4500014901b5cd0700c75e0000510c4500014901b5cd0700c75e0000500c450001490100f7')
        values = samples(packet)
        self.assertEqual(len(values), 4)
        self.assertEqual(values[0][:2], (5.11413, .24263))
        self.assertAlmostEqual(values[0][2], 5.11413*.24263)
        self.assertEqual(values[0][3], 32.9)
        damaged = bytearray(packet)
        damaged[8] ^= 1
        with self.assertRaises(ValueError):
            samples(damaged)
        self.assertEqual(command(0x81)[-1], 0x8e)
        self.assertEqual(command(0x82)[-1], 0x96)
        self.assertEqual(command(0x83)[-1], 0x9e)
        with self.assertRaises(ValueError):
            command(0x85)  # Voltage/protocol-trigger commands must never be sent.


if __name__ == '__main__':
    unittest.main()
