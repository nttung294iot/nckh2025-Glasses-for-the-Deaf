/*
 * ESP32-S3 Realtime Voice Recognition với INMP441
 * Streaming audio realtime lên server để nhận diện giọng nói tiếng Việt
 * Sử dụng FontMaker để hiển thị tiếng Việt đúng trên OLED
 * Chỉ xóa văn bản khi nhận được dấu chấm (.), chấm than (!), hoặc hỏi chấm (?) v.v.
 */ 

 #include "driver/i2s.h"
 #include "WiFi.h"
 #include "WiFiClientSecure.h"
 #include "WebServer.h"  // Thêm cho Captive Portal
 #include "DNSServer.h"  // Thêm cho Captive Portal
 #include "WebSocketsClient.h"
 #include "ArduinoJson.h"
 #include "base64.h"
 #include <Wire.h>
 #include <Adafruit_GFX.h>
 #include <Adafruit_SSD1306.h>
 #include "FontMaker.h"
 #include <Preferences.h>  // Lưu cấu hình vào flash
 
 // WiFi Provisioning - Captive Portal
 WebServer server(80);
 DNSServer dnsServer;
 Preferences preferences;
 
 const byte DNS_PORT = 53;
 bool isProvisioned = false;
 bool isAPMode = false;
 
 // Cấu hình WiFi - Sẽ được lưu vào flash
 String current_ssid = "";
 String current_password = "";
 String apSSID = "";  // Tên WiFi AP của ESP32
 
 // Thời gian kiểm tra cấu hình WiFi mới
 unsigned long lastWifiConfigCheck = 0;
 const unsigned long wifiConfigCheckInterval = 30000; // 30 giây
 
 // Nút Reset WiFi Config (Tùy chọn - nếu không dùng thì comment lại)
 #define RESET_WIFI_BUTTON 0  // GPIO 0 (BOOT button trên ESP32-S3)
 // Hoặc dùng GPIO khác nếu muốn: #define RESET_WIFI_BUTTON 7
 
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
 
// WebSocket server - Sử dụng URL công khai từ Cloudflare
const char* wsServer = "esp32.ptitavitech.online";  // URL công khai
const int wsPort = 443;  // WSS qua Cloudflare

// Device ID duy nhất cho ESP32 này (sẽ được tạo từ MAC address)
String deviceId = "";
 
 // Buffer cho audio data
 int16_t audioBuffer[BUFFER_SIZE];
 int32_t i2sBuffer32[CHUNK_SIZE];
 size_t bytesRead = 0;
 bool isRecording = false;
 
 // WebSocket client
 WebSocketsClient webSocket;
 
 // OLED I2C (SSD1306 128x64)
 #define OLED_SDA 8
 #define OLED_SCL 9
 #define OLED_ADDR 0x3C
 #define SCREEN_WIDTH 128
 #define SCREEN_HEIGHT 64
 Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);
 

 void setPixelForFont(int16_t x, int16_t y, uint16_t color) {
   if (x >= 0 && x < SCREEN_WIDTH && y >= 0 && y < SCREEN_HEIGHT) {
     if (color > 0) {
       display.drawPixel(x, y, SSD1306_WHITE);
     } else {
       display.drawPixel(x, y, SSD1306_BLACK);
     }
   }
 }

// void setPixelForFont(int16_t x, int16_t y, uint16_t color) {
//   // Bật chế độ hiển thị gương (mirror) cho chữ vẽ bằng FontMaker
//   static const bool mirrorText = true;

//   // Ánh xạ hoành độ sang vị trí đối xứng qua trục dọc (gương)
//   int16_t drawX = mirrorText ? (SCREEN_WIDTH - 1 - x) : x;

