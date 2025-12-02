"""
Server Python nhận realtime audio stream từ ESP32 và xử lý với Speechmatics API
Tương tự như stream_vi.py nhưng nhận audio từ ESP32 thay vì microphone laptop
"""

import speechmatics
from httpx import HTTPStatusError
import asyncio
import websockets
import json
import base64
from datetime import datetime

# API Key Speechmatics
API_KEY = "1oGNxLiOVwf8VHaz2BbGePMDM84bKCRx"
LANGUAGE = "vi"
CONNECTION_URL = f"wss://eu2.rt.speechmatics.com/v2/{LANGUAGE}"

# Cấu hình audio
SAMPLE_RATE = 16000
CHUNK_SIZE = 1024

class ESP32AudioProcessor:
    def __init__(self):
        self.wave_data = bytearray()
        self.read_offset = 0

    async def read(self, chunk_size):
        while self.read_offset + chunk_size > len(self.wave_data):
            await asyncio.sleep(0.001)
        new_offset = self.read_offset + chunk_size
        data = self.wave_data[self.read_offset: new_offset]
        self.read_offset = new_offset
        return data

    def write_audio(self, data):
        # Nhận audio từ ESP32 và đẩy vào buffer cho Speechmatics
        self.wave_data.extend(data)

# Global audio processor
audio_processor = ESP32AudioProcessor()

# Speechmatics connection
conn = speechmatics.models.ConnectionSettings(
    url=CONNECTION_URL,
    auth_token=API_KEY,
)

# Create transcription client
ws = speechmatics.client.WebsocketClient(conn)

# Define transcription parameters
conf = speechmatics.models.TranscriptionConfig(
    language=LANGUAGE,
    enable_partials=True,
    operating_point="enhanced",
    max_delay=1,
)

# Audio settings
settings = speechmatics.models.AudioSettings()
settings.encoding = "pcm_s16le"
settings.sample_rate = SAMPLE_RATE
settings.chunk_size = CHUNK_SIZE

# Global variables for results
current_partial_transcript = ""
current_final_transcript = ""

# Biến toàn cục lưu websocket client
esp32_websocket = None

def print_partial_transcript(msg):
    # Chỉ in FINAL → bỏ qua PARTIAL hoàn toàn
    return

def print_transcript(msg):
    global current_final_transcript, esp32_websocket
    final_transcript = msg['metadata']['transcript']
    print(f"\r[  FINAL] {final_transcript}\n", end="", flush=True)
    current_final_transcript = final_transcript
    # Gửi về ESP32 nếu websocket còn mở
    if esp32_websocket is not None:
        asyncio.create_task(
            esp32_websocket.send(json.dumps({
                'partial': "",
                'final': final_transcript,
                'timestamp': datetime.now().isoformat()
            }))
        )

# Register event handlers
ws.add_event_handler(
    event_name=speechmatics.models.ServerMessageType.AddPartialTranscript,
    event_handler=print_partial_transcript,
)

ws.add_event_handler(
    event_name=speechmatics.models.ServerMessageType.AddTranscript,
    event_handler=print_transcript,
)

# WebSocket server for ESP32
async def handle_esp32_client(websocket, path):
    global esp32_websocket
    esp32_websocket = websocket
    print(f"📡 ESP32 connected from {websocket.remote_address}")
    try:
        async for message in websocket:
            try:
                # Parse JSON message from ESP32
                data = json.loads(message)
                if data.get('type') == 'audio':
                    # Decode base64 audio data
                    audio_data = base64.b64decode(data['data'])
                    # Add to audio processor
                    audio_processor.write_audio(audio_data)
                    # Send acknowledgment
                    await websocket.send(json.dumps({
                        'status': 'received',
                        'timestamp': datetime.now().isoformat()
                    }))
            except json.JSONDecodeError:
                print("❌ Invalid JSON from ESP32")
            except Exception as e:
                print(f"❌ Error processing ESP32 message: {e}")
    except websockets.exceptions.ConnectionClosed:
        print("📡 ESP32 disconnected")
        esp32_websocket = None
    except Exception as e:
        print(f"❌ ESP32 connection error: {e}")

# Start Speechmatics transcription in background
async def start_transcription():
    print("🎤 Starting Speechmatics transcription...")
    try:
        # Chạy client đồng bộ ở thread phụ để không block asyncio loop
        await asyncio.to_thread(ws.run_synchronously, audio_processor, conf, settings)
    except Exception as e:
        print(f"❌ Speechmatics error: {e}")

# Main server function
async def main():
    print("🚀 Starting ESP32 Realtime Audio Server...")
    print("📡 WebSocket server: ws://0.0.0.0:8765")
    print("🎤 Speechmatics: Real-time Vietnamese transcription")
    print("-" * 60)
    # Start WebSocket server
    server = await websockets.serve(
        handle_esp32_client,
        "0.0.0.0",
        8765,
        ping_interval=20,
        ping_timeout=20,
        max_size=2**22,  # ~4MB, phòng khi gói base64 lớn
    )
    # Start transcription in background
    transcription_task = asyncio.create_task(start_transcription())
    print("✅ Server ready! Waiting for ESP32 connection...")
    # Keep server running
    await server.wait_closed()

if __name__ == "__main__":
    try:
        asyncio.run(main())
    except KeyboardInterrupt:
        print("\n🛑 Server stopped by user")
    except Exception as e:
        print(f"❌ Server error: {e}")