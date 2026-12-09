"""Verify USB global routing to local RS485 channels on the identified hub units."""
import argparse
from pathlib import Path
import rs485_link_test as base


class AddressingTest(base.Test):
    def direction(self, master, peer, cycles):
        super().direction(master, peer, cycles)
        self.command(master, 'INSTR:RS485:SET 1')
        gains=['1','2','4','8']
        try:
            for local,gain in enumerate(gains,1):
                self.command(peer,f'INSTR:GAIN {gain},{local}')
            self.command(peer,'INSTR:DR 240,0')
            self.command(peer,'INSTR:MODE 1,0')
            for address in range(2,33):
                self.command(peer,f'INSTR:RS485:SET {address}')
                for local in range(1,5):
                    for header in base.HEADERS:
                        self.compare(master,peer,address,header,local)
                    # A remote setter must affect exactly this peer input.
                    global_channel=(address-1)*4+local
                    alternate='2' if gains[local-1]!='2' else '4'
                    wanted=gains.copy();wanted[local-1]=alternate
                    for values in (wanted,gains):
                        self.command(master,f'INSTR:GAIN {values[local-1]},{global_channel}')
                        # An ordered query on the same RS485 stream proves that
                        # the peer executed the silent setter before USB readback.
                        if self.forwarded(master,f'INSTR:GAIN? {global_channel}')!=values[local-1]:
                            raise RuntimeError('Global USB setter failed remote readback')
                        if self.query(peer,'INSTR:GAIN? 0')!=','.join(values):
                            raise RuntimeError('Global USB setter changed an unintended input')
                    self.counts['all_address_checked_setters']+=2
                self.no_errors(peer);self.no_errors(master)
                self.counts['all_address_channel_matrix_boards']+=1
            if self.query(master,'INSTR:GAIN? 0')!=','.join(self.units[master]['before']['configuration']['GAIN']):
                raise RuntimeError('Remote routing affected the USB gateway')
            self.phases.append({'master':master,'peer':peer,'matrix':'USB channels5..128 / RS485 destinations2..32, local channels1..4','passed':True})
            print(f'PASS {master}->{peer}: all31 remote addresses, all124 USB channels and exact setter targets',flush=True)
        finally:
            self.restore_settings()


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cycles',type=int,default=240)
    parser.add_argument('--version',default='V5.7.0')
    parser.add_argument('--output',type=Path,required=True)
    args=parser.parse_args()
    if args.cycles<24:parser.error('Use at least24 cycles')
    base.Test=AddressingTest
    base.run(args)