//   if (drawX >= 0 && drawX < SCREEN_WIDTH && y >= 0 && y < SCREEN_HEIGHT) {
//     if (color > 0) {
//       display.drawPixel(drawX, y, SSD1306_WHITE);
//     } else {
//       display.drawPixel(drawX, y, SSD1306_BLACK);
//     }
//   }
// }

 
 // Khởi tạo FontMaker
 MakeFont vietnameseFont(&setPixelForFont);
 
 // Biến để lưu trữ văn bản hiện tại và quản lý màn hình
 String currentText = "";
 String lastPartialText = ""; // Lưu partial text cuối cùng
 int currentScreenLines = 0;
 const int maxScreenLines = 6; // Số dòng tối đa trên màn hình
 
 // Hàm kiểm tra và tự động chuyển màn hình khi đầy
 bool shouldClearScreen(const String &newText) {
   // Ước tính số dòng cần thiết cho text mới
   int estimatedLines = (newText.length() / 15) + 1; // Ước tính ~15 ký tự/dòng
   
   // Nếu thêm text mới sẽ vượt quá màn hình, cần clear
   if (currentScreenLines + estimatedLines > maxScreenLines) {
     return true;
   }
   
   return false;
 }
 
 // Hàm hiển thị partial text (thay thế partial cũ)
 void showPartialText(const String &text) {
   // Xóa partial text cũ khỏi currentText nếu có
   if (lastPartialText.length() > 0) {
     int pos = currentText.lastIndexOf(lastPartialText);
     if (pos != -1) {
       currentText = currentText.substring(0, pos);
     }
   }
   
   // Thêm partial text mới
   currentText += (currentText.length() > 0 ? " " : "") + text;
   lastPartialText = text;
   
   // Hiển thị lại toàn bộ
   redrawScreen();
 }
 
 // Hàm hiển thị final text (thêm vào màn hình)
 void showFinalText(const String &text) {
   // Xóa partial text cũ nếu có
   if (lastPartialText.length() > 0) {
     int pos = currentText.lastIndexOf(lastPartialText);
     if (pos != -1) {
       currentText = currentText.substring(0, pos);
     }
     lastPartialText = "";
   }
   
   // Kiểm tra tự động clear màn hình nếu sắp đầy
   if (shouldClearScreen(text)) {
     display.clearDisplay();
     currentText = "";
     currentScreenLines = 0;
     Serial.println("🔄 Auto-clearing screen - full");
   }
   
   // Thêm final text
   currentText += (currentText.length() > 0 ? "\n" : "") + text;
   
   // Hiển thị lại toàn bộ
   redrawScreen();
 }

 void showOnOLED(const String &text, bool clearScreen) {
   // Hàm cũ - giữ lại để tương thích
   if (clearScreen) {
     display.clearDisplay();
     currentText = "";
     currentScreenLines = 0;
   }
   
   currentText += (currentText.length() > 0 && !text.startsWith(" ") ? " " : "") + text;
   
   // Sử dụng FontMaker để hiển thị tiếng Việt
   vietnameseFont.set_font(MakeFont_Font1);  // Thay đổi thành font bạn vừa tạo
   
   Serial.print("Displaying with FontMaker: ");
   Serial.println(currentText);
   
   // Tính toán vị trí hiển thị
   int startY = 2;
   int lineHeight = 10;  // Điều chỉnh theo font size
   int currentY = startY;
   int maxWidth = SCREEN_WIDTH - 4;  // Margin
   
   // Chia text thành các dòng
   String remainingText = currentText;
   
   while (remainingText.length() > 0 && currentY < SCREEN_HEIGHT - lineHeight) {
     String line = "";
     int lineWidth = 0;
     int charIndex = 0;
     
     // Tìm text vừa với độ rộng màn hình, thêm từng từ nguyên vẹn
     while (charIndex < remainingText.length()) {
       // Tìm từ tiếp theo (phân cách bởi space hoặc \n)
       int wordStart = charIndex;
       while (charIndex < remainingText.length() && remainingText[charIndex] != ' ' && remainingText[charIndex] != '\n') {
         charIndex++;
       }
       String word = remainingText.substring(wordStart, charIndex);
       
       // Bỏ qua space hoặc \n sau từ
       bool isNewline = false;
       if (charIndex < remainingText.length()) {
         if (remainingText[charIndex] == '\n') {
           isNewline = true;
         }
         charIndex++;  // Skip space or \n
       }
       
       // Kiểm tra nếu thêm word có vừa (thêm space nếu line không rỗng)
       String testLine = line + (line.length() > 0 && !word.startsWith("\n") ? " " : "") + word;
       int testWidth = vietnameseFont.getLength(testLine.c_str());
       
       if (testWidth <= maxWidth) {
         line = testLine;
         lineWidth = testWidth;
         
         // Nếu gặp \n, break sau khi thêm
         if (isNewline) {
           break;
         }
       } else {
         // Không vừa, nếu line rỗng thì thêm word (giả sử từ không quá dài, nếu quá có thể cắt)
         if (line.length() == 0) {
           line = word;
           // Nếu vẫn không vừa, có thể xử lý cắt từ, nhưng tạm thời bỏ qua
           break;
         } else {
           // Không thêm từ này, break để xuống dòng
           charIndex = wordStart;  // Quay lại vị trí bắt đầu từ để remainingText giữ nguyên từ này
           break;
         }
       }
     }
     
     // Hiển thị dòng nếu có nội dung
     if (line.length() > 0) {
       // Loại bỏ \n ở cuối dòng nếu có
       if (line.endsWith("\n")) {
         line = line.substring(0, line.length() - 1);
       }
       
       // Sử dụng print_noBackColor để không có nền
       vietnameseFont.print_noBackColor(2, currentY, line.c_str(), 1);  // 1 = WHITE
       currentY += lineHeight;
       currentScreenLines++; // Đếm số dòng đã hiển thị
       
       Serial.print("Line displayed: ");
       Serial.println(line);
     }
     
     // Cập nhật text còn lại
     remainingText = remainingText.substring(charIndex);
     
     // Tránh vòng lặp vô hạn
     if (charIndex == 0 && remainingText.length() > 0) {
       // Nếu từ đầu tiên quá dài, thêm ký tự đầu và tiếp tục
       remainingText = remainingText.substring(1);
     }
   }
   
   display.display();
 }
 
 // Hàm vẽ lại toàn bộ màn hình
 void redrawScreen() {
   display.clearDisplay();
   currentScreenLines = 0;
   
   if (currentText.length() == 0) {
     display.display();
     return;
   }
   
   // Sử dụng FontMaker để hiển thị tiếng Việt
   vietnameseFont.set_font(MakeFont_Font1);
   
   Serial.print("Redrawing screen: ");
   Serial.println(currentText);
   
   // Tính toán vị trí hiển thị
   int startY = 2;
   int lineHeight = 10;
   int currentY = startY;
   int maxWidth = SCREEN_WIDTH - 4;
   
   // Chia text thành các dòng theo \n
   int startPos = 0;
   int newlinePos = 0;
   
   while (startPos < currentText.length() && currentY < SCREEN_HEIGHT - lineHeight) {
     // Tìm dòng tiếp theo (phân cách bởi \n)
     newlinePos = currentText.indexOf('\n', startPos);
     if (newlinePos == -1) {
       newlinePos = currentText.length();
     }
     
     String line = currentText.substring(startPos, newlinePos);
     
     // Hiển thị dòng
     if (line.length() > 0) {
       vietnameseFont.print_noBackColor(2, currentY, line.c_str(), 1);
       currentY += lineHeight;
       currentScreenLines++;
       
       Serial.print("Line: ");
       Serial.println(line);
     }
     
     startPos = newlinePos + 1;
   }
   
   display.display();
 }
 
 // Hàm hiển thị đơn giản cho thông báo hệ thống
 void showOnOLEDSimple(const String &text) {
   display.clearDisplay();
   currentText = "";
   currentScreenLines = 0;
   
   // Sử dụng FontMaker để hiển thị
   vietnameseFont.set_font(MakeFont_Font1);
   vietnameseFont.print_noBackColor(2, 2, text.c_str(), 1);
   
   display.display();
   Serial.print("Simple OLED: ");
   Serial.println(text);
 }
 
 // Hàm chuyển đổi UTF-8 thành ASCII gần đúng cho tiếng Việt
 String convertVietnameseToASCII(const String& input) {
   String output = "";
   
   for (int i = 0; i < input.length(); i++) {
     unsigned char c = input[i];
     
     // Nếu là ký tự ASCII thường
     if (c < 128) {
       output += (char)c;
       continue;
     }
     
     // Xử lý UTF-8 tiếng Việt cơ bản
     if (i + 1 < input.length()) {
       unsigned char c1 = input[i];
       unsigned char c2 = input[i + 1];
       
       // Chữ a có dấu
       if (c1 == 0xC3) {
         switch (c2) {
           case 0xA0: case 0xA1: case 0xA2: case 0xA3: case 0xA4: case 0xA5: output += "a"; break; // à á â ã ä å
           case 0x80: case 0x81: case 0x82: case 0x83: case 0x84: case 0x85: output += "A"; break; // À Á Â Ã Ä Å
           case 0xA8: case 0xA9: case 0xAA: case 0xAB: output += "e"; break; // è é ê ë
           case 0x88: case 0x89: case 0x8A: case 0x8B: output += "E"; break; // È É Ê Ë
           case 0xAC: case 0xAD: case 0xAE: case 0xAF: output += "i"; break; // ì í î ï
           case 0x8C: case 0x8D: case 0x8E: case 0x8F: output += "I"; break; // Ì Í Î Ï
           case 0xB2: case 0xB3: case 0xB4: case 0xB5: case 0xB6: output += "o"; break; // ò ó ô õ ö
           case 0x92: case 0x93: case 0x94: case 0x95: case 0x96: output += "O"; break; // Ò Ó Ô Õ Ö
           case 0xB9: case 0xBA: case 0xBB: case 0xBC: output += "u"; break; // ù ú û ü
           case 0x99: case 0x9A: case 0x9B: case 0x9C: output += "U"; break; // Ù Ú Û Ü
           case 0xBD: case 0xBF: output += "y"; break; // ý ÿ
           case 0x9D: output += "Y"; break; // Ý
           default: output += "?"; break;
         }
         i++; // Skip next byte
       }
       // Xử lý các ký tự tiếng Việt khác (ă, đ, ê, ô, ơ, ư...)
       else if (c1 == 0xC4) {
         switch (c2) {
           case 0x83: output += "a"; break; // ă
           case 0x82: output += "A"; break; // Ă
           case 0x91: output += "d"; break; // đ
           case 0x90: output += "D"; break; // Đ
           default: output += "?"; break;
         }
         i++;
       }
       else if (c1 == 0xC6) {
         switch (c2) {
           case 0xB0: output += "u"; break; // ư
           case 0xAF: output += "U"; break; // Ư
           case 0xA1: output += "o"; break; // ơ
           case 0xA0: output += "O"; break; // Ơ
           default: output += "?"; break;
         }
         i++;
       }
       else {
         // Các ký tự UTF-8 khác, thay thế bằng ?
         output += "?";
         if ((c & 0xE0) == 0xC0) i++; // 2-byte UTF-8
         else if ((c & 0xF0) == 0xE0) i += 2; // 3-byte UTF-8
         else if ((c & 0xF8) == 0xF0) i += 3; // 4-byte UTF-8
       }
     } else {
       output += "?";
     }
   }
   
   return output;
 }
 

 
