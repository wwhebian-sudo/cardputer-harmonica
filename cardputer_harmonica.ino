/*
 * Cardputer ADV — 十孔口琴模拟器 v2（全真音色版）
 * ---------------------------------------------------------------
 * 音频引擎：离线合成的簧片采样（含起吹瞬态/气息噪声/簧片晃动）
 *           自管 I2S + ES8311，实时线性插值变调播放
 * 支持：三档调音切换 / 压音(实时变调) / 颤音 / 8 复音 / 倍频加厚
 *
 * 硬件：M5Stack Cardputer ADV (ESP32-S3FN8 + ES8311 + 1W 喇叭)
 *       I2S: BCLK=41 WS=43 DOUT=42 (I2S_NUM_1, ES8311 MCLK=BCLK)
 *       ES8311 I2C: 0x18, In_I2C (SDA=8 SCL=9)
 * 依赖：M5Cardputer（内含 M5Unified / M5GFX）
 */

#include <M5Cardputer.h>
#include <math.h>
#include <string.h>
#include "driver/i2s.h"
#include "harmonica_samples.h"

// ============================================================
// 1. 音阶表（MIDI 音高，C4 = 60）
// ============================================================
enum Tuning { T_RICHTER = 0, T_PADDY_STD = 1, T_PADDY_ALT = 2, T_COUNT = 3 };

static const char* TUNING_NAMES[T_COUNT] = {
    "Richter  ",   // 标准：吹 CEGCEGCEGC / 吸 DGBDFABDFA
    "Paddy-STD",   // 标准 Paddy：第 3 孔吹音 G4 -> A4
    "Paddy-ALT"    // 替代 Paddy：第 2 孔吸音 G4 -> A4
};

static const uint16_t SCALE[T_COUNT][2][10] = {
    { // 0 Richter（标准）
        {60, 64, 67, 72, 76, 79, 84, 88, 91, 96},
        {62, 67, 71, 74, 77, 81, 83, 86, 89, 93}
    },
    { // 1 Paddy 标准：3 孔吹音 G4(67) -> A4(69)
        {60, 64, 69, 72, 76, 79, 84, 88, 91, 96},
        {62, 67, 71, 74, 77, 81, 83, 86, 89, 93}
    },
    { // 2 Paddy 替代：2 孔吸音 G4(67) -> A4(69)
        {60, 64, 67, 72, 76, 79, 84, 88, 91, 96},
        {62, 69, 71, 74, 77, 81, 83, 86, 89, 93}
    }
};

static const char* NOTE_NAMES[12] = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};

static const char BLOW_KEYS[10] = {'1','2','3','4','5','6','7','8','9','0'};
static const char DRAW_KEYS[10] = {'q','w','e','r','t','y','u','i','o','p'};

// ============================================================
// 2. 音频引擎（采样播放 + 实时变调）
// ============================================================
static const int   VOICES  = 8;
static const float VIB_RATE = 5.6f;     // 颤音频率 Hz
static const float VIB_DEPTH = 0.008f;  // 颤音音高深度 (约 ±14 音分)

enum VState : uint8_t { V_IDLE = 0, V_PLAY = 1, V_RELEASE = 2 };

struct Voice {
    const int16_t* data;
    int   len, loopStart, loopEnd;
    float pos;
    float baseRate;    // 不含颤音的速率
    float gain, target;
    uint32_t tStart;   // 抢占判定用
    uint8_t state;
    uint8_t midi;      // 显示用
    bool    isDraw;
};

static Voice voices[VOICES];
static portMUX_TYPE audioMux = portMUX_INITIALIZER_UNLOCKED;

static volatile bool    g_vibrato   = false;
static volatile int     g_bend      = 0;      // 0..3 半音（仅吸音有效）
static volatile float   g_master    = 0.5f;   // 0..1
static volatile bool    g_octave2   = false;  // 倍频加厚

// 选与目标频率最接近的采样（对数距离）
static int pickSample(float targetHz) {
    int best = 0;
    float bestD = 1e9f;
    for (int i = 0; i < HARM_COUNT; i++) {
        float d = fabsf(12.0f * log2f(targetHz / HARM_SAMPLES[i].hz));
        if (d < bestD) { bestD = d; best = i; }
    }
    return best;
}

