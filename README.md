<!-- en-overview-added -->
> **English Overview** · *Full Chinese documentation is preserved below.*

# cardputer-harmonica

10-hole harmonica simulator v2 with offline-synthesized reed sample engine and Paddy Richter tuning for **M5Stack Cardputer ADV**.

- **Hardware / Platform**: M5Stack Cardputer ADV (ESP32-S3)
- **Author**: [Hebian (`wwhebian-sudo`)](https://github.com/wwhebian-sudo)

---

# Cardputer ADV 十孔口琴模拟器 v2（全真音色版）

用 M5Stack Cardputer ADV 模拟十孔布鲁斯口琴。**v2 采用离线合成的簧片采样引擎**（含起吹瞬态、气息噪声、簧片晃动、共振峰音色），通过自管 I2S + ES8311 实时变调播放，音色远比 v1 的波形合成接近真实口琴。开机默认 **Paddy 标准调音（3 孔吹音改 A）**，对应 HOHNER Special 20 Paddy 款。

- `harmonica_samples.h`：嵌入固件的 20 个孔位采样（22.05kHz int16，约 640KB），由 `tools/gen_samples.py` 离线生成，改音色参数后重跑该脚本即可重新生成
- `demo/harmonica_demo.wav`：采样引擎渲染的试听样张（PC 上可先听再决定参数）

## 硬件

- M5Stack Cardputer ADV（ESP32-S3FN8 + ES8311 编解码 + 1W 喇叭 + 56 键键盘 + 1.14" LCD）
- 无需外接任何元件，USB-C 供电即可

## 依赖

Arduino IDE 中安装：

1. **M5Cardputer**（库管理器搜 `M5Cardputer`，会自动带上 M5Unified / M5GFX）
2. ESP32 开发板支持包（ESP32S3 Dev Module）

开发板设置：

- Board: `ESP32S3 Dev Module`
- USB CDC On Boot: `Enabled`
- Upload Speed: `921600`
-端口选 Cardputer 的 USB-C 串口

## 烧录

1. 把 `cardputer_harmonica.ino` 放在同名文件夹 `cardputer_harmonica/` 中（Arduino IDE 要求）
2. 用 USB-C 连接电脑，侧边电源开关拨到 **ON**
3. Arduino IDE 打开该 .ino，点上传
4. 如果上传失败：开关拨到 OFF，按住 **G0** 键不放，接通/切换电源后松开，进入下载模式再传

开机后会听到一段上行音阶（G4-A4-B4-C5-D5），说明喇叭正常。

## 键盘映射

| 功能 | 按键 |
|---|---|
| 1～10 孔**吹**音 | `1 2 3 4 5 6 7 8 9 0` |
| 1～10 孔**吸**音 | `q w e r t y u i o p` |
| 压音（降 1 半音） | 按住 `a` + 吸音键 |
| 压音（降 2 半音） | 按住 `s` + 吸音键 |
| 压音（降 3 半音） | 按住 `d` + 吸音键 |
| 切换调音 | `Tab`（循环：Paddy标准 → Paddy替代 → Richter） |
| 颤音开关 | `空格`（真实的音高颤音 vibrato，非音量调制） |
| 倍频加厚 | `z`（叠加一个高八度轻声声道，音色更饱满） |
| 音量增减 | `,` / `.`（每次 ±8） |

压音只对 1～6 孔吸音生效（低音区），且**边按边弯**：先按住吸音键再按 A/S/D 可以实时弯音，符合真实压音手感。多键同时按下可吹和弦（最多 8 个声道）。每次按下的音有 ±3 音分随机微调，模拟真实簧片的个体差异。

## 三档调音表（C 调）

| 调音 | 吹音 | 吸音 |
|---|---|---|
| **Paddy 标准**（默认） | C E **A** C E G C E G C | D G B D F A B D F A |
| **Paddy 替代** | C E G C E G C E G C | D **A** B D F A B D F A |
| **Richter 标准** | C E G C E G C E G C | D G B D F A B D F A |

你那把 HOHNER SP20 Paddy 款对应第一行：**3 孔吹音是 A（低音 6）**。

## LCD 显示

```
Cardputer Harmonica  Paddy-STD
Hole   1  2  3  4  5  6  7  8  9 10
Blow  [1][2][3][4][5][6][7][8][9][0]
      C  E  A  C  E  G  C  E  G  C
Draw  [q][w][e][r][t][y][u][i][o][p]
      D  G  B  D  F  A  B  D  F  A
Play: A4 D5 ...
Bend:-1  Vib:ON  Vol:180  Wave:Saw
TAB:tune  A/S/D:bend  SPC:vib  Z:wave  ,/.:vol
```

正在按下的键会高亮成黄色边框。

## 已知限制

- **音色为高保真合成采样**：由物理特征模型离线渲染（自由簧片谐波结构 + 气息噪声 + 起吹瞬态 + 簧片晃动），接近但非实录。想再进一步可把 `tools/gen_samples.py` 换成实录采样数据源重新生成头文件。
- **压音音色不变**：弯音只变音高不变音色（真实压音时簧片音色也会变化）。
- **低音区音量偏小**：1W 喇叭对低频响应弱，插 3.5mm 耳机或外接音箱会明显改善。

## 后续可扩展

- 用 BMI270 姿态传感器做"倾斜吹气力度"控制
- 用麦克风 + 气流检测实现"真吹真吸"触发（需要外接气流传感器，Cardputer 自带麦克风只能测声音不能测气流方向）
- microSD 采样回放真实口琴音色
- 把 8 通道扩展到更多复音
