#!/usr/bin/env python3
# 生成 5 张浅色系宣传海报：真实设备截屏 + 排版文字
from PIL import Image, ImageDraw, ImageFont, ImageFilter
import os

W, H = 1080, 1920
BASE = os.path.dirname(os.path.abspath(__file__))
SHOT = os.path.join(BASE, 'screens')

FB = '/System/Library/Fonts/Hiragino Sans GB.ttc'
def bold(sz): return ImageFont.truetype(FB, sz, index=2)
def reg(sz):  return ImageFont.truetype(FB, sz, index=0)

CREAM = (251, 246, 234)
MINT = (222, 240, 231)
INK = (18, 59, 51)
MUTED = (93, 123, 114)
GREEN = (35, 160, 107)
ORANGE = (224, 122, 63)
WHITE = (255, 255, 255)

def gradient_bg():
    img = Image.new('RGB', (W, H), CREAM)
    d = ImageDraw.Draw(img)
    for y in range(H):
        t = y / H
        c = (int(251 - 6 * t), int(246 - 2 * t), int(234 + 8 * t))
        d.line([(0, y), (W, y)], fill=c)
    # 柔和色块
    ov = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    od = ImageDraw.Draw(ov)
    od.ellipse([760, -180, 1250, 310], fill=MINT + (255,))
    od.ellipse([-160, 1500, 380, 2040], fill=(236, 226, 205, 255))
    ov = ov.filter(ImageFilter.GaussianBlur(40))
    img = Image.alpha_composite(img.convert('RGBA'), ov).convert('RGB')
    return img

def pill(d, xy, text, fnt, fg, bg, padx=22, pady=10, r=28):
    box = d.textbbox((0, 0), text, font=fnt)
    w, h = box[2] - box[0], box[3] - box[1]
    x, y = xy
    d.rounded_rectangle([x, y, x + w + padx * 2, y + h + pady * 2], r, fill=bg)
    d.text((x + padx, y + pady - box[1]), text, font=fnt, fill=fg)
    return w + padx * 2

def wrap(d, text, fnt, maxw):
    lines, cur = [], ''
    for ch in text:
        if ch == '\n':
            lines.append(cur); cur = ''; continue
        if d.textlength(cur + ch, font=fnt) <= maxw:
            cur += ch
        else:
            lines.append(cur); cur = ch
    lines.append(cur)
    return lines

def draw_shot(img, path, top, scale=2.85, accent=GREEN):
    d = ImageDraw.Draw(img)
    sw, sh = int(240 * scale), int(320 * scale)
    card_w, card_h = int(sw + 80), int(sh + 80)
    x = int((W - card_w) // 2)
    # 阴影
    sh_layer = Image.new('RGBA', (W, H), (0, 0, 0, 0))
    sd = ImageDraw.Draw(sh_layer)
    sd.rounded_rectangle([x + 6, top + 18, x + card_w + 6, top + card_h + 18], 34, fill=(18, 59, 51, 55))
    sh_layer = sh_layer.filter(ImageFilter.GaussianBlur(26))
    img.paste(Image.alpha_composite(img.convert('RGBA'), sh_layer).convert('RGB'), (0, 0))
    d = ImageDraw.Draw(img)
    d.rounded_rectangle([x, top, x + card_w, top + card_h], 34, fill=WHITE)
    # 屏幕
    shot = Image.open(path).convert('RGB').resize((sw, sh), Image.LANCZOS)
    mask = Image.new('L', shot.size, 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, shot.size[0] - 1, shot.size[1] - 1], 18, fill=255)
    img.paste(shot, (x + 40, top + 40), mask)
    # 真机截屏角标
    f = reg(24)
    pill(d, (x + card_w - 176, top - 20), '真机截屏', f, WHITE, accent, padx=18, pady=8, r=24)
    return top + card_h

