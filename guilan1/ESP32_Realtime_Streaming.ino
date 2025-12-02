/*
 * ESP32-S3 Realtime Voice Recognition với INMP441
 * Streaming audio realtime lên server để nhận diện giọng nói tiếng Việt
 */

#include "driver/i2s.h"
#include "WiFi.h"
#include "WebSocketsClient.h"
#include "ArduinoJson.h"
#include "base64.h"

// Cấu hình WiFi
const char* ssid = "PTIT.HCM_SV";
const char* password = "";

// Cấu hình I2S cho INMP441
#define I2S_WS 4
#define I2S_SD 6
#define I2S_SCK 5
#define I2S_PORT I2S_NUM_0

// Cấu hình audio
#define SAMPLE_RATE 16000
#define SAMPLE_BITS 16
#define CHUNK_SIZE 512
#define BUFFER_SIZE (CHUNK_SIZE * 4)  // Buffer lớn hơn cho streaming

// WebSocket server
const char* wsServer = "10.251.11.228";  // IP của laptop
const int wsPort = 8765;


// Buffer cho audio data
int16_t audioBuffer[BUFFER_SIZE];
int32_t i2sBuffer32[CHUNK_SIZE];
size_t bytesRead = 0;
bool isRecording = false;

// WebSocket client
WebSocketsClient webSocket;

void setup() {
  Serial.begin(57600);
  Serial.println("🎤 ESP32-S3 Realtime Voice Recognition Starting...");
  initI2S();
  connectWiFi();
  initWebSocket();
  Serial.println("✅ Setup completed! Ready for realtime streaming...");
  Serial.println("🎙️ Press any key to start/stop streaming...");
}

void loop() {
  webSocket.loop();

  // Kiểm tra input từ Serial để bắt đầu/dừng streaming
  if (Serial.available()) {
    char c = Serial.read();
    if (!isRecording) {
      startStreaming();
    } else {
      stopStreaming();
    }
  }

  // Streaming audio nếu đang recording
  if (isRecording) {
    streamAudio();
  }

  delay(10);
}

void initI2S() {
  Serial.println("🔧 Initializing I2S...");
  i2s_config_t i2s_config = {
    .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_RX),
    .sample_rate = SAMPLE_RATE,
    .bits_per_sample = I2S_BITS_PER_SAMPLE_32BIT,
    .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT,
    .communication_format = I2S_COMM_FORMAT_STAND_I2S,
    .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
    .dma_buf_count = 8,
    .dma_buf_len = CHUNK_SIZE,
    .use_apll = false,
    .tx_desc_auto_clear = false,
    .fixed_mclk = 0
  };

  i2s_pin_config_t pin_config = {
    .bck_io_num = I2S_SCK,
    .ws_io_num = I2S_WS,
    .data_out_num = -1,
    .data_in_num = I2S_SD
  };

  i2s_driver_install(I2S_PORT, &i2s_config, 0, NULL);
  i2s_set_pin(I2S_PORT, &pin_config);
}

void connectWiFi() {
  Serial.print("🔌 Connecting to WiFi: ");
  Serial.println(ssid);
  WiFi.begin(ssid, password);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println();
  Serial.print("📡 IP address: ");
  Serial.println(WiFi.localIP());
}

void initWebSocket() {
  Serial.println("🔌 Initializing WebSocket...");
  webSocket.begin(wsServer, wsPort, "/");
  webSocket.onEvent(webSocketEvent);
  // Tự động reconnect và heartbeat để tránh ngắt kết nối
  webSocket.setReconnectInterval(3000);
  webSocket.enableHeartbeat(15000, 3000, 2);
}

void webSocketEvent(WStype_t type, uint8_t * payload, size_t length) {
  switch(type) {
    case WStype_DISCONNECTED:
      Serial.println("❌ WebSocket disconnected!");
      break;
    case WStype_CONNECTED:
      Serial.println("✅ WebSocket connected to: /");
      break;
    case WStype_TEXT:
      Serial.printf("📄 Transcript: %s\n", payload);
      break;
    case WStype_ERROR:
      Serial.println("❌ WebSocket error!");
      break;
    default:
      break;
  }
}

void startStreaming() {
  isRecording = true;
  Serial.println("🎙️ Starting realtime streaming...");
  Serial.println("🔴 Streaming active - Speak into microphone!");
  Serial.println("🎙️ Press any key to stop streaming...");
}

void stopStreaming() {
  isRecording = false;
  Serial.println("⏹️ Stopping streaming...");
}

// throttle gửi để hiển thị chậm, tự nhiên
unsigned long lastSendMs = 0;
const uint16_t sendIntervalMs = 35; // ~28 gói/giây, gần tốc độ nói tự nhiên

void streamAudio() {
  if (!webSocket.isConnected()) {
    Serial.println("❌ WebSocket not connected!");
    return;
  }

  // Hạn chế tốc độ gửi để dễ đọc trên Serial Monitor và ổn định mạng
  unsigned long now = millis();
  if (now - lastSendMs < sendIntervalMs) {
    return;
  }

  // Đọc dữ liệu audio từ I2S ở 32-bit, sau đó chuyển về 16-bit
  size_t bytesRead32 = 0;
  esp_err_t result = i2s_read(I2S_PORT, (char*)i2sBuffer32, CHUNK_SIZE * sizeof(int32_t), &bytesRead32, 0);

  if (result == ESP_OK && bytesRead32 > 0) {
    size_t samples = bytesRead32 / sizeof(int32_t);
    if (samples > BUFFER_SIZE) samples = BUFFER_SIZE; // an toàn
    for (size_t i = 0; i < samples; ++i) {
      // INMP441: 24-bit MSB trong 32-bit, dịch để còn 16-bit
      audioBuffer[i] = (int16_t)(i2sBuffer32[i] >> 14);
    }

    // Encode audio 16-bit PCM sang base64
    String encodedAudio = base64::encode((uint8_t*)audioBuffer, samples * sizeof(int16_t));

    // Create JSON message
    DynamicJsonDocument doc(2048);
    doc["type"] = "audio";
    doc["data"] = encodedAudio;
    doc["timestamp"] = millis();

    String message;
    serializeJson(doc, message);

    // Send via WebSocket
    webSocket.sendTXT(message);

    // cập nhật nhịp gửi
    lastSendMs = now;
  }
}