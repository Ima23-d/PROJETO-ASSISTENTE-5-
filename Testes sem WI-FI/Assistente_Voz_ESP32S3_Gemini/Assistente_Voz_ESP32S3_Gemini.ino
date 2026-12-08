#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <ESP_I2S.h>

// ============================================================================
// PINOS (mesmos do seu projeto)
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

// ============================================================================
// TEXTO E DISPLAY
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

void mostrar(const char* titulo, const String& texto, uint16_t cor) {
  const int COLUNAS = (LARGURA - 16) / 12;
  const int LINHAS  = (ALTURA - 56) / 20;

  String t = semAcento(texto);
  t.trim();
  int pos = 0;

  do {
    tft.fillScreen(ST77XX_BLACK);
    tft.setTextSize(2);
    tft.setTextColor(cor);
    tft.setCursor(8, 20);
    tft.print(titulo);

    tft.setTextColor(ST77XX_WHITE);
    for (int l = 0; l < LINHAS && pos < (int)t.length(); l++) {
      int fim = min(pos + COLUNAS, (int)t.length());

      int nl = t.indexOf('\n', pos);
      if (nl >= 0 && nl <= fim) {
        fim = nl;
      } else if (fim < (int)t.length()) {
        int esp = t.lastIndexOf(' ', fim);
        if (esp > pos) fim = esp;
      }

      tft.setCursor(8, 48 + l * 20);
      tft.print(t.substring(pos, fim));
      pos = fim;

      if (pos < (int)t.length() && (t[pos] == ' ' || t[pos] == '\n')) pos++;
    }

    if (pos < (int)t.length()) delay(5000);
  } while (pos < (int)t.length());
}

// ============================================================================
// AUDIO WAV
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

size_t gravar() {
  mostrar("Ouvindo...", "Fale e solte BOOT", ST77XX_YELLOW);

  int16_t* pcm = (int16_t*)(audio + TAM_CABECALHO);
  int32_t bloco[256];
  size_t n = 0;

  while (digitalRead(BOTAO) == LOW && n < AMOSTRAS_MAX) {
    size_t lidos = i2s.readBytes((char*)bloco, sizeof(bloco)) / 4;
    for (size_t i = 0; i < lidos && n < AMOSTRAS_MAX; i++) {
      pcm[n++] = constrain(bloco[i] >> 14, -32768, 32767);
    }
  }

  cabecalhoWav(audio, n * 2);
  return n;
}

void enviarAudioParaPC(size_t amostras) {
  size_t tamWav = TAM_CABECALHO + amostras * 2;
  mostrar("Enviando...", "Aguardando Gemini", ST77XX_YELLOW);

  Serial.print("WAV_START:");
  Serial.println(tamWav);
  Serial.write(audio, tamWav);
  Serial.println();
  Serial.println("WAV_END");
  Serial.flush();
}

// ============================================================================
// RECEPCAO DO PC (Q: pergunta | A: resposta)
// ============================================================================
void verificarSerial() {
  if (!Serial.available()) return;

  String linha = Serial.readStringUntil('\n');
  linha.trim();

  if (linha.startsWith("Q:")) {
    String pergunta = linha.substring(2);
    mostrar("Voce:", pergunta, ST77XX_CYAN);
    delay(2000); // Tempo para ler a pergunta antes da resposta aparecer
  } else if (linha.startsWith("A:")) {
    String resposta = linha.substring(2);
    mostrar("Bot:", resposta, ST77XX_GREEN);
  } else if (linha.startsWith("E:")) {
    String erro = linha.substring(2);
    mostrar("Erro:", erro, ST77XX_RED);
  }
}

// ============================================================================
// SETUP E LOOP
// ============================================================================
void setup() {
  Serial.begin(115200);
  Serial.setTimeout(2000);
  pinMode(BOTAO, INPUT_PULLUP);

  pinMode(TFT_BLK, OUTPUT);
  digitalWrite(TFT_BLK, HIGH);
  SPI.begin(TFT_SCL, -1, TFT_SDA, TFT_CS);
  tft.init(LARGURA, ALTURA);
  tft.setRotation(0);
  tft.setTextWrap(false);

  audio = (uint8_t*)ps_malloc(TAM_CABECALHO + AMOSTRAS_MAX * 2);
  if (!audio) {
    mostrar("Erro", "Ative OPI PSRAM", ST77XX_RED);
    while (true) delay(1000);
  }

  i2s.setPins(MIC_SCK, MIC_WS, -1, MIC_SD);
  if (!i2s.begin(I2S_MODE_STD, TAXA, I2S_DATA_BIT_WIDTH_32BIT,
                 I2S_SLOT_MODE_MONO, I2S_STD_SLOT_LEFT)) {
    mostrar("Erro", "Microfone I2S", ST77XX_RED);
    while (true) delay(1000);
  }

  mostrar("Pronto!", "Segure BOOT e fale\n(Conectado ao PC)", ST77XX_GREEN);
}

void loop() {
  verificarSerial();

  if (digitalRead(BOTAO) == LOW) {
    size_t n = gravar();
    if (n > TAXA / 2) {
      enviarAudioParaPC(n);
    } else {
      mostrar("Curto", "Segure mais tempo", ST77XX_RED);
    }
    delay(200);
  }

  delay(10);
}