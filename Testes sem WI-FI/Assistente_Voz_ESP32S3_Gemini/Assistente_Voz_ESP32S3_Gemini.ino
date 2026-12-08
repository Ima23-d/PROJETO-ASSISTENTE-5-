#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <ESP_I2S.h>
#include <math.h>

// ============================================================================
// PINOS (ESP32-S3 + ST7789V3 + INMP441 + BOTAO BOOT)
// ============================================================================
#define TFT_SCL 12
#define TFT_SDA 11
#define TFT_RES 9
#define TFT_DC  8
#define TFT_CS  10
#define TFT_BLK 7

#define MIC_WS  4
#define MIC_SCK 5
#define MIC_SD  6

#define BOTAO   0

// ============================================================================
// PALETA UI/UX (RGB565)
// ============================================================================
#define COR_BG        0x0843
#define COR_CARD      0x10A6
#define COR_BORDA     0x296A
#define COR_CIANO     0x07FF
#define COR_VERDE     0x07E0
#define COR_AMBAR     0xFD20
#define COR_ROXO      0x897F
#define COR_VERMELHO  0xF800
#define COR_TEXTO     0xFFFF

// ============================================================================
// CONFIGURACOES
// ============================================================================
const int    LARGURA       = 240;
const int    ALTURA        = 280;
const int    TAXA          = 16000;
const int    SEGUNDOS_MAX  = 6;
const size_t AMOSTRAS_MAX  = TAXA * SEGUNDOS_MAX;
const size_t TAM_CABECALHO = 44;

Adafruit_ST7789 tft(TFT_CS, TFT_DC, TFT_RES);
I2SClass        i2s;
uint8_t*        audio = nullptr;

enum EstadoUI {
  ESTADO_IDLE,
  ESTADO_OUVINDO,
  ESTADO_PROCESSANDO,
  ESTADO_RESPOSTA,
  ESTADO_ERRO
};

EstadoUI estadoAtual      = ESTADO_IDLE;
String   ultimaPergunta   = "";
String   ultimaResposta   = "";
uint32_t ultimoPiscaIdle  = 0;

// Guarda ultimo estado visual para atualizar sem piscar a tela
float lastAberturaE = -1.0f;
float lastAberturaD = -1.0f;
int   lastDxPupila  = 999;
int   lastNivelBoca = -1;
int   lastRaioResp  = -1;

// ============================================================================
// TEXTO SEM ACENTO
// ============================================================================
String semAcento(const String& s) {
  const char* mapa =
      "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPsaaaaaaaceeeeiiiidnooooo/ouuuuypy";
  String r;

  for (size_t i = 0; i < s.length(); i++) {
    uint8_t c = s[i];
    if (c < 128) {
      r += (char)c;
    } else if (c == 0xC3 && i + 1 < s.length()) {
      r += mapa[(uint8_t)s[++i] - 0x80];
    } else if (c >= 0xC0) {
      while (i + 1 < s.length() && ((uint8_t)s[i + 1] & 0xC0) == 0x80) i++;
      r += ' ';
    }
  }
  return r;
}

void resetarCacheVisual() {
  lastAberturaE = -1.0f;
  lastAberturaD = -1.0f;
  lastDxPupila  = 999;
  lastNivelBoca = -1;
  lastRaioResp  = -1;
}

// ============================================================================
// ROSTO: OLHOS + BOCA (SEM TEXTOS DE INSTRUCAO)
// ============================================================================
void desenharOlhoUnico(int cx, int cy, float abertura, int dxPupila, uint16_t cor) {
  const int rx = 28;
  const int ry = 26;

  // Limpa apenas a area do olho
  tft.fillRect(cx - rx - 8, cy - ry - 8, (rx + 8) * 2, (ry + 8) * 2, COR_BG);
  tft.drawCircle(cx, cy, rx + 5, COR_BORDA);

  if (abertura <= 0.14f) {
    tft.drawFastHLine(cx - rx + 4, cy, (rx - 4) * 2, cor);
    tft.drawFastHLine(cx - rx + 4, cy + 1, (rx - 4) * 2, cor);
    return;
  }

  int hAtual = max(4, (int)(ry * abertura));
  tft.fillRoundRect(cx - rx, cy - hAtual, rx * 2, hAtual * 2, hAtual, COR_TEXTO);

  int rPupila = max(4, (int)(10 * abertura));
  int px = constrain(cx + dxPupila, cx - rx + rPupila + 4, cx + rx - rPupila - 4);
  tft.fillCircle(px, cy, rPupila, COR_BG);
  tft.fillCircle(px, cy, max(2, rPupila / 2), cor);
  tft.fillCircle(px - 2, cy - 2, 2, COR_TEXTO);
}

