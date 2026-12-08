/*
 * ============================================================================
 *  CHATBOT POR VOZ E TEXTO
 *  ESP32-S3 + Display ST7789V3 + Microfone INMP441 + API Gemini
 * ============================================================================
 *  COMO USAR
 *    - Primeira vez (ou sem Wi-Fi salvo): a placa cria a rede "Chatbot-ESP32".
 *      Conecte nela, abra http://192.168.4.1 e informe o Wi-Fi com internet.
 *    - Depois de configurada: a placa conecta sozinha na sua rede (sem AP).
 *    - Segure o botao BOOT para falar e solte para enviar.
 *    - Ou digite a pergunta no Monitor Serial (115200).
 *    - Para trocar de rede: digite "config" no Monitor Serial.
 *
 *  ORGANIZACAO DO CODIGO
 *    1. Bibliotecas
 *    2. Configuracoes (o que voce precisa preencher)
 *    3. Pinos
 *    4. Constantes e variaveis globais
 *    5. Texto       -> remove acentos para a fonte do display
 *    6. Display     -> mostra textos com quebra de linha e paginas
 *    7. Wi-Fi       -> modo estacao (STA) e modo de configuracao (AP)
 *    8. Gemini      -> envia texto/audio e mostra a resposta
 *    9. Audio       -> grava o microfone e monta o arquivo WAV
 *   10. Servidor web-> pagina de perguntas e configuracao do Wi-Fi
 *   11. Inicializacao (setup)
 *   12. Loop principal
 * ============================================================================
 */


// ============================================================================
// 1. BIBLIOTECAS
// ============================================================================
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


// ============================================================================
// 2. CONFIGURACOES  (PREENCHA AQUI)
// ============================================================================

// --- Rede criada pela ESP, usada SOMENTE para configurar o Wi-Fi ---
const char* AP_NOME  = "Chatbot-ESP32";
const char* AP_SENHA = "chatbot123";          // minimo de 8 caracteres

// --- Gemini ---
const char* API_KEY = "SUA_CHAVE_GEMINI";
// Confira no Google AI Studio se o modelo existe para a sua conta
const char* MODELO  = "gemini-3.5-flash-lite";

// Instrucao fixa enviada junto de toda pergunta
const char* INSTRUCAO =
    "Responda em portugues do Brasil, texto simples, no maximo 300 caracteres.";

// --- Potencia do Wi-Fi: menor = menos pico de corrente (menos brownout) ---
const wifi_power_t POTENCIA_WIFI = WIFI_POWER_8_5dBm;

// --- Tela (use ALTURA = 320 se sua tela for 240x320) ---
const int LARGURA = 240;
const int ALTURA  = 280;


// ============================================================================
// 3. PINOS
// ============================================================================

// Display ST7789V3 (SPI)
#define TFT_SCL 12
#define TFT_SDA 11
#define TFT_RES 9
#define TFT_DC  8
#define TFT_CS  10
#define TFT_BLK 7

// Microfone INMP441 (I2S)
#define MIC_WS  4
#define MIC_SCK 5
#define MIC_SD  6

// Botao BOOT da placa
#define BOTAO   0


// ============================================================================
// 4. CONSTANTES E VARIAVEIS GLOBAIS
// ============================================================================

// --- Audio ---
const int    TAXA          = 16000;               // amostras por segundo
const int    SEGUNDOS_MAX  = 6;                   // gravacao maxima
const size_t AMOSTRAS_MAX  = TAXA * SEGUNDOS_MAX;
const size_t TAM_CABECALHO = 44;                  // tamanho do cabecalho WAV

// --- Certificados HTTPS (embutidos pelo Arduino-ESP32) ---
extern const uint8_t ca_ini[] asm("_binary_x509_crt_bundle_start");
extern const uint8_t ca_fim[] asm("_binary_x509_crt_bundle_end");

// --- Objetos ---
Adafruit_ST7789 tft(TFT_CS, TFT_DC, TFT_RES);
I2SClass        i2s;
WebServer       web(80);
Preferences     prefs;

// --- Estado ---
String   ultimaResposta;      // ultima resposta do Gemini (mostrada na pagina web)
uint8_t* audio;               // buffer na PSRAM: cabecalho WAV + amostras


// ============================================================================
// 5. TEXTO
// ============================================================================