void setup() {
  Serial.begin(115200);
  delay(1000);
  
  Serial.println("🚀 ESP32-S3 Realtime Voice Recognition Starting...");
  Serial.println("📋 Version: WiFi Provisioning + Speaker Diarization");
  Serial.println("============================================================");
  
  // 1. Khởi tạo OLED
  Wire.begin(OLED_SDA, OLED_SCL);
  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    Serial.println("❌ SSD1306 initialization failed");
  } else {
    Serial.println("✅ OLED initialized");
    display.clearDisplay();
    display.display();
  }
  
  // 2. Khởi tạo WiFi Provisioning
  Serial.println("🔧 Initializing WiFi Provisioning...");
  initWiFiProvisioning();
  
  // 3. Kết nối WiFi hoặc khởi động AP Mode
  if (!connectToWiFi()) {
    Serial.println("⚠️ Entering AP Mode - Waiting for configuration...");
    Serial.println("💡 Connect to WiFi: " + apSSID);
    Serial.println("💡 Open browser to configure");
    
    // Ở AP Mode, chờ người dùng cấu hình
    // Loop sẽ xử lý Captive Portal
    return;
  }
  
  // 4. WiFi đã kết nối, tiếp tục khởi tạo
  Serial.println("✅ WiFi connected, continuing setup...");
  
  // 5. Khởi tạo I2S
  Serial.println("🎤 Initializing I2S...");
  initI2S();
  
  // 6. Khởi tạo WebSocket
  Serial.println("🔌 Initializing WebSocket...");
  initWebSocket();
  
  // 7. Hiển thị sẵn sàng
  showOnOLEDSimple("Ready to stream\nPress any key...");
  
  Serial.println("============================================================");
  Serial.println("✅ Setup complete!");
  Serial.println("🎙️ Press any key to start/stop streaming...");
  Serial.println("🔧 Press 'w' to check WiFi config manually");
  Serial.println("🔧 Press 'r' to reset WiFi config");
}
 