void desenharBoca(int nivel0a100, uint16_t cor, bool modoRespirar) {
  const int cx = LARGURA / 2;
  const int cy = 186;
  const int wArea = 150;
  const int hArea = 56;

  tft.fillRect(cx - wArea / 2, cy - hArea / 2, wArea, hArea, COR_BG);

  if (modoRespirar) {
    // Boca/nucleo respirando suavemente
    int r = max(6, nivel0a100);
    tft.drawCircle(cx, cy, r + 6, COR_BORDA);
    tft.fillCircle(cx, cy, r, cor);
    tft.fillCircle(cx, cy, max(3, r / 2), COR_CIANO);
    return;
  }

  if (nivel0a100 <= 4) {
    // Boca em repouso (sorriso suave)
    tft.drawRoundRect(cx - 28, cy - 8, 56, 16, 8, cor);
    return;
  }

  // Boca/onda animada ao falar
  const int barras = 9;
  int esp = 14;
  int xIni = cx - ((barras - 1) * esp) / 2;
  for (int i = 0; i < barras; i++) {
    float peso = 1.0f - (fabs(i - barras / 2.0f) / (barras / 2.0f)) * 0.55f;
    int alt = max(4, (int)((nivel0a100 / 100.0f) * 22.0f * peso));
    int x = xIni + i * esp;
    tft.fillRoundRect(x - 3, cy - alt, 6, alt * 2, 3, cor);
  }
}

void atualizarRosto(float abertura, int dxPupila, int nivelBoca, uint16_t corRosto, bool modoRespirar) {
  bool mudouOlhos = (fabs(abertura - lastAberturaE) > 0.04f) || (dxPupila != lastDxPupila);
  bool mudouBoca  = (abs(nivelBoca - lastNivelBoca) >= 2) || (lastNivelBoca < 0);

  if (mudouOlhos) {
    desenharOlhoUnico(72, 108, abertura, dxPupila, corRosto);
    desenharOlhoUnico(168, 108, abertura, dxPupila, corRosto);
    lastAberturaE = abertura;
    lastAberturaD = abertura;
    lastDxPupila  = dxPupila;
  }

  if (mudouBoca) {
    desenharBoca(nivelBoca, corRosto, modoRespirar);
    lastNivelBoca = nivelBoca;
  }
}

void entrarEstadoIdle() {
  estadoAtual = ESTADO_IDLE;
  resetarCacheVisual();
  tft.fillScreen(COR_BG);
  atualizarRosto(1.0f, 0, 0, COR_CIANO, false);
}

// ============================================================================
// EXIBICAO DA PERGUNTA E RESPOSTA (UNICO MOMENTO COM TEXTO)
// ============================================================================
void exibirPerguntaEResposta(const String& perguntaRaw, const String& respostaRaw) {
  estadoAtual = ESTADO_RESPOSTA;
  String p = semAcento(perguntaRaw);
  p.trim();
  String r = semAcento(respostaRaw);
  r.trim();

  // --- Cartao superior: Pergunta ---
  tft.fillScreen(COR_BG);
  tft.fillRoundRect(10, 12, LARGURA - 20, 68, 8, COR_CARD);
  tft.drawRoundRect(10, 12, LARGURA - 20, 68, 8, COR_CIANO);
  tft.fillRect(10, 12, 6, 68, COR_CIANO);

  tft.setTextSize(1);
  tft.setTextColor(COR_CIANO);
  tft.setCursor(24, 20);
  tft.print("PERGUNTA");

  tft.setTextColor(COR_TEXTO);
  int pPos = 0;
  for (int l = 0; l < 3 && pPos < (int)p.length(); l++) {
    int fim = min(pPos + 31, (int)p.length());
    if (fim < (int)p.length()) {
      int esp = p.lastIndexOf(' ', fim);
      if (esp > pPos) fim = esp;
    }
    tft.setCursor(24, 34 + l * 12);
    tft.print(p.substring(pPos, fim));
    pPos = fim;
    if (pPos < (int)p.length() && p[pPos] == ' ') pPos++;
  }
  if (pPos < (int)p.length()) {
    tft.setCursor(24, 68);
    tft.print("...");
  }

  // --- Cartao inferior: Resposta do assistente (com paginacao se longa) ---
  int rPos = 0;
  int pagina = 1;

  do {
    tft.fillRect(10, 88, LARGURA - 20, ALTURA - 98, COR_BG);
    tft.fillRoundRect(10, 88, LARGURA - 20, ALTURA - 98, 8, COR_CARD);
    tft.drawRoundRect(10, 88, LARGURA - 20, ALTURA - 98, 8, COR_VERDE);
    tft.fillRect(10, 88, 6, ALTURA - 98, COR_VERDE);

    tft.setTextSize(1);
    tft.setTextColor(COR_VERDE);
    tft.setCursor(24, 96);
    tft.print("RESPOSTA");

    tft.setTextSize(2);
    tft.setTextColor(COR_TEXTO);
    for (int l = 0; l < 6 && rPos < (int)r.length(); l++) {
      int fim = min(rPos + 16, (int)r.length());
      int nl  = r.indexOf('\n', rPos);
      if (nl >= 0 && nl <= fim) {
        fim = nl;
      } else if (fim < (int)r.length()) {
        int esp = r.lastIndexOf(' ', fim);
        if (esp > rPos) fim = esp;
      }

      tft.setCursor(22, 112 + l * 20);
      tft.print(r.substring(rPos, fim));
      rPos = fim;
      if (rPos < (int)r.length() && (r[rPos] == ' ' || r[rPos] == '\n')) rPos++;
    }

    if (rPos < (int)r.length()) {
      tft.setTextSize(1);
      tft.setTextColor(COR_AMBAR);
      tft.setCursor(LARGURA - 74, ALTURA - 20);
      tft.printf("Pag %d ->", pagina++);
      delay(4500);
    }
  } while (rPos < (int)r.length());
}