// A fonte padrao do display nao tem acentos.
// Converte texto UTF-8 em letras simples (ex.: "a" com til vira "a").
String semAcento(const String& s) {
  // Tabela dos caracteres 0xC0..0xFF (Latin-1) sem acento
  const char* mapa =
      "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYPsaaaaaaaceeeeiiiidnooooo/ouuuuypy";
  String r;

  for (size_t i = 0; i < s.length(); i++) {
    uint8_t c = s[i];

    if (c < 128) {
      r += (char)c;                                   // ASCII normal
    } else if (c == 0xC3 && i + 1 < s.length()) {
      r += mapa[(uint8_t)s[++i] - 0x80];              // letra acentuada
    } else if (c >= 0xC0) {
      while (i + 1 < s.length() && ((uint8_t)s[i + 1] & 0xC0) == 0x80) i++;
      r += ' ';                                       // caractere desconhecido
    }
  }
  return r;
}


// ============================================================================
// 6. DISPLAY
// ============================================================================

// Mostra um titulo e um texto, com quebra de linha automatica.
// Se o texto nao couber em uma tela, mostra em varias paginas (6 s cada).
void mostrar(const char* titulo, const String& texto, uint16_t cor) {
  const int COLUNAS = (LARGURA - 16) / 12;   // caracteres por linha (fonte tamanho 2)
  const int LINHAS  = (ALTURA - 56) / 20;    // linhas de texto por pagina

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

    if (pos < (int)t.length()) delay(6000);
  } while (pos < (int)t.length());
}


// ============================================================================
// 7. WI-FI
// ============================================================================

// Liga o modo de configuracao: so a rede da ESP, sem conexao com a sua rede.
void iniciarModoConfig() {
  WiFi.disconnect(true);
  WiFi.mode(WIFI_AP);                     // so AP: menos corrente que AP+STA
  WiFi.setTxPower(POTENCIA_WIFI);
  WiFi.softAP(AP_NOME, AP_SENHA);
  mostrar("Config Wi-Fi",
          String("Rede: ") + AP_NOME + "\nSenha: " + AP_SENHA + "\nAbra 192.168.4.1",
          ST77XX_YELLOW);
}

// Conecta na sua rede (somente modo estacao) e espera ate o timeout.
bool conectarWifi(const String& ssid, const String& senha, uint32_t timeoutMs = 15000) {
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);                    // so cliente: sem AP
  WiFi.setTxPower(POTENCIA_WIFI);
  WiFi.begin(ssid.c_str(), senha.c_str());

  mostrar("WiFi", "Conectando em " + ssid, ST77XX_YELLOW);

  uint32_t inicio = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - inicio < timeoutMs) {
    delay(250);
  }
  return WiFi.status() == WL_CONNECTED;
}


// ============================================================================
// 8. GEMINI
// ============================================================================

// Envia o corpo JSON ao Gemini, le a resposta e mostra no display.
void enviar(uint8_t* corpo, size_t tam) {
  NetworkClientSecure cli;
  cli.setCACertBundle(ca_ini, ca_fim - ca_ini);

  HTTPClient http;
  http.begin(cli, String("https://generativelanguage.googleapis.com/v1beta/models/")
                  + MODELO + ":generateContent");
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

  // Junta os trechos de texto (ignora os "pensamentos")
  String r;
  for (JsonObject p : doc["candidates"][0]["content"]["parts"].as<JsonArray>()) {
    if (!(p["thought"] | false)) r += p["text"] | "";
  }
  if (!r.length()) {
    Serial.println(resp);
    r = "Sem resposta.";
  }

  Serial.println(r);
  ultimaResposta = r;
  mostrar("Bot:", r, ST77XX_GREEN);
}

// Pergunta feita por TEXTO (Serial ou pagina web)
void perguntar(const String& pergunta) {
  mostrar("Voce:", pergunta, ST77XX_CYAN);

  JsonDocument req;
  req["system_instruction"]["parts"][0]["text"] = INSTRUCAO;
  req["contents"][0]["parts"][0]["text"]        = pergunta;

  String corpo;
  serializeJson(req, corpo);
  enviar((uint8_t*)corpo.c_str(), corpo.length());
}