// 音频任务：固定在 core 0，持续填充 I2S
static void audioTask(void* arg) {
    static int16_t block[256 * 2];   // 立体声帧缓冲
    float vibPhase = 0.0f;
    const int FRAMES = 128;
    size_t written;

    while (true) {
        portENTER_CRITICAL(&audioMux);
        if (g_vibrato) {
            vibPhase += 2.0f * 3.14159265f * VIB_RATE * FRAMES / HARM_SR;
            if (vibPhase > 2.0f * 3.14159265f) vibPhase -= 2.0f * 3.14159265f;
        }
        float vib = g_vibrato ? (1.0f + VIB_DEPTH * sinf(vibPhase)) : 1.0f;
        float master = g_master;

        float acc[FRAMES];
        memset(acc, 0, sizeof(acc));

        for (int v = 0; v < VOICES; v++) {
            Voice& vc = voices[v];
            if (vc.state == V_IDLE) continue;
            bool rel = (vc.state == V_RELEASE);
            if (!rel) {
                vc.gain += (vc.target - vc.gain) * 0.12f;
            }
            float rate = vc.baseRate * vib;
            const int16_t* d = vc.data;
            float p = vc.pos;
            float g = vc.gain;
            int loop = vc.loopEnd - vc.loopStart;
            bool dead = false;
            for (int i = 0; i < FRAMES; i++) {
                int i0 = (int)p;
                float fr = p - i0;
                float s;
                if (i0 + 1 < vc.loopEnd) {
                    s = d[i0] + (d[i0 + 1] - d[i0]) * fr;
                } else {                              // 环路回绕插值
                    int j0 = vc.loopStart + (i0 - vc.loopStart) % loop;
                    int j1 = vc.loopStart + (j0 - vc.loopStart + 1) % loop;
                    s = d[j0] + (d[j1] - d[j0]) * fr;
                }
                acc[i] += s * g;
                if (rel) {
                    g -= 0.00075f;                    // 逐帧衰减，约 65ms 收干净
                    if (g <= 0.0f) { dead = true; break; }
                }
                p += rate;
                if (p >= vc.loopEnd) p -= loop;
            }
            vc.pos = p;
            vc.gain = g;
            if (dead) vc.state = V_IDLE;
        }
        portEXIT_CRITICAL(&audioMux);

        float scale = master * 0.9f;
        for (int i = 0; i < FRAMES; i++) {
            int s = (int)(acc[i] * scale);
            if (s > 32767) s = 32767;
            if (s < -32767) s = -32767;
            block[2 * i]     = (int16_t)s;
            block[2 * i + 1] = (int16_t)s;
        }
        i2s_write(I2S_NUM_1, block, FRAMES * 4, &written, portMAX_DELAY);
    }
}

// ---- 音符控制（在 loop 线程调用，短临界区保护）----
static void noteOn(float targetHz, uint8_t midi, bool isDraw, float gainScale) {
    int si = pickSample(targetHz);
    const HarmSample& hs = HARM_SAMPLES[si];
    float baseRate = targetHz / hs.hz;
    // 簧片个体差异：每次按下 ±3 音分随机微调
    baseRate *= powf(2.0f, ((random(0, 601) - 300.0f) / 100.0f) / 1200.0f);
    if (isDraw && g_bend > 0) baseRate *= powf(2.0f, -g_bend / 12.0f);

    // 找空闲声道，否则抢占最老的
    int slot = -1;
    uint32_t oldest = 0xFFFFFFFF;
    int oldestIdx = 0;
    portENTER_CRITICAL(&audioMux);
    for (int v = 0; v < VOICES; v++) {
        if (voices[v].state == V_IDLE) { slot = v; break; }
        if (voices[v].tStart < oldest) { oldest = voices[v].tStart; oldestIdx = v; }
    }
    if (slot < 0) slot = oldestIdx;
    Voice& vc = voices[slot];
    vc.data = hs.data; vc.len = hs.len;
    vc.loopStart = hs.loopStart; vc.loopEnd = hs.loopEnd;
    vc.pos = 0.0f;
    vc.baseRate = baseRate;
    vc.target = 0.85f * gainScale;
    vc.gain = 0.0f;
    vc.tStart = millis();
    vc.state = V_PLAY;
    vc.midi = midi;
    vc.isDraw = isDraw;
    portEXIT_CRITICAL(&audioMux);

    // 倍频加厚：再开一个高八度轻声声道
    if (g_octave2) {
        portENTER_CRITICAL(&audioMux);
        for (int v = 0; v < VOICES; v++) {
            if (voices[v].state == V_IDLE) {
                Voice& v2 = voices[v];
                v2.data = hs.data; v2.len = hs.len;
                v2.loopStart = hs.loopStart; v2.loopEnd = hs.loopEnd;
                v2.pos = 0.0f;
                v2.baseRate = baseRate * 2.0f;
                v2.target = 0.18f * gainScale;
                v2.gain = 0.0f;
                v2.tStart = vc.tStart;
                v2.state = V_PLAY;
                v2.midi = midi + 12;
                v2.isDraw = isDraw;
                break;
            }
        }
        portEXIT_CRITICAL(&audioMux);
    }
}

