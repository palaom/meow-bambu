#!/bin/bash
# 生成 AI Passport(C3) 用的 12/16/24/28/30/40 中文子集字库
set -e
cd "$(dirname "$0")/.."
FONT=${FONT:-/tmp/f.otf}
python3 - <<'PY'
import glob, re
chars=set()
pat=re.compile(r'"((?:[^"\\]|\\.)*)"')
for f in glob.glob('passport/main/**/*.[ch]', recursive=True):
    if '/fonts/' in f or '/icons/' in f: continue
    for line in open(f, encoding='utf8', errors='ignore'):
        if line.lstrip().startswith(('/*', '*', '//')): continue
        for m in pat.finditer(line):
            for ch in m.group(1):
                if ord(ch) > 0x7E: chars.add(ch)
chars |= set('°·×—→、，。：；！？（）《》“”‘’…％±℃')
print('子集字符数:', len(chars))
open('/tmp/syms_c3.txt','w').write(''.join(sorted(chars)))
PY
for SZ in 14 16 18 20 24 28 30 40; do
  npx -y lv_font_conv@1.5.2 --font "$FONT" --size $SZ --bpp 4 \
    --format lvgl --lv-include lvgl.h -o "passport/main/fonts/ui_font_$SZ.c" \
    --range 0x20-0x7E --symbols "$(cat /tmp/syms_c3.txt)" --force-fast-kern-format
done
ls -l passport/main/fonts/*.c