// Pergunta feita por VOZ: o WAV vai em base64 numa unica chamada.
void perguntarPorVoz(size_t amostras) {
  mostrar("Aguarde", "Pensando...", ST77XX_YELLOW);

  String inicio = String("{\"system_instruction\":{\"parts\":[{\"text\":\"") + INSTRUCAO +
      "\"}]},\"contents\":[{\"parts\":[{\"text\":\"Responda ao que foi dito no audio.\"},"
      "{\"inline_data\":{\"mime_type\":\"audio/wav\",\"data\":\"";
  const char* final = "\"}}]}]}";

  size_t tamWav = TAM_CABECALHO + amostras * 2;
  size_t tamB64 = 4 * ((tamWav + 2) / 3);

  uint8_t* corpo = (uint8_t*)ps_malloc(inicio.length() + tamB64 + 1 + strlen(final));
  if (!corpo) {
    mostrar("Erro", "Sem memoria", ST77XX_RED);
    return;
  }

  memcpy(corpo, inicio.c_str(), inicio.length());

  size_t escrito = 0;
  if (mbedtls_base64_encode(corpo + inicio.length(), tamB64 + 1, &escrito,
                            audio, tamWav) != 0) {
    free(corpo);
    mostrar("Erro", "Base64", ST77XX_RED);
    return;
  }

  memcpy(corpo + inicio.length() + escrito, final, strlen(final));

  enviar(corpo, inicio.length() + escrito + strlen(final));
  free(corpo);
}


// ============================================================================
// 9. AUDIO
// ============================================================================

// Escreve os 44 bytes de cabecalho de um WAV (PCM, mono, 16 bits, 16 kHz).
void cabecalhoWav(uint8_t* h, uint32_t bytesDeAudio) {
  auto p32 = [&](int o, uint32_t v) { memcpy(h + o, &v, 4); };
  auto p16 = [&](int o, uint16_t v) { memcpy(h + o, &v, 2); };

  memcpy(h, "RIFF", 4);
  p32(4, bytesDeAudio + 36);
  memcpy(h + 8, "WAVEfmt ", 8);
  p32(16, 16);
  p16(20, 1);                         // PCM
  p16(22, 1);                         // mono
  p32(24, TAXA);
  p32(28, TAXA * 2);
  p16(32, 2);
  p16(34, 16);
  memcpy(h + 36, "data", 4);
  p32(40, bytesDeAudio);
}

// Grava enquanto o botao estiver pressionado (ate SEGUNDOS_MAX).
size_t gravar() {
  mostrar("Ouvindo...", "Solte o botao para enviar.", ST77XX_YELLOW);

  int16_t* pcm = (int16_t*)(audio + TAM_CABECALHO);
  int32_t bloco[256];
  size_t n = 0;

  while (digitalRead(BOTAO) == LOW && n < AMOSTRAS_MAX) {
    size_t lidos = i2s.readBytes((char*)bloco, sizeof(bloco)) / 4;

    for (size_t i = 0; i < lidos && n < AMOSTRAS_MAX; i++) {
      pcm[n++] = constrain(bloco[i] >> 14, -32768, 32767);   // 24 bits -> 16 bits
    }
  }

  cabecalhoWav(audio, n * 2);
  return n;
}


// ============================================================================
// 10. SERVIDOR WEB
// ============================================================================

// Evita que o texto da resposta seja interpretado como HTML.
String escapar(String t) {
  t.replace("&", "&amp;");
  t.replace("<", "&lt;");
  t.replace(">", "&gt;");
  return t;
}

void voltar() {
  web.sendHeader("Location", "/");
  web.send(303);
}

// GET / -> pagina de pergunta (e de configuracao, quando estiver em modo AP)
void pagina() {
  bool online = (WiFi.status() == WL_CONNECTED);
  String estado = online ? "Internet: conectada (" + WiFi.localIP().toString() + ")"
                         : "Internet: desconectada";

  String h =
      "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'>"
      "<body style='font-family:sans-serif;max-width:420px;margin:auto;padding:16px'>"
      "<h2>Chatbot ESP32</h2><p>" + estado + "</p>";

  if (online) {
    h += "<form method=post action=/perguntar><input name=p placeholder='Sua pergunta' required> "
         "<button>Enviar</button></form><p>" + escapar(ultimaResposta) + "</p>";
  }

  // Formulario de Wi-Fi (sempre disponivel no modo AP)
  h += "<h3>Wi-Fi com internet</h3><form method=post action=/wifi>"
       "<input name=s placeholder='Nome da rede' required><br><br>"
       "<input name=k type=password placeholder='Senha'><br><br>"
       "<button>Conectar</button></form>";

  web.send(200, "text/html", h);
}

