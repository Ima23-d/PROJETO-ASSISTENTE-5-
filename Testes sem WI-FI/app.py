# pip install pyserial google-genai pydantic
import time
import serial
from pydantic import BaseModel
from google import genai
from google.genai import types

# ================= CONFIGURAÇÕES =================
PORTA_COM = "COM4"                 # Ajuste para a porta da sua ESP32-S3
BAUD_RATE = 115200
API_KEY   = "AQ.Ab8RN6Iw5vWQDao_dnuqD5jiaXHfUS66vwlQ6qannkOZG-bqiA"     # Sua chave do Google AI Studio
MODELO    = "gemini-3.5-flash"     # Rápido e suporta áudio nativamente
# =================================================

client = genai.Client(api_key=API_KEY)

class TurnoChat(BaseModel):
    pergunta: str
    resposta: str

def processar_audio(wav_bytes: bytes) -> TurnoChat:
    prompt = (
        "Ouça o áudio enviado. "
        "1) No campo 'pergunta', transcreva exatamente o que o usuário falou em português. "
        "2) No campo 'resposta', responda à pergunta em português do Brasil de forma direta, "
        "em texto simples (sem markdown ou asteriscos), com no máximo 280 caracteres."
    )

    response = client.models.generate_content(
        model=MODELO,
        contents=[
            types.Part.from_bytes(data=wav_bytes, mime_type="audio/wav"),
            prompt,
        ],
        config=types.GenerateContentConfig(
            response_mime_type="application/json",
            response_schema=TurnoChat,
        ),
    )
    return response.parsed

def main():
    print(f"Conectando na porta {PORTA_COM}...")
    ser = serial.Serial(PORTA_COM, BAUD_RATE, timeout=1)
    time.sleep(2)
    print("Pronto! Segure o botão BOOT na ESP32-S3 e fale.")

    while True:
        try:
            linha = ser.readline().decode("utf-8", errors="ignore").strip()
            if not linha:
                continue

            if linha.startswith("WAV_START:"):
                tam_wav = int(linha.split(":")[1])
                print(f"\nRecebendo áudio ({tam_wav} bytes)...")

                wav_bytes = ser.read(tam_wav)
                if len(wav_bytes) != tam_wav:
                    print("Erro: áudio incompleto recebido.")
                    ser.write(b"E:Audio incompleto\n")
                    continue

                print("Enviando áudio para o Gemini...")
                resultado = processar_audio(wav_bytes)

                # Remove quebras de linha internas para não quebrar o protocolo Serial
                pergunta_limpa = resultado.pergunta.replace("\n", " ").strip()
                resposta_limpa = resultado.resposta.replace("\n", " ").strip()

                print(f"Você: {pergunta_limpa}")
                print(f"Bot : {resposta_limpa}")

                ser.write(f"Q:{pergunta_limpa}\n".encode("utf-8"))
                ser.flush()
                time.sleep(0.1)
                ser.write(f"A:{resposta_limpa}\n".encode("utf-8"))
                ser.flush()

        except KeyboardInterrupt:
            print("\nEncerrando...")
            break
        except Exception as e:
            print(f"Erro: {e}")
            ser.write(f"E:{str(e)[:60]}\n".encode("utf-8"))

    ser.close()

if __name__ == "__main__":
    main()