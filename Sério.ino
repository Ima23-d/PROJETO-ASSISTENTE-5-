/*
 * ASSISTENTE COM OLHOS ANIMADOS + CORES + SERVO VIVO (GPIO 20)
 * ESP32-S3 + ST7789V3 + INMP441 + API Gemini
 */

#include <WiFi.h>
#include <NetworkClientSecure.h>
#include <HTTPClient.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <ArduinoJson.h>
#include <ESP_I2S.h>
#include <mbedtls/base64.h>
#include <math.h>

enum Estado { DORMINDO, ACORDANDO, ACORDADO, PENSANDO, FELIZ, TRISTE };

// ===================== PREENCHA AQUI =====================
const char* WIFI_NOME  = "";
const char* WIFI_SENHA = "";
const char* API_KEY    = "AQ.Ab8RN6LcGwNfJ-71nLOXxtPHodsceNf5Ly_0bfYgDXPkooq4Iw";
const char* MODELO     = "gemini-3.5-flash-lite";

const char* PALAVRA_ATIVACAO = "assistente";
const unsigned long TEMPO_PARA_DORMIR = 10000;

const int   LIMIAR_MINIMO = 300;
const float FATOR_RUIDO   = 3.0;

// ===================== TELA E PINOS ======================
const int LARGURA = 240;
const int ALTURA  = 280;

#define TFT_SCL 12
#define TFT_SDA 11
#define TFT_RES 9
#define TFT_DC  8
#define TFT_CS  10
#define TFT_BLK 7

#define MIC_WS  4
#define MIC_SCK 5
#define MIC_SD  6

#define PINO_LED   48
#define PINO_SERVO 20     // ATENCAO: no ESP32-S3 costuma ser USB D+; troque se perder USB/Serial

// ===================== SERVO (LEDC 50 Hz) ================
const int SERVO_FREQ_HZ  = 50;
const int SERVO_RES_BITS = 12;
const int SERVO_MIN_US   = 500;
const int SERVO_MAX_US   = 2500;

volatile float servoAtualGraus = 90.0f;
volatile int   servoAlvoSom    = 90;       // 45 = esq, 90 = centro, 135 = dir
volatile unsigned long ultimoSomDirecao = 0;
volatile bool  boasVindasServo = true;
volatile unsigned long inicioBoasVindas = 0;

void escreverServoGraus(float graus) {
  int g = constrain((int)roundf(graus), 0, 180);
  int us = map(g, 0, 180, SERVO_MIN_US, SERVO_MAX_US);
  uint32_t duty = (uint32_t)(((uint64_t)us * ((1ULL << SERVO_RES_BITS) - 1)) / 20000ULL);
  ledcWrite(PINO_SERVO, duty);
}

void iniciarServo() {
  bool ok = ledcAttach(PINO_SERVO, SERVO_FREQ_HZ, SERVO_RES_BITS);
  Serial.printf("Servo LEDC pino %d: %s\n", PINO_SERVO, ok ? "OK" : "FALHOU");
  escreverServoGraus(servoAtualGraus);
}

// Cor alvo do LED
volatile uint8_t alvoR = 0, alvoG = 0, alvoB = 0;
volatile bool luzLigada = false;

int atualR = 0, atualG = 0, atualB = 0;
bool transicionandoCor = false;
uint16_t corOlho = ST77XX_WHITE;

const uint8_t BRILHO_LED = 40;

void aplicarLed(uint8_t r, uint8_t g, uint8_t b) {
  rgbLedWrite(PINO_LED, r, g, b);
}

