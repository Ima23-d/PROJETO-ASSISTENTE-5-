/*
 * ============================================================
 *  BARRA DE VOLUME
 *  ESP32-S3 + Tela ST7789V3 + Microfone INMP441
 * ============================================================
 *  Como funciona:
 *   1. Ao ligar, o ESP32 "escuta" o silêncio por 1,5 s e
 *      guarda o nível de ruído do ambiente (calibração).
 *   2. Depois, a cada ~50 ms ele mede o volume do microfone.
 *   3. O volume é convertido para uma escala de 0 a 100%
 *      e mostrado numa barra vertical de segmentos coloridos,
 *      com um marcador branco que indica o pico recente.
 * ============================================================
 */

// ============================================================
//  1. BIBLIOTECAS
// ============================================================
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <ESP_I2S.h>


// ============================================================
//  2. CONFIGURAÇÕES (altere aqui o que precisar)
// ============================================================

// ----- 2.1 Pinos da tela -----
#define TFT_SCL 12
#define TFT_SDA 11
#define TFT_RES 9
#define TFT_DC  8
#define TFT_CS  10
#define TFT_BLK 7          // luz de fundo (backlight)

// ----- 2.2 Tamanho da tela -----
const int LARGURA = 240;
const int ALTURA  = 280;   // use 320 se sua tela for 240x320

// ----- 2.3 Pinos do microfone -----
#define MIC_WS  4          // seleção de canal (word select)
#define MIC_SCK 5          // clock
#define MIC_SD  6          // dados

// ----- 2.4 Áudio -----
const int TAXA_AMOSTRAGEM = 16000;   // amostras por segundo
const int DESLOCAMENTO_BITS = 14;    // reduz a escala do sinal de 32 bits

// ----- 2.5 Sensibilidade -----
const float FAIXA_DB      = 40.0;    // faixa da barra acima do ruído (menor = mais sensível)
const float MARGEM_RUIDO  = 1.3;     // folga sobre o ruído de fundo medido
const int   TEMPO_CALIBRACAO_MS = 1500;
const int   IGNORAR_INICIO_MS   = 300;  // descarta o começo da calibração

// ----- 2.6 Suavização da animação -----
const float VELOCIDADE_SUBIDA = 0.7;    // quanto maior, mais rápido sobe
const float VELOCIDADE_DESCIDA = 0.25;  // quanto menor, mais devagar desce
const float QUEDA_PICO = 0.02;          // quanto o marcador de pico cai a cada ciclo

// ----- 2.7 Layout da barra -----
const int NSEG       = 22;   // quantidade de segmentos
const int SEG_H      = 8;    // altura de cada segmento
const int GAP        = 2;    // espaço entre segmentos
const int BARRA_X    = 70;   // posição horizontal
const int BARRA_W    = 100;  // largura
const int BARRA_TOPO = 40;   // posição vertical do topo

// ----- 2.8 Layout do texto de porcentagem -----
const int PCT_X = 84;
const int PCT_Y = 8;

// ----- 2.9 Cores -----
const uint16_t COR_APAGADO = 0x2104;   // cinza escuro

// ----- 2.10 Estados de cada segmento -----
const int8_t SEG_APAGADO = 0;
const int8_t SEG_ACESO   = 1;
const int8_t SEG_PICO    = 2;


// ============================================================
//  3. OBJETOS E VARIÁVEIS GLOBAIS
// ============================================================
Adafruit_ST7789 tft(TFT_CS, TFT_DC, TFT_RES);
I2SClass i2s;

float pisoRuido = 1;            // nível de ruído do ambiente (definido na calibração)
float nivel = 0;                // nível atual da barra (0.0 a 1.0)
float pico  = 0;                // nível do marcador de pico (0.0 a 1.0)

int8_t estadoSegmento[NSEG];    // estado desenhado de cada segmento
int pctAnterior = -1;           // última porcentagem escrita na tela