def poster(fname, kicker, title, sub, tips, shot, accent=GREEN, badge=None, chips=None):
    img = gradient_bg()
    d = ImageDraw.Draw(img)
    f_kick = reg(28)
    d.text((72, 88), kicker, font=f_kick, fill=MUTED)
    if badge:
        f_b = bold(32)
        bw = d.textlength(badge, font=f_b) + 56
        d.rounded_rectangle([W - 72 - bw, 76, W - 72, 138], 31, fill=accent)
        d.text((W - 72 - bw + 28, 94), badge, font=f_b, fill=WHITE)

    f_t = bold(90)
    y = 160
    for ln in title.split('\n'):
        d.text((72, y), ln, font=f_t, fill=INK)
        y += 112
    f_s = reg(38)
    for ln in wrap(d, sub, f_s, W - 144):
        d.text((72, y + 8), ln, font=f_s, fill=MUTED)
        y += 54
    f_tip = reg(28)
    y += 18
    for t in tips:
        d.ellipse([74, y + 8, 92, y + 26], fill=accent)
        d.text((110, y), t, font=f_tip, fill=INK)
        y += 44

    if chips:
        f_c = reg(26)
        cx = 74
        cy = y + 16
        for c in chips:
            tw = d.textlength(c, font=f_c)
            d.rounded_rectangle([cx, cy, cx + tw + 44, cy + 52], 26, fill=MINT, outline=(18, 59, 51, 30))
            d.text((cx + 22, cy + 8), c, font=f_c, fill=INK)
            cx += tw + 60
    top = 660
    end = draw_shot(img, os.path.join(SHOT, shot), top, accent=accent)
    d = ImageDraw.Draw(img)
    d.line([(72, end + 56), (W - 72, end + 56)], fill=(18, 59, 51, 40), width=2)
    f_f = reg(26)
    d.text((72, end + 74), '喵喵拓竹伴侣 · 拓竹打印机只读看板', font=f_f, fill=MUTED)
    right = '老猫出品 · AI Passport'
    d.text((W - 72 - d.textlength(right, font=f_f), end + 74), right, font=f_f, fill=MUTED)
    img.save(os.path.join(BASE, fname), quality=95)
    print(fname, img.size)

poster('01_主海报_关于页.png', 'AI PASSPORT · ESP32-C3',
       '喵喵拓竹伴侣', 'V0.9 · 一屏看住你的拓竹打印机',
       ['P2S / X1 / P1S / A1 / H2D 系列都能用', '云端只读，绝不下发任何指令'],
       'about.png', accent=GREEN, badge='V0.9',
       chips=['240×320 小屏', 'UP / DOWN / OK', '云端只读'])

poster('02_首页_状态一眼看清.png', '01 / 首页看板',
       '打印机状态\n一眼看清',
       '进度、层数、喷嘴和热床，全在这块小屏上',
       ['真机界面，开机即连', '完成后自动停在结果页'],
       'home.png', accent=(56, 132, 220), badge='真机实拍')

poster('03_温度页.png', '02 / 温度',
       '四路温度\n随手可查',
       '喷嘴、热床、腔体、热端，还有 AMS 环境',
       ['短按刷新，长按回首页', '喷嘴规格与材料建议同屏'],
       'temp.png', accent=(224, 122, 63))

poster('04_AMS耗材.png', '03 / 耗材',
       '余料与烘干\n心里有数',
       'AMS 2 Pro 与 AMS HT 的料位、湿度和烘干温度',
       ['四槽余料一屏排开', '湿度、腔温、待烘干一眼识别'],
       'ams.png', accent=(35, 160, 107))

poster('05_云端设置.png', '04 / 拓竹云',
       '手机登录拓竹云\n出门也能看',
       '连上热点就能登录，只读同步打印机状态',
       ['扫码/网址配网，小白也能连', '账号、WiFi、亮度都能在屏上调'],
       'settings.png', accent=(18, 122, 114))
