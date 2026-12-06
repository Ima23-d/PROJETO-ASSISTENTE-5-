// Chatbot por voz/texto: ESP32-S3 + ST7789V3 + INMP441 (API Gemini)
// Segure o botao BOOT para falar, ou digite no Monitor Serial (115200).
#include <WiFi.h>
#include <NetworkClientSecure.h>
#include <HTTPClient.h>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <ArduinoJson.h>
#include <ESP_I2S.h>
#include <WebServer.h>
#include <Preferences.h>
#include <mbedtls/base64.h>

// ===== PREENCHA =====
const char* AP_NOME  = "Chatbot-ESP32";   // rede criada pela ESP
const char* AP_SENHA = "chatbot123";      // minimo de 8 caracteres
const char* API_KEY   = "SUA_CHAVE_GEMINI";
// ====================
// O gemini-2.5-flash foi aposentado em 01/12/2026; este e o substituto
const char* MODELO = "gemini-3.5-flash-lite";
const int LARGURA = 240, ALTURA = 280;   // use 320 se sua tela for 240x320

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

const int TAXA = 16000, SEG_MAX = 6;
const size_t AMOSTRAS_MAX = TAXA * SEG_MAX;

extern const uint8_t ca_ini[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t ca_fim[] asm("_binary_x509_crt_bundle_end");

Adafruit_ST7789 tft(TFT_CS, TFT_DC, TFT_RES);
I2SClass i2s;
WebServer web(80);
Preferences prefs;
String ultimaResposta;
uint8_t* audio;               // cabecalho WAV + amostras

// A fonte padrao nao tem acentos: converte UTF-8 para letras simples
String semAcento(const String& s) {
  const char* mapa = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPsaaaaaaaceeeeiiiidnooooo/ouuuuypy";
  String r;
  for (size_t i = 0; i < s.length(); i++) {
    uint8_t c = s[i];
    if (c < 128) r += (char)c;
    else if (c == 0xC3 && i + 1 < s.length()) r += mapa[(uint8_t)s[++i] - 0x80];
    else if (c >= 0xC0) {
      while (i + 1 < s.length() && ((uint8_t)s[i + 1] & 0xC0) == 0x80) i++;
      r += ' ';
    }
  }
  return r;
}

// Mostra o texto com quebra de linha e paginas
void mostrar(const char* titulo, const String& texto, uint16_t cor) {
  const int COLS = (LARGURA - 16) / 12, LINHAS = (ALTURA - 56) / 20;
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
      int fim = min(pos + COLS, (int)t.length());
      int nl = t.indexOf('\n', pos);
      if (nl >= 0 && nl <= fim) fim = nl;
      else if (fim < (int)t.length()) {
        int esp = t.lastIndexOf(' ', fim);
        if (esp > pos) fim = esp;
      }
      tft.setCursor(8, 48 + l * 20);
      tft.print(t.substring(pos, fim));
      pos = fim;
      if (pos < (int)t.length() && (t[pos] == ' ' || t[pos] == '\n')) pos++;
    }
    if (pos < (int)t.length()) delay(6000);
  } while (pos < (int)t.length());
}

// Envia o JSON ao Gemini e mostra a resposta
void enviar(uint8_t* corpo, size_t tam) {
  NetworkClientSecure cli;
  cli.setCACertBundle(ca_ini, ca_fim - ca_ini);
  HTTPClient http;
  http.begin(cli, String("https://generativelanguage.googleapis.com/v1beta/models/") + MODELO + ":generateContent");
  http.addHeader("Content-Type", "application/json");
  http.addHeader("x-goog-api-key", API_KEY);
  http.setTimeout(30000);
  int cod = http.POST(corpo, tam);
  String resp = http.getString();
  http.end();
  JsonDocument doc;
  if (cod != 200 || deserializeJson(doc, resp)) {
    Serial.println(resp);
    mostrar("Erro Gemini", String(cod), ST77XX_RED);
    return;
  }
  String r;
  for (JsonObject p : doc["candidates"][0]["content"]["parts"].as<JsonArray>())
    if (!(p["thought"] | false)) r += p["text"] | "";
  if (!r.length()) { Serial.println(resp); r = "Sem resposta."; }
  Serial.println(r);
  ultimaResposta = r;
  mostrar("Bot:", r, ST77XX_GREEN);
}

