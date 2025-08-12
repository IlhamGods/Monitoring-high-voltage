#include <Wire.h>
#include <Adafruit_ADS1X15.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ArduinoJson.h>

// ===== KONFIGURASI HARDWARE =====
#define SDA_PIN 8   
#define SCL_PIN 9   

// ===== KONFIGURASI WIFI =====
const char* ssid = "Kimmich";
const char* password = "YourWiFi";

// ===== KONFIGURASI KALIBRASI DENGAN DATA BARU =====
const float ORIGINAL_SLOPE_M = 0.030628;        // Slope original
const float ORIGINAL_INTERCEPT_C = 6.005765;    // Intercept original

// Data kalibrasi berdasarkan perbandingan dengan multimeter
const int CALIBRATION_POINTS = 5;
float system_readings[CALIBRATION_POINTS] = {579.64, 604.8, 663.0, 752.04, 800.0};     // Pembacaan sistem Anda
float multimeter_readings[CALIBRATION_POINTS] = {395.4, 402.2, 450.4, 504.2, 552.3};   // Pembacaan multimeter (referensi)

// Voltage range
const float MIN_VOLTAGE = 0.0;        
const float MAX_VOLTAGE = 800.0;      

// ===== OBJEK GLOBAL =====
Adafruit_ADS1115 ads;
WebServer server(80);

// ===== STRUKTUR DATA =====
struct ReadingData {
  float rawVoltage;        // Tegangan dari formula original
  float correctedVoltage;  // Tegangan setelah koreksi kalibrasi
  int16_t adc;            // Nilai ADC mentah
  unsigned long timestamp;
  String timeString;
};

// ===== VARIABEL GLOBAL =====
ReadingData currentReading;
ReadingData readings[100];  
int readingIndex = 0;
int totalReadings = 0;
unsigned long lastMeasurement = 0;
const unsigned long MEASUREMENT_INTERVAL = 2000; 

// ===== FUNGSI INTERPOLASI LINEAR UNTUK KOREKSI =====
float interpolateCorrection(float systemVoltage) {
  // Jika di bawah range terendah
  if (systemVoltage <= system_readings[0]) {
    float ratio = multimeter_readings[0] / system_readings[0];
    return systemVoltage * ratio;
  }
  
  // Jika di atas range tertinggi
  if (systemVoltage >= system_readings[CALIBRATION_POINTS-1]) {
    float ratio = multimeter_readings[CALIBRATION_POINTS-1] / system_readings[CALIBRATION_POINTS-1];
    return systemVoltage * ratio;
  }
  
  // Interpolasi linear untuk nilai di dalam range
  for (int i = 0; i < CALIBRATION_POINTS - 1; i++) {
    if (systemVoltage >= system_readings[i] && systemVoltage <= system_readings[i+1]) {
      float t = (systemVoltage - system_readings[i]) / (system_readings[i+1] - system_readings[i]);
      return multimeter_readings[i] + t * (multimeter_readings[i+1] - multimeter_readings[i]);
    }
  }
  
  return systemVoltage; // Fallback
}

// ===== ALTERNATIF: MENGGUNAKAN REGRESI LINEAR BARU =====
// Menghitung slope dan intercept baru berdasarkan data kalibrasi
void calculateNewCalibration(float &newSlope, float &newIntercept) {
  float sumX = 0, sumY = 0, sumXY = 0, sumX2 = 0;
  int n = CALIBRATION_POINTS;
  
  for (int i = 0; i < n; i++) {
    sumX += system_readings[i];
    sumY += multimeter_readings[i];
    sumXY += system_readings[i] * multimeter_readings[i];
    sumX2 += system_readings[i] * system_readings[i];
  }
  
  newSlope = (n * sumXY - sumX * sumY) / (n * sumX2 - sumX * sumX);
  newIntercept = (sumY - newSlope * sumX) / n;
}

// ===== FUNGSI KALIBRASI YANG DIPERBAIKI =====
float calculateRawVoltage(int16_t rawADC) {
  // Hitung voltage dengan rumus regresi linear original
  float voltage = (ORIGINAL_SLOPE_M * rawADC) + ORIGINAL_INTERCEPT_C;
  
  // Validasi range
  if (voltage < MIN_VOLTAGE) voltage = MIN_VOLTAGE;
  if (voltage > MAX_VOLTAGE) voltage = MAX_VOLTAGE;
  
  return voltage;
}

