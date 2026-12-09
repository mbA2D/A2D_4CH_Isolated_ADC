import struct
import sys
from pathlib import Path
import unittest
import zlib
sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
from migrate_development_identity import decode_record, active_record, verify_migrated


def record(serial, sequence=1, *, magic=0x36444341, offset=.03125321):
    raw=struct.pack('<II8fIII',magic,sequence,2.752341,offset,2.8,0,2.9,0,2.7,0,17,0x00020003,serial)
    return (raw+struct.pack('<II',zlib.crc32(raw),0xc0dec0de)).hex()


class ServiceRecordTests(unittest.TestCase):
    def test_exact_metadata_preservation(self):
        before=[decode_record(record(0x40000001,i)) for i in (1,2)]
        after=[decode_record(record(0xc0000000|2650001,i)) for i in (3,4)]
        verify_migrated(before,after,'2650001')
        self.assertEqual(active_record(before)['sequence'],2)

    def test_legacy_fallback_is_only_allowed_before_migration(self):
        text=record(1,magic=0x35444341)
        with self.assertRaises(RuntimeError):decode_record(text)
        self.assertEqual(decode_record(text,allow_legacy=True)['serial_word'],0x40000001)

    def test_corrupt_or_unlocked_record_is_rejected(self):
        for text in ('00','zz',record(1),record(0xffffffff),record(0x40000001)[:-2]+'00'):
            with self.subTest(text=text):
                with self.assertRaises(RuntimeError):decode_record(text)

    def test_wrong_identity_or_one_bit_coefficient_change_is_rejected(self):
        before=[decode_record(record(0x40000001))]*2
        for bad in (record(0xc0000000|2650002),record(0xc0000000|2650001,offset=.03125322)):
            after=[decode_record(record(0xc0000000|2650001)),decode_record(bad)]
            with self.assertRaises(RuntimeError):verify_migrated(before,after,'2650001')

    def test_active_sequence_wrap_matches_firmware(self):
        a=decode_record(record(0x40000001,0xffffffff));b=decode_record(record(0x40000001,0))
        self.assertIs(active_record([a,b]),b)
        self.assertIs(active_record([b,a]),b)


if __name__=='__main__':unittest.main()