void definirCor(const String& nomeCor) {
  String c = nomeCor;
  c.toLowerCase();
  c.trim();

  if (c == "desligar" || c == "apagar" || c == "preto" || c == "off") {
    luzLigada = false;
    alvoR = alvoG = alvoB = 0;
    aplicarLed(0, 0, 0);
  } else if (c == "branco" || c == "branca") {
    luzLigada = true;
    alvoR = alvoG = alvoB = 255;
    aplicarLed(BRILHO_LED, BRILHO_LED, BRILHO_LED);
  } else if (c == "vermelho" || c == "vermelha") {
    luzLigada = true;
    alvoR = 255; alvoG = 0; alvoB = 0;
    aplicarLed(BRILHO_LED, 0, 0);
  } else if (c == "verde") {
    luzLigada = true;
    alvoR = 0; alvoG = 255; alvoB = 0;
    aplicarLed(0, BRILHO_LED, 0);
  } else if (c == "azul") {
    luzLigada = true;
    alvoR = 0; alvoG = 0; alvoB = 255;
    aplicarLed(0, 0, BRILHO_LED);
  } else if (c == "amarelo" || c == "amarela") {
    luzLigada = true;
    alvoR = 255; alvoG = 255; alvoB = 0;
    aplicarLed(BRILHO_LED, BRILHO_LED, 0);
  } else if (c == "ciano" || c == "azul claro") {
    luzLigada = true;
    alvoR = 0; alvoG = 255; alvoB = 255;
    aplicarLed(0, BRILHO_LED, BRILHO_LED);
  } else if (c == "magenta" || c == "roxo" || c == "rosa") {
    luzLigada = true;
    alvoR = 255; alvoG = 0; alvoB = 255;
    aplicarLed(BRILHO_LED, 0, BRILHO_LED);
  }
}

// ===================== AUDIO =============================
const int    TAXA         = 16000;
const size_t AMOSTRAS_MAX = TAXA * 5;
const size_t CABECALHO    = 44;
const int    BLOCO        = 256;
const size_t PRE_AMOSTRAS = BLOCO * 32;

