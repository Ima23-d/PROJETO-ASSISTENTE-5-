# Chatbot por voz com ESP32-S3

Chatbot de voz feito com **ESP32-S3**, **display LCD ST7789V3** e **microfone INMP441**. Você segura o botão **BOOT**, fala, solta, e a **resposta do Gemini** aparece na tela.

> **Status:** o código foi escrito para este projeto, mas ainda não foi validado de ponta a ponta na placa. O teste isolado do microfone funcionou (canal esquerdo com sinal). Teste cada parte separadamente, como descrito em [Testes por etapas](#testes-por-etapas).

---

## Sumário
1. [Como funciona](#como-funciona)
2. [Materiais](#materiais)
3. [Diagrama de ligações](#diagrama-de-ligações)
4. [Preparação da Arduino IDE](#preparação-da-arduino-ide)
5. [Configuração do código](#configuração-do-código)
6. [Primeiro uso e Wi-Fi](#primeiro-uso-e-wi-fi)
7. [Como usar](#como-usar)
8. [Testes por etapas](#testes-por-etapas)
9. [Solução de problemas](#solução-de-problemas)
10. [Limitações](#limitações)
11. [Segurança](#segurança)
12. [Personalização](#personalização)
13. [Sugestão de protótipo](#sugestão-de-protótipo)

---

## Como funciona

```
Voz → INMP441 (I2S) → ESP32-S3 grava até 6 s → WAV em base64
    → Wi-Fi com internet → API do Gemini → texto da resposta → tela ST7789V3
```

1. A ESP32-S3 cria a própria rede Wi-Fi (**Chatbot-ESP32**) e uma página de configuração em `192.168.4.1`.
2. Pela página, você informa o Wi-Fi **com internet**. A placa guarda esses dados na memória.
3. Com **BOOT** pressionado, o microfone grava a 16 kHz, 16 bits, mono, por até **6 segundos**.
4. O áudio vai em **base64** para o Gemini em uma única chamada. O modelo entende a fala e responde em texto.
5. A resposta aparece na tela, com quebra de linha e paginação.

A inteligência **não roda na ESP32**. Ela está nos servidores do Google, então é preciso internet e chave de API.

A rede criada pela ESP32 **não tem internet**. Por isso a placa usa dois modos ao mesmo tempo: ponto de acesso (para configurar) e estação (para acessar a internet).

## Materiais

| Item | Observação |
|---|---|
| ESP32-S3-DevKitC-1 (ou similar) | Com **PSRAM** (N8R8, N16R8, N8R2…) |
| Display LCD ST7789V3 SPI, 8 pinos | Resolução 240x280 ou 240x320 |
| Microfone INMP441 (I2S) | Com os pinos **soldados** |
| Cabo USB de dados | Curto e de boa qualidade |
| Jumpers e protoboard | |
| Wi-Fi 2,4 GHz com internet | A ESP32-S3 não conecta em 5 GHz |
| Chave da API do Gemini | Criada no Google AI Studio |

## Diagrama de ligações

![Diagrama de ligações](imagens/diagrama_esp32s3.png)

### Microfone INMP441

| INMP441 | ESP32-S3 | Cor sugerida |
|---|---|---|
| VDD | 3V3 | Vermelho |
| GND | GND | Preto |
| SD | GPIO6 | Verde |
| WS | GPIO4 | Amarelo |
| SCK | GPIO5 | Laranja |
| L/R | GND | Preto |

### Display ST7789V3

| LCD | ESP32-S3 | Cor sugerida |
|---|---|---|
| GND | GND | Preto |
| VCC | 3V3 | Vermelho |
| SCL | GPIO12 | Amarelo |
| SDA | GPIO11 | Azul |
| RES | GPIO9 | Roxo |
| DC | GPIO8 | Verde |
| CS | GPIO10 | Laranja |
| BLK | GPIO7 | Cinza |

### Botão
Usa o botão **BOOT** da própria placa (**GPIO0**). Não precisa de ligação extra.

### Observações sobre as ligações
- **Alimente o microfone em 3,3 V.** Nunca em 5 V.
- O display deve ficar no **3V3**, a menos que o módulo informe um regulador e aceite 5 V.
- **L/R no GND** seleciona o canal esquerdo (o código usa `I2S_STD_SLOT_LEFT`). O canal direito ficará em zero, e isso é normal.
- Em alguns módulos, **SCL** é o clock SPI e **SDA** é o MOSI, apesar dos nomes parecerem de I2C. Alguns usam **BL** no lugar de **BLK**.
- Todos os GND devem ser comuns.
- Desligue o USB antes de mudar qualquer fio.

## Preparação da Arduino IDE

### 1. Suporte à ESP32
Em **Arquivo > Preferências**, adicione em "URLs Adicionais para Gerenciadores de Placas":
```
https://espressif.github.io/arduino-esp32/package_esp32_index.json
```
Depois, em **Ferramentas > Placa > Gerenciador de Placas**, instale **esp32** (Espressif Systems), versão **3.x**.

### 2. Bibliotecas
Em **Ferramentas > Gerenciar Bibliotecas**:
- **Adafruit ST7735 and ST7789 Library**
- **Adafruit GFX Library**
- **ArduinoJson** (Benoit Blanchon), versão 7

As demais (`WiFi`, `WebServer`, `Preferences`, `ESP_I2S`, `HTTPClient`, `NetworkClientSecure`) vêm com o pacote da ESP32.

### 3. Menu Ferramentas

| Opção | Valor |
|---|---|
| Placa | ESP32S3 Dev Module |
| Porta | A porta COM da placa |
| USB CDC On Boot | **Disabled** no conector UART; **Enabled** no conector USB |
| Flash Size | Conforme o módulo (N8 = 8 MB, N16 = 16 MB) |
| **PSRAM** | **OPI PSRAM** (N8R8, N16R8) ou **QSPI PSRAM** (N8R2, N4R2) |
| Partition Scheme | Huge APP (3MB No OTA/1MB SPIFFS) |
| Upload Speed | 921600 (use 115200 se falhar) |

> A **PSRAM é obrigatória**: o código reserva a gravação e o corpo da requisição nela. Sem ela, a tela mostra *"Ative a PSRAM no menu Ferramentas"*.

O código do módulo costuma estar na tampa metálica (por exemplo, N16R8).

## Configuração do código

Abra `chatbot_esp32s3.ino` e ajuste:

```cpp
const char* AP_NOME  = "Chatbot-ESP32";   // rede criada pela ESP
const char* AP_SENHA = "chatbot123";      // mínimo de 8 caracteres
const char* API_KEY  = "SUA_CHAVE_GEMINI";
const char* MODELO   = "gemini-3.5-flash-lite";
const int LARGURA = 240, ALTURA = 280;    // use 320 se a tela for 240x320
```

| Constante | Função |
|---|---|
| `AP_NOME` / `AP_SENHA` | Rede criada pela ESP32. Troque a senha padrão |
| `API_KEY` | Chave do Gemini. **Não compartilhe o arquivo preenchido** |
| `MODELO` | gemini-3.5-flash-lite |
| `LARGURA` / `ALTURA` | Resolução da tela |
| `SEG_MAX` | Duração máxima da gravação (padrão 6 s) |
| `INSTRUCAO` | Instrução que orienta o estilo da resposta |

A chave é criada em [aistudio.google.com](https://aistudio.google.com) (opção *Get API key*). Verifique no Google AI Studio os modelos e limites disponíveis para a sua conta.

## Primeiro uso e Wi-Fi

1. Grave o código e aguarde a tela mostrar **"Pronto!"** com o nome e a senha da rede.
2. No celular ou computador, conecte em **Chatbot-ESP32**. Se o aparelho avisar que não há internet, mantenha a conexão.
3. Abra **http://192.168.4.1**.
4. Em **Wi-Fi com internet**, informe o nome e a senha da rede **2,4 GHz**. Clique em **Conectar**.
5. Quando a conexão for feita, a tela mostra **"Online!"**. Os dados ficam guardados e serão usados nas próximas inicializações.

## Como usar

1. Espere o aviso **"Online!"**.
2. **Segure o BOOT** (a tela mostra *"Ouvindo..."*). Fale perto do microfone.
3. **Solte o botão.** A tela mostra *"Pensando..."* e depois a resposta (*"Bot:"*).
4. Respostas longas são mostradas em páginas, trocadas a cada 6 segundos.

Outras formas de perguntar:
- **Monitor Serial** (115200): digite a pergunta e envie.
- **Página 192.168.4.1:** use o campo de pergunta (precisa estar com internet).

Gravações de menos de meio segundo são ignoradas (*"Segure o botao por mais tempo"*). Não segure o BOOT ao ligar a placa, pois isso a coloca em modo de gravação de firmware.

## Testes por etapas

Se algo não funcionar, teste cada parte isolada. Não tente validar o chatbot completo de uma vez.

### 1. Alimentação
Grave um código mínimo, sem Wi-Fi, tela nem microfone:
```cpp
void setup() { Serial.begin(115200); }
void loop() { Serial.println("Placa funcionando"); delay(1000); }
```

### 2. Display
Grave um código que desenhe algo na tela (por exemplo, olhos e coração). Se a tela mostrar a imagem certa, as ligações SPI estão corretas.

### 3. Microfone
```cpp
#include <ESP_I2S.h>
#define MIC_WS  4
#define MIC_SCK 5
#define MIC_SD  6
I2SClass i2s;

void setup() {
  Serial.begin(115200);
  delay(2000);
  i2s.setPins(MIC_SCK, MIC_WS, -1, MIC_SD);
  if (!i2s.begin(I2S_MODE_STD, 16000, I2S_DATA_BIT_WIDTH_32BIT,
                 I2S_SLOT_MODE_MONO, I2S_STD_SLOT_LEFT)) {
    Serial.println("Erro no I2S");
    while (true) delay(1000);
  }
  Serial.println("Fale no microfone...");
}

void loop() {
  static int32_t b[1600];
  int n = i2s.readBytes((char*)b, sizeof(b)) / 4;
  if (n <= 0) return;
  int64_t soma = 0;
  for (int i = 0; i < n; i++) soma += b[i] >> 14;
  long media = soma / n;
  int64_t total = 0;
  for (int i = 0; i < n; i++) total += labs((long)(b[i] >> 14) - media);
  long volume = total / n;
  Serial.printf("Volume: %6ld |", volume);
  for (int i = 0; i < min(volume / 50, 50L); i++) Serial.print('#');
  Serial.println();
}
```
- **Volume baixo no silêncio e subindo com a voz:** microfone funcionando.
- **Sempre 0:** confira fios, solda e alimentação.
- **Valores no máximo sem mudar:** mau contato.

### 4. Wi-Fi
Teste apenas a conexão com a rede 2,4 GHz, com a potência reduzida (`WiFi.setTxPower(WIFI_POWER_8_5dBm);` depois do `WiFi.begin`). Se aparecer *Brownout*, veja a próxima seção.

### 5. Chatbot completo
Só depois de todas as etapas anteriores.

## Solução de problemas

| Sintoma | Causa provável | O que fazer |
|---|---|---|
| Tela: *"Ative a PSRAM no menu Ferramentas"* | PSRAM desativada ou do tipo errado | Ferramentas > PSRAM: OPI (N8R8/N16R8) ou QSPI (N8R2/N4R2) |
| `Brownout detector was triggered`, placa reiniciando | Queda de tensão, geralmente no pico do Wi-Fi | Cabo curto e de dados, carregador de 5 V e 2 A, outra porta, capacitor de 470 a 1000 µF entre 5V e GND, `WiFi.setTxPower(WIFI_POWER_8_5dBm)` |
| Luz da placa apaga ao ligar um GND | Curto-circuito | Desligue na hora. Meça continuidade entre 3V3/5V e GND, e confira solda e fiação |
| Monitor Serial mostra só `ESP-ROM:esp32s3...` | USB CDC On Boot incompatível com o conector | UART: Disabled. USB nativa: Enabled. Carregue de novo |
| Upload falha | Placa não entrou em modo de gravação | Segure BOOT, aperte RESET, solte BOOT, carregue de novo |
| Microfone em 0 nos dois canais | Fio, solda ou módulo | Confira SD→GPIO6, WS→GPIO4, SCK→GPIO5, VDD e L/R. Soldar os pinos |
| Só o canal esquerdo varia | Normal com L/R no GND | Nenhuma ação |
| Fica em "Conectando..." | Rede de 5 GHz, nome ou senha errados | Use a rede 2,4 GHz e confira os dados |
| Imagem deslocada ou cortada | Resolução diferente | Ajuste `ALTURA` (280 ou 320) |
| Cores trocadas | Ordem de cores do módulo | Teste a inversão de cores ou o comando MADCTL |
| Tela acesa, mas sem imagem | Pinos ou configuração SPI | Confira SCL=12, SDA=11, RES=9, DC=8, CS=10, BLK=7 |
| *Erro Gemini 400/401/403* | Chave inválida ou sem permissão | Confira `API_KEY` e a conta |
| *Erro Gemini 404* | Modelo inexistente ou aposentado | Troque `MODELO` por um disponível na sua conta |
| *Erro Gemini 429* | Limite de uso excedido | Aguarde ou confira a cota |
| *Sem resposta* | Áudio vazio ou muito ruidoso | Fale mais perto e em local silencioso |
| Acentos faltando na tela | A fonte padrão não tem acentos | O código remove os acentos automaticamente |

## Limitações

- **Precisa de internet e de chave de API.** O áudio é enviado ao Google.
- Gravação de no máximo **6 segundos**.
- **Sem memória de conversa:** cada pergunta é independente.
- A tela usa a fonte padrão, **sem acentos**.
- O áudio vai sem compressão. A transferência pode demorar conforme a rede.
- A IA pode errar. Confira respostas importantes.
- O uso da API pode ter **limites e custos**, conforme o plano da conta.
- A página de configuração usa **HTTP sem criptografia**, e a senha do Wi-Fi passa por ela dentro da rede da própria placa.

## Segurança

- Não publique o código com a **chave da API** ou a **senha do Wi-Fi** preenchidas. Se isso acontecer, apague a chave no Google AI Studio e crie outra.
- Troque `AP_SENHA` e a senha do seu Wi-Fi se elas foram expostas.
- Use um arquivo separado de configuração e não o envie ao repositório (por exemplo, `segredos.h` no `.gitignore`).
- A rede da ESP32 usa senha, mas qualquer aparelho conectado a ela pode abrir a página de configuração. Use uma senha forte.

## Personalização

- **Estilo da resposta:** edite `INSTRUCAO` (tamanho, tom, idioma).
- **Duração da gravação:** altere `SEG_MAX`. Gravações mais longas usam mais memória e demoram mais para enviar.
- **Cores e tamanho do texto:** ajuste `tft.setTextSize` e as cores em `mostrar()`.
- **Outro modelo:** altere `MODELO`.
- **Outros pinos:** altere os `#define` e as ligações, mantendo o diagrama atualizado.

## Sugestão de protótipo

A ideia é sair da protoboard e montar um aparelho compacto, que dê para segurar e usar em cima da mesa.

![Protótipo de referência](imagens/prototipo_referencia.webp)

*Foto de referência: aparelho em caixa preta impressa em 3D, com tela pequena na frente, janela para câmera, grade circular para som e dois conectores no topo. A tela mostra a mensagem "Đang quét Wi-Fi..." (em vietnamita, "Escaneando Wi-Fi...") e um nome de placa/firmware. Parece ser um projeto de assistente de voz com ESP32-S3, usado aqui só como inspiração de formato.*

### O que aproveitar da referência
| Na foto | Neste projeto |
|---|---|
| Tela pequena na frente, de lado | Display ST7789V3 de 240x280 |
| Grade circular de som | Furo de entrada do INMP441 (e, se quiser, um alto-falante no futuro) |
| Caixa preta compacta | Caixa impressa em 3D, com ESP32-S3 e módulos dentro |
| Conectores no topo | Acesso ao USB (e a uma antena externa, se usar uma placa com conector) |
| Janela quadrada para a lente | **Não usada.** Este projeto não tem câmera; deixe fechada ou use para um botão |

### Etapas sugeridas
1. **Protoboard (fase atual).** Valide alimentação, tela, microfone e Wi-Fi um de cada vez, como em [Testes por etapas](#testes-por-etapas).
2. **Fios curtos.** Troque os jumpers longos por fios de 5 a 10 cm, ou use placa perfurada ou conectores. Isso reduz mau contato e ruído no microfone.
3. **Solda definitiva.** Solde os pinos do INMP441 e confira com o multímetro que não há curto entre VDD e GND antes de ligar.
4. **Caixa.** Modele ou baixe uma caixa e imprima em 3D (PLA ou PETG). Teste o encaixe sem colar nada.
5. **Alimentação portátil (opcional).** Power bank no cabo USB ou bateria 18650 com TP4056 e conversor para 5 V. Veja os cuidados abaixo.

### Layout sugerido da caixa
```
┌───────────────────────────┐
│  ○ furo do mic     ┌─────┐│   ← parte da frente
│    (2 a 3 mm)      │TELA ││
│                    │     ││
│  [BOOT]            └─────┘│
└───────────────────────────┘
        furo do USB na lateral ou na base
```
- **Tela:** abra uma janela do tamanho da área visível do display e prenda o módulo por trás, com parafusos M2 ou suportes. Meça o seu módulo, porque o tamanho muda entre fabricantes.
- **Microfone:** faça um furo de 2 a 3 mm alinhado com o furo do INMP441 (a entrada de som pode ficar do lado oposto ao dos componentes). **Não tampe** nem encoste o módulo na parede sem folga. Mantenha-o longe do alto-falante e de ventilação.
- **Botão BOOT:** o botão BOOT da placa precisa ficar acessível. Deixe uma abertura para pressioná-lo ou ligue um botão externo entre o **GPIO0 e o GND** (o código lê o GPIO0).
- **USB:** deixe o conector acessível para gravar o código e alimentar o aparelho.
- **Reset:** deixe um furo pequeno para apertar o RESET com um clipe.
- **Ventilação:** pequenas aberturas ajudam, principalmente com Wi-Fi ligado por muito tempo.
- **Fios:** use folga suficiente para abrir a tampa sem puxar as ligações.

### Peças extras para o protótipo
| Item | Uso |
|---|---|
| Parafusos e espaçadores M2 | Fixar a tela e a placa |
| Fios finos e flexíveis | Ligações internas |
| Terminais ou conectores JST | Facilitar a desmontagem |
| Capacitor de 470 a 1000 µF | Reduzir quedas de tensão (brownout) |
| Fita Kapton | Isolar contatos e solda |
| Botão externo (opcional) | Para falar sem abrir a caixa |

### Expansões possíveis (exigem alterar o código)
- **Alto-falante:** amplificador I2S **MAX98357A** em **pinos separados** do microfone, por exemplo BCLK no GPIO15, LRC no GPIO16 e DIN no GPIO17. O código atual não toca áudio. O Gemini precisaria devolver áudio ou o texto seria convertido em voz.
- **Câmera:** a foto tem uma janela de lente, mas este projeto não a utiliza. Uma câmera exigiria placa com conector de câmera, mais pinos e outro código.
- **Bateria:** ver abaixo.

### Cuidados com bateria 18650
- Use módulo **TP4056 com proteção** e bateria de boa procedência.
- Ajuste o conversor para **5,0 V com multímetro antes** de ligar na ESP32.
- **Nunca ligue a bateria direto no pino 3V3** (4,2 V pode danificar a placa).
- Não ligue o USB e a fonte externa no pino 5V ao mesmo tempo, a menos que a placa tenha proteção.
- Não deixe a bateria carregando sem supervisão e evite curto-circuito.
- Na dúvida, comece com um **power bank**.

### Checklist antes de fechar a caixa
- [ ] A placa liga e não reinicia (sem *Brownout*).
- [ ] A tela mostra imagem sem cortes, e as cores estão corretas.
- [ ] O microfone mostra volume subindo com a voz, com a caixa montada.
- [ ] O Wi-Fi conecta e o Gemini responde.
- [ ] O botão BOOT funciona por fora.
- [ ] O USB funciona e nada esquenta.
- [ ] Nenhum fio fica espremido pela tampa.

## Estrutura do repositório

```
.
├── README.md
├── chatbot_esp32s3.ino
└── imagens/
    ├── diagrama_esp32s3.png
    ├── diagrama_esp32s3.svg
    └── prototipo_referencia.webp
```

## Licença

Defina a licença do projeto (por exemplo, MIT) antes de publicar.
