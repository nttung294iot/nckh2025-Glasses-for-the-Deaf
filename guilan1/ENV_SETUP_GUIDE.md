# Hướng dẫn cài môi trường và chạy dự án ESP32 + Realtime Speech

Tài liệu này giúp thiết lập nhanh hệ thống nhận diện giọng nói realtime: ESP32-S3 + INMP441 (gửi audio qua WebSocket) và Python server xử lý bằng Speechmatics.

## 1) Phần Python (Laptop/PC)

### 1.1. Tạo và kích hoạt môi trường ảo (Windows PowerShell)
```powershell
cd D:\NCKH2025
python -m venv .venv
.\.venv\Scripts\Activate.ps1
```

### 1.2. Cài thư viện cần thiết
- Dùng server realtime (`esp32_realtime_server.py`):
```powershell
pip install speechmatics-python websockets
```
- (Tuỳ chọn) HTTP server nhận file WAV (`esp32_audio_server.py`):
```powershell
pip install flask requests
```

### 1.3. Chạy server
- Realtime WebSocket server (khuyến nghị):
```powershell
python esp32_realtime_server.py
```
Sau khi chạy thành công sẽ in kiểu:
```
🚀 Starting ESP32 Realtime Audio Server...
📡 WebSocket server: ws://0.0.0.0:8765
🎤 Speechmatics: Real-time Vietnamese transcription
✅ Server ready! Waiting for ESP32 connection...
```

- (Tuỳ chọn) HTTP server nhận WAV:
```powershell
python esp32_audio_server.py
```

Lưu ý firewall: Cho phép Python nhận kết nối trên port 8765 (WebSocket) hoặc 5000 (Flask).

---

## 2) Phần Arduino/ESP32 (ESP32-S3 + INMP441)

### 2.1. Thư viện cần cài trên Arduino IDE
Tools → Manage Libraries, cài:
- WebSockets (tác giả: Markus Sattler)
- ArduinoJson (tác giả: Benoit Blanchon)

Các thư viện core ESP32 (WiFi, Network, …) cài qua Board Manager (ESP32 by Espressif Systems).

### 2.2. Cấu hình Board cho ESP32-S3
- Tools → Board: ESP32 Arduino → ESP32S3 Dev Module
- Gợi ý cấu hình:
  - Upload Speed: 115200 (ổn định khi upload)
  - USB Mode: Hardware CDC
  - CDC On Boot: Enabled (cdc)
  - Partition Scheme: Huge APP
  - PSRAM: Enabled (nếu lỗi upload có thể tạm Disable)
  - Erase Flash: None (nếu lỗi, thử All Flash Contents 1 lần)

### 2.3. Kết nối phần cứng INMP441
Xem `Hardware_Connection_Guide.md`. Tóm tắt:
```
ESP32-S3    INMP441
3.3V   -->  VDD
GND    -->  GND
GPIO4  -->  WS (LRCLK)
GPIO5  -->  SCK (BCLK)
GPIO6  -->  SD (DOUT)
```

### 2.4. Sửa thông tin WiFi và IP server trong code .ino
Mở `ESP32_Realtime_Streaming/ESP32_Realtime_Streaming.ino`:
```cpp
const char* ssid = "TEN_WIFI";
const char* password = "MAT_KHAU";
const char* wsServer = "192.168.x.x"; // IP laptop chạy server
const int wsPort = 8765;
```

### 2.5. Upload code và chạy
- Đóng Serial Monitor trước khi Upload.
- Upload sketch.
- Mở Serial Monitor ở 57600 baud (đã đặt trong code).
- Nhấn phím bất kỳ để start streaming → nói vào INMP441.

---

## 3) Thứ tự chạy đề xuất
1. Đảm bảo laptop và ESP32 cùng mạng.
2. Python:
```powershell
.\.venv\Scripts\Activate.ps1
python esp32_realtime_server.py
```
3. Arduino: Upload `ESP32_Realtime_Streaming.ino`, mở Serial (57600), nhấn phím để bắt đầu.
4. Nói vào INMP441 → Transcript FINAL hiển thị trên Serial Monitor.

---

## 4) Lưu ý & khắc phục sự cố
- Upload lỗi (No serial data received):
  - Đóng Serial Monitor, Upload Speed 115200, giữ BOOT → nhấn EN (RST) → thả EN → thả BOOT khi “Connecting…”.
  - Đổi cáp/cổng USB, Erase Flash 1 lần, tắt app chiếm COM.
- WebSocket hay ngắt:
  - Đã bật heartbeat và giảm tải gói; nếu cần, giảm `CHUNK_SIZE=256` hoặc tăng `sendIntervalMs` trong .ino.
- Chỉ hiển thị kết quả cuối (FINAL):
  - Server đã cấu hình bỏ qua PARTIAL, chỉ gửi FINAL về ESP32.

---

## 5) File liên quan
- Realtime server: `esp32_realtime_server.py`
- Arduino sketch realtime: `ESP32_Realtime_Streaming/ESP32_Realtime_Streaming.ino`
- (Tuỳ chọn) HTTP server nhận WAV: `esp32_audio_server.py`
- Sơ đồ đấu nối: `Hardware_Connection_Guide.md`
