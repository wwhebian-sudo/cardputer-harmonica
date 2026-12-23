# -*- coding: utf-8 -*-
"""离线合成真实口琴音色：生成 20 个孔位采样(嵌入固件) + 试听 demo wav"""
import math, wave, struct, random, os, sys

SR = 22050
random.seed(20261210)

# ---- Paddy-STD C 调口琴 20 个音 (吹10 + 吸10) ----
BLOW = [261.63, 329.63, 440.00, 523.25, 659.26, 783.99, 1046.50, 1318.51, 1567.98, 2093.00]
DRAW = [293.66, 392.00, 493.88, 587.33, 698.46, 880.00, 987.77, 1174.66, 1396.91, 1760.00]

def one_pole_lp(x, fc):
    a = 1.0 - math.exp(-2 * math.pi * fc / SR)
    y = 0.0
    out = []
    for v in x:
        y += a * (v - y)
        out.append(y)
    return out

def synth_note(f0, is_draw, idx):
    """合成一个音: 攻击段(起吹噪声+爬升) + 环路段(周期性, 可无缝循环)"""
    # 低音更"气声"、起音慢; 高音更亮、起音快
    reg = idx / 19.0                      # 0=低音区 1=高音区
    bright     = 0.75 - 0.30 * reg        # 谐波衰减指数
    formant_hz = 1600 + 700 * reg         # 共振峰中心
    formant_bw = 620 + 260 * reg
    noise_sus  = (0.055 - 0.022 * reg) * (1.15 if is_draw else 1.0)  # 持续气息噪声
    attack_ms  = 90 - 45 * reg            # 起音时长
    wobble     = 0.045                    # 振幅晃动深度(簧片不稳定感)

    k = max(2, round(0.42 * f0))          # 环路 = 整数个基频周期 → 无缝
    loop_len = int(round(k * SR / f0))
    attack_len = max(64, int(SR * attack_ms / 1000))
    total = attack_len + loop_len
    loop_start = attack_len
    loop_end = total

    # 晃动频率取环路整数分频 → 环路内周期一致, 保证无缝
    m = max(1, round(5.2 * loop_len / SR))
    fw = m * SR / loop_len
    wob_phi = random.uniform(0, 2 * math.pi)

    # 谐波表: 自由簧片 = 奇偶谐波都有, 谐波数越多越弱, 共振峰区增强
    n_max = min(28, int(SR / 2 / f0))
    harm = []
    for n in range(1, n_max + 1):
        fn = n * f0
        amp = (1.0 / n ** bright)
        amp *= 0.55 + 0.85 * math.exp(-((fn - formant_hz) ** 2) / (2 * formant_bw ** 2))
        amp += 0.22 * math.exp(-((fn - 3300) ** 2) / (2 * 950 ** 2))   # 高频毛刺感
        if is_draw:
            amp *= 1.06  # 吸音略亮
        # 每个谐波±8%随机(簧片个体差异)
        amp *= 0.92 + 0.16 * random.random()
        ph = random.uniform(0, 2 * math.pi)
        harm.append((fn, amp, ph))

    # 气息噪声: 白噪声带通 900~3400Hz
    raw_n = [random.uniform(-1, 1) for _ in range(total)]
    lp1 = one_pole_lp(raw_n, 3400)
    lp2 = one_pole_lp(lp1, 700)
    noise = [a - b for a, b in zip(lp1, lp2)]
    # 噪声环路接缝交叉淡化(噪声非周期, 淡化消除爆点)
    cf = min(256, loop_len // 4)
    for i in range(cf):
        w = i / cf
        p = loop_end - cf + i
        noise[p] = (1 - w) * noise[p] + w * noise[loop_start + i]

    out = [0.0] * total
    for j in range(total):
        t = j / SR
        in_attack = j < attack_len
        # 振幅包络: 起音爬升(略带曲线)
        if in_attack:
            r = j / attack_len
            env = r ** 0.65
        else:
            env = 1.0
        # 簧片晃动(全段连续, 周期化)
        env *= 1.0 + wobble * math.sin(2 * math.pi * fw * t + wob_phi)
        # 谐波叠加
        s = 0.0
        for fn, amp, ph in harm:
            s += amp * math.sin(2 * math.pi * fn * t + ph)
        s *= env
        # 噪声包络: 起吹强脉冲 → 衰减到持续气声
        if in_attack:
            ne = 0.28 + 0.72 * math.exp(-j / (SR * 0.045))
        else:
            ts = (j - attack_len) / SR
            ne = noise_sus + 0.30 * math.exp(-ts / 0.06)   # 攻击尾 Noise 残留
        out[j] = s + noise[j] * ne
    # 归一化
    peak = max(abs(min(out)), max(out)) or 1.0
    g = 0.70 / peak
    pcm = [max(-32767, min(32767, int(v * g * 32767))) for v in out]
    return pcm, loop_start, loop_end

notes = []
for i, f in enumerate(BLOW):
    notes.append((f, True, i))
for i, f in enumerate(DRAW):
    notes.append((f, False, i))

samples = []
for f, is_blow, idx in notes:
    pcm, ls, le = synth_note(f, is_blow, idx)
    samples.append((pcm, ls, le, f, is_blow))
    print(f"note f0={f:8.2f} blow={is_blow} len={len(pcm):5d} loop=[{ls},{le}] {len(pcm)*2/1024:.1f}KB")

# ---- 生成固件头文件 ----
out_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
demo_dir = os.path.join(out_dir, "demo")
os.makedirs(demo_dir, exist_ok=True)
hdr = os.path.join(out_dir, "harmonica_samples.h")
with open(hdr, "w", encoding="utf-8") as fp:
    fp.write("// 自动生成: 离线合成的口琴簧片采样 (SR=%dHz int16)\n" % SR)
    fp.write("#pragma once\n#include <stdint.h>\n\n")
    fp.write("#define HARM_SR %d\n#define HARM_COUNT %d\n\n" % (SR, len(samples)))
    names = []
    for i, (pcm, ls, le, f, is_blow) in enumerate(samples):
        nm = "HS_%s%d" % ("B" if is_blow else "D", i % 10)
        names.append(nm)
        fp.write("static const int16_t %s[%d] = {" % (nm, len(pcm)))
        for j, v in enumerate(pcm):
            if j % 12 == 0:
                fp.write("\n  ")
            fp.write("%d," % v)
        fp.write("\n};\n\n")
    fp.write("struct HarmSample { const int16_t* data; int len; int loopStart; int loopEnd; float hz; };\n")
    fp.write("static const HarmSample HARM_SAMPLES[HARM_COUNT] = {\n")
    for i, (pcm, ls, le, f, is_blow) in enumerate(samples):
        fp.write("  { %s, %d, %d, %d, %.2ff },\n" % (names[i], len(pcm), ls, le, f))
    fp.write("};\n")
print("header written:", hdr, os.path.getsize(hdr) // 1024, "KB")

# ---- 渲染试听 demo (小星星 G 调转位 + 和弦, 全部用口琴可用音) ----
NAME2F = {"C4":261.63,"D4":293.66,"E4":329.63,"F4":349.23,"G4":392.00,"A4":440.00,"B4":493.88,
          "C5":523.25,"D5":587.33,"E5":659.26,"F5":698.46,"G5":783.99,"A5":880.00,"B5":987.77,"C6":1046.50}

def pick(f_target):
    """选最接近的采样(半音距离最近)"""
    best, bd = None, 1e9
    for pcm, ls, le, f, _ in samples:
        d = abs(12 * math.log2(f_target / f))
        if d < bd:
            bd, best = d, (pcm, ls, le, f)
    return best

def play(out, pcm, ls, le, ratio, start, dur, gain=1.0):
    n = int(dur * SR)
    rel = int(0.06 * SR)
    pos = 0.0
    for i in range(n):
        p = start + i
        if p >= len(out):
            break
        if i < n - rel:
            g = gain
        else:
            g = gain * max(0.0, (n - i) / rel)   # 释放淡化
        i0 = int(pos)
        fr = pos - i0
        if i0 + 1 < ls:
            v = pcm[i0] * (1 - fr) + pcm[i0 + 1] * fr
        else:  # 环路区内插值(考虑回绕)
            j0 = ls + (i0 - ls) % (le - ls)
            j1 = ls + (j0 - ls + 1) % (le - ls)
            v = pcm[j0] * (1 - fr) + pcm[j1] * fr
        pos += ratio
        out[p] += v * g

melody = [("G4", .25), ("G4", .25), ("D5", .5), ("D5", .25), ("E5", .25), ("E5", .5),
          ("D5", .5), ("C5", .25), ("C5", .25), ("B4", .5), ("B4", .25), ("A4", .5),
          ("A4", .25), ("G4", .75)]
demo_len = int(6.4 * SR)
demo = [0.0] * demo_len
t = 0.05
for nm, dur in melody:
    f = NAME2F[nm]
    pcm, ls, le, f0 = pick(f)
    ratio = f / f0
    play(demo, pcm, ls, le, ratio, int(t * SR), dur + 0.06, 0.8)
    t += dur
# 结尾吹奏和弦: 1-4 孔吹 = C4 E4 A4 C5
t = t + 0.1
for f in [261.63, 329.63, 440.00, 523.25]:
    pcm, ls, le, f0 = pick(f)
    play(demo, pcm, ls, le, f / f0, int(t * SR), 1.1, 0.55)
peak = max(abs(min(demo)), max(demo)) or 1.0
g = 32000 / peak
with wave.open(os.path.join(demo_dir, "harmonica_demo.wav"), "wb") as w:
    w.setnchannels(1); w.setsampwidth(2); w.setframerate(SR)
    w.writeframes(b"".join(struct.pack("<h", max(-32767, min(32767, int(v * g)))) for v in demo))
print("demo wav written")
