"""Send console commands to the board and save what it answers.
usage: board.py OUT.log [--flash BIN] [--wait S] "cmd1" "cmd2@SECONDS" ...   (default 3 s per command)
Wi-Fi name and secret values are masked before anything is written."""
import configparser, os, shutil, sys, time, serial
a = sys.argv[1:]; out = a.pop(0); binf = None; wait = 25.0; cmds = []
while a:
    x = a.pop(0)
    if x == "--flash": binf = a.pop(0)
    elif x == "--wait": wait = float(a.pop(0))
    else: cmds.append(x)
c = configparser.ConfigParser(interpolation=None)
c.read(os.path.expanduser("~/bca182-secrets/secrets.ini"), encoding="utf-8-sig")
hide = sorted({v.strip() for s in c.sections() for k, v in c[s].items() if len(v.strip()) >= 6 and k != "lan_ip"}, key=len, reverse=True)
s = serial.Serial(); s.port = "COM3"; s.baudrate = 115200; s.timeout = 0.05; s.open(); s.set_buffer_size(rx_size=1 << 20); s.reset_input_buffer()
b = b""
def rd(t):
    global b
    e = time.time() + t
    while time.time() < e: b += s.read(65536)
if binf: shutil.copyfile(binf, "F:/firmware.bin"); rd(wait)
for x in cmds:
    n, _, t = x.partition("@"); s.write(n.encode() + b"\r\n"); rd(float(t or 3))
t = b.decode("utf-8", "replace").replace("\r", "")
for h in hide: t = t.replace(h, "<hidden>")
open(out, "a", encoding="utf-8").write(time.strftime("# PC time %Y-%m-%d %H:%M:%S\n") + t + "\n"); sys.stdout.reconfigure(encoding="utf-8"); print(t)