float calculateCorrectedVoltage(float rawVoltage) {
  // Terapkan koreksi interpolasi berdasarkan data multimeter
  float correctedVoltage = interpolateCorrection(rawVoltage);
  
  // Validasi range
  if (correctedVoltage < MIN_VOLTAGE) correctedVoltage = MIN_VOLTAGE;
  if (correctedVoltage > MAX_VOLTAGE) correctedVoltage = MAX_VOLTAGE;
  
  return correctedVoltage;
}

// ===== UTILITY FUNCTIONS =====
String getWiFiStatusString(wl_status_t status) {
  switch (status) {
    case WL_IDLE_STATUS: return "IDLE";
    case WL_NO_SSID_AVAIL: return "NO_SSID_AVAILABLE";
    case WL_SCAN_COMPLETED: return "SCAN_COMPLETED";
    case WL_CONNECTED: return "CONNECTED";
    case WL_CONNECT_FAILED: return "CONNECT_FAILED";
    case WL_CONNECTION_LOST: return "CONNECTION_LOST";
    case WL_DISCONNECTED: return "DISCONNECTED";
    default: return "UNKNOWN";
  }
}

String formatTime(unsigned long timestamp) {
  unsigned long seconds = timestamp / 1000;
  unsigned long minutes = seconds / 60;
  unsigned long hours = minutes / 60;
  
  seconds %= 60;
  minutes %= 60;
  hours %= 24;
  
  char timeStr[20];
  sprintf(timeStr, "%02lu:%02lu:%02lu", hours, minutes, seconds);
  return String(timeStr);
}

// ===== WIFI CONNECTION =====
void connectToWiFi() {
  Serial.println("🌐 Menginisialisasi WiFi...");
  
  WiFi.mode(WIFI_STA);
  delay(1000);
  WiFi.disconnect();
  delay(1000);
  WiFi.setSleep(false);
  WiFi.setHostname("ESP32-S3-VoltageMonitor");
  
  Serial.println("📡 Scanning WiFi networks...");
  int n = WiFi.scanNetworks();
  if (n == 0) {
    Serial.println("❌ Tidak ada network yang terdeteksi!");
  } else {
    Serial.printf("✅ Ditemukan %d networks:\n", n);
    for (int i = 0; i < n; ++i) {
      Serial.printf("   %d: %s (%d dBm) %s\n", 
                    i + 1, 
                    WiFi.SSID(i).c_str(), 
                    WiFi.RSSI(i),
                    WiFi.encryptionType(i) == WIFI_AUTH_OPEN ? "Open" : "Secured");
      
      if (WiFi.SSID(i) == ssid) {
        Serial.printf("   → Target network '%s' found! Signal: %d dBm\n", ssid, WiFi.RSSI(i));
      }
    }
  }
  
  Serial.printf("🔗 Menghubungkan ke: %s\n", ssid);
  WiFi.begin(ssid, password);
  
  unsigned long startTime = millis();
  const unsigned long timeout = 30000;
  int dotCount = 0;
  
  while (WiFi.status() != WL_CONNECTED && (millis() - startTime) < timeout) {
    delay(500);
    Serial.print(".");
    dotCount++;
    
    if (dotCount % 20 == 0) {
      Serial.println();
      Serial.printf("⏳ Status: %s | Uptime: %lu ms\n", 
                    getWiFiStatusString(WiFi.status()).c_str(), 
                    millis() - startTime);
      
      if (WiFi.status() == WL_DISCONNECTED) {
        Serial.println("🔄 Mencoba reconnect...");
        WiFi.disconnect();
        delay(1000);
        WiFi.begin(ssid, password);
      }
    }
  }
  
  Serial.println();
  
  if (WiFi.status() == WL_CONNECTED) {
    Serial.println("✅ WiFi berhasil terhubung!");
    Serial.printf("   IP Address: %s\n", WiFi.localIP().toString().c_str());
    Serial.printf("   Gateway: %s\n", WiFi.gatewayIP().toString().c_str());
    Serial.printf("   RSSI: %d dBm\n", WiFi.RSSI());
  } else {
    Serial.printf("❌ WiFi gagal terhubung! Status: %s\n", getWiFiStatusString(WiFi.status()).c_str());
  }
}