void loop() {
  // 1. Xử lý Captive Portal nếu đang ở AP Mode
  if (isAPMode) {
    handleCaptivePortal();
    delay(10);
    return;  // Không làm gì khác khi ở AP Mode
  }
  
  // 2. Xử lý WebSocket
  webSocket.loop();
  
  // 3. Xử lý Serial commands
  if (Serial.available()) {
    char cmd = Serial.read();
    
    if (cmd == 'w' || cmd == 'W') {
      // Kiểm tra WiFi config
      Serial.println("📋 Current WiFi Config:");
      Serial.println("   SSID: " + current_ssid);
      Serial.println("   IP: " + WiFi.localIP().toString());
      Serial.println("   RSSI: " + String(WiFi.RSSI()) + " dBm");
      Serial.println("   Device ID: " + deviceId);
    }
    else if (cmd == 'r' || cmd == 'R') {
      // Reset WiFi config
      Serial.println("🔄 Resetting WiFi config...");
      resetWiFiConfig();
    }
    else {
      // Toggle streaming
      if (!isRecording) {
        startStreaming();
      } else {
        stopStreaming();
      }
    }
  }
  
  // 4. Stream audio nếu đang recording
  if (isRecording) {
    streamAudio();
  }
  
  // 5. Gửi keepalive app-level định kỳ nếu đã kết nối
  static unsigned long lastKeepaliveMs = 0;
  const unsigned long keepaliveIntervalMs = 15000; // 15s
  unsigned long nowMs = millis();
  if (webSocket.isConnected()) {
    if (nowMs - lastKeepaliveMs >= keepaliveIntervalMs) {
      DynamicJsonDocument pingDoc(128);
      pingDoc["type"] = "ping";
      pingDoc["ts"] = nowMs;
      String pingMsg;
      serializeJson(pingDoc, pingMsg);
      webSocket.sendTXT(pingMsg);
      lastKeepaliveMs = nowMs;
    }
  }

  // 6. Kiểm tra cấu hình WiFi mới từ server (mỗi 30s)
  if (nowMs - lastWifiConfigCheck >= wifiConfigCheckInterval) {
    if (WiFi.status() == WL_CONNECTED) {
      checkForWiFiConfigUpdate();
    }
    lastWifiConfigCheck = nowMs;
  }

  delay(1);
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
 
   esp_err_t result = i2s_driver_install(I2S_PORT, &i2s_config, 0, NULL);
   if (result != ESP_OK) {
     Serial.printf("❌ I2S driver install failed: %d\n", result);
     return;
   }
   
   result = i2s_set_pin(I2S_PORT, &pin_config);
   if (result != ESP_OK) {
     Serial.printf("❌ I2S pin config failed: %d\n", result);
     return;
   }
   
   Serial.println("✅ I2S initialized successfully");
   Serial.printf("📍 I2S Pins - SCK: %d, WS: %d, SD: %d\n", I2S_SCK, I2S_WS, I2S_SD);
 }
 

 
 void initWebSocket() {
   Serial.println("🔌 Initializing WebSocket...");
   
   // Tạo device ID từ MAC address
   deviceId = "ESP32_" + WiFi.macAddress();
   deviceId.replace(":", "");  // Xóa dấu :
   Serial.print("📱 Device ID: ");
   Serial.println(deviceId);
   
   // Kết nối WSS (TLS) qua Cloudflare
   webSocket.beginSSL(wsServer, wsPort, "/");
   webSocket.onEvent(webSocketEvent);
   // Tự động reconnect và heartbeat để tránh ngắt kết nối
   webSocket.setReconnectInterval(3000);
   // Không dùng heartbeat protocol; dùng keepalive app-level trong loop()
 }
 
 void webSocketEvent(WStype_t type, uint8_t * payload, size_t length) {
   switch(type) {
     case WStype_DISCONNECTED:
       Serial.println("❌ WebSocket disconnected!");
       if (isRecording) stopStreaming();
       showOnOLEDSimple("WebSocket\ndisconnected");
       break;
     case WStype_CONNECTED:
       Serial.println("✅ WebSocket connected to: /");
       Serial.print("🔗 Connected to: ");
       Serial.println(wsServer);
       showOnOLEDSimple("WebSocket\nconnected");
       
       // Đăng ký device với server
       registerDevice();
       
       // Tự động bắt đầu streaming sau khi kết nối
       delay(1000); // Đợi registration hoàn tất
       if (!isRecording) {
         Serial.println("🎙️ Auto-starting audio streaming...");
         startStreaming();
       }
       break;
     case WStype_TEXT:
       {
         // In ra dữ liệu thô để debug
         Serial.print("Raw payload: ");
         for (size_t i = 0; i < length; i++) {
           Serial.printf("%02X ", payload[i]);
         }
         Serial.println();
         
         // Thử parse JSON
         DynamicJsonDocument doc(1024);
         DeserializationError err = deserializeJson(doc, payload, length);
         if (!err) {
           const char* finalText = doc["final"] | "";
           const char* partialText = doc["partial"] | ""; // Hỗ trợ partial nếu server gửi
           const char* speaker = doc["speaker"] | ""; // Thông tin người nói
 
           String textToDisplay = "";
           bool clearScreen = false;
           bool isFinal = false;
 
           if (partialText[0] != '\0') {
             // Hiển thị partial với speaker info - format đẹp hơn
             if (speaker[0] != '\0' && strcmp(speaker, "Unknown") != 0) {
               // Chuyển speaker_0 thành Người 1, speaker_1 thành Người 2, etc.
               String speakerNum = String(speaker);
               speakerNum.replace("speaker_", "");
               int num = speakerNum.toInt() + 1; // Bắt đầu từ 1 thay vì 0
               textToDisplay = "Nguoi " + String(num) + ": " + String(partialText);
             } else {
               textToDisplay = String(partialText);
             }
             
             // Hiển thị partial text (thay thế partial cũ)
             showPartialText(textToDisplay);
             Serial.print("Partial text: ");
             Serial.println(textToDisplay);
             
           } else if (finalText[0] != '\0') {
             // Hiển thị final với speaker info - format đẹp hơn
             if (speaker[0] != '\0' && strcmp(speaker, "Unknown") != 0) {
               // Chuyển speaker_0 thành Người 1, speaker_1 thành Người 2, etc.
               String speakerNum = String(speaker);
               speakerNum.replace("speaker_", "");
               int num = speakerNum.toInt() + 1; // Bắt đầu từ 1 thay vì 0
               textToDisplay = "Nguoi " + String(num) + ": " + String(finalText);
             } else {
               textToDisplay = String(finalText);
             }
             
             // Hiển thị final text (thêm vào màn hình)
             showFinalText(textToDisplay);
             Serial.print("Final text: ");
             Serial.println(textToDisplay);
           }
         } else {
           Serial.print("JSON parse error: ");
           Serial.println(err.c_str());
           
           // Fallback: hiển thị trực tiếp
           String rawText = "";
           for (size_t i = 0; i < length; i++) {
             if (payload[i] >= 32 && payload[i] < 127) { // Chỉ lấy ký tự có thể in được
               rawText += (char)payload[i];
             }
           }
           Serial.print("Raw text: ");
           Serial.println(rawText);
           
           // Hiển thị rawText, KHÔNG xóa màn hình
           showOnOLED(rawText, false);
         }
       }
       break;
     case WStype_ERROR:
       Serial.println("❌ WebSocket error!");
       showOnOLEDSimple("WebSocket error");
       break;
     default:
       break;
   }
 }
 
 void registerDevice() {
   Serial.println("📝 Registering device with server...");
   
   // Tạo JSON message để đăng ký device với IP
   DynamicJsonDocument doc(512);
   doc["type"] = "register";
   doc["device_id"] = deviceId;
   doc["ip_address"] = WiFi.localIP().toString();
   doc["mac_address"] = WiFi.macAddress();
   doc["rssi"] = WiFi.RSSI();
   doc["timestamp"] = millis();
   
   String message;
   serializeJson(doc, message);
   
   // Gửi qua WebSocket
   webSocket.sendTXT(message);
   Serial.print("📤 Sent registration: ");
   Serial.println(message);
   Serial.print("📍 Local IP: ");
   Serial.println(WiFi.localIP());
 }

 void reportWiFiStatus(String status) {
   Serial.println("📡 Reporting WiFi status to web portal...");
   
   // Tạo HTTP client để gửi status
   WiFiClientSecure client;
   client.setInsecure(); // Bỏ qua SSL certificate validation
   
   if (client.connect("esp32.ptitavitech.online", 443)) {
     DynamicJsonDocument doc(256);
     doc["device_id"] = deviceId;
     doc["status"] = status;
     doc["wifi_name"] = current_ssid;
     doc["rssi"] = WiFi.RSSI();
     
     String jsonString;
     serializeJson(doc, jsonString);
     
     client.println("POST /api/device/wifi-status HTTP/1.1");
     client.println("Host: esp32.ptitavitech.online");
     client.println("Content-Type: application/json");
     client.print("Content-Length: ");
     client.println(jsonString.length());
     client.println();
     client.println(jsonString);
     
     Serial.println("✅ WiFi status reported: " + status);
   } else {
     Serial.println("❌ Failed to report WiFi status");
   }
   client.stop();
 }

 void checkForWiFiConfigUpdate() {
   Serial.println("🔍 Checking for WiFi config updates...");
   
   WiFiClientSecure client;
   client.setInsecure();
   
   if (client.connect("esp32.ptitavitech.online", 443)) {
     client.println("GET /api/device/wifi-config/" + deviceId + " HTTP/1.1");
     client.println("Host: esp32.ptitavitech.online");
     client.println("Connection: close");
     client.println();
     
     // Đọc response
     String response = "";
     bool headersPassed = false;
     
     while (client.connected() || client.available()) {
       if (client.available()) {
         String line = client.readStringUntil('\n');
         if (!headersPassed) {
           if (line == "\r") {
             headersPassed = true;
           }
         } else {
           response += line;
         }
       }
     }
     
     client.stop();
     
     // Parse JSON response
     DynamicJsonDocument doc(512);
     DeserializationError error = deserializeJson(doc, response);
     
     if (!error && doc["success"]) {
       String newSSID = doc["wifi_name"];
       String newPassword = doc["wifi_password"];
       
       // Kiểm tra xem có thay đổi không
       if (newSSID != current_ssid || newPassword != current_password) {
         Serial.println("🔄 New WiFi config detected!");
         Serial.println("New SSID: " + newSSID);
         
         // Cập nhật cấu hình
         current_ssid = newSSID;
         current_password = newPassword;
         
         // Ngắt kết nối hiện tại và kết nối lại
         WiFi.disconnect();
         delay(1000);
         
         showOnOLEDSimple("Updating WiFi...\n" + newSSID);
         connectToWiFi();
         
         if (WiFi.status() == WL_CONNECTED) {
           showOnOLEDSimple("WiFi Updated!\n" + newSSID);
           // Kết nối lại WebSocket
           initWebSocket();
         } else {
           showOnOLEDSimple("WiFi Failed!\n" + newSSID);
         }
       } else {
         Serial.println("✅ WiFi config unchanged");
       }
     } else {
       Serial.println("❌ Failed to get WiFi config or no config found");
     }
   } else {
     Serial.println("❌ Failed to connect to web portal for WiFi config");
   }
 }

 void startStreaming() {
   isRecording = true;
   currentText = ""; // Xóa văn bản hiện tại khi bắt đầu streaming
   Serial.println("🎙️ Starting realtime streaming...");
   Serial.println("🔴 Streaming active - Speak into microphone!");
   Serial.println("🎙️ Press any key to stop streaming...");
   showOnOLEDSimple("Streaming...\nSpeak now");
 }
 
 void stopStreaming() {
   isRecording = false;
   currentText = ""; // Xóa văn bản hiện tại khi dừng streaming
   Serial.println("⏹️ Stopping streaming...");
   showOnOLEDSimple("Stopped\nPress any key...");
 }
 
 // Cân bằng tốc độ gửi và chất lượng audio
 unsigned long lastSendMs = 0;
 const uint16_t sendIntervalMs = 25; // Tăng từ 35ms xuống 15ms để nhanh hơn
 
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
     
     // Kiểm tra có âm thanh thực sự không (không phải chỉ noise)
     bool hasAudio = false;
     for (size_t i = 0; i < samples; ++i) {
       // INMP441: 24-bit MSB trong 32-bit, dịch để còn 16-bit
       audioBuffer[i] = (int16_t)(i2sBuffer32[i] >> 14);
       // Kiểm tra có tín hiệu âm thanh không (threshold để lọc noise)
       if (abs(audioBuffer[i]) > 100) {
         hasAudio = true;
       }
     }
 
     // Debug: In thông tin audio
     static unsigned long lastDebugMs = 0;
     if (now - lastDebugMs > 2000) {
       Serial.printf("🎤 Audio: %d samples, hasAudio: %s, first sample: %d\n", 
                     samples, hasAudio ? "YES" : "NO", audioBuffer[0]);
       lastDebugMs = now;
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
 
     // Send via WebSocket - Không chờ ACK để tăng tốc độ
     webSocket.sendTXT(message);
     
     // Debug: Confirm sent
     static unsigned long lastSentMs = 0;
     if (now - lastSentMs > 3000) {
       Serial.printf("📤 Sent audio packet: %d bytes\n", message.length());
       lastSentMs = now;
     }
 
     // cập nhật nhịp gửi
     lastSendMs = now;
   } else {
     // Debug I2S read error
     static unsigned long lastErrorMs = 0;
     if (now - lastErrorMs > 5000) {
       Serial.printf("❌ I2S read error: %d, bytes: %d\n", result, bytesRead32);
       lastErrorMs = now;
     }
   }
 }


