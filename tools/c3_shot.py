#!/usr/bin/env python3
"""AI Passport 串口整屏回读：BD 行(base64 RGB565 BE, LV_COLOR_16_SWAP=1) -> PNG"""
import re, base64, time, argparse, struct, subprocess, serial
W, H = 240, 320

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--port', default='/dev/cu.usbmodem141201')
    ap.add_argument('--sec', type=float, default=34)
    ap.add_argument('-o', '--out', default='design/c3_page')
    a = ap.parse_args()
    s = serial.Serial(a.port, 115200, timeout=0.2)
    s.setDTR(False); s.setRTS(False)
    t0 = time.time(); buf = b''
    while time.time() - t0 < a.sec:
        d = s.read(65536)
        if d: buf += d
    s.close()

    frames, cur = [], None
    for line in buf.decode('utf8', 'ignore').split('\n'):
        line = line.strip()
        if not line.startswith('BD '): continue
        p = line.split(' ')
        if len(p) < 5: continue
        y, wpx, rows = int(p[1]), int(p[2]), int(p[3])
        if y >= H: continue
        rows = min(rows, H - y)
        try:
            raw = base64.b64decode(p[4] + '=' * (-len(p[4]) % 4), validate=False)
        except Exception:
            continue
        if y == 0:
            cur = {'pix': bytearray(W * H * 2), 'bands': 0}
            frames.append(cur)
        if cur is None: continue
        for r in range(rows):
            dst = ((y + r) * W) * 2
            cur['pix'][dst:dst + wpx * 2] = raw[r * wpx * 2:(r + 1) * wpx * 2]
        cur['bands'] += 1

    full = [f for f in frames if f['bands'] >= 7]
    print(f'frames={len(frames)} full={len(full)}')
    pad = (-(W * 3)) % 4
    for i, f in enumerate(full):
        pix = f['pix']; rows = []
        for y in range(H - 1, -1, -1):
            b = y * W * 2; row = bytearray()
            for x in range(W):
                v = (pix[b + x * 2] << 8) | pix[b + x * 2 + 1]
                r = ((v >> 11) & 31) * 255 // 31
                g = ((v >> 5) & 63) * 255 // 63
                bl = (v & 31) * 255 // 31
                row += bytes((bl, g, r))
            rows.append(bytes(row) + b'\0' * pad)
        body = b''.join(rows)
        hdr = b'BM' + struct.pack('<IHHI', 14 + 40 + len(body), 0, 0, 54)
        info = struct.pack('<IiiHHIIiiII', 40, W, H, 1, 24, 0, len(body), 2835, 2835, 0, 0)
        bmp = f'/tmp/c3shot_{i+1}.bmp'
        open(bmp, 'wb').write(hdr + info + body)
        out = f'{a.out}{i+1}.png'
        subprocess.run(['sips', '-s', 'format', 'png', bmp, '--out', out],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        print(out)

if __name__ == '__main__':
    main()