// ===== ADS1115 INITIALIZATION =====
bool initializeADS1115() {
  Serial.println("🔧 Inisialisasi ADS1115...");
  
  if (!ads.begin()) {
    Serial.println("❌ Gagal menginisialisasi ADS1115!");
    return false;
  }
  
  ads.setGain(GAIN_ONE);
  ads.setDataRate(RATE_ADS1115_860SPS);
  
  Serial.println("✅ ADS1115 berhasil diinisialisasi");
  Serial.printf("   Gain: ±4.096V\n");
  Serial.printf("   Sample Rate: 860 SPS\n");
  Serial.printf("   Mode: Corrected Calibration dengan data multimeter\n");
  Serial.printf("   Original Slope (m): %.6f\n", ORIGINAL_SLOPE_M);
  Serial.printf("   Original Intercept (c): %.6f\n", ORIGINAL_INTERCEPT_C);
  
  // Tampilkan tabel kalibrasi
  Serial.println("\n📊 Tabel Kalibrasi:");
  Serial.println("   Point | Sistem (V) | Multimeter (V) | Error (V) | Error (%)");
  Serial.println("   ------|------------|----------------|-----------|----------");
  for (int i = 0; i < CALIBRATION_POINTS; i++) {
    float error = system_readings[i] - multimeter_readings[i];
    float errorPercent = (error / multimeter_readings[i]) * 100;
    Serial.printf("   %2d    | %8.2f   | %10.2f     | %7.2f   | %7.2f%%\n", 
                  i+1, system_readings[i], multimeter_readings[i], error, errorPercent);
  }
  
  // Hitung dan tampilkan regresi linear baru
  float newSlope, newIntercept;
  calculateNewCalibration(newSlope, newIntercept);
  Serial.printf("\n🔧 Kalibrasi Alternatif (Linear Regression):\n");
  Serial.printf("   New Slope: %.6f\n", newSlope);
  Serial.printf("   New Intercept: %.6f\n", newIntercept);
  Serial.printf("   Formula: V_corrected = %.6f × V_system + %.6f\n", newSlope, newIntercept);
  Serial.println();
  
  return true;
}

// ===== SENSOR READING =====
void readSensorData() {
  if (millis() - lastMeasurement < MEASUREMENT_INTERVAL) {
    return;
  }
  
  // Baca ADC mentah dari channel 0
  int16_t rawADC = ads.readADC_SingleEnded(0);
  
  // Hitung tegangan dengan formula original
  float rawVoltage = calculateRawVoltage(rawADC);
  
  // Hitung tegangan yang dikoreksi berdasarkan data multimeter
  float correctedVoltage = calculateCorrectedVoltage(rawVoltage);
  
  // Update current reading
  currentReading.rawVoltage = rawVoltage;
  currentReading.correctedVoltage = correctedVoltage;
  currentReading.adc = rawADC;
  currentReading.timestamp = millis();
  currentReading.timeString = formatTime(millis());
  
  // Store in array untuk history
  readings[readingIndex] = currentReading;
  readingIndex = (readingIndex + 1) % 100;
  if (totalReadings < 100) totalReadings++;
  
  // Debug output - prioritaskan corrected voltage
  Serial.printf("📊 ADC: %d | Raw: %.2f V | Corrected: %.2f V | Time: %s\n", 
                rawADC, rawVoltage, correctedVoltage, currentReading.timeString.c_str());
  
  lastMeasurement = millis();
}