static void noteOffVoice(int slot) {
    portENTER_CRITICAL(&audioMux);
    if (voices[slot].state == V_PLAY) voices[slot].state = V_RELEASE;
    portEXIT_CRITICAL(&audioMux);
}

// ============================================================
// 3. ES8311 + I2S 初始化
// ============================================================
static bool es8311_init() {
    // 寄存器序列来自 M5Unified _speaker_enabled_cb_cardputer_adv
    static const uint8_t regs[][2] = {
        {0x00, 0x80},  // CSM power on
        {0x01, 0xB5},  // CLOCK_MANAGER: MCLK = BCLK
        {0x02, 0x18},  // CLOCK_MANAGER: MULT_PRE = 3
        {0x0D, 0x01},  // power up analog circuitry
        {0x12, 0x00},  // power up DAC
        {0x13, 0x10},  // enable output to HP drive
        {0x32, 0xBF},  // DAC volume 0dB
        {0x37, 0x08},  // bypass DAC equalizer
    };
    bool ok = true;
    for (auto& r : regs) {
        ok &= M5.In_I2C.writeRegister8(0x18, r[0], r[1], 100000);
        delay(2);
    }
    return ok;
}

static bool audio_init() {
    i2s_config_t cfg = {};
    cfg.mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX);
    cfg.sample_rate = HARM_SR;
    cfg.bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT;
    cfg.channel_format = I2S_CHANNEL_FMT_RIGHT_LEFT;
    cfg.communication_format = I2S_COMM_FORMAT_STAND_I2S;
    cfg.intr_alloc_flags = ESP_INTR_FLAG_LEVEL1;
    cfg.dma_buf_count = 8;
    cfg.dma_buf_len = 256;
    cfg.use_apll = false;
    cfg.tx_desc_auto_clear = true;
    cfg.fixed_mclk = 0;

    if (i2s_driver_install(I2S_NUM_1, &cfg, 0, nullptr) != ESP_OK) return false;

    i2s_pin_config_t pins = {};
    pins.mck_io_num = I2S_PIN_NO_CHANGE;
    pins.bck_io_num = 41;
    pins.ws_io_num = 43;
    pins.data_out_num = 42;
    pins.data_in_num = I2S_PIN_NO_CHANGE;
    if (i2s_set_pin(I2S_NUM_1, &pins) != ESP_OK) return false;

    i2s_zero_dma_buffer(I2S_NUM_1);

    if (!es8311_init()) return false;

    xTaskCreatePinnedToCore(audioTask, "harm-audio", 8192, nullptr, 6, nullptr, 0);
    return true;
}

// ============================================================
// 4. 键盘 -> 音符（复音 + 边沿检测，逻辑在 loop 内联实现）
// ============================================================
static int     tuning       = T_PADDY_STD;
static int     volume       = 200;          // 0..255
static bool    prevKey[128] = {false};