void exibirErroCurto(const String& msg) {
  estadoAtual = ESTADO_ERRO;
  tft.fillScreen(COR_BG);
  tft.fillRoundRect(14, 80, LARGURA - 28, 110, 10, COR_CARD);
  tft.drawRoundRect(14, 80, LARGURA - 28, 110, 10, COR_VERMELHO);

  tft.setTextSize(2);
  tft.setTextColor(COR_VERMELHO);
  tft.setCursor(26, 96);
  tft.print("ERRO");

  tft.setTextSize(1);
  tft.setTextColor(COR_TEXTO);
  tft.setCursor(26, 128);
  tft.print(semAcento(msg));
}

// ============================================================================
// AUDIO WAV E ENVIO PELA SERIAL
// ============================================================================
void cabecalhoWav(uint8_t* h, uint32_t bytesDeAudio) {
  auto p32 = [&](int o, uint32_t v) { memcpy(h + o, &v, 4); };
  auto p16 = [&](int o, uint16_t v) { memcpy(h + o, &v, 2); };

  memcpy(h, "RIFF", 4);
  p32(4, bytesDeAudio + 36);
  memcpy(h + 8, "WAVEfmt ", 8);
  p32(16, 16);
  p16(20, 1);
  p16(22, 1);
  p32(24, TAXA);
  p32(28, TAXA * 2);
  p16(32, 2);
  p16(34, 16);
  memcpy(h + 36, "data", 4);
  p32(40, bytesDeAudio);
}

size_t gravarOuvindo() {
  estadoAtual = ESTADO_OUVINDO;
  resetarCacheVisual();
  tft.fillScreen(COR_BG);

  int16_t* pcm = (int16_t*)(audio + TAM_CABECALHO);
  int32_t bloco[256];
  size_t n = 0;

  uint32_t inicioAnim = millis();
  uint32_t proxPiscada = millis() + 1300;
  bool piscando = false;
  uint32_t fimPiscada = 0;
  uint32_t ultimoQuadro = 0;

  while (digitalRead(BOTAO) == LOW && n < AMOSTRAS_MAX) {
    size_t lidos = i2s.readBytes((char*)bloco, sizeof(bloco)) / 4;
    long somaAbs = 0;

    for (size_t i = 0; i < lidos && n < AMOSTRAS_MAX; i++) {
      int16_t s = constrain(bloco[i] >> 14, -32768, 32767);
      pcm[n++] = s;
      somaAbs += abs((long)s);
    }

    uint32_t agora = millis();
    if (!piscando && agora >= proxPiscada) {
      piscando = true;
      fimPiscada = agora + 130;
      proxPiscada = agora + random(1500, 3000);
    }
    if (piscando && agora >= fimPiscada) {
      piscando = false;
    }

    if (agora - ultimoQuadro >= 80) {
      ultimoQuadro = agora;
      float abertura = piscando ? 0.05f : 1.0f;
      int dxPupila = (int)(6.0f * sin((agora - inicioAnim) * 0.005f));
      float media = (lidos > 0) ? ((float)somaAbs / (float)lidos) : 0.0f;
      int nivel = constrain((int)(media / 25.0f), 10, 100);

      atualizarRosto(abertura, dxPupila, nivel, COR_AMBAR, false);
    }
  }

  cabecalhoWav(audio, n * 2);
  return n;
}