const char* INSTRUCAO = "Responda em portugues do Brasil, texto simples, no maximo 300 caracteres.";

void perguntar(const String& pergunta) {
  mostrar("Voce:", pergunta, ST77XX_CYAN);
  JsonDocument req;
  req["system_instruction"]["parts"][0]["text"] = INSTRUCAO;
  req["contents"][0]["parts"][0]["text"] = pergunta;
  String corpo;
  serializeJson(req, corpo);
  enviar((uint8_t*)corpo.c_str(), corpo.length());
}

// O Gemini entende audio: a gravacao vai em base64 numa unica chamada
void perguntarPorVoz(size_t n) {
  mostrar("Aguarde", "Pensando...", ST77XX_YELLOW);
  String ini = String("{\"system_instruction\":{\"parts\":[{\"text\":\"") + INSTRUCAO +
    "\"}]},\"contents\":[{\"parts\":[{\"text\":\"Responda ao que foi dito no audio.\"},"
    "{\"inline_data\":{\"mime_type\":\"audio/wav\",\"data\":\"";
  const char* fim = "\"}}]}]}";
  size_t tamWav = 44 + n * 2;
  size_t tamB64 = 4 * ((tamWav + 2) / 3);
  uint8_t* corpo = (uint8_t*)ps_malloc(ini.length() + tamB64 + 1 + strlen(fim));
  if (!corpo) { mostrar("Erro", "Sem memoria", ST77XX_RED); return; }
  memcpy(corpo, ini.c_str(), ini.length());
  size_t escrito = 0;
  if (mbedtls_base64_encode(corpo + ini.length(), tamB64 + 1, &escrito, audio, tamWav) != 0) {
    free(corpo); mostrar("Erro", "Base64", ST77XX_RED); return;
  }
  memcpy(corpo + ini.length() + escrito, fim, strlen(fim));
  enviar(corpo, ini.length() + escrito + strlen(fim));
  free(corpo);
}

void cabecalhoWav(uint8_t* h, uint32_t bytes) {
  auto p32 = [&](int o, uint32_t v) { memcpy(h + o, &v, 4); };
  auto p16 = [&](int o, uint16_t v) { memcpy(h + o, &v, 2); };
  memcpy(h, "RIFF", 4); p32(4, bytes + 36); memcpy(h + 8, "WAVEfmt ", 8);
  p32(16, 16); p16(20, 1); p16(22, 1); p32(24, TAXA); p32(28, TAXA * 2);
  p16(32, 2); p16(34, 16); memcpy(h + 36, "data", 4); p32(40, bytes);
}

size_t gravar() {
  mostrar("Ouvindo...", "Solte o botao para enviar.", ST77XX_YELLOW);
  int16_t* pcm = (int16_t*)(audio + 44);
  int32_t bloco[256];
  size_t n = 0;
  while (digitalRead(BOTAO) == LOW && n < AMOSTRAS_MAX) {
    size_t lidos = i2s.readBytes((char*)bloco, sizeof(bloco)) / 4;
    for (size_t i = 0; i < lidos && n < AMOSTRAS_MAX; i++)
      pcm[n++] = constrain(bloco[i] >> 14, -32768, 32767);
  }
  cabecalhoWav(audio, n * 2);
  return n;
}

String escapar(String t) {
  t.replace("&", "&amp;"); t.replace("<", "&lt;"); t.replace(">", "&gt;");
  return t;
}