// ============================================================
//  4. MICROFONE
// ============================================================

// Inicia o microfone. Retorna false se der erro.
bool iniciarMicrofone() {
  i2s.setPins(MIC_SCK, MIC_WS, -1, MIC_SD);
  return i2s.begin(I2S_MODE_STD, TAXA_AMOSTRAGEM, I2S_DATA_BIT_WIDTH_32BIT,
                   I2S_SLOT_MODE_MONO, I2S_STD_SLOT_LEFT);
}

// Lê ~50 ms de áudio e devolve o volume (RMS) sem o deslocamento DC.
// Retorna -1 se não houver dados.
float lerVolume() {
  static int32_t buffer[800];
  int n = i2s.readBytes((char*)buffer, sizeof(buffer)) / 4;
  if (n <= 0) return -1;

  // Passo 1: média das amostras (é o deslocamento DC)
  int64_t soma = 0;
  for (int i = 0; i < n; i++) soma += buffer[i] >> DESLOCAMENTO_BITS;
  float media = (float)soma / n;

  // Passo 2: média dos quadrados, já sem o DC
  double somaQuadrados = 0;
  for (int i = 0; i < n; i++) {
    float v = (float)(buffer[i] >> DESLOCAMENTO_BITS) - media;
    somaQuadrados += v * v;
  }

  // Passo 3: raiz da média = RMS
  return sqrt(somaQuadrados / n);
}

// Mede o ruído de fundo para usar como "zero" da barra.
void calibrar() {
  // Aviso na tela
  tft.fillScreen(ST77XX_BLACK);
  tft.setTextColor(ST77XX_YELLOW);
  tft.setTextSize(2);
  tft.setCursor(20, 100);
  tft.print("Calibrando...");
  tft.setCursor(20, 130);
  tft.print("Fique em silencio");

  // Mede o volume durante alguns segundos e tira a média
  double soma = 0;
  int n = 0;
  unsigned long inicio = millis();

  while (millis() - inicio < TEMPO_CALIBRACAO_MS) {
    float v = lerVolume();
    bool passouInicio = (millis() - inicio) > IGNORAR_INICIO_MS;
    if (v >= 0 && passouInicio) {
      soma += v;
      n++;
    }
  }

  // Piso = média do ruído + margem (mínimo 1)
  pisoRuido = n ? max(1.0f, (float)(soma / n) * MARGEM_RUIDO) : 1;
  Serial.printf("Ruido de fundo (RMS): %.1f\n", pisoRuido);
}


// ============================================================
//  5. CÁLCULO DO NÍVEL
// ============================================================

// Converte o volume (RMS) para 0.0 a 1.0 em escala logarítmica,
// parecida com a percepção do ouvido humano.
float volumeParaNivel(float volume) {
  float alvo = 0;
  if (volume > pisoRuido) {
    alvo = log10f(volume / pisoRuido) / (FAIXA_DB / 20.0f);
  }
  return constrain(alvo, 0.0f, 1.0f);
}

// Suaviza o movimento: sobe rápido e desce devagar.
// Também atualiza o marcador de pico.
void atualizarNivel(float alvo) {
  float velocidade = (alvo > nivel) ? VELOCIDADE_SUBIDA : VELOCIDADE_DESCIDA;
  nivel += (alvo - nivel) * velocidade;

  if (nivel >= pico) pico = nivel;
  else               pico = max(nivel, pico - QUEDA_PICO);
}


// ============================================================
//  6. DESENHO NA TELA
// ============================================================

// Cor de um segmento aceso: verde embaixo, amarelo no meio, vermelho no topo.
uint16_t corSegmento(int i) {
  if (i < NSEG * 2 / 3) return ST77XX_GREEN;
  if (i < NSEG * 6 / 7) return ST77XX_YELLOW;
  return ST77XX_RED;
}

// Desenha um segmento (i = 0 é o de baixo).
void desenharSegmento(int i, int8_t estado) {
  int y = BARRA_TOPO + (NSEG - 1 - i) * (SEG_H + GAP);

  uint16_t cor;
  if      (estado == SEG_ACESO) cor = corSegmento(i);
  else if (estado == SEG_PICO)  cor = ST77XX_WHITE;
  else                          cor = COR_APAGADO;

  tft.fillRect(BARRA_X, y, BARRA_W, SEG_H, cor);
}

// Redesenha só os segmentos que mudaram (evita piscar a tela).
void atualizarBarra() {
  int acesos  = (int)(nivel * NSEG + 0.5f);
  int picoSeg = (int)(pico  * NSEG + 0.5f);

  for (int i = 0; i < NSEG; i++) {
    int8_t novo = (i < acesos) ? SEG_ACESO : SEG_APAGADO;

    // O marcador de pico fica no segmento logo acima da barra
    if (novo == SEG_APAGADO && picoSeg > 0 && i == picoSeg - 1) novo = SEG_PICO;

    if (novo != estadoSegmento[i]) {
      estadoSegmento[i] = novo;
      desenharSegmento(i, novo);
    }
  }
}

// Escreve a porcentagem no topo (só quando o valor muda).
void atualizarPorcentagem() {
  int pct = (int)(nivel * 100 + 0.5f);
  if (pct == pctAnterior) return;
  pctAnterior = pct;

  char texto[8];
  snprintf(texto, sizeof(texto), "%3d%%", pct);
  tft.setTextSize(3);
  tft.setTextColor(ST77XX_WHITE, ST77XX_BLACK);  // fundo preto apaga o número antigo
  tft.setCursor(PCT_X, PCT_Y);
  tft.print(texto);
}

// Desenha a barra inicial, toda apagada.
void desenharBarraInicial() {
  tft.fillScreen(ST77XX_BLACK);
  for (int i = 0; i < NSEG; i++) {
    estadoSegmento[i] = SEG_APAGADO;
    desenharSegmento(i, SEG_APAGADO);
  }
}

// Mostra mensagem de erro e trava o programa.
void erroFatal(const char* mensagem) {
  tft.setTextColor(ST77XX_RED);
  tft.setTextSize(2);
  tft.setCursor(10, 120);
  tft.print(mensagem);
  while (true) delay(1000);
}


// ============================================================
//  7. DEPURAÇÃO (monitor serial)
// ============================================================

// Imprime o volume no monitor serial a cada 500 ms.
void imprimirDebug(float volume) {
  static unsigned long ultimo = 0;
  if (millis() - ultimo < 500) return;
  ultimo = millis();

  int pct = (int)(nivel * 100 + 0.5f);
  Serial.printf("RMS: %6.1f  nivel: %3d%%\n", volume, pct);
}


// ============================================================
//  8. PROGRAMA PRINCIPAL
// ============================================================

void setup() {
  Serial.begin(115200);

  // --- Tela ---
  pinMode(TFT_BLK, OUTPUT);
  digitalWrite(TFT_BLK, HIGH);               // liga a luz de fundo
  SPI.begin(TFT_SCL, -1, TFT_SDA, TFT_CS);
  tft.init(LARGURA, ALTURA);
  tft.setRotation(0);
  tft.fillScreen(ST77XX_BLACK);

  // --- Microfone ---
  if (!iniciarMicrofone()) erroFatal("Erro no microfone");

  // --- Calibração e tela inicial ---
  calibrar();
  desenharBarraInicial();
}

void loop() {
  // 1. Mede o volume
  float volume = lerVolume();
  if (volume < 0) return;

  // 2. Converte para nível (0 a 1) e suaviza
  atualizarNivel(volumeParaNivel(volume));

  // 3. Atualiza a tela
  atualizarBarra();
  atualizarPorcentagem();

  // 4. Mensagens no monitor serial
  imprimirDebug(volume);
}