extern const uint8_t ca_ini[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t ca_fim[] asm("_binary_x509_crt_bundle_end");

Adafruit_ST7789 tft(TFT_CS, TFT_DC, TFT_RES);
const int TELA_H = 160;
GFXcanvas16 quadro(LARGURA, TELA_H);
I2SClass i2s;

uint8_t* audio;
int16_t* preBuffer;

// ===================== ESTADOS ===========================
volatile Estado estado = ACORDADO;
volatile unsigned long inicioEstado = 0;
unsigned long ultimoComando = 0;

void mudar(Estado novo) {
  inicioEstado = millis();
  estado = novo;
}

// ===================== TAREFA DO SERVO ===================
// Calcula o fator de hibernacao (1.0 acordado -> 0.0 dormindo) nos ultimos 10s
float fatorEnergiaHibernacao() {
  if (estado == DORMINDO) return 0.05f;
  unsigned long decorrido = millis() - ultimoComando;
  if (decorrido >= TEMPO_PARA_DORMIR) return 0.05f;
  float restante = 1.0f - ((float)decorrido / (float)TEMPO_PARA_DORMIR);
  return 0.05f + 0.95f * restante;
}

void tarefaServo(void*) {
  inicioBoasVindas = millis();
  for (;;) {
    unsigned long agora = millis();
    float alvo = 90.0f;
    float velMax = 2.0f; // graus por passo (25 ms)

    if (boasVindasServo) {
      unsigned long tb = agora - inicioBoasVindas;
      if (tb < 1800) {
        // Movimentacao alegre inicial para os lados
        alvo = 90.0f + 28.0f * sinf((tb / 1800.0f) * 2.0f * M_PI);
        velMax = 4.5f;
      } else {
        boasVindasServo = false;
      }
    }

    if (!boasVindasServo) {
      float energia = fatorEnergiaHibernacao();
      if (estado == DORMINDO) {
        // Quase parado / respiracao bem lenta
        alvo = 90.0f + 4.0f * sinf(agora / 2200.0f);
        velMax = 0.35f;
      } else if (estado == FELIZ) {
        alvo = 90.0f + 20.0f * sinf(agora / 180.0f);
        velMax = 4.0f * energia;
      } else if (estado == PENSANDO) {
        alvo = (float)servoAlvoSom + 10.0f * sinf(agora / 450.0f);
        velMax = 2.2f * energia;
      } else {
        // ACORDADO / ACORDANDO / TRISTE: acompanha a direcao estimada do som
        bool somRecente = (agora - ultimoSomDirecao) < 5000;
        float base = somRecente ? (float)servoAlvoSom : 90.0f;
        float oscilacao = (somRecente ? 4.0f : 12.0f) * sinf(agora / (1200.0f / max(0.25f, energia)));
        alvo = base + oscilacao;
        velMax = max(0.35f, 3.0f * energia);
      }
    }

    float diff = alvo - servoAtualGraus;
    if (fabsf(diff) > 0.2f) {
      servoAtualGraus += constrain(diff, -velMax, velMax);
      escreverServoGraus(servoAtualGraus);
    }

    vTaskDelay(pdMS_TO_TICKS(25));
  }
}

// ===================== OLHOS =============================
const int OLHO_E = 80, OLHO_D = 160, MEIO = 80;

void olho(int cx, int cy, int rx, int ry, int corteE = 0, int corteD = 0) {
  if (transicionandoCor) ry = max(2, ry / 5);
  if (ry < 3) {
    quadro.fillRoundRect(cx - rx, cy - 3, rx * 2, 6, 3, corOlho);
    return;
  }
  for (int dx = -rx; dx <= rx; dx++) {
    float k = (float)dx / rx;
    int dy = ry * sqrtf(1.0f - k * k);
    int palpebra = cy - ry + corteE + (corteD - corteE) * (dx + rx) / (2 * rx);
    int topo = max(cy - dy, palpebra);
    int base = cy + dy;
    if (base > topo) quadro.drawFastVLine(cx + dx, topo, base - topo, corOlho);
  }
}

void par(int dx, int dy, int rx, int ry, int corte = 0) {
  olho(OLHO_E + dx, MEIO + dy, rx, ry, corte, corte);
  olho(OLHO_D + dx, MEIO + dy, rx, ry, corte, corte);
}

void olhoDormindo(int cx, int cy) {
  for (int dx = -28; dx <= 28; dx++) {
    float k = dx / 28.0f;
    quadro.fillCircle(cx + dx, cy + 12 * (1.0f - k * k), 4, corOlho);
  }
}

static int passoCor(int atual, int alvo) {
  if (atual < alvo) return min(atual + 32, alvo);
  if (atual > alvo) return max(atual - 32, alvo);
  return atual;
}

void desenhar() {
  unsigned long t = millis() - inicioEstado;

  int antR = atualR, antG = atualG, antB = atualB;
  atualR = passoCor(atualR, alvoR);
  atualG = passoCor(atualG, alvoG);
  atualB = passoCor(atualB, alvoB);
  transicionandoCor = (atualR != alvoR || atualG != alvoG || atualB != alvoB);

  uint16_t corFundo = tft.color565(atualR, atualG, atualB);
  int lum = (atualR * 299 + atualG * 587 + atualB * 114) / 1000;
  corOlho = (lum >= 180) ? ST77XX_BLACK : ST77XX_WHITE;

  if (atualR != antR || atualG != antG || atualB != antB) {
    int margem = (ALTURA - TELA_H) / 2;
    tft.fillRect(0, 0, LARGURA, margem, corFundo);
    tft.fillRect(0, margem + TELA_H, LARGURA, margem, corFundo);
  }
  quadro.fillScreen(corFundo);

  // Deslocamento sutil dos olhos acompanhando o servo
  int olharServo = constrain((int)((servoAtualGraus - 90.0f) * 0.25f), -14, 14);

  switch (estado) {
    case DORMINDO: {
      int y = MEIO + 7 * sinf(millis() / 800.0f);
      olhoDormindo(OLHO_E, y);
      olhoDormindo(OLHO_D, y);
      break;
    }
    case ACORDANDO: {
      if      (t < 400)  par(0, 0, 33, 3 + t * 20 / 400, 0);
      else if (t < 600)  par(0, 0, 33, 2);
      else if (t < 900)  par(0, 0, 33, 2 + (t - 600) * 50 / 300);
      else if (t < 1200) par(0, 0, 34, 52 - (t - 900) * 9 / 300);
      else { par(0, 0, 34, 43); if (estado == ACORDANDO) mudar(ACORDADO); }
      break;
    }
    case ACORDADO: {
      int ry = (millis() % 3300 < 140) ? 2 : 43;
      par(olharServo, 0, 34, ry);
      break;
    }
    case PENSANDO:
      par(18 * sinf(millis() / 250.0f), -8, 32, 36, 14);
      break;
    case FELIZ:
      par(olharServo, -10 * fabsf(sinf(t / 140.0f)), 35, 34, 24);
      break;
    case TRISTE:
      olho(OLHO_E, MEIO + 6, 33, 38, 30, 6);
      olho(OLHO_D, MEIO + 6, 33, 38, 6, 30);
      break;
  }
  tft.drawRGBBitmap(0, (ALTURA - TELA_H) / 2, quadro.getBuffer(), LARGURA, TELA_H);
}

void tarefaOlhos(void*) {
  for (;;) {
    desenhar();
    vTaskDelay(pdMS_TO_TICKS(25));
  }
}

// ===================== GEMINI ============================
void cabecalhoWav(uint8_t* h, uint32_t bytes) {
  auto p32 = [&](int o, uint32_t v) { memcpy(h + o, &v, 4); };
  auto p16 = [&](int o, uint16_t v) { memcpy(h + o, &v, 2); };
  memcpy(h, "RIFF", 4);          p32(4, bytes + 36);
  memcpy(h + 8, "WAVEfmt ", 8);  p32(16, 16);
  p16(20, 1);                    p16(22, 1);
  p32(24, TAXA);                 p32(28, TAXA * 2);
  p16(32, 2);                    p16(34, 16);
  memcpy(h + 36, "data", 4);     p32(40, bytes);
}

bool consultar(size_t amostras, String& ouvi, String& acao, String& cor, String& resposta) {
  if (WiFi.status() != WL_CONNECTED) { Serial.println("Sem Wi-Fi"); return false; }

  String inicio =
      "{\"generationConfig\":{\"responseMimeType\":\"application/json\"},"
      "\"contents\":[{\"parts\":[{\"text\":\""
      "Voce e um assistente de voz chamado assistente. Ouca o audio e devolva um JSON com: "
      "ouvi (transcricao exata em portugues do Brasil, vazio se nao houver fala); "
      "acao (uma destas: nenhuma, ligar_luz, desligar_luz, piscar_luz, dormir); "
      "cor (uma destas: nenhuma, branco, vermelho, verde, azul, amarelo, ciano, magenta, desligar); "
      "resposta (resposta curta em portugues, ate 300 caracteres, sem inventar "
      "que fez algo fora da lista de acoes)."
      "\"},{\"inline_data\":{\"mime_type\":\"audio/wav\",\"data\":\"";
  const char* fim = "\"}}]}]}";

  size_t tamWav = CABECALHO + amostras * 2;
  size_t tamB64 = 4 * ((tamWav + 2) / 3);
  uint8_t* corpo = (uint8_t*)ps_malloc(inicio.length() + tamB64 + 1 + strlen(fim));
  if (!corpo) return false;

  cabecalhoWav(audio, amostras * 2);
  memcpy(corpo, inicio.c_str(), inicio.length());
  size_t n = 0;
  if (mbedtls_base64_encode(corpo + inicio.length(), tamB64 + 1, &n, audio, tamWav) != 0) {
    free(corpo);
    return false;
  }
  memcpy(corpo + inicio.length() + n, fim, strlen(fim));

  int cod = 0;
  String resp;
  for (int tentativa = 1; tentativa <= 3; tentativa++) {
    NetworkClientSecure cli;
    cli.setCACertBundle(ca_ini, ca_fim - ca_ini);
    HTTPClient http;
    http.begin(cli, String("https://generativelanguage.googleapis.com/v1beta/models/")
                    + MODELO + ":generateContent");
    http.addHeader("Content-Type", "application/json");
    http.addHeader("x-goog-api-key", API_KEY);
    http.setTimeout(20000);
    cod = http.POST(corpo, inicio.length() + n + strlen(fim));
    resp = http.getString();
    http.end();

    if (cod != 503 || tentativa == 3) break;
    Serial.println("Gemini ocupado, tentando de novo...");
    delay(2000 * tentativa);
  }
  free(corpo);

  JsonDocument doc;
  if (cod != 200 || deserializeJson(doc, resp)) {
    Serial.printf("Erro Gemini %d\n%s\n", cod, resp.c_str());
    return false;
  }
  String json;
  for (JsonObject p : doc["candidates"][0]["content"]["parts"].as<JsonArray>()) {
    if (!(p["thought"] | false)) json += p["text"] | "";
  }
  JsonDocument r;
  if (deserializeJson(r, json)) {
    Serial.println("Resposta invalida: " + json);
    return false;
  }
  ouvi     = r["ouvi"] | "";
  acao     = r["acao"] | "nenhuma";
  cor      = r["cor"] | "nenhuma";
  resposta = r["resposta"] | "";
  ouvi.toLowerCase();
  return true;
}

String detectarCorNaFala(const String& fala) {
  if (fala.indexOf("deslig") >= 0 || fala.indexOf("apag") >= 0) return "desligar";
  if (fala.indexOf("vermelh") >= 0) return "vermelho";
  if (fala.indexOf("verde") >= 0)   return "verde";
  if (fala.indexOf("azul claro") >= 0 || fala.indexOf("ciano") >= 0) return "ciano";
  if (fala.indexOf("azul") >= 0)    return "azul";
  if (fala.indexOf("amarel") >= 0)  return "amarelo";
  if (fala.indexOf("magenta") >= 0 || fala.indexOf("roxo") >= 0 || fala.indexOf("rosa") >= 0) return "magenta";
  if (fala.indexOf("branc") >= 0)   return "branco";
  return "nenhuma";
}

// ===================== COMANDOS ==========================
void executarAcao(const String& acao, const String& cor, const String& ouvi) {
  String corFinal = cor;
  if (corFinal == "nenhuma" || corFinal == "") {
    corFinal = detectarCorNaFala(ouvi);
  }

  if (acao == "desligar_luz" || corFinal == "desligar") {
    definirCor("desligar");
    return;
  }

  if (corFinal != "nenhuma" && corFinal != "") {
    definirCor(corFinal);
  } else if (acao == "ligar_luz") {
    definirCor("branco");
  } else if (acao == "piscar_luz") {
    uint8_t rBase = luzLigada ? alvoR : 255;
    uint8_t gBase = luzLigada ? alvoG : 255;
    uint8_t bBase = luzLigada ? alvoB : 255;
    for (int i = 0; i < 10; i++) {
      if (i % 2 == 0) aplicarLed(rBase / 6, gBase / 6, bBase / 6);
      else aplicarLed(0, 0, 0);
      delay(250);
    }
    aplicarLed(luzLigada ? alvoR / 6 : 0, luzLigada ? alvoG / 6 : 0, luzLigada ? alvoB / 6 : 0);
  }
}

void processarFala(size_t amostras) {
  bool dormindo = (estado == DORMINDO);
  if (!dormindo) mudar(PENSANDO);

  String ouvi, acao, cor, resposta;
  if (!consultar(amostras, ouvi, acao, cor, resposta)) {
    if (!dormindo) { mudar(TRISTE); delay(1500); mudar(ACORDADO); }
    return;
  }

  int pos = ouvi.indexOf(PALAVRA_ATIVACAO);
  if (dormindo) {
    if (pos < 0) return;
    mudar(ACORDANDO);
    delay(1300);
  }

  bool temComando = ouvi.length() > 0;
  if (pos >= 0) {
    temComando = false;
    for (size_t i = pos + strlen(PALAVRA_ATIVACAO); i < ouvi.length(); i++) {
      if (isalnum((unsigned char)ouvi[i])) temComando = true;
    }
  }

  if (temComando) {
    Serial.println("Voce: " + ouvi);
    Serial.println("Assistente: " + resposta);
    mudar(FELIZ);
    executarAcao(acao, cor, ouvi);
    delay(1500);
  }

  if (temComando || pos >= 0) ultimoComando = millis();
  mudar(temComando && acao == "dormir" ? DORMINDO : ACORDADO);
}

// ===================== MICROFONE =========================
int lerBloco(int16_t* pcm) {
  int32_t cru[BLOCO];
  size_t n = i2s.readBytes((char*)cru, sizeof(cru)) / 4;
  long soma = 0;
  for (int i = 0; i < BLOCO; i++) {
    pcm[i] = (i < (int)n) ? constrain(cru[i] >> 14, -32768, 32767) : 0;
    soma += pcm[i];
  }
  int media = soma / BLOCO;
  long volume = 0;
  for (int i = 0; i < BLOCO; i++) volume += abs(pcm[i] - media);
  return volume / BLOCO;
}

void atualizarDirecaoPorEnvelope(int volume, int limiar) {
  static int passoVarredura = 0;
  static unsigned long ultimoGiro = 0;
  if (volume <= limiar) return;

  ultimoSomDirecao = millis();
  if (millis() - ultimoGiro > 1200) {
    // Aproximacao com 1 microfone mono: alterna setores ao detectar fala
    const int setores[3] = { 45, 90, 135 };
    servoAlvoSom = setores[passoVarredura % 3];
    passoVarredura++;
    ultimoGiro = millis();
  }
}

void escutar() {
  static size_t posPre = 0, total = 0;
  static bool gravando = false;
  static int altos = 0, voz = 0, silencio = 0;
  static float ruido = 100;

  int16_t bloco[BLOCO];
  int volume = lerBloco(bloco);
  int limiar = max((int)(ruido * FATOR_RUIDO), LIMIAR_MINIMO);
  atualizarDirecaoPorEnvelope(volume, limiar);

  int16_t* pcm = (int16_t*)(audio + CABECALHO);

  if (!gravando) {
    memcpy(preBuffer + posPre, bloco, sizeof(bloco));
    posPre = (posPre + BLOCO) % PRE_AMOSTRAS;

    if (volume > limiar) altos++;
    else { altos = 0; ruido = ruido * 0.99f + volume * 0.01f; }

    if (altos >= 3) {
      memcpy(pcm, preBuffer + posPre, (PRE_AMOSTRAS - posPre) * 2);
      memcpy(pcm + PRE_AMOSTRAS - posPre, preBuffer, posPre * 2);
      total = PRE_AMOSTRAS;
      gravando = true;
      voz = altos;
      silencio = 0;
    }
    return;
  }

  memcpy(pcm + total, bloco, sizeof(bloco));
  total += BLOCO;
  if (volume > limiar * 0.7f) { voz++; silencio = 0; }
  else silencio++;

  bool cheio = total + BLOCO > AMOSTRAS_MAX;
  if (silencio < 45 && !cheio) return;

  if (cheio) ruido = ruido * 0.5f + volume * 0.5f;
  if (voz >= 15) processarFala(total);

  for (int i = 0; i < 10; i++) lerBloco(bloco);
  memset(preBuffer, 0, PRE_AMOSTRAS * 2);
  gravando = false;
  altos = 0;
}

// ===================== SETUP / LOOP ======================
void setup() {
  Serial.begin(115200);
  aplicarLed(0, 0, 0);
  iniciarServo();

  pinMode(TFT_BLK, OUTPUT);
  digitalWrite(TFT_BLK, HIGH);
  SPI.begin(TFT_SCL, -1, TFT_SDA, TFT_CS);
  tft.init(LARGURA, ALTURA);
  tft.setSPISpeed(40000000);
  tft.setRotation(0);
  tft.fillScreen(ST77XX_BLACK);

  audio = (uint8_t*)ps_malloc(CABECALHO + AMOSTRAS_MAX * 2);
  preBuffer = (int16_t*)ps_calloc(PRE_AMOSTRAS, 2);
  if (!audio || !preBuffer || !quadro.getBuffer()) {
    Serial.println("Sem memoria: ative a PSRAM no menu Ferramentas.");
    while (true) delay(1000);
  }

  i2s.setPins(MIC_SCK, MIC_WS, -1, MIC_SD);
  if (!i2s.begin(I2S_MODE_STD, TAXA, I2S_DATA_BIT_WIDTH_32BIT,
                 I2S_SLOT_MODE_MONO, I2S_STD_SLOT_LEFT)) {
    Serial.println("Erro no microfone I2S");
    while (true) delay(1000);
  }

  mudar(ACORDADO);
  xTaskCreatePinnedToCore(tarefaOlhos, "olhos", 4096, NULL, 1, NULL, 0);
  xTaskCreatePinnedToCore(tarefaServo, "servo", 4096, NULL, 1, NULL, 0);

  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_NOME, WIFI_SENHA);
  while (WiFi.status() != WL_CONNECTED) delay(200);
  Serial.println("Wi-Fi conectado. Diga: assistente");

  for (int i = 0; i < 30; i++) { int16_t b[BLOCO]; lerBloco(b); }
  ultimoComando = millis();
}

void loop() {
  escutar();
  if (estado == ACORDADO && millis() - ultimoComando > TEMPO_PARA_DORMIR) {
    mudar(DORMINDO);
  }
}