void pagina() {
  String estado = WiFi.status() == WL_CONNECTED ? "Internet: conectada" : "Internet: desconectada";
  String h = "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'>"
    "<body style='font-family:sans-serif;max-width:420px;margin:auto;padding:16px'>"
    "<h2>Chatbot ESP32</h2><p>" + estado + "</p>"
    "<form method=post action=/perguntar><input name=p placeholder='Sua pergunta' required> "
    "<button>Enviar</button></form><p>" + escapar(ultimaResposta) + "</p>"
    "<h3>Wi-Fi com internet</h3><form method=post action=/wifi>"
    "<input name=s placeholder='Nome da rede' required><br><br>"
    "<input name=k type=password placeholder='Senha'><br><br><button>Conectar</button></form>";
  web.send(200, "text/html", h);
}

void voltar() {
  web.sendHeader("Location", "/");
  web.send(303);
}

void salvarWifi() {
  String ssid = web.arg("s"), senha = web.arg("k");
  prefs.putString("s", ssid);
  prefs.putString("k", senha);
  voltar();
  WiFi.disconnect();
  WiFi.begin(ssid.c_str(), senha.c_str());
  mostrar("WiFi", "Conectando em " + ssid, ST77XX_YELLOW);
}

void perguntaWeb() {
  String p = web.arg("p");
  p.trim();
  if (WiFi.status() != WL_CONNECTED) ultimaResposta = "Sem internet. Configure o Wi-Fi abaixo.";
  else if (p.length()) { ultimaResposta = ""; perguntar(p); if (!ultimaResposta.length()) ultimaResposta = "Erro no Gemini."; }
  voltar();
}

void setup() {
  Serial.begin(115200);
  pinMode(BOTAO, INPUT_PULLUP);
  pinMode(TFT_BLK, OUTPUT);
  digitalWrite(TFT_BLK, HIGH);
  SPI.begin(TFT_SCL, -1, TFT_SDA, TFT_CS);
  tft.init(LARGURA, ALTURA);
  tft.setRotation(0);
  tft.setTextWrap(false);

  audio = (uint8_t*)ps_malloc(44 + AMOSTRAS_MAX * 2);
  if (!audio) { mostrar("Erro", "Ative a PSRAM no menu Ferramentas.", ST77XX_RED); while (true) delay(1000); }

  i2s.setPins(MIC_SCK, MIC_WS, -1, MIC_SD);
  if (!i2s.begin(I2S_MODE_STD, TAXA, I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_MONO, I2S_STD_SLOT_LEFT)) {
    mostrar("Erro", "Microfone I2S", ST77XX_RED); while (true) delay(1000);
  }

  WiFi.mode(WIFI_AP_STA);
  WiFi.softAP(AP_NOME, AP_SENHA);
  prefs.begin("wifi", false);
  String ssid = prefs.getString("s", "");
  if (ssid.length()) WiFi.begin(ssid.c_str(), prefs.getString("k", "").c_str());

  web.on("/", HTTP_GET, pagina);
  web.on("/wifi", HTTP_POST, salvarWifi);
  web.on("/perguntar", HTTP_POST, perguntaWeb);
  web.begin();
  mostrar("Pronto!", String("Rede: ") + AP_NOME + "\nSenha: " + AP_SENHA + "\nAbra 192.168.4.1", ST77XX_GREEN);
}

void loop() {
  web.handleClient();
  static bool antes = false;
  bool agora = WiFi.status() == WL_CONNECTED;
  if (agora && !antes) mostrar("Online!", "Segure BOOT e fale, ou use 192.168.4.1", ST77XX_GREEN);
  antes = agora;
  if (Serial.available()) {
    String p = Serial.readStringUntil('\n');
    p.trim();
    if (p.length()) perguntar(p);
  }
  if (digitalRead(BOTAO) == LOW) {
    size_t n = gravar();
    if (n > TAXA / 2) {
      perguntarPorVoz(n);
    } else mostrar("Pronto!", "Segure o botao por mais tempo.", ST77XX_GREEN);
  }
  delay(10);
}