// ============================================
// WiFi Provisioning Functions
// ============================================

#include "captive_portal.h"

void initWiFiProvisioning() {
  preferences.begin("wifi-config", false);
  
  // Đọc cấu hình WiFi đã lưu
  current_ssid = preferences.getString("ssid", "");
  current_password = preferences.getString("password", "");
  
  // Tạo AP SSID từ MAC address
  String mac = WiFi.macAddress();
  mac.replace(":", "");
  apSSID = "ESP32_" + mac.substring(6);
  
  Serial.println("📋 WiFi Config loaded:");
  Serial.println("   SSID: " + current_ssid);
  Serial.println("   AP SSID: " + apSSID);
}

bool connectToWiFi() {
  if (current_ssid.length() == 0) {
    Serial.println("⚠️ No WiFi config found");
    startAPMode();
    return false;
  }
  
  Serial.print("🔌 Connecting to: ");
  Serial.println(current_ssid);
  
  WiFi.mode(WIFI_STA);
  WiFi.begin(current_ssid.c_str(), current_password.c_str());
  
  int attempts = 0;
  while (WiFi.status() != WL_CONNECTED && attempts < 20) {
    delay(500);
    Serial.print(".");
    attempts++;
  }
  
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println();
    Serial.print("✅ Connected! IP: ");
    Serial.println(WiFi.localIP());
    WiFi.setSleep(false);
    Serial.print("📶 RSSI: ");
    Serial.println(WiFi.RSSI());
    
    isProvisioned = true;
    isAPMode = false;
    
    // Tạo device ID
    deviceId = "ESP32_" + WiFi.macAddress();
    deviceId.replace(":", "");
    
    // Báo cáo trạng thái kết nối thành công
    reportWiFiStatus("connected");
    
    // Đồng bộ thời gian cho TLS (NTP)
    configTime(0, 0, "pool.ntp.org", "time.nist.gov");
    time_t now = time(nullptr);
    uint32_t waitStart = millis();
    while (now < 8 * 3600 * 2 && millis() - waitStart < 10000) { // đợi tối đa 10s
      delay(200);
      now = time(nullptr);
    }
    struct tm timeinfo;
    if (localtime_r(&now, &timeinfo)) {
      Serial.printf("🕒 Time synced: %04d-%02d-%02d %02d:%02d:%02d\n",
                    timeinfo.tm_year + 1900, timeinfo.tm_mon + 1, timeinfo.tm_mday,
                    timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);
    } else {
      Serial.println("⚠️ Time sync failed or timed out");
    }
    
    return true;
  } else {
    Serial.println();
    Serial.println("❌ Connection failed");
    reportWiFiStatus("failed");
    startAPMode();
    return false;
  }
}

