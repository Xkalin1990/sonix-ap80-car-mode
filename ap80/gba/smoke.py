#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Own synthetic GBA cartridge, no Nintendo logo, BIOS, or commercial game.
Exercises actual gpSP worker protocol, RGB565 rendering, shoulder input, PCM,
save/load, frameskip, and clean termination on native Linux or qemu-mipsel."""
import argparse, mmap, os, pathlib, socket, struct, subprocess, tempfile, time

def make_rom(path):
    data=bytearray(32768)
    struct.pack_into("<I",data,0,0xEA00002E)  # branch to 0xc0
    data[0xa0:0xac]=b"SONIX TEST  "
    data[0xac:0xb0]=b"ST01"
    data[0xb0:0xb2]=b"00"
    data[0xb2]=0x96
    data[0xbd]=(-sum(data[0xa0:0xbd])-0x19)&255
    # ARMv4T: mode 3 BG2, loop writes pixel zero red; L=green, R=blue.
    code=[
       0xE59F0030,0xE59F1030,0xE1C010B0,0xE59F2030,0xE59F4030,
       0xE1D230B0,0xE3A0501F,0xE3130C02,0x059F5024,0xE3130C01,
       0x059F5020,0xE1C450B0,0xEAFFFFF7,0xE1A00000,
       0x04000000,0x00000403,0,0x04000130,0x06000000,0x000003E0,0x00007C00,
    ]
    struct.pack_into("<"+"I"*len(code),data,0xc0,*code)
    path.write_bytes(data)

def main():
    parser=argparse.ArgumentParser()
    parser.add_argument("--make-rom",type=pathlib.Path)
    parser.add_argument("worker",nargs="*")
    a=parser.parse_args()
    if a.make_rom:
        make_rom(a.make_rom);return
    assert a.worker
    with tempfile.TemporaryDirectory() as d:
        d=pathlib.Path(d);rom=d/"test.gba";make_rom(rom)
        sav=d/"test.sav";state=d/"test.state1"
        parent,child=socket.socketpair(socket.AF_UNIX,socket.SOCK_SEQPACKET)
        parent.settimeout(10)
        size=8+240*160*2+1100*2*2
        with tempfile.TemporaryFile() as file:
          file.truncate(size)
          with mmap.mmap(file.fileno(),size) as buf:
            cmd=a.worker+[str(child.fileno()),str(file.fileno()),str(rom),str(sav),str(state),str(d)]
            p=subprocess.Popen(cmd,pass_fds=(child.fileno(),file.fileno()))
            child.close()
            def ack():
                assert struct.unpack("=II",parent.recv(8))==(1,1)
            def request(op,keys=0,skip=0):
                parent.sendall(struct.pack("=IIII",1,op,keys,skip));ack()
            def sample(keys=0,skip=0):
                request(1,keys,skip)
                audio,valid=struct.unpack_from("=II",buf)
                assert audio<=1100
                return audio,valid,struct.unpack_from("=H",buf,8)[0]
            try:
                ack()
                for _ in range(6):red=sample()
                for _ in range(6):green=sample(0x100)
                for _ in range(6):blue=sample(0x200)
                print("RGB565 input:",red,green,blue,flush=True)
                assert all(x[1] and x[0]>0 for x in (red,green,blue))
                assert len({red[2],green[2],blue[2]})==3
                assert red[2]>>11 > (red[2]&31)
                assert (green[2]>>5)&63 > (green[2]>>11)
                assert (blue[2]&31) > (blue[2]>>11)
                request(2);assert state.stat().st_size>0
                request(3)
                seen=[sample(0,1)[1] for _ in range(8)]
                assert 0 in seen and 1 in seen, seen
                request(4);assert p.wait(timeout=5)==0
                assert sav.stat().st_size==128*1024
                print("GBA protocol, generated ROM, RGB565 L/R, PCM, state, frameskip and exit PASS")
                # A malformed prior save must not become blank SRAM on exit.
                sentinel=b"old-save-format-or-damaged-data"
                sav.write_bytes(sentinel)
                bad_parent,bad_child=socket.socketpair(socket.AF_UNIX,socket.SOCK_SEQPACKET)
                bad_parent.settimeout(10)
                bad_p=subprocess.Popen(a.worker+[str(bad_child.fileno()),str(file.fileno()),str(rom),str(sav),str(state),str(d)],
                                      pass_fds=(bad_child.fileno(),file.fileno()))
                bad_child.close()
                try:
                    assert struct.unpack("=II",bad_parent.recv(8))==(1,0)
                    assert bad_p.wait(timeout=5)!=0
                    assert sav.read_bytes()==sentinel
                    print("Incompatible SRAM preserved; launch refused PASS")
                finally:
                    if bad_p.poll() is None:bad_p.kill();bad_p.wait()
                    bad_parent.close()

            finally:
                if p.poll() is None:p.kill();p.wait()
                parent.close()
if __name__=="__main__":main()
