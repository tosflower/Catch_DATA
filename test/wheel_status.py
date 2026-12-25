"""With GNSS unplugged, inspect encoder data or inhibit drive until reset."""
import argparse
import serial
import time

parser=argparse.ArgumentParser()
parser.add_argument("port")
parser.add_argument("--lock",action="store_true",help="Disable motor output until reboot")
parser.add_argument("--seconds",type=float,default=0)
args=parser.parse_args()
with serial.Serial(port=None, baudrate=115200,timeout=0.25) as port:
    port.dtr=port.rts=False
    port.port=args.port
    port.open()
    deadline=time.monotonic()+18
    last=None
    while time.monotonic()<deadline:
        port.write(b"$CAR,LOCK\r\n" if args.lock else b"$CAR,ENC?\r\n")
        line=port.readline(256)
        if line.startswith(b"ENC ") and (not args.lock or b"locked=1" in line):
            if last is None:
                deadline=time.monotonic()+args.seconds
            if line!=last:
                print(line.decode("ascii","replace").strip(),flush=True)
                last=line
        time.sleep(.12)
    if last is None:
        raise SystemExit("No matching encoder reply")