void startAPMode() {
  Serial.println("🔧 Starting AP Mode...");
  isAPMode = true;
  
  WiFi.mode(WIFI_AP);
  WiFi.softAP(apSSID.c_str());
  
  IPAddress IP = WiFi.softAPIP();
  Serial.print("📡 AP IP: ");
  Serial.println(IP);
  Serial.println("💡 Connect to: " + apSSID);
  
  // Khởi động DNS server cho Captive Portal
  dnsServer.start(DNS_PORT, "*", IP);
  
  // Thiết lập web server routes
  server.on("/", HTTP_GET, handleRoot);
  server.on("/save", HTTP_POST, handleSave);
  server.onNotFound(handleRoot);
  
  server.begin();
  Serial.println("✅ Captive Portal started");
  
  showOnOLEDSimple("AP Mode\n" + apSSID);
}

void handleRoot() {
  String html = CAPTIVE_PORTAL_HTML;
  
  // Thay thế device ID
  String mac = WiFi.macAddress();
  mac.replace(":", "");
  html.replace("%DEVICE_ID%", "ESP32_" + mac.substring(6));
  
  // Scan WiFi networks
  String wifiList = "";
  int n = WiFi.scanNetworks();
  
  for (int i = 0; i < n; i++) {
    wifiList += "<option value=\"" + WiFi.SSID(i) + "\">";
    wifiList += WiFi.SSID(i) + " (" + String(WiFi.RSSI(i)) + " dBm)";
    wifiList += "</option>";
  }
  
  html.replace("%WIFI_LIST%", wifiList);
  
  server.send(200, "text/html", html);
}