static float midiToFreq(uint16_t m) {
    return 440.0f * powf(2.0f, (m - 69) / 12.0f);
}

// ============================================================
// 5. 屏幕显示（彩色卡片式 UI）
//   静态区只画一次，动态区局部刷新，避免全屏重绘闪烁。
//   注意：Cardputer ADV 面板旋转偏移由 M5GFX 自动处理（默认即横屏），
//         不要调用 setRotation()，否则会叠加成竖屏。
// ============================================================
static const int COL_X0      = 5;
static const int COL_W       = 23;
static const int KEY_W       = 19;
static const int KEY_H       = 15;
static const int KEY_Y_BLOW  = 30;
static const int KEY_Y_DRAW  = 59;
static const int NOTE_Y_BLOW = 47;
static const int NOTE_Y_DRAW = 76;

static uint16_t C_BG, C_PANEL, C_BLOW, C_DRAW, C_DIM, C_PURPLE;
static void initColors() {
    static bool done = false;
    if (done) return;
    auto& d = M5Cardputer.Display;
    C_BG     = d.color565(9, 13, 20);
    C_PANEL  = d.color565(22, 30, 42);
    C_BLOW   = d.color565(255, 165, 55);
    C_DRAW   = d.color565(55, 205, 230);
    C_DIM    = d.color565(100, 115, 130);
    C_PURPLE = d.color565(190, 130, 255);
    done = true;
}

static uint16_t tuneColor() {
    if (tuning == T_RICHTER)   return C_DRAW;
    if (tuning == T_PADDY_STD) return C_BLOW;
    return C_PURPLE;
}

static bool uiDirty = true;
static bool prevBlowOn[10] = {false};
static bool prevDrawOn[10] = {false};
static char prevPlay[64] = {0};
static char prevStat[16] = {0};

// 画键帽：on=按下高亮（填充主色、字反白）
static void drawKey(int i, bool isDraw, bool on) {
    auto& d = M5Cardputer.Display;
    int x = COL_X0 + i * COL_W;
    int y = isDraw ? KEY_Y_DRAW : KEY_Y_BLOW;
    uint16_t ac = isDraw ? C_DRAW : C_BLOW;
    if (on) {
        d.fillRoundRect(x, y, KEY_W, KEY_H, 3, ac);
    } else {
        d.fillRoundRect(x, y, KEY_W, KEY_H, 3, C_PANEL);
        d.drawRoundRect(x, y, KEY_W, KEY_H, 3, ac);
    }
    d.setTextDatum(textdatum_t::middle_center);
    d.setTextColor(on ? TFT_BLACK : ac, on ? ac : C_PANEL);
    d.drawString(String(isDraw ? DRAW_KEYS[i] : BLOW_KEYS[i]), x + KEY_W / 2, y + KEY_H / 2 + 1);
    d.setTextDatum(textdatum_t::top_left);
}

// 画音名：on=随键帽高亮
static void drawNoteName(int i, bool isDraw, bool on) {
    auto& d = M5Cardputer.Display;
    int x = COL_X0 + i * COL_W;
    int y = isDraw ? NOTE_Y_DRAW : NOTE_Y_BLOW;
    uint16_t ac = isDraw ? C_DRAW : C_BLOW;
    uint16_t m = SCALE[tuning][isDraw ? 1 : 0][i];
    d.setTextDatum(textdatum_t::middle_center);
    d.setTextColor(on ? ac : C_DIM, C_BG);
    d.drawString(NOTE_NAMES[m % 12], x + KEY_W / 2, y + 5);
    d.setTextDatum(textdatum_t::top_left);
}