void enviarAudioParaPC(size_t amostras) {
  size_t tamWav = TAM_CABECALHO + amostras * 2;
  estadoAtual = ESTADO_PROCESSANDO;
  resetarCacheVisual();
  tft.fillScreen(COR_BG);

  Serial.print("WAV_START:");
  Serial.println(tamWav);
  Serial.write(audio, tamWav);
  Serial.println();
  Serial.println("WAV_END");
  Serial.flush();
}

// ============================================================================
// RECEPCAO DO PC (Q: pergunta | A: resposta | E: erro)
// ============================================================================
void verificarSerial() {
  if (!Serial.available()) return;

  String linha = Serial.readStringUntil('\n');
  linha.trim();
  if (!linha.length()) return;

  if (linha.startsWith("Q:")) {
    ultimaPergunta = linha.substring(2);
    if (ultimaResposta.length()) {
      exibirPerguntaEResposta(ultimaPergunta, ultimaResposta);
    }
  } else if (linha.startsWith("A:")) {
    ultimaResposta = linha.substring(2);
    exibirPerguntaEResposta(
      ultimaPergunta.length() ? ultimaPergunta : "Pergunta",
      ultimaResposta
    );
  } else if (linha.startsWith("E:")) {
    exibirErroCurto(linha.substring(2));
  }
}

// ============================================================================
// SETUP E LOOP
// ============================================================================
void setup() {
  Serial.begin(115200);
  Serial.setTimeout(2000);
  randomSeed(millis());
  pinMode(BOTAO, INPUT_PULLUP);

  pinMode(TFT_BLK, OUTPUT);
  digitalWrite(TFT_BLK, HIGH);
  SPI.begin(TFT_SCL, -1, TFT_SDA, TFT_CS);
  tft.init(LARGURA, ALTURA);
  tft.setRotation(0);
  tft.setTextWrap(false);

  audio = (uint8_t*)ps_malloc(TAM_CABECALHO + AMOSTRAS_MAX * 2);
  if (!audio) {
    exibirErroCurto("Ative OPI PSRAM");
    while (true) delay(1000);
  }

  i2s.setPins(MIC_SCK, MIC_WS, -1, MIC_SD);
  if (!i2s.begin(I2S_MODE_STD, TAXA, I2S_DATA_BIT_WIDTH_32BIT,
                 I2S_SLOT_MODE_MONO, I2S_STD_SLOT_LEFT)) {
    exibirErroCurto("Erro no mic I2S");
    while (true) delay(1000);
  }

  entrarEstadoIdle();
  ultimoPiscaIdle = millis();
}

void loop() {
  verificarSerial();

  if (digitalRead(BOTAO) == LOW) {
    ultimaPergunta = "";
    ultimaResposta = "";
    size_t n = gravarOuvindo();

    if (n > TAXA / 2) {
      enviarAudioParaPC(n);
    } else {
      exibirErroCurto("Segure mais tempo");
      delay(1200);
      entrarEstadoIdle();
    }
    delay(150);
  }

  if (estadoAtual == ESTADO_PROCESSANDO) {
    static uint32_t ultimoQuadroResp = 0;
    static float faseResp = 0.0f;

    if (millis() - ultimoQuadroResp >= 70) {
      ultimoQuadroResp = millis();
      faseResp += 0.18f;
      if (faseResp > TWO_PI) faseResp -= TWO_PI;

      float pulso = 0.5f + 0.5f * sin(faseResp);
      int raioBoca = 10 + (int)(pulso * 14.0f);
      atualizarRosto(0.75f + 0.25f * pulso, 0, raioBoca, COR_ROXO, true);
    }
  } else if (estadoAtual == ESTADO_IDLE) {
    if (millis() - ultimoPiscaIdle >= 3500) {
      ultimoPiscaIdle = millis();
      atualizarRosto(0.05f, 0, 0, COR_CIANO, false);
      delay(100);
      atualizarRosto(1.0f, 0, 0, COR_CIANO, false);
    }
  }

  delay(10);
}