void handleSave() {
  if (server.hasArg("plain")) {
    String body = server.arg("plain");
    
    DynamicJsonDocument doc(512);
    DeserializationError error = deserializeJson(doc, body);
    
    if (!error) {
      String ssid = doc["ssid"];
      String password = doc["password"];
      
      // Lưu vào flash
      preferences.putString("ssid", ssid);
      preferences.putString("password", password);
      
      Serial.println("✅ WiFi config saved:");
      Serial.println("   SSID: " + ssid);
      
      // Gửi response thành công
      DynamicJsonDocument response(256);
      response["success"] = true;
      response["message"] = "Configuration saved. Restarting...";
      
      String responseStr;
      serializeJson(response, responseStr);
      server.send(200, "application/json", responseStr);
      
      // Đợi 3 giây rồi restart
      delay(3000);
      ESP.restart();
    } else {
      DynamicJsonDocument response(256);
      response["success"] = false;
      response["message"] = "Invalid JSON";
      
      String responseStr;
      serializeJson(response, responseStr);
      server.send(400, "application/json", responseStr);
    }
  }
}

void handleCaptivePortal() {
  dnsServer.processNextRequest();
  server.handleClient();
}

void resetWiFiConfig() {
  preferences.clear();
  Serial.println("✅ WiFi config cleared");
  Serial.println("🔄 Restarting...");
  delay(1000);
  ESP.restart();
}
