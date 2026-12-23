"""Saves the output of the console command `micdump <s>` (build env rt_spark_micdump) as a WAV file.

Usage: python micdump.py COM3 5 out.wav        (needs pyserial; close every other serial monitor first)
For verification only. Record nobody without asking, and delete the file afterwards.
"""
import re
import sys
import time
import wave

import serial

port, seconds, name = sys.argv[1], int(sys.argv[2]), sys.argv[3]
with serial.Serial(port, 115200, timeout=3) as s:
    s.reset_input_buffer()
    s.write(f"micdump {seconds}\r\n".encode())
    for _ in range(50):
        line = s.readline().decode("ascii", "replace")
        m = re.search(r"MICDUMP bytes=(\d+) rate=(\d+) baud=(\d+)", line)
        if m:
            break
    else:
        sys.exit("no answer: is this the rt_spark_micdump build?")
    total, rate, baud = map(int, m.groups())
    time.sleep(0.1)
    s.baudrate = baud
    data = bytearray()
    while len(data) < total:
        part = s.read(min(4096, total - len(data)))
        if not part:
            break
        data += part
    s.baudrate = 115200
    print(s.readline().decode("ascii", "replace").strip())
print(f"{len(data)} of {total} bytes")
if len(data) != total:
    sys.exit("incomplete: nothing saved")
with wave.open(name, "wb") as w:
    w.setnchannels(1)
    w.setsampwidth(2)
    w.setframerate(rate)
    w.writeframes(data)