static void drawStatic() {
    initColors();
    auto& d = M5Cardputer.Display;
    d.fillScreen(C_BG);
    d.setTextSize(1);
    d.setTextDatum(textdatum_t::top_left);

    // 标题栏
    d.fillRect(0, 0, 240, 17, C_PANEL);
    d.setTextColor(C_BLOW, C_PANEL);
    d.drawString("HARMONICA", 6, 4);
    d.setTextColor(C_DIM, C_PANEL);
    d.drawString("10H", 82, 4);
    uint16_t tc = tuneColor();
    d.fillRoundRect(150, 2, 86, 13, 3, tc);
    d.setTextColor(TFT_BLACK, tc);
    d.setTextDatum(textdatum_t::middle_center);
    d.drawString(TUNING_NAMES[tuning], 193, 8);
    d.setTextDatum(textdatum_t::top_left);

    // 标题栏下的彩色渐变分隔线（吹橙 -> 吸青）
    for (int i = 0; i < 10; i++) {
        d.drawFastHLine(i * 24, 17, 24, d.color565(255 - i * 20, 165 + i * 4, 55 + i * 17));
    }

    // 孔号
    for (int i = 0; i < 10; i++) {
        d.setTextColor(C_DIM, C_BG);
        d.setTextDatum(textdatum_t::middle_center);
        d.drawString(String(i + 1), COL_X0 + i * COL_W + KEY_W / 2, 24);
    }
    d.setTextDatum(textdatum_t::top_left);

    // 10 个孔的吹/吸键帽与音名
    for (int i = 0; i < 10; i++) {
        drawKey(i, false, false);
        drawKey(i, true, false);
        drawNoteName(i, false, false);
        drawNoteName(i, true, false);
    }

    // 分区线
    d.drawFastHLine(0, 87, 240, C_PANEL);
    d.setTextColor(C_DIM, C_BG);
    d.drawString("PLAY", 5, 91);
    d.drawFastHLine(0, 114, 240, C_PANEL);

    // 快捷键提示（两行）
    d.drawString("1-0 BLOW   Q-P DRAW   A/S/D BEND", 5, 118);
    d.drawString("TAB TUNE   SPC VIB   Z OCT   ,/. VOL", 5, 127);

    for (int i = 0; i < 10; i++) { prevBlowOn[i] = false; prevDrawOn[i] = false; }
    prevPlay[0] = 0;
    prevStat[0] = 0;
    uiDirty = false;
}

static void updateDisplay() {
    if (uiDirty) { drawStatic(); return; }

    auto& d = M5Cardputer.Display;
    d.setTextSize(1);

    // 按键高亮：变化才重绘对应键帽 + 音名
    for (int i = 0; i < 10; i++) {
        bool b = M5Cardputer.Keyboard.isKeyPressed(BLOW_KEYS[i]);
        if (b != prevBlowOn[i]) { drawKey(i, false, b); drawNoteName(i, false, b); prevBlowOn[i] = b; }
        bool dr = M5Cardputer.Keyboard.isKeyPressed(DRAW_KEYS[i]);
        if (dr != prevDrawOn[i]) { drawKey(i, true, dr); drawNoteName(i, true, dr); prevDrawOn[i] = dr; }
    }

    // 发声列表：内容变化才重绘
    char buf[64];
    int n = 0, p = 0;
    for (int v = 0; v < VOICES && n < 4; v++) {
        if (voices[v].state == V_IDLE) continue;
        if (voices[v].midi >= 96) continue;   // 倍频声道不重复显示
        p += snprintf(buf + p, sizeof(buf) - p, "%s%d ",
                      NOTE_NAMES[voices[v].midi % 12], (int)(voices[v].midi / 12) - 1);
        n++;
    }
    if (n == 0) p += snprintf(buf + p, sizeof(buf) - p, "--");
    if (strcmp(buf, prevPlay) != 0) {
        d.fillRect(42, 89, 194, 12, C_BG);
        d.setTextColor(n ? TFT_GREEN : C_DIM, C_BG);
        d.setTextDatum(textdatum_t::top_left);
        d.drawString(buf, 44, 91);
        strcpy(prevPlay, buf);
    }

    // 状态行：Bend / Vib / Oct / Vol 各自颜色，变化才重绘
    char sig[16];
    snprintf(sig, sizeof(sig), "%d%d%d%d", g_bend, (int)g_vibrato, (int)g_octave2, volume);
    if (strcmp(sig, prevStat) != 0) {
        d.fillRect(0, 101, 240, 12, C_BG);
        d.setTextDatum(textdatum_t::top_left);
        char s[16];
        d.setTextColor(g_bend ? C_BLOW : C_DIM, C_BG);
        snprintf(s, sizeof(s), "BEND:%d", g_bend); d.drawString(s, 5, 103);
        d.setTextColor(g_vibrato ? C_DRAW : C_DIM, C_BG);
        d.drawString(g_vibrato ? "VIB:ON" : "VIB:OFF", 68, 103);
        d.setTextColor(g_octave2 ? C_PURPLE : C_DIM, C_BG);
        d.drawString(g_octave2 ? "OCT:2x" : "OCT:1x", 133, 103);
        d.setTextColor(TFT_WHITE, C_BG);
        snprintf(s, sizeof(s), "VOL:%d%%", volume * 100 / 255); d.drawString(s, 190, 103);
        strcpy(prevStat, sig);
    }
}

// ============================================================
// 6. 初始化与主循环
// ============================================================
static void bootChime() {
    const uint16_t seq[6] = {67, 69, 71, 72, 74, 76};  // G4 A4 B4 C5 D5 E5
    for (int i = 0; i < 6; i++) {
        noteOn(midiToFreq(seq[i]), seq[i], false, 0.8f);
        delay(140);
        // 简单关闭：释放所有非当前音
        for (int v = 0; v < VOICES; v++) {
            if (voices[v].state == V_PLAY && voices[v].midi != seq[i])
                noteOffVoice(v);
        }
    }
    delay(400);
    for (int v = 0; v < VOICES; v++) noteOffVoice(v);
}

void setup() {
    Serial.begin(115200);

    auto cfg = M5.config();
    cfg.internal_spk = false;   // 不让 M5Unified 占用 I2S，自管
    cfg.internal_mic = false;
    M5Cardputer.begin(cfg, true);

    // 横屏由 M5GFX 板级自动处理（rotation_offset），不要手动 setRotation(1)
    M5Cardputer.Display.setBrightness(128);

    memset(voices, 0, sizeof(voices));

    bool ok = audio_init();
    Serial.printf("audio init: %s\n", ok ? "OK" : "FAILED");
    if (!ok) {
        M5Cardputer.Display.setTextColor(TFT_RED, TFT_BLACK);
        M5Cardputer.Display.drawString("AUDIO INIT FAILED", 4, 60);
    }

    randomSeed(esp_random());
    g_master = volume / 255.0f * 0.75f;

    bootChime();
    updateDisplay();

    Serial.println("Cardputer Harmonica v2 (sample engine) ready.");
    Serial.println("Keys: 1-0 blow / Q-P draw / A,S,D bend / TAB tune / SPC vibrato / Z octave / , . volume");
}

void loop() {
    M5Cardputer.update();
    auto& ks = M5Cardputer.Keyboard.keysState();

    // --- 压音修饰键（A/S/D = 1/2/3 半音），实时作用于按住的吸音 ---
    static int lastBend = 0;
    int newBend = 0;
    if (M5Cardputer.Keyboard.isKeyPressed('a')) newBend = 1;
    else if (M5Cardputer.Keyboard.isKeyPressed('s')) newBend = 2;
    else if (M5Cardputer.Keyboard.isKeyPressed('d')) newBend = 3;
    if (newBend != lastBend) {
        g_bend = newBend;
        // 刷新所有按住的吸音声道（边按边弯）
        for (int idx = 0; idx < 128; idx++) {
            if (!prevKey[idx]) continue;
            char c = (char)idx;
            bool isDraw = false;
            int hole = -1;
            for (int i = 0; i < 10; i++) if (DRAW_KEYS[i] == c) { isDraw = true; hole = i; break; }
            if (!isDraw || hole >= 6) continue;
            int t = tuning;
            float f = midiToFreq(SCALE[t][1][hole]) * powf(2.0f, -newBend / 12.0f);
            // 更新匹配声道的 baseRate（保留 detune 近似）
            for (int v = 0; v < VOICES; v++) {
                Voice& vc = voices[v];
                if (vc.state == V_IDLE || !vc.isDraw) continue;
                if (vc.midi == SCALE[t][1][hole]) {
                    // baseRate 新值 = 目标率 × 保留 detune
                    portENTER_CRITICAL(&audioMux);
                    vc.baseRate = f / HARM_SAMPLES[pickSample(f)].hz;
                    portEXIT_CRITICAL(&audioMux);
                }
            }
        }
        lastBend = newBend;
    }
    g_bend = newBend;

    // --- TAB 切换调音 ---
    static bool prevTab = false;
    if (ks.tab && !prevTab) {
        tuning = (tuning + 1) % T_COUNT;
        Serial.printf("Tuning -> %s\n", TUNING_NAMES[tuning]);
        uiDirty = true;   // 音阶表是静态区内容，需要整屏重绘
        // 切调音时停掉所有音，避免残留变调音
        for (int v = 0; v < VOICES; v++) noteOffVoice(v);
        for (int i = 0; i < 128; i++) prevKey[i] = false;
    }
    prevTab = ks.tab;

    // --- 空格切换颤音 ---
    static bool prevSpace = false;
    if (ks.space && !prevSpace) g_vibrato = !g_vibrato;
    prevSpace = ks.space;

    // --- Z 倍频加厚 ---
    static bool prevZ = false;
    bool curZ = M5Cardputer.Keyboard.isKeyPressed('z');
    if (curZ && !prevZ) g_octave2 = !g_octave2;
    prevZ = curZ;

    // --- , / . 调节音量 ---
    if (M5Cardputer.Keyboard.isKeyPressed(',')) volume = max(0, volume - 8);
    if (M5Cardputer.Keyboard.isKeyPressed('.')) volume = min(255, volume + 8);
    static int lastVol = -1;
    if (volume != lastVol) {
        g_master = volume / 255.0f * 0.75f;
        lastVol = volume;
    }

    // --- 吹音：数字行 ---
    for (int i = 0; i < 10; i++) {
        char key = BLOW_KEYS[i];
        int idx = (int)key;
        bool cur = M5Cardputer.Keyboard.isKeyPressed(key);
        bool prev = prevKey[idx];
        if (cur && !prev) {
            float f = midiToFreq(SCALE[tuning][0][i]);
            noteOn(f, SCALE[tuning][0][i], false, 1.0f);
            Serial.printf("[ON ] blow%d %s%d %.1fHz\n", i + 1,
                          NOTE_NAMES[SCALE[tuning][0][i] % 12],
                          (int)(SCALE[tuning][0][i] / 12) - 1, f);
        } else if (!cur && prev) {
            // 停所有匹配的吹音声道
            for (int v = 0; v < VOICES; v++) {
                Voice& vc = voices[v];
                if (vc.state != V_IDLE && !vc.isDraw && vc.midi == SCALE[tuning][0][i])
                    noteOffVoice(v);
            }
            Serial.printf("[OFF] blow%d\n", i + 1);
        }
        prevKey[idx] = cur;
    }

    // --- 吸音：QWERTY 行（1-6 孔可压音）---
    for (int i = 0; i < 10; i++) {
        char key = DRAW_KEYS[i];
        int idx = (int)key;
        bool cur = M5Cardputer.Keyboard.isKeyPressed(key);
        bool prev = prevKey[idx];
        if (cur && !prev) {
            float f = midiToFreq(SCALE[tuning][1][i]);
            if (i < 6 && g_bend > 0) f *= powf(2.0f, -g_bend / 12.0f);
            noteOn(f, SCALE[tuning][1][i], true, 1.0f);
            Serial.printf("[ON ] draw%d %s%d %.1fHz bend=%d\n", i + 1,
                          NOTE_NAMES[SCALE[tuning][1][i] % 12],
                          (int)(SCALE[tuning][1][i] / 12) - 1, f, (i < 6) ? g_bend : 0);
        } else if (!cur && prev) {
            for (int v = 0; v < VOICES; v++) {
                Voice& vc = voices[v];
                if (vc.state != V_IDLE && vc.isDraw && vc.midi == SCALE[tuning][1][i])
                    noteOffVoice(v);
            }
            Serial.printf("[OFF] draw%d\n", i + 1);
        }
        prevKey[idx] = cur;
    }

    updateDisplay();
    delay(8);
}
