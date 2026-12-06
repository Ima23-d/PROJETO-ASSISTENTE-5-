/*
 * ============================================================================
 *  CHATBOT POR VOZ E TEXTO
 *  ESP32-S3 + Display ST7789V3 + Microfone INMP441 + API Gemini
 * ============================================================================
 *  COMO USAR
 *    - Segure o botao BOOT para falar e solte para enviar.
 *    - Ou digite a pergunta no Monitor Serial (115200).
 *    - Ou conecte na rede Wi-Fi da ESP e abra http://192.168.4.1
 *
 *  ORGANIZACAO DO CODIGO
 *    1. Bibliotecas
 *    2. Configuracoes (o que voce precisa preencher)
 *    3. Pinos
 *    4. Constantes e variaveis globais
 *    5. Texto       -> remove acentos para a fonte do display
 *    6. Display     -> mostra textos com quebra de linha e paginas
 *    7. Gemini      -> envia texto/audio e mostra a resposta
 *    8. Audio       -> grava o microfone e monta o arquivo WAV
 *    9. Servidor web-> pagina de perguntas e configuracao do Wi-Fi
 *   10. Inicializacao (setup)
 *   11. Loop principal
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

// --- Rede Wi-Fi criada pela propria ESP (para acessar a pagina de controle) ---
const char* AP_NOME  = "Chatbot-ESP32";
const char* AP_SENHA = "chatbot123";          // minimo de 8 caracteres

// --- Gemini ---
const char* API_KEY = "SUA_CHAVE_GEMINI";
// O gemini-2.5-flash foi aposentado em 01/12/2026; este e o substituto
const char* MODELO  = "gemini-3.5-flash-lite";

// Instrucao fixa enviada junto de toda pergunta
const char* INSTRUCAO =
    "Responda em portugues do Brasil, texto simples, no maximo 300 caracteres.";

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
      // ASCII normal: copia direto
      r += (char)c;
    } else if (c == 0xC3 && i + 1 < s.length()) {
      // Letras acentuadas do portugues: usa a tabela
      r += mapa[(uint8_t)s[++i] - 0x80];
    } else if (c >= 0xC0) {
      // Outro caractere UTF-8 desconhecido: pula e coloca um espaco
      while (i + 1 < s.length() && ((uint8_t)s[i + 1] & 0xC0) == 0x80) i++;
      r += ' ';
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
  int pos = 0;                               // posicao atual dentro do texto

  do {
    // Cabecalho da pagina
    tft.fillScreen(ST77XX_BLACK);
    tft.setTextSize(2);
    tft.setTextColor(cor);
    tft.setCursor(8, 20);
    tft.print(titulo);

    // Corpo da pagina
    tft.setTextColor(ST77XX_WHITE);
    for (int l = 0; l < LINHAS && pos < (int)t.length(); l++) {
      int fim = min(pos + COLUNAS, (int)t.length());

      // Quebra no '\n' se houver um dentro da linha
      int nl = t.indexOf('\n', pos);
      if (nl >= 0 && nl <= fim) {
        fim = nl;
      }
      // Senao, tenta quebrar no ultimo espaco para nao cortar palavras
      else if (fim < (int)t.length()) {
        int esp = t.lastIndexOf(' ', fim);
        if (esp > pos) fim = esp;
      }

      tft.setCursor(8, 48 + l * 20);
      tft.print(t.substring(pos, fim));
      pos = fim;

      // Pula o espaco/quebra de linha usado como separador
      if (pos < (int)t.length() && (t[pos] == ' ' || t[pos] == '\n')) pos++;
    }

    // Ainda tem texto? Espera e mostra a proxima pagina
    if (pos < (int)t.length()) delay(6000);
  } while (pos < (int)t.length());
}


// ============================================================================
// 7. GEMINI
// ============================================================================

// Envia o corpo JSON ao Gemini, le a resposta e mostra no display.
void enviar(uint8_t* corpo, size_t tam) {
  // --- Requisicao HTTPS ---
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

  // --- Verifica erros ---
  JsonDocument doc;
  if (cod != 200 || deserializeJson(doc, resp)) {
    Serial.println(resp);
    mostrar("Erro Gemini", String(cod), ST77XX_RED);
    return;
  }

  // --- Junta os trechos de texto da resposta (ignora os "pensamentos") ---
  String r;
  for (JsonObject p : doc["candidates"][0]["content"]["parts"].as<JsonArray>()) {
    if (!(p["thought"] | false)) r += p["text"] | "";
  }
  if (!r.length()) {
    Serial.println(resp);
    r = "Sem resposta.";
  }

  // --- Mostra e guarda ---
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

// Pergunta feita por VOZ.
// O Gemini entende audio: o WAV gravado vai em base64 numa unica chamada.
// O JSON e montado "na mao" para nao duplicar o audio na memoria.
void perguntarPorVoz(size_t amostras) {
  mostrar("Aguarde", "Pensando...", ST77XX_YELLOW);

  // Parte inicial e final do JSON (o audio fica no meio)
  String inicio = String("{\"system_instruction\":{\"parts\":[{\"text\":\"") + INSTRUCAO +
      "\"}]},\"contents\":[{\"parts\":[{\"text\":\"Responda ao que foi dito no audio.\"},"
      "{\"inline_data\":{\"mime_type\":\"audio/wav\",\"data\":\"";
  const char* final = "\"}}]}]}";

  // Tamanhos: WAV original e quanto ele ocupa depois do base64
  size_t tamWav = TAM_CABECALHO + amostras * 2;
  size_t tamB64 = 4 * ((tamWav + 2) / 3);

  // Reserva a memoria do corpo inteiro na PSRAM
  uint8_t* corpo = (uint8_t*)ps_malloc(inicio.length() + tamB64 + 1 + strlen(final));
  if (!corpo) {
    mostrar("Erro", "Sem memoria", ST77XX_RED);
    return;
  }

  // Monta: [inicio][audio em base64][final]
  memcpy(corpo, inicio.c_str(), inicio.length());

  size_t escrito = 0;
  if (mbedtls_base64_encode(corpo + inicio.length(), tamB64 + 1, &escrito,
                            audio, tamWav) != 0) {
    free(corpo);
    mostrar("Erro", "Base64", ST77XX_RED);
    return;
  }

  memcpy(corpo + inicio.length() + escrito, final, strlen(final));

  // Envia e libera a memoria
  enviar(corpo, inicio.length() + escrito + strlen(final));
  free(corpo);
}


// ============================================================================
// 8. AUDIO
// ============================================================================

// Escreve os 44 bytes de cabecalho de um WAV (PCM, mono, 16 bits, 16 kHz).
void cabecalhoWav(uint8_t* h, uint32_t bytesDeAudio) {
  auto p32 = [&](int o, uint32_t v) { memcpy(h + o, &v, 4); };
  auto p16 = [&](int o, uint16_t v) { memcpy(h + o, &v, 2); };

  memcpy(h, "RIFF", 4);
  p32(4, bytesDeAudio + 36);          // tamanho do arquivo - 8
  memcpy(h + 8, "WAVEfmt ", 8);
  p32(16, 16);                        // tamanho do bloco "fmt"
  p16(20, 1);                         // formato: PCM
  p16(22, 1);                         // canais: 1 (mono)
  p32(24, TAXA);                      // taxa de amostragem
  p32(28, TAXA * 2);                  // bytes por segundo
  p16(32, 2);                         // bytes por amostra
  p16(34, 16);                        // bits por amostra
  memcpy(h + 36, "data", 4);
  p32(40, bytesDeAudio);              // tamanho do audio
}

// Grava enquanto o botao estiver pressionado (ate SEGUNDOS_MAX).
// Retorna o numero de amostras gravadas.
size_t gravar() {
  mostrar("Ouvindo...", "Solte o botao para enviar.", ST77XX_YELLOW);

  int16_t* pcm = (int16_t*)(audio + TAM_CABECALHO);   // amostras vem depois do cabecalho
  int32_t bloco[256];                                 // leitura do I2S (32 bits por amostra)
  size_t n = 0;

  while (digitalRead(BOTAO) == LOW && n < AMOSTRAS_MAX) {
    size_t lidos = i2s.readBytes((char*)bloco, sizeof(bloco)) / 4;

    for (size_t i = 0; i < lidos && n < AMOSTRAS_MAX; i++) {
      // O INMP441 entrega 24 bits dentro de 32: reduz para 16 bits
      pcm[n++] = constrain(bloco[i] >> 14, -32768, 32767);
    }
  }

  cabecalhoWav(audio, n * 2);
  return n;
}


// ============================================================================
// 9. SERVIDOR WEB
// ============================================================================

// Evita que o texto da resposta seja interpretado como HTML.
String escapar(String t) {
  t.replace("&", "&amp;");
  t.replace("<", "&lt;");
  t.replace(">", "&gt;");
  return t;
}

// Redireciona o navegador de volta para a pagina inicial.
void voltar() {
  web.sendHeader("Location", "/");
  web.send(303);
}

// GET /  -> pagina principal (pergunta + configuracao do Wi-Fi)
void pagina() {
  String estado = (WiFi.status() == WL_CONNECTED) ? "Internet: conectada"
                                                  : "Internet: desconectada";
  String h =
      "<!doctype html><meta charset=utf-8><meta name=viewport content='width=device-width'>"
      "<body style='font-family:sans-serif;max-width:420px;margin:auto;padding:16px'>"
      "<h2>Chatbot ESP32</h2><p>" + estado + "</p>"

      // Formulario de pergunta + ultima resposta
      "<form method=post action=/perguntar><input name=p placeholder='Sua pergunta' required> "
      "<button>Enviar</button></form><p>" + escapar(ultimaResposta) + "</p>"

      // Formulario de Wi-Fi
      "<h3>Wi-Fi com internet</h3><form method=post action=/wifi>"
      "<input name=s placeholder='Nome da rede' required><br><br>"
      "<input name=k type=password placeholder='Senha'><br><br>"
      "<button>Conectar</button></form>";

  web.send(200, "text/html", h);
}

// POST /wifi -> salva a rede na memoria e tenta conectar
void salvarWifi() {
  String ssid  = web.arg("s");
  String senha = web.arg("k");

  prefs.putString("s", ssid);
  prefs.putString("k", senha);

  voltar();                               // responde antes de reconectar
  WiFi.disconnect();
  WiFi.begin(ssid.c_str(), senha.c_str());
  mostrar("WiFi", "Conectando em " + ssid, ST77XX_YELLOW);
}

// POST /perguntar -> envia a pergunta digitada na pagina ao Gemini
void perguntaWeb() {
  String p = web.arg("p");
  p.trim();

  if (WiFi.status() != WL_CONNECTED) {
    ultimaResposta = "Sem internet. Configure o Wi-Fi abaixo.";
  } else if (p.length()) {
    ultimaResposta = "";
    perguntar(p);
    if (!ultimaResposta.length()) ultimaResposta = "Erro no Gemini.";
  }

  voltar();
}


// ============================================================================
// 10. INICIALIZACAO (setup)
// ============================================================================

// Liga o display e a luz de fundo.
void iniciarDisplay() {
  pinMode(TFT_BLK, OUTPUT);
  digitalWrite(TFT_BLK, HIGH);

  SPI.begin(TFT_SCL, -1, TFT_SDA, TFT_CS);
  tft.init(LARGURA, ALTURA);
  tft.setRotation(0);
  tft.setTextWrap(false);
}

// Reserva o buffer de audio na PSRAM (precisa estar ativada no menu Ferramentas).
void iniciarBufferAudio() {
  audio = (uint8_t*)ps_malloc(TAM_CABECALHO + AMOSTRAS_MAX * 2);
  if (!audio) {
    mostrar("Erro", "Ative a PSRAM no menu Ferramentas.", ST77XX_RED);
    while (true) delay(1000);
  }
}

// Configura o microfone I2S.
void iniciarMicrofone() {
  i2s.setPins(MIC_SCK, MIC_WS, -1, MIC_SD);

  bool ok = i2s.begin(I2S_MODE_STD, TAXA, I2S_DATA_BIT_WIDTH_32BIT,
                      I2S_SLOT_MODE_MONO, I2S_STD_SLOT_LEFT);
  if (!ok) {
    mostrar("Erro", "Microfone I2S", ST77XX_RED);
    while (true) delay(1000);
  }
}

// Cria a rede da ESP e reconecta no Wi-Fi salvo (se existir).
void iniciarWifi() {
  WiFi.mode(WIFI_AP_STA);                 // AP (rede da ESP) + STA (internet)
  WiFi.softAP(AP_NOME, AP_SENHA);

  prefs.begin("wifi", false);
  String ssid = prefs.getString("s", "");
  if (ssid.length()) {
    WiFi.begin(ssid.c_str(), prefs.getString("k", "").c_str());
  }
}

// Registra as rotas da pagina web e liga o servidor.
void iniciarServidorWeb() {
  web.on("/",          HTTP_GET,  pagina);
  web.on("/wifi",      HTTP_POST, salvarWifi);
  web.on("/perguntar", HTTP_POST, perguntaWeb);
  web.begin();
}

void setup() {
  Serial.begin(115200);
  pinMode(BOTAO, INPUT_PULLUP);

  iniciarDisplay();
  iniciarBufferAudio();
  iniciarMicrofone();
  iniciarWifi();
  iniciarServidorWeb();

  mostrar("Pronto!",
          String("Rede: ") + AP_NOME + "\nSenha: " + AP_SENHA + "\nAbra 192.168.4.1",
          ST77XX_GREEN);
}


// ============================================================================
// 11. LOOP PRINCIPAL
// ============================================================================

// Avisa no display quando a internet acabou de conectar.
void verificarConexao() {
  static bool estavaOnline = false;
  bool online = (WiFi.status() == WL_CONNECTED);

  if (online && !estavaOnline) {
    mostrar("Online!", "Segure BOOT e fale, ou use 192.168.4.1", ST77XX_GREEN);
  }
  estavaOnline = online;
}

// Le uma pergunta digitada no Monitor Serial.
void verificarSerial() {
  if (!Serial.available()) return;

  String p = Serial.readStringUntil('\n');
  p.trim();
  if (p.length()) perguntar(p);
}

// Se o botao BOOT estiver pressionado, grava e envia a pergunta por voz.
void verificarBotao() {
  if (digitalRead(BOTAO) != LOW) return;

  size_t n = gravar();
  if (n > TAXA / 2) {                     // precisa de pelo menos 0,5 s de audio
    perguntarPorVoz(n);
  } else {
    mostrar("Pronto!", "Segure o botao por mais tempo.", ST77XX_GREEN);
  }
}

void loop() {
  web.handleClient();       // atende a pagina web
  verificarConexao();       // avisa quando ficar online
  verificarSerial();        // pergunta por texto (Serial)
  verificarBotao();         // pergunta por voz (botao BOOT)
  delay(10);
}