// POST /wifi -> salva a rede e conecta (so em modo STA)
void salvarWifi() {
  String ssid  = web.arg("s");
  String senha = web.arg("k");

  prefs.putString("s", ssid);
  prefs.putString("k", senha);

  voltar();
  delay(500);                             // tempo para o navegador receber o redirecionamento

  if (conectarWifi(ssid, senha)) {
    mostrar("Online!", "IP: " + WiFi.localIP().toString() + "\nSegure BOOT e fale", ST77XX_GREEN);
  } else {
    mostrar("Falha", "Nao conectou. Verifique a rede e a senha.", ST77XX_RED);
    delay(3000);
    iniciarModoConfig();
  }
}

// POST /perguntar -> envia a pergunta digitada na pagina ao Gemini
void perguntaWeb() {
  String p = web.arg("p");
  p.trim();

  if (WiFi.status() != WL_CONNECTED) {
    ultimaResposta = "Sem internet. Configure o Wi-Fi.";
  } else if (p.length()) {
    ultimaResposta = "";
    perguntar(p);
    if (!ultimaResposta.length()) ultimaResposta = "Erro no Gemini.";
  }

  voltar();
}


// ============================================================================
// 11. INICIALIZACAO (setup)
// ============================================================================

void iniciarDisplay() {
  pinMode(TFT_BLK, OUTPUT);
  digitalWrite(TFT_BLK, HIGH);

  SPI.begin(TFT_SCL, -1, TFT_SDA, TFT_CS);
  tft.init(LARGURA, ALTURA);
  tft.setRotation(0);
  tft.setTextWrap(false);
}

void iniciarBufferAudio() {
  audio = (uint8_t*)ps_malloc(TAM_CABECALHO + AMOSTRAS_MAX * 2);
  if (!audio) {
    mostrar("Erro", "Ative a PSRAM no menu Ferramentas.", ST77XX_RED);
    while (true) delay(1000);
  }
}

void iniciarMicrofone() {
  i2s.setPins(MIC_SCK, MIC_WS, -1, MIC_SD);

  bool ok = i2s.begin(I2S_MODE_STD, TAXA, I2S_DATA_BIT_WIDTH_32BIT,
                      I2S_SLOT_MODE_MONO, I2S_STD_SLOT_LEFT);
  if (!ok) {
    mostrar("Erro", "Microfone I2S", ST77XX_RED);
    while (true) delay(1000);
  }
}

void iniciarServidorWeb() {
  web.on("/",          HTTP_GET,  pagina);
  web.on("/wifi",      HTTP_POST, salvarWifi);
  web.on("/perguntar", HTTP_POST, perguntaWeb);
  web.begin();
}

// Conecta na rede salva. Se nao houver rede ou falhar, sobe o modo de configuracao.
void iniciarWifi() {
  prefs.begin("wifi", false);
  String ssid  = prefs.getString("s", "");
  String senha = prefs.getString("k", "");

  if (ssid.length() && conectarWifi(ssid, senha)) {
    mostrar("Online!", "IP: " + WiFi.localIP().toString() + "\nSegure BOOT e fale", ST77XX_GREEN);
  } else {
    if (ssid.length()) {
      mostrar("Falha", "Sem conexao com a rede salva.", ST77XX_RED);
      delay(3000);
    }
    iniciarModoConfig();
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(BOTAO, INPUT_PULLUP);

  iniciarDisplay();
  iniciarBufferAudio();
  iniciarMicrofone();
  iniciarWifi();
  iniciarServidorWeb();
}


// ============================================================================
// 12. LOOP PRINCIPAL
// ============================================================================

// Comandos e perguntas pelo Monitor Serial.
void verificarSerial() {
  if (!Serial.available()) return;

  String p = Serial.readStringUntil('\n');
  p.trim();

  if (p.equalsIgnoreCase("config")) {
    iniciarModoConfig();                  // volta a criar a rede para trocar o Wi-Fi
  } else if (p.length()) {
    perguntar(p);
  }
}

// Se o botao BOOT estiver pressionado, grava e envia a pergunta por voz.
void verificarBotao() {
  if (digitalRead(BOTAO) != LOW) return;

  size_t n = gravar();
  if (n > TAXA / 2) {                     // pelo menos 0,5 s de audio
    perguntarPorVoz(n);
  } else {
    mostrar("Pronto!", "Segure o botao por mais tempo.", ST77XX_GREEN);
  }
}

void loop() {
  web.handleClient();
  verificarSerial();
  verificarBotao();
  delay(10);
}