// ===== WEB SERVER HANDLERS =====
void handleRoot() {
  String html = R"rawliteral(
<!DOCTYPE html>
<html lang="en">
<head>
    <meta charset="UTF-8">
    <meta name="viewport" content="width=device-width, initial-scale=1.0">
    <title>High Voltage Monitor - Corrected Calibration</title>
    <script src="https://cdn.jsdelivr.net/npm/chart.js"></script>
    <style>
        body {
            font-family: Arial, sans-serif;
            margin: 0;
            padding: 20px;
            background-color: #f5f5f5;
        }
        .container {
            max-width: 1200px;
            margin: 0 auto;
            background: white;
            border-radius: 10px;
            padding: 20px;
            box-shadow: 0 4px 6px rgba(0,0,0,0.1);
        }
        .header {
            text-align: center;
            color: #333;
            margin-bottom: 30px;
        }
        .calibration-info {
            background: #fff3e0;
            border: 1px solid #ff9800;
            padding: 15px;
            border-radius: 8px;
            margin-bottom: 20px;
        }
        .calibration-info h4 {
            margin-top: 0;
            color: #f57c00;
        }
        .current-reading {
            display: flex;
            justify-content: space-around;
            margin-bottom: 30px;
            background: #e8f5e8;
            padding: 20px;
            border-radius: 8px;
        }
        .reading-card {
            text-align: center;
        }
        .reading-value {
            font-size: 2.5em;
            font-weight: bold;
            color: #2e7d32;
        }
        .reading-value.secondary {
            font-size: 1.8em;
            color: #666;
        }
        .reading-label {
            color: #333;
            margin-top: 5px;
            font-weight: bold;
        }
        .reading-label.secondary {
            color: #666;
            font-weight: normal;
        }
        .charts-container {
            display: grid;
            grid-template-columns: 1fr 1fr;
            gap: 20px;
            margin-bottom: 20px;
        }
        .chart-container {
            background: white;
            border: 1px solid #ddd;
            border-radius: 8px;
            padding: 15px;
        }
        .controls {
            display: flex;
            justify-content: center;
            gap: 10px;
            margin-bottom: 20px;
        }
        .btn {
            padding: 10px 20px;
            border: none;
            border-radius: 5px;
            cursor: pointer;
            font-size: 16px;
        }
        .btn-primary { background: #1976d2; color: white; }
        .btn-success { background: #388e3c; color: white; }
        .btn-danger { background: #d32f2f; color: white; }
        .btn:hover { opacity: 0.9; }
        .status {
            text-align: center;
            padding: 10px;
            border-radius: 5px;
            margin-bottom: 20px;
        }
        .status.connected { background: #c8e6c9; color: #2e7d32; }
        .status.disconnected { background: #ffcdd2; color: #c62828; }
        @media (max-width: 768px) {
            .charts-container {
                grid-template-columns: 1fr;
            }
            .current-reading {
                flex-direction: column;
                gap: 10px;
            }
        }
    </style>
</head>
<body>
    <div class="container">
        <div class="header">
            <h1>⚡ High Voltage Monitor Dashboard</h1>
            <p>Real-time DC Voltage Monitoring System (0 - 800V)</p>
            <p>Developer: IlhamGods | ESP32-S3 + ADS1115 | Corrected Calibration</p>
        </div>
        
        <div class="calibration-info">
            <h4>🔧 Corrected Calibration Information</h4>
            <p><strong>Mode:</strong> Interpolasi linear berdasarkan data multimeter</p>
            <p><strong>Data Points:</strong> 5 titik kalibrasi</p>
            <p><strong>Reference:</strong> Multimeter readings (395.4V - 552.3V)</p>
            <p><strong>Output:</strong> Tegangan Corrected (sesuai multimeter)</p>
        </div>
        
        <div id="status" class="status connected">
            🟢 Connected to ESP32-S3 - Corrected Calibration Mode
        </div>
        
        <div class="current-reading">
            <div class="reading-card">
                <div id="correctedVoltage" class="reading-value">0.00</div>
                <div class="reading-label">Tegangan Corrected (V)</div>
            </div>
            <div class="reading-card">
                <div id="currentADC" class="reading-value">0</div>
                <div class="reading-label">ADC Reading</div>
            </div>
            <div class="reading-card">
                <div id="rawVoltage" class="reading-value secondary">0.00</div>
                <div class="reading-label secondary">Raw Voltage (V)</div>
            </div>
            <div class="reading-card">
                <div id="lastUpdate" class="reading-value">--:--:--</div>
                <div class="reading-label">Last Update</div>
            </div>
        </div>
        
        <div class="charts-container">
            <div class="chart-container">
                <h3>📈 Tegangan Corrected vs Time</h3>
                <canvas id="voltageChart"></canvas>
            </div>
            <div class="chart-container">
                <h3>🔢 Tegangan vs ADC</h3>
                <canvas id="adcChart"></canvas>
            </div>
        </div>
        
        <div class="controls">
            <button class="btn btn-primary" onclick="refreshData()">🔄 Refresh</button>
            <button class="btn btn-success" onclick="exportToCSV()">💾 Export CSV</button>
            <button class="btn btn-danger" onclick="clearData()">🗑️ Clear Data</button>
        </div>
    </div>

    <script>
        let voltageChart, adcChart;
        let voltageData = [];
        let adcData = [];
        let timeLabels = [];

        function initCharts() {
            const voltageCtx = document.getElementById('voltageChart').getContext('2d');
            const adcCtx = document.getElementById('adcChart').getContext('2d');

            voltageChart = new Chart(voltageCtx, {
                type: 'line',
                data: {
                    labels: timeLabels,
                    datasets: [{
                        label: 'Tegangan Corrected (V)',
                        data: voltageData,
                        borderColor: '#2e7d32',
                        backgroundColor: 'rgba(46, 125, 50, 0.1)',
                        tension: 0.4
                    }]
                },
                options: {
                    responsive: true,
                    scales: {
                        y: {
                            beginAtZero: true,
                            max: 650
                        }
                    }
                }
            });

            adcChart = new Chart(adcCtx, {
                type: 'scatter',
                data: {
                    datasets: [{
                        label: 'ADC vs Tegangan Corrected',
                        data: adcData,
                        backgroundColor: '#1976d2',
                        borderColor: '#1976d2'
                    }]
                },
                options: {
                    responsive: true,
                    scales: {
                        x: {
                            title: {
                                display: true,
                                text: 'ADC Reading'
                            }
                        },
                        y: {
                            title: {
                                display: true,
                                text: 'Tegangan Corrected (V)'
                            },
                            beginAtZero: true
                        }
                    }
                }
            });
        }

        function updateCurrentReadings(data) {
            document.getElementById('correctedVoltage').textContent = data.correctedVoltage.toFixed(2);
            document.getElementById('rawVoltage').textContent = data.rawVoltage.toFixed(2);
            document.getElementById('currentADC').textContent = data.adc;
            document.getElementById('lastUpdate').textContent = data.timeString;
        }

        function addDataPoint(data) {
            timeLabels.push(data.timeString);
            voltageData.push(data.correctedVoltage);
            
            if (timeLabels.length > 50) {
                timeLabels.shift();
                voltageData.shift();
            }
            
            adcData.push({x: data.adc, y: data.correctedVoltage});
            if (adcData.length > 100) {
                adcData.shift();
            }
            
            voltageChart.update();
            adcChart.update();
        }

        async function fetchData() {
            try {
                const response = await fetch('/api/current');
                const data = await response.json();
                updateCurrentReadings(data);
                addDataPoint(data);
                
                document.getElementById('status').className = 'status connected';
                document.getElementById('status').innerHTML = '🟢 Connected to ESP32-S3 - Corrected Calibration Mode';
            } catch (error) {
                console.error('Error fetching data:', error);
                document.getElementById('status').className = 'status disconnected';
                document.getElementById('status').innerHTML = '🔴 Connection Error';
            }
        }

        async function exportToCSV() {
            try {
                const response = await fetch('/api/export');
                const data = await response.json();
                
                let csv = 'Timestamp,CorrectedVoltage(V),RawVoltage(V),ADC,TimeString\n';
                data.readings.forEach(reading => {
                    csv += reading.timestamp + ',' + reading.correctedVoltage + ',' + reading.rawVoltage + ',' + reading.adc + ',' + reading.timeString + '\n';
                });
                
                const blob = new Blob([csv], { type: 'text/csv' });
                const url = window.URL.createObjectURL(blob);
                const a = document.createElement('a');
                a.href = url;
                a.download = 'voltage_monitor_corrected_' + new Date().toISOString().split('T')[0] + '.csv';
                a.click();
                window.URL.revokeObjectURL(url);
            } catch (error) {
                alert('Error exporting data: ' + error.message);
            }
        }

        async function clearData() {
            if (confirm('Are you sure you want to clear all data? This action cannot be undone.')) {
                try {
                    await fetch('/api/clear', { method: 'POST' });
                    alert('Data cleared successfully!');
                    voltageData.length = 0;
                    adcData.length = 0;
                    timeLabels.length = 0;
                    voltageChart.update();
                    adcChart.update();
                } catch (error) {
                    alert('Error clearing data: ' + error.message);
                }
            }
        }

        function refreshData() {
            fetchData();
        }

        window.onload = function() {
            initCharts();
            fetchData();
            setInterval(fetchData, 3000);
        };
    </script>
</body>
</html>
)rawliteral";
  
  server.send(200, "text/html", html);
}

void handleAPICurrent() {
  DynamicJsonDocument doc(512);
  
  doc["correctedVoltage"] = currentReading.correctedVoltage;
  doc["rawVoltage"] = currentReading.rawVoltage;
  doc["adc"] = currentReading.adc;
  doc["timestamp"] = currentReading.timestamp;
  doc["timeString"] = currentReading.timeString;
  doc["calibrationMode"] = "Corrected";
  
  String jsonString;
  serializeJson(doc, jsonString);
  
  server.send(200, "application/json", jsonString);
}

void handleAPIExport() {
  DynamicJsonDocument doc(8192);
  JsonArray readingsArray = doc.createNestedArray("readings");
  
  for (int i = 0; i < totalReadings; i++) {
    JsonObject reading = readingsArray.createNestedObject();
    reading["correctedVoltage"] = readings[i].correctedVoltage;
    reading["rawVoltage"] = readings[i].rawVoltage;
    reading["adc"] = readings[i].adc;
    reading["timestamp"] = readings[i].timestamp;
    reading["timeString"] = readings[i].timeString;
  }
  
  doc["calibrationMode"] = "Corrected with multimeter data";
  doc["calibrationDate"] = "2025-07-20 15:36:17 UTC";
  
  String jsonString;
  serializeJson(doc, jsonString);
  
  server.send(200, "application/json", jsonString);
}

void handleAPIClear() {
  totalReadings = 0;
  readingIndex = 0;
  
  DynamicJsonDocument doc(256);
  doc["status"] = "cleared";
  doc["timestamp"] = millis();
  
  String jsonString;
  serializeJson(doc, jsonString);
  
  server.send(200, "application/json", jsonString);
  
  Serial.println("🗑️ Data cleared via web interface");
}

void handleNotFound() {
  String message = "File Not Found\n\n";
  message += "URI: ";
  message += server.uri();
  message += "\nMethod: ";
  message += (server.method() == HTTP_GET) ? "GET" : "POST";
  message += "\nArguments: ";
  message += server.args();
  message += "\n";
  
  for (uint8_t i = 0; i < server.args(); i++) {
    message += " ";
    message += server.argName(i);
    message += ": ";
    message += server.arg(i);
    message += "\n";
  }
  
  server.send(404, "text/plain", message);
}

// ===== SETUP =====
void setup() {
  Serial.begin(115200);
  delay(100);
  
  Serial.println("\n" + String('=', 70));
  Serial.println("  ESP32-S3 High Voltage Monitor - Corrected Calibration");
  Serial.println("  Developer: IlhamGods");
  Serial.println("  Version: 2.0 - Corrected with Multimeter Data");
  Serial.println("  Date: 2025-07-20");
  Serial.println(String('=', 70));
  
  Wire.begin(SDA_PIN, SCL_PIN);
  Wire.setClock(100000);
  
  if (!initializeADS1115()) {
    Serial.println("❌ Setup gagal - ADS1115 tidak terdeteksi");
    while (1) delay(1000);
  }
  
  connectToWiFi();
  
  if (WiFi.status() == WL_CONNECTED) {
    server.on("/", HTTP_GET, handleRoot);
    server.on("/api/current", HTTP_GET, handleAPICurrent);
    server.on("/api/export", HTTP_GET, handleAPIExport);
    server.on("/api/clear", HTTP_POST, handleAPIClear);
    server.onNotFound(handleNotFound);
    
    server.begin();
    Serial.println("🌐 Web server started");
    
    Serial.println(String('=', 70));
    Serial.println("🚀 CORRECTED CALIBRATION SYSTEM READY!");
    Serial.println("   Web Interface: http://" + WiFi.localIP().toString());
    Serial.println("   Mode: Interpolasi linear dengan data multimeter");
    Serial.println("   Output: Tegangan yang dikoreksi sesuai multimeter");
    Serial.println(String('=', 70));
  } else {
    Serial.println("⚠️ WiFi not connected, web server not started");
  }
  
  currentReading = {0.0, 0.0, 0, 0, "00:00:00"};
}

// ===== MAIN LOOP =====
void loop() {
  if (WiFi.status() == WL_CONNECTED) {
    server.handleClient();
  }
  
  readSensorData();
  
  // WiFi reconnection check
  static unsigned long lastWiFiCheck = 0;
  if (millis() - lastWiFiCheck > 30000) {
    if (WiFi.status() != WL_CONNECTED) {
      Serial.println("⚠️ WiFi terputus, mencoba reconnect...");
      connectToWiFi();
      
      if (WiFi.status() == WL_CONNECTED) {
        server.begin();
        Serial.println("🌐 Web server restarted after reconnect");
      }
    }
    lastWiFiCheck = millis();
  }
  
  delay(100);
}