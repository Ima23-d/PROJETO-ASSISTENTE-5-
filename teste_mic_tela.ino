// Barra de volume: ESP32-S3 + ST7789V3 + INMP441
// Fale no microfone e a barra sobe e desce conforme o som.
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <ESP_I2S.h>

// ----- Tela -----
#define TFT_SCL 12
#define TFT_SDA 11
#define TFT_RES 9
#define TFT_DC  8
#define TFT_CS  10
#define TFT_BLK 7
const int LARGURA = 240, ALTURA = 280;   // use 320 se sua tela for 240x320

// ----- Microfone -----
#define MIC_WS  4
#define MIC_SCK 5
#define MIC_SD  6

// ----- Ajustes da barra -----
const float FAIXA_DB = 40.0;   // faixa da barra acima do ruido de fundo (menor = mais sensivel)
const int   NSEG  = 22;        // quantidade de segmentos
const int   SEG_H = 8, GAP = 2;
const int   BARRA_X = 70, BARRA_W = 100, BARRA_TOPO = 40;

Adafruit_ST7789 tft(TFT_CS, TFT_DC, TFT_RES);
I2SClass i2s;

float piso = 1;                // nivel de ruido do ambiente (calibrado no inicio)
float nivel = 0, pico = 0;     // 0.0 a 1.0
int8_t estado[NSEG];           // 0 apagado, 1 aceso, 2 marcador de pico
int pctAnterior = -1;

// Volume (RMS) de 50 ms de audio, sem o deslocamento DC
float lerVolume() {
  static int32_t b[800];
  int n = i2s.readBytes((char*)b, sizeof(b)) / 4;
  if (n <= 0) return -1;
  int64_t soma = 0;
  for (int i = 0; i < n; i++) soma += b[i] >> 14;
  float media = (float)soma / n;
  double q = 0;
  for (int i = 0; i < n; i++) {
    float v = (float)(b[i] >> 14) - media;
    q += v * v;
  }
  return sqrt(q / n);
}

uint16_t corSegmento(int i) {
  if (i < NSEG * 2 / 3) return ST77XX_GREEN;
  if (i < NSEG * 6 / 7) return ST77XX_YELLOW;
  return ST77XX_RED;
}

void desenharSegmento(int i, int8_t e) {
  int y = BARRA_TOPO + (NSEG - 1 - i) * (SEG_H + GAP);
  uint16_t cor = e == 1 ? corSegmento(i) : e == 2 ? ST77XX_WHITE : 0x2104;
  tft.fillRect(BARRA_X, y, BARRA_W, SEG_H, cor);
}

void calibrar() {
  tft.fillScreen(ST77XX_BLACK);
  tft.setTextColor(ST77XX_YELLOW);
  tft.setTextSize(2);
  tft.setCursor(20, 100);
  tft.print("Calibrando...");
  tft.setCursor(20, 130);
  tft.print("Fique em silencio");
  double soma = 0;
  int n = 0;
  unsigned long ini = millis();
  while (millis() - ini < 1500) {
    float v = lerVolume();
    if (v >= 0 && millis() - ini > 300) { soma += v; n++; }  // ignora o inicio
  }
  piso = n ? max(1.0f, (float)(soma / n) * 1.3f) : 1;
  Serial.printf("Ruido de fundo (RMS): %.1f\n", piso);
}

void setup() {
  Serial.begin(115200);
  pinMode(TFT_BLK, OUTPUT);
  digitalWrite(TFT_BLK, HIGH);
  SPI.begin(TFT_SCL, -1, TFT_SDA, TFT_CS);
  tft.init(LARGURA, ALTURA);
  tft.setRotation(0);
  tft.fillScreen(ST77XX_BLACK);

  i2s.setPins(MIC_SCK, MIC_WS, -1, MIC_SD);
  if (!i2s.begin(I2S_MODE_STD, 16000, I2S_DATA_BIT_WIDTH_32BIT,
                 I2S_SLOT_MODE_MONO, I2S_STD_SLOT_LEFT)) {
    tft.setTextColor(ST77XX_RED);
    tft.setTextSize(2);
    tft.setCursor(10, 120);
    tft.print("Erro no microfone");
    while (true) delay(1000);
  }

  calibrar();
  tft.fillScreen(ST77XX_BLACK);
  for (int i = 0; i < NSEG; i++) { estado[i] = 0; desenharSegmento(i, 0); }
}

void loop() {
  float v = lerVolume();
  if (v < 0) return;

  // converte para 0..1 em escala logaritmica (parecida com a percepcao do ouvido)
  float alvo = 0;
  if (v > piso) alvo = log10f(v / piso) / (FAIXA_DB / 20.0f);
  alvo = constrain(alvo, 0.0f, 1.0f);

  // sobe rapido e desce devagar
  nivel += (alvo - nivel) * (alvo > nivel ? 0.7f : 0.25f);
  if (nivel >= pico) pico = nivel;
  else pico = max(nivel, pico - 0.02f);

  int acesos = (int)(nivel * NSEG + 0.5f);
  int picoSeg = (int)(pico * NSEG + 0.5f);

  // redesenha so os segmentos que mudaram (evita piscar)
  for (int i = 0; i < NSEG; i++) {
    int8_t e = i < acesos ? 1 : 0;
    if (e == 0 && picoSeg > 0 && i == picoSeg - 1) e = 2;
    if (e != estado[i]) { estado[i] = e; desenharSegmento(i, e); }
  }

  // porcentagem no topo
  int pct = (int)(nivel * 100 + 0.5f);
  if (pct != pctAnterior) {
    pctAnterior = pct;
    char t[8];
    snprintf(t, sizeof(t), "%3d%%", pct);
    tft.setTextSize(3);
    tft.setTextColor(ST77XX_WHITE, ST77XX_BLACK);
    tft.setCursor(84, 8);
    tft.print(t);
  }

  static unsigned long ultimo = 0;
  if (millis() - ultimo > 500) {
    ultimo = millis();
    Serial.printf("RMS: %6.1f  nivel: %3d%%\n", v, pct);
  }
}
