#include <Arduino.h>

#define BOARD_SCREEN_COMBO 506

#include <FS.h>
#include <TFT_eSPI.h>
#include <WiFi.h>
#include <ArduinoJson.h>
#include <Wire.h>
#include <time.h>
#include <Preferences.h>
#include <WebServer.h>
#include <PubSubClient.h>
#include <QRCode.h>
#include "BatteryMonitor.h"
#include "InputManager.h"

#define EINK_SCLK D8
#define EINK_MOSI D10
#define EINK_CS   D1
#define EINK_DC   D3
#define EINK_RST  D0
#define EINK_BUSY D5

const uint8_t ADC_PIN = 4;
const float DIVIDER_RATIO = 2.0f;

#define MODE_TODO 0
#define MODE_CALENDAR 1
#define MAX_TODOS 10

Preferences preferences;
EPaper display;
BatteryMonitor battery(ADC_PIN, DIVIDER_RATIO);
InputManager buttons;
WebServer server(80);
WiFiClient espClient;
PubSubClient mqtt(espClient);

char wifiSSID[32] = "";
char wifiPassword[32] = "";
char mqttBroker[64] = "192.168.1.50";
int mqttPort = 1883;
char mqttTopic[64] = "xteink/calendar";
String calendar_json = "";

bool darkMode = false;
int displayRotation = 0;
int currentMode = MODE_TODO;
char ntpServer[64] = "pool.ntp.org";
int8_t timezoneOffsetHours = 8;
int sleepDurationMin = 5;
int sleepMode = 1;
bool preparing_to_sleep = false;
bool sleepPending = false;
unsigned long lastActivityTime = millis();
unsigned long lastMQTTAttempt = 0;
bool data_received = false;

static unsigned long powerBtnFirstPress = 0;
static bool waitingForDoubleTap = false;

struct Todo {
    char title[64];
    char date[11];
    char time[6];
    bool completed;
};
Todo todos[MAX_TODOS];
uint8_t todoCount = 0;
int batt = 0;

void loadConfig();
void saveConfig();
void loadTodos();
void saveTodos();
void syncTime();
void handleButtons();
void refreshDisplay();
void enterSleep();
void showWakeScreen();
String htmlEscape(const String& s);
void handleRoot();
void handleTodo();
void handleCalendar();
void handleGetTodos();
void handleToggleTodo();
void handleAddTodo();
void handleUpdateTodo();
void handleDeleteTodo();
void handlePortalSave();
void handleSettingsRoot();
void handleSettingsSave();
void handleDownloadICS();
void handleDownloadTXT();
void handleSetMode();
void renderTodoDisplay();
void renderCalendarDisplay();
void drawStatusBar();
void connectMQTT();
void requestCalendar();

void mqttCallback(char* topic, byte* payload, unsigned int length) {
    String message((char*)payload, length);
    if (String(topic) == mqttTopic) {
        if (calendar_json != message) {
            calendar_json = message;
            data_received = true;
        }
    }
}

void connectMQTT() {
    if (WiFi.status() != WL_CONNECTED || mqtt.connected()) return;
    if (strlen(mqttBroker) == 0) return;

    Serial.println("MQTT connecting...");
    String clientId = "xiao-caltodo-" + String(WiFi.macAddress());
    if (mqtt.connect(clientId.c_str())) {
        Serial.println("MQTT connected");
        mqtt.subscribe(mqttTopic);
        requestCalendar();
    }
}

void requestCalendar() {
    if (mqtt.connected()) {
        mqtt.publish("xteink/request", "1");
    }
}

void setup() {
    Serial.begin(115200);
    delay(1000);
    Serial.println("\n=== Xiao ESP32C3 Calendar + To-Do ===");

    preferences.begin("xiao-todo", false);
    currentMode = preferences.getInt("mode", MODE_TODO);
    preferences.end();
    Serial.printf("Current mode: %d\n", currentMode);

    display.init();
    display.setRotation(0);
    batt = battery.readPercentage();
    buttons.begin();

    mqtt.setServer(mqttBroker, mqttPort);
    mqtt.setCallback(mqttCallback);

    loadConfig();
    loadTodos();

    syncTime();


    WiFi.mode(WIFI_STA);
    if (strlen(wifiSSID) > 0) {
        Serial.print("WiFi: ");
        Serial.println(wifiSSID);
        WiFi.begin(wifiSSID, wifiPassword);
        int attempts = 0;
        while (WiFi.status() != WL_CONNECTED && attempts < 20) {
            delay(500);
            Serial.print(".");
            attempts++;
        }
        Serial.println();
    }

    syncTime();

    server.on("/", HTTP_GET, handleRoot);
    server.on("/todo", HTTP_GET, handleTodo);
    server.on("/calendar", HTTP_GET, handleCalendar);
    server.on("/getTodos", HTTP_GET, handleGetTodos);
    server.on("/toggle", HTTP_GET, handleToggleTodo);
    server.on("/add", HTTP_POST, handleAddTodo);
    server.on("/update", HTTP_POST, handleUpdateTodo);
    server.on("/delete", HTTP_POST, handleDeleteTodo);
    server.on("/save", HTTP_POST, handlePortalSave);
    server.on("/settings", HTTP_GET, handleSettingsRoot);
    server.on("/settings/save", HTTP_POST, handleSettingsSave);
    server.on("/download.ics", HTTP_GET, handleDownloadICS);
    server.on("/download.txt", HTTP_GET, handleDownloadTXT);
    server.on("/setMode", HTTP_GET, handleSetMode);
    server.begin();
    Serial.println("Web server started");

    refreshDisplay();
    Serial.println("Setup complete");
}

void loop() {
    server.handleClient();
    handleButtons();

    if (mqtt.connected()) {
        mqtt.loop();
    } else if (WiFi.status() == WL_CONNECTED && millis() - lastMQTTAttempt > 10000) {
        lastMQTTAttempt = millis();
        connectMQTT();
    }

    if (data_received) {
        data_received = false;
        refreshDisplay();
    }

    if (sleepPending) {
        Serial.println("Preparing for sleep (button triggered)");
        preparing_to_sleep = true;
        refreshDisplay();
        
        unsigned long waitStart = millis();
        while (digitalRead(EINK_BUSY) == HIGH) {
            if (millis() - waitStart > 5000) break;
            delay(50);
        }
        
        while (digitalRead(InputManager::POWER_BUTTON_PIN) == LOW) {
            delay(10);
            buttons.update();
        }
        delay(100);

        WiFi.disconnect(true);
        WiFi.mode(WIFI_OFF);
        enterSleep();
        return;
    }

    if (sleepDurationMin > 0 && millis() - lastActivityTime > 300000) {
        if (!sleepPending) {
            sleepPending = true;
            preparing_to_sleep = true;
            refreshDisplay();
            delay(2000);
            WiFi.disconnect(true);
            WiFi.mode(WIFI_OFF);
            enterSleep();
            return;
        }
    }
    delay(200);
}

void refreshDisplay() {
    display.setRotation(displayRotation);
    display.fillScreen(darkMode ? TFT_BLACK : TFT_WHITE);
    if (currentMode == MODE_TODO) renderTodoDisplay();
    else renderCalendarDisplay();
    display.update();
}

void handleButtons() {
    buttons.update();
    static unsigned long powerPressStart = 0;
    bool anyButtonPressed = false;

    if (buttons.isPressed(InputManager::BTN_POWER)) {
        anyButtonPressed = true;
        if (powerPressStart == 0) {
            powerPressStart = millis();
            Serial.println("Button Pressed...");
        }
        
        // Optional: Provide Serial feedback while holding
        unsigned long holdTime = millis() - powerPressStart;
        if (holdTime > 6000) { /* Can add LED feedback here if available */ }
    } else {
        if (powerPressStart > 0) {
            unsigned long duration = millis() - powerPressStart;
            Serial.printf("Button Released after %lu ms\n", duration);

            if (duration < 1500) {
                // 1. SHORT PRESS: Toggle Mode
                currentMode = (currentMode == MODE_TODO) ? MODE_CALENDAR : MODE_TODO;
                preferences.begin("xiao-todo", false);
                preferences.putInt("mode", currentMode);
                preferences.end();
                Serial.printf("Action: Toggle Mode -> %d\n", currentMode);
                if (currentMode == MODE_CALENDAR) requestCalendar();
                refreshDisplay();
            } 
            else if (duration >= 2000 && duration < 5000) {
                // 2. MEDIUM HOLD: Sleep
                Serial.println("Action: Sleep");
                if (!preparing_to_sleep) {
                    sleepPending = true;
                }
            }
            else if (duration >= 6000) {
                // 3. LONG HOLD: Rotate
                displayRotation = (displayRotation == 0) ? 2 : 0;
                saveConfig();
                Serial.printf("Action: Rotate -> %d\n", displayRotation);
                refreshDisplay();
            }
            powerPressStart = 0;
        }
    }

    if (anyButtonPressed) {
        lastActivityTime = millis();
    }
}
void drawStatusBar() {
    uint16_t bg = darkMode ? TFT_BLACK : TFT_WHITE;
    uint16_t fg = darkMode ? TFT_WHITE : TFT_BLACK;
    display.setTextColor(fg, bg);
    display.setTextSize(2);

    // Battery
    display.setCursor(10, 5);
    int currentBatt = battery.readPercentage();
    currentBatt = constrain(currentBatt, 0, 100);
    display.printf("Batt: %d%%", currentBatt);

    // WiFi
    display.setCursor(150, 5);
    if (preparing_to_sleep) {
        display.print("WiFi: Sleep");
    } else {
        bool connected = (WiFi.status() == WL_CONNECTED);
        long rssi = connected ? WiFi.RSSI() : -100;
        const char* sig = (rssi > -60) ? "Excellent" : (rssi > -70) ? "Good" : (rssi > -80) ? "Fair" : "Weak";
        if (connected) {
            display.printf("WiFi: %s (%s)", sig, WiFi.localIP().toString().c_str());
        } else {
            display.printf("WiFi: %s", sig);
        }
    }

    // Time
    struct tm now = {};
    getLocalTime(&now);
    char timeStr[32];
    strftime(timeStr, sizeof(timeStr), "Updated: %d-%b %H:%M", &now);
    int timeWidth = display.textWidth(timeStr);
    display.setCursor(800 - timeWidth - 10, 5);
    display.print(timeStr);

    display.drawLine(0, 30, 800, 30, fg);
}

void renderTodoDisplay() {
    uint16_t bg = darkMode ? TFT_BLACK : TFT_WHITE;
    uint16_t fg = darkMode ? TFT_WHITE : TFT_BLACK;
    
    drawStatusBar();

    // Column Definitions (Matching standalone ToDo)
    int leftCol = 10;
    int midCol = 500;   // Deadline start
    int rightCol = 650; // QR Code area start

    int completedCount = 0;
    for (int i = 0; i < todoCount; i++) if (todos[i].completed) completedCount++;

    display.setTextColor(fg, bg);
    display.setTextSize(2);
    display.setCursor(leftCol, 40);
    display.printf("Progress: %d/%d", completedCount, todoCount);
    
    display.setCursor(midCol + 5, 40);
    display.print("Deadline");

    display.setCursor(rightCol + 5, 33);
    display.print("Connect WiFi");
    display.setCursor(rightCol + 5, 49);
    display.print("to update:");
    
    display.drawLine(10, 65, rightCol - 5, 65, fg);
    display.drawLine(midCol, 30, midCol, 470, fg);
    display.drawLine(rightCol, 30, rightCol, 470, fg);

    // QR Code
    String url = "http://" + WiFi.localIP().toString();
    QRCode qrcode;
    uint8_t qrBuffer[qrcode_getBufferSize(3)];
    qrcode_initText(&qrcode, qrBuffer, 3, ECC_LOW, url.c_str());
    int qrSize = qrcode.size;
    int cellSize = 5;
    int qrX = rightCol + (150 - (qrSize * cellSize)) / 2;
    int qrY = 65 + (405 - (qrSize * cellSize)) / 2;
    for (int y = 0; y < qrSize; y++) {
        for (int x = 0; x < qrSize; x++) {
            if (qrcode_getModule(&qrcode, x, y)) {
                display.fillRect(qrX + x * cellSize, qrY + y * cellSize, cellSize, cellSize, fg);
            }
        }
    }

    // --- Task List (active first, then completed) ---
    int yPos = 75;
    
    // First pass: Active tasks
    for (int i = 0; i < todoCount && yPos < 450; i++) {
        if (todos[i].completed) continue;
        
        int currentFontSize = (i < 3) ? 3 : 2;
        int rowHeight = (currentFontSize == 3) ? 38 : 28;
        int maxLineChars = 24;
        int titleOffset = (currentFontSize == 3) ? 45 : 35;

        display.setTextColor(fg, bg);
        display.setTextSize(currentFontSize);
        display.setCursor(leftCol + 5, yPos);
        display.printf("%d.", i + 1);
        
        String t = String(todos[i].title);
        String line1 = "", line2 = "";
        
        if (t.length() <= maxLineChars) {
            line1 = t;
        } else {
            int spacePos = t.lastIndexOf(' ', maxLineChars);
            if (spacePos > (maxLineChars/2)) {
                line1 = t.substring(0, spacePos);
                line2 = t.substring(spacePos + 1);
            } else {
                line1 = t.substring(0, maxLineChars);
                line2 = t.substring(maxLineChars);
            }
        }
        
        display.setCursor(leftCol + titleOffset, yPos);
        display.print(line1);
        
        // Deadline Column
        display.setTextSize(2); 
        display.setCursor(midCol + 5, yPos + ((currentFontSize == 3) ? 4 : 0));
        if (strlen(todos[i].date) >= 10) {
            String d = String(todos[i].date);
            String dd = d.substring(8, 10);
            int mm = d.substring(5, 7).toInt();
            const char* months[] = {"","Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
            if (strlen(todos[i].time) > 0) display.printf("%s-%s %s", dd.c_str(), months[mm], todos[i].time);
            else display.printf("%s-%s", dd.c_str(), months[mm]);
        }

        yPos += rowHeight;
        if (line2.length() > 0) {
            display.setTextSize(currentFontSize);
            display.setCursor(leftCol + titleOffset, yPos);
            display.print(line2);
            yPos += rowHeight;
        }
        display.drawLine(leftCol, yPos - 2, rightCol - 5, yPos - 2, fg);
        yPos += 2;
    }

    // Second pass: Completed tasks
    bool firstCompleted = true;
    for (int i = 0; i < todoCount && yPos < 450; i++) {
        if (!todos[i].completed) continue;
        
        if (firstCompleted) {
            display.drawLine(leftCol, yPos - 1, rightCol - 5, yPos - 1, fg);
            yPos += 5;
            firstCompleted = false;
        }
        
        int currentFontSize = 2;
        int rowHeight = 28;
        int maxLineChars = 22;
        int titleOffset = 50;

        display.setTextColor(fg, bg);
        display.setTextSize(currentFontSize);
        display.setCursor(leftCol + 5, yPos);
        display.printf("%d. X", i + 1);
        
        String t = String(todos[i].title);
        String line1 = "", line2 = "";
        if (t.length() <= maxLineChars) {
            line1 = t;
        } else {
            int spacePos = t.lastIndexOf(' ', maxLineChars);
            if (spacePos > (maxLineChars/2)) {
                line1 = t.substring(0, spacePos);
                line2 = t.substring(spacePos + 1);
            } else {
                line1 = t.substring(0, maxLineChars);
                line2 = t.substring(maxLineChars);
            }
        }
        
        display.setCursor(leftCol + titleOffset, yPos);
        display.print(line1);
        
        display.setCursor(midCol + 5, yPos);
        if (strlen(todos[i].date) >= 10) {
            String d = String(todos[i].date);
            String dd = d.substring(8, 10);
            int mm = d.substring(5, 7).toInt();
            const char* months[] = {"","Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
            if (strlen(todos[i].time) > 0) display.printf("%s-%s %s", dd.c_str(), months[mm], todos[i].time);
            else display.printf("%s-%s", dd.c_str(), months[mm]);
        }

        yPos += rowHeight;
        if (line2.length() > 0) {
            display.setCursor(leftCol + titleOffset, yPos);
            display.print(line2);
            yPos += rowHeight;
        }
        display.drawLine(leftCol, yPos - 2, rightCol - 5, yPos - 2, fg);
        yPos += 2;
    }
}

void renderCalendarDisplay() {
    uint16_t bg = darkMode ? TFT_BLACK : TFT_WHITE;
    uint16_t fg = darkMode ? TFT_WHITE : TFT_BLACK;
    
    drawStatusBar();

    struct tm now = {};
    getLocalTime(&now);

    // 1. Sidebar (Date Info)
    const int left_center = 110;
    display.setTextColor(fg, bg);
    display.setTextSize(3);
    char monthStr[15];
    strftime(monthStr, sizeof(monthStr), "%B", &now);
    int monthWidth = display.textWidth(monthStr);
    display.setCursor(left_center - monthWidth / 2, 60);
    display.print(monthStr);

    display.setTextSize(8);
    char dayStr[4];
    sprintf(dayStr, "%d", now.tm_mday);
    int dayWidth = display.textWidth(dayStr);
    display.setCursor(left_center - dayWidth / 2, 120);
    display.print(dayStr);

    display.setTextSize(2);
    char weekdayStr[15];
    strftime(weekdayStr, sizeof(weekdayStr), "%A", &now);
    int weekdayWidth = display.textWidth(weekdayStr);
    display.setCursor(left_center - weekdayWidth / 2, 280);
    display.print(weekdayStr);

    char yearStr[10];
    strftime(yearStr, sizeof(yearStr), "%Y", &now);
    int yearWidth = display.textWidth(yearStr);
    display.setCursor(left_center - yearWidth / 2, 305);
    display.print(yearStr);

    display.drawLine(220, 50, 220, 330, fg);

    // 2. Calendar Grid
    int cal_x = 260;
    int cal_y = 60;
    const char* dayNames[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    for (int i = 0; i < 7; i++) {
        display.setCursor(cal_x + (i * 75), cal_y);
        display.print(dayNames[i]);
    }
    display.drawLine(245, cal_y + 20, 780, cal_y + 20, fg);

    struct tm first = now;
    first.tm_mday = 1;
    mktime(&first);
    int start_weekday = first.tm_wday;
    int m = now.tm_mon + 1;
    int y = now.tm_year + 1900;
    int dim = (m == 4 || m == 6 || m == 9 || m == 11) ? 30 : (m == 2) ? ((y % 4 == 0 && (y % 100 != 0 || y % 400 == 0)) ? 29 : 28) : 31;

    int day_count = 1;
    for (int week = 0; week < 6; week++) {
        for (int d = 0; d < 7; d++) {
            if (week == 0 && d < start_weekday) continue;
            if (day_count > dim) break;
            int x_pos = cal_x + (d * 75);
            int y_pos = cal_y + 45 + (week * 45);
            if (day_count == now.tm_mday) {
                display.fillRoundRect(x_pos - 5, y_pos - 5, 45, 35, 5, fg);
                display.setTextColor(bg);
            } else {
                display.setTextColor(fg, bg);
            }
            display.setCursor(x_pos, y_pos);
            display.print(day_count);
            day_count++;
        }
    }

    // 3. Events
    display.setTextColor(fg, bg);
    display.drawLine(20, 350, 780, 350, fg);
    if (calendar_json.length() > 10) {
        JsonDocument doc;
        if (!deserializeJson(doc, calendar_json)) {
            JsonArray arr = doc.as<JsonArray>();
            int idx = 0, ly = 365, ry = 365;
            for (JsonObject v : arr) {
                bool isLeft = (idx % 2 == 0);
                int x = isLeft ? 40 : 420;
                int &y_ptr = isLeft ? ly : ry;
                if (y_ptr > 450) { idx++; continue; }
                const char* date = v["d"] | "";
                const char* time = v["s"] | "--:--";
                const char* title = v["t"] | "No Title";
                String titleStr = String(title);

                display.setTextSize(2);
                display.setCursor(x, y_ptr);
                display.printf("%s %s", date, time);
                y_ptr += 20;

                const int max_chars = 32;
                int start = 0;
                for (int line = 0; line < 2 && start < titleStr.length(); line++) {
                    int end;
                    if (titleStr.length() - start <= max_chars) {
                        end = titleStr.length();
                    } else {
                        end = start + max_chars;
                        int space_pos = titleStr.lastIndexOf(' ', end - 1);
                        if (space_pos > start) {
                            end = space_pos;
                        }
                    }
                    String part = titleStr.substring(start, end);
                    display.setCursor(x, y_ptr);
                    display.print(part);
                    y_ptr += 20;
                    start = end + 1;
                }

                display.drawLine(x, y_ptr + 5, x + 340, y_ptr + 5, fg);
                y_ptr += 15;
                idx++;
            }
        }
    } else {
        display.setCursor(40, 365);
        display.print("No calendar data (MQTT)");
    }
}

void loadConfig() {
    preferences.begin("xiao-todo", false);
    preferences.getString("wifiSSID", wifiSSID, sizeof(wifiSSID));
    preferences.getString("wifiPassword", wifiPassword, sizeof(wifiPassword));
    preferences.getString("mqttBroker", mqttBroker, sizeof(mqttBroker));
    mqttPort = preferences.getInt("mqttPort", 1883);
    preferences.getString("mqttTopic", mqttTopic, sizeof(mqttTopic));
    sleepDurationMin = preferences.getInt("sleepDuration", 5);
    darkMode = preferences.getBool("darkMode", false);
    displayRotation = preferences.getInt("displayRotation", 0);
    preferences.getString("ntpServer", ntpServer, sizeof(ntpServer));
    timezoneOffsetHours = preferences.getInt("timezone", 8);
    preferences.end();
    Serial.println("Config loaded from xiao-todo");
}

void saveConfig() {
    preferences.begin("xiao-todo", false);
    preferences.putString("wifiSSID", wifiSSID);
    preferences.putString("wifiPassword", wifiPassword);
    preferences.putString("mqttBroker", mqttBroker);
    preferences.putInt("mqttPort", mqttPort);
    preferences.putString("mqttTopic", mqttTopic);
    preferences.putInt("sleepDuration", sleepDurationMin);
    preferences.putBool("darkMode", darkMode);
    preferences.putInt("displayRotation", displayRotation);
    preferences.putString("ntpServer", ntpServer);
    preferences.putInt("timezone", timezoneOffsetHours);
    preferences.end();
    Serial.println("Config saved to xiao-todo");
}

void loadTodos() {
    preferences.begin("xiao-todo", false);
    todoCount = preferences.getInt("count", 0);
    for (int i = 0; i < todoCount; i++) {
        String key = "t" + String(i);
        preferences.getString((key + "t").c_str(), todos[i].title, sizeof(todos[i].title));
        preferences.getString((key + "d").c_str(), todos[i].date, sizeof(todos[i].date));
        preferences.getString((key + "tm").c_str(), todos[i].time, sizeof(todos[i].time));
        todos[i].completed = preferences.getBool((key + "c").c_str(), false);
    }
    preferences.end();
    Serial.printf("Loaded %d todos\n", todoCount);
}

void saveTodos() {
    preferences.begin("xiao-todo", false);
    preferences.putInt("count", todoCount);
    for (int i = 0; i < todoCount; i++) {
        String key = "t" + String(i);
        preferences.putString((key + "t").c_str(), todos[i].title);
        preferences.putString((key + "d").c_str(), todos[i].date);
        preferences.putString((key + "tm").c_str(), todos[i].time);
        preferences.putBool((key + "c").c_str(), todos[i].completed);
    }
    preferences.end();
}

void syncTime() {
    if (strlen(wifiSSID) > 0 && WiFi.status() == WL_CONNECTED) {
        setenv("TZ", "UTC-8", 1);
        configTzTime("UTC-8", ntpServer);
        Serial.println("Time sync");
    }
}

void enterSleep() {
    if (sleepDurationMin == 0 && !sleepPending) {
        Serial.println("Sleep disabled");
        return;
    }
    Serial.println("Sleep...");
    gpio_wakeup_enable((gpio_num_t)InputManager::POWER_BUTTON_PIN, GPIO_INTR_LOW_LEVEL);
    esp_sleep_enable_gpio_wakeup();
    if (sleepDurationMin > 0) {
        esp_sleep_enable_timer_wakeup(sleepDurationMin * 60ULL * 1000000ULL);
    }
    if (sleepMode == 0) {
        display.sleep();
        delay(100);
        esp_deep_sleep_start();
    } else {
        esp_light_sleep_start();
    }
    Serial.println("Wake");
    preparing_to_sleep = false;
    sleepPending = false;
    lastActivityTime = millis();
    showWakeScreen();
    WiFi.mode(WIFI_STA);
    WiFi.begin(wifiSSID, wifiPassword);
    int attempts = 0;
    while (WiFi.status() != WL_CONNECTED && attempts < 20) {
        delay(500);
        attempts++;
    }
    syncTime();
    refreshDisplay();
}

void showWakeScreen() {
    uint16_t bg = darkMode ? TFT_BLACK : TFT_WHITE;
    uint16_t fg = darkMode ? TFT_WHITE : TFT_BLACK;
    display.setRotation(0);
    display.fillScreen(bg);
    display.setTextColor(fg, bg);
    display.setTextSize(4);
    String line1 = "Waking up...";
    int w = display.textWidth(line1);
    display.setCursor((display.width() - w) / 2, display.height() / 2 - 40);
    display.print(line1);
    display.update();
}

String htmlEscape(const String& s) {
    String result = s;
    result.replace("&", "&amp;");
    result.replace("<", "&lt;");
    result.replace(">", "&gt;");
    result.replace("\"", "&quot;");
    return result;
}

void handleRoot() {
    if (currentMode == MODE_TODO) handleTodo();
    else handleCalendar();
}

void handleTodo() {
    String h = "<!DOCTYPE html><html><head><meta charset='utf-8'>";
    h += "<meta name='viewport' content='width=device-width,initial-scale=1'>";
    h += "<title>XIAO To-Do</title>";
    h += "<style>";
    h += "body{font-family:sans-serif;padding:20px;background:#f4f4f4;color:#333;max-width:480px;margin:auto;}";
    h += ".card{background:white;padding:20px;border-radius:12px;box-shadow:0 4px 12px rgba(0,0,0,0.1);margin-bottom:15px;}";
    h += "input, .btn, select{width:100%;padding:12px;margin:8px 0;border:1px solid #ccc;border-radius:6px;box-sizing:border-box;font-size:16px;}";
    h += ".btn{color:white;border:none;cursor:pointer;background:#2196F3;display:block;text-align:center;text-decoration:none;font-weight:bold;}";
    h += ".btn-orange{background:#FF9800;} .btn-green{background:#4CAF50;} .btn-secondary{background:#757575;}";
    h += ".info{background:#e3f2fd;padding:12px;border-radius:8px;border-left:5px solid #2196F3;font-size:14px;margin-bottom:15px;line-height:1.4;}";
    h += ".todo-item{background:#fff;padding:12px;margin:10px 0;border-radius:8px;border:1px solid #eee;display:flex;flex-direction:column;position:relative;}";
    h += ".todo-item.completed{background:#f9f9f9;border-color:#ddd;opacity:0.8;}";
    h += ".todo-item.completed .todo-title{text-decoration:line-through;color:#888;}";
    h += ".todo-header{display:flex;align-items:center;margin-bottom:8px;}";
    h += ".todo-title{flex-grow:1;font-weight:bold;margin-left:10px;}";
    h += ".todo-meta{font-size:12px;color:#666;margin-left:34px;}";
    h += ".todo-actions{display:flex;justify-content:flex-end;align-items:center;gap:8px;margin-top:10px;border-top:1px solid #eee;padding-top:10px;}";
    h += ".action-btn{padding:8px 12px;border-radius:6px;border:1px solid #ddd;background:#fff;cursor:pointer;font-size:13px;text-decoration:none;color:#333;}";
    h += ".btn-del{background:#f44336 !important;color:white !important;border:none !important;}";
    h += ".progress-container{background:#eee;border-radius:10px;height:10px;margin:15px 0;overflow:hidden;}";
    h += ".progress-bar{background:#4CAF50;height:100%;transition:width 0.3s;}";
    h += "</style>";
    
    h += "<script>";
    h += "function editTask(idx, title, date, time) {";
    h += " document.getElementById('form-title').innerText = 'Edit Task #' + (idx+1);";
    h += " document.getElementById('todo-idx').value = idx;";
    h += " document.getElementById('todo-title').value = title;";
    h += " document.getElementById('todo-date').value = date;";
    h += " document.getElementById('todo-time').value = time;";
    h += " document.getElementById('todo-form').action = '/update';";
    h += " document.getElementById('todo-submit').value = 'Update Task';";
    h += " document.getElementById('cancel-edit').style.display = 'block';";
    h += " window.scrollTo(0, document.body.scrollHeight);";
    h += "}";
    h += "function cancelEdit() {";
    h += " document.getElementById('form-title').innerText = 'Add New Task';";
    h += " document.getElementById('todo-idx').value = '';";
    h += " document.getElementById('todo-title').value = '';";
    h += " document.getElementById('todo-date').value = '';";
    h += " document.getElementById('todo-time').value = '';";
    h += " document.getElementById('todo-form').action = '/add';";
    h += " document.getElementById('todo-submit').value = 'Add To-Do';";
    h += " document.getElementById('cancel-edit').style.display = 'none';";
    h += "}";
    h += "</script></head><body><div class='card'>";
    
    h += "<h2>XIAO To-Do Control</h2>";
    h += "<a href='/setMode?mode=1' class='btn btn-orange'>Switch Display to Calendar</a>";
    h += "<hr>";

    int completedCount = 0;
    for (int i = 0; i < todoCount; i++) if (todos[i].completed) completedCount++;
    int progress = (todoCount > 0) ? (completedCount * 100 / todoCount) : 0;
    
    h += "<div class='info'><strong>WiFi:</strong> " + htmlEscape(String(wifiSSID)) + " (" + WiFi.localIP().toString() + ")<br>";
    h += "<strong>Battery:</strong> " + String(batt) + "% | <strong>Mode:</strong> To-Do</div>";
    
    h += "<h3>Progress (" + String(completedCount) + "/" + String(todoCount) + ")</h3>";
    h += "<div class='progress-container'><div class='progress-bar' style='width:" + String(progress) + "%'></div></div>";
    
    for (int i = 0; i < todoCount; i++) {
        h += "<div class='todo-item " + String(todos[i].completed ? "completed" : "") + "'>";
        h += "<div class='todo-header'>";
        h += "<a href='/toggle?id=" + String(i) + "' style='text-decoration:none;font-size:24px;'>" + String(todos[i].completed ? "&#9745;" : "&#9744;") + "</a>";
        h += "<span class='todo-title' onclick='editTask(" + String(i) + ",\"" + htmlEscape(todos[i].title) + "\",\"" + String(todos[i].date) + "\",\"" + String(todos[i].time) + "\")' style='cursor:pointer;'>" + htmlEscape(String(todos[i].title)) + "</span>";
        h += "</div>";
        
        if (strlen(todos[i].date) > 0) {
            h += "<div class='todo-meta'>Deadline: " + htmlEscape(String(todos[i].date));
            if (strlen(todos[i].time) > 0) h += " " + htmlEscape(String(todos[i].time));
            h += "</div>";
        }
        
        h += "<div class='todo-actions'>";
        h += "<button class='action-btn' onclick='editTask(" + String(i) + ",\"" + htmlEscape(todos[i].title) + "\",\"" + String(todos[i].date) + "\",\"" + String(todos[i].time) + "\")'>Edit</button>";
        h += "<form action='/delete' method='POST' style='margin:0;'><input type='hidden' name='id' value='" + String(i) + "'><button type='submit' class='action-btn btn-del'>Delete</button></form>";
        h += "</div></div>";
    }
    
    h += "<hr><h3 id='form-title'>Add New Task</h3>";
    h += "<form id='todo-form' action='/add' method='POST'>";
    h += "<input type='hidden' id='todo-idx' name='index' value=''>";
    h += "<input id='todo-title' name='title' placeholder='What needs to be done?' required maxlength='48'>";
    h += "<label>Date:</label><input id='todo-date' name='date' type='date'>";
    h += "<label>Time:</label><input id='todo-time' name='time' type='time'>";
    h += "<input type='submit' id='todo-submit' value='Add To-Do' class='btn btn-green'>";
    h += "<button type='button' id='cancel-edit' class='btn btn-secondary' style='display:none;margin-top:10px;' onclick='cancelEdit()'>Cancel Edit</button>";
    h += "</form>";
    
    h += "<hr><h3>Export & Tools</h3>";
    h += "<div style='display:flex;gap:10px;'><a href='/download.ics' class='btn' style='background:#FF9800;flex:1;font-size:12px;'>Calendar (ICS)</a>";
    h += "<a href='/download.txt' class='btn' style='background:#2196F3;flex:1;font-size:12px;'>Text (TXT)</a></div>";
    h += "<a href='/settings' class='btn btn-secondary' style='background:#757575;margin-top:10px;'>Settings</a>";
    
    h += "</div></body></html>";
    server.send(200, "text/html", h);
}

void handleCalendar() {
    String h = "<!DOCTYPE html><html><head><meta charset='utf-8'>";
    h += "<meta name='viewport' content='width=device-width,initial-scale=1'>";
    h += "<title>XIAO Calendar</title>";
    h += "<style>";
    h += "body{font-family:sans-serif;padding:20px;background:#f4f4f4;color:#333;max-width:480px;margin:auto;}";
    h += ".card{background:white;padding:20px;border-radius:12px;box-shadow:0 4px 12px rgba(0,0,0,0.1);margin-bottom:15px;}";
    h += ".btn{color:white;border:none;cursor:pointer;background:#2196F3;display:block;text-align:center;text-decoration:none;font-weight:bold;padding:12px;border-radius:6px;}";
    h += ".btn-green{background:#4CAF50;} .btn-secondary{background:#757575;}";
    h += ".info{background:#e3f2fd;padding:12px;border-radius:8px;border-left:5px solid #2196F3;font-size:14px;margin-bottom:15px;line-height:1.4;}";
    h += "</style></head><body><div class='card'>";
    h += "<h2>XIAO Calendar Control</h2>";
    h += "<a href='/setMode?mode=0' class='btn btn-green'>Switch Display to To-Do</a>";
    h += "<hr>";
    
    h += "<div class='info'><strong>WiFi:</strong> " + htmlEscape(String(wifiSSID)) + " (" + WiFi.localIP().toString() + ")<br>";
    h += "<strong>Battery:</strong> " + String(batt) + "% | <strong>Mode:</strong> Calendar<br>";
    h += "<strong>MQTT Broker:</strong> " + htmlEscape(String(mqttBroker)) + "</div>";
    
    h += "<p>The ePaper display is currently showing the monthly calendar view with upcoming events.</p>";
    
    h += "<hr><a href='/settings' class='btn btn-secondary' style='background:#757575;margin-top:10px;'>Settings</a>";
    h += "</div></body></html>";
    server.send(200, "text/html", h);
}

void handleGetTodos() {
    String result = "[";
    for (int i = 0; i < todoCount; i++) {
        if (i > 0) result += ",";
        result += "{\"title\":\"" + htmlEscape(String(todos[i].title)) + "\",";
        result += "\"date\":\"" + String(todos[i].date) + "\",";
        result += "\"time\":\"" + String(todos[i].time) + "\",";
        result += "\"completed\":" + String(todos[i].completed ? "true" : "false") + "}";
    }
    result += "]";
    server.send(200, "application/json", result);
}

void handleToggleTodo() {
    if (server.hasArg("id")) {
        int id = server.arg("id").toInt();
        if (id >= 0 && id < todoCount) {
            todos[id].completed = !todos[id].completed;
            saveTodos();
        }
    }
    server.send(200, "text/plain", "OK");
    refreshDisplay();
}

void handleAddTodo() {
    if (server.hasArg("title") && todoCount < MAX_TODOS) {
        strncpy(todos[todoCount].title, server.arg("title").c_str(), sizeof(todos[todoCount].title) - 1);
        todos[todoCount].title[sizeof(todos[todoCount].title)-1] = '\0';
        if (server.hasArg("date")) strncpy(todos[todoCount].date, server.arg("date").c_str(), sizeof(todos[todoCount].date) - 1);
        if (server.hasArg("time")) strncpy(todos[todoCount].time, server.arg("time").c_str(), sizeof(todos[todoCount].time) - 1);
        todos[todoCount].completed = false;
        todoCount++;
        saveTodos();
        refreshDisplay();
    }
    server.sendHeader("Location", "/");
    server.send(303);
}

void handleUpdateTodo() {
    if (server.hasArg("index") && server.hasArg("title")) {
        int idx = server.arg("index").toInt();
        if (idx >= 0 && idx < todoCount) {
            strncpy(todos[idx].title, server.arg("title").c_str(), sizeof(todos[idx].title) - 1);
            todos[idx].title[sizeof(todos[idx].title)-1] = '\0';
            if (server.hasArg("date")) strncpy(todos[idx].date, server.arg("date").c_str(), sizeof(todos[idx].date) - 1);
            if (server.hasArg("time")) strncpy(todos[idx].time, server.arg("time").c_str(), sizeof(todos[idx].time) - 1);
            saveTodos();
            refreshDisplay();
        }
    }
    server.sendHeader("Location", "/");
    server.send(303);
}

void handleDeleteTodo() {
    if (server.hasArg("id")) {
        int id = server.arg("id").toInt();
        if (id >= 0 && id < todoCount) {
            for (int i = id; i < todoCount - 1; i++) todos[i] = todos[i + 1];
            todoCount--;
            saveTodos();
            refreshDisplay();
        }
    }
    server.sendHeader("Location", "/");
    server.send(303);
}

void handlePortalSave() {
    if (server.hasArg("darkMode")) darkMode = server.arg("darkMode").toInt() == 1;
    saveConfig();
    server.send(200, "text/html", "<html><body><h1>Saved!</h1><p><a href='/'>Back</a></p></body></html>");
    refreshDisplay();
}

void handleSettingsRoot() {
    String h = "<!DOCTYPE html><html><head><meta charset='utf-8'><meta name='viewport' content='width=device-width,initial-scale=1'><title>Settings</title>";
    h += "<style>body{font-family:sans-serif;padding:20px;background:#f4f4f4;color:#333;max-width:480px;margin:auto;}.card{background:white;padding:20px;border-radius:12px;box-shadow:0 2px 8px rgba(0,0,0,0.1);}input,select{width:100%;padding:12px;margin:8px 0;border:1px solid #ccc;border-radius:6px;box-sizing:border-box;font-size:16px;}.btn{background:#2196F3;color:white;border:none;padding:12px;border-radius:6px;cursor:pointer;width:100%;}.link-btn{background:#4CAF50;padding:10px;border-radius:6px;color:white;text-decoration:none;display:inline-block;margin-bottom:15px;}</style></head><body><div class='card'>";
    h += "<h2>Settings</h2><a href='/' class='link-btn'>&larr; Back</a>";
    h += "<form action='/settings/save' method='POST'>";
    h += "<label>WiFi SSID:</label><input name='ssid' value='" + htmlEscape(String(wifiSSID)) + "' maxlength='31'>";
    h += "<label>WiFi Password:</label><input type='password' name='pass' value='" + htmlEscape(String(wifiPassword)) + "' maxlength='31'>";
    h += "<label>MQTT Broker:</label><input name='mqtt' value='" + htmlEscape(String(mqttBroker)) + "' maxlength='63'>";
    h += "<label>MQTT Port:</label><input name='port' type='number' value='" + String(mqttPort) + "'>";
    h += "<label>MQTT Topic:</label><input name='topic' value='" + htmlEscape(String(mqttTopic)) + "' maxlength='63'>";
    
    String tzOptions = "";
    for (int tz = -12; tz <= 14; tz++) {
        String tzLabel = "UTC" + String(tz >= 0 ? "+" : "") + String(tz);
        tzOptions += "<option value='" + String(tz) + "' " + String(timezoneOffsetHours == tz ? "selected" : "") + ">" + tzLabel + "</option>";
    }
    h += "<label>NTP Server:</label><input name='ntp' value='" + htmlEscape(String(ntpServer)) + "' maxlength='63'>";
    h += "<label>Timezone:</label><select name='tz'>" + tzOptions + "</select>";
    
    h += "<label>Sleep Mode:</label><select name='sleepMode'><option value='1' " + String(sleepMode == 1 ? "selected" : "") + ">Light</option><option value='0' " + String(sleepMode == 0 ? "selected" : "") + ">Deep</option></select>";
    h += "<label>Sleep Duration (min, 0=never):</label><input name='sleepDur' type='number' value='" + String(sleepDurationMin) + "' min='0'>";
    h += "<input type='submit' value='Save' class='btn'></form>";
    
    h += "<form action='/settings/save' method='POST' style='margin-top:15px;'><input type='hidden' name='darkMode' value='" + String(darkMode ? "0" : "1") + "'><input type='submit' value='Toggle " + String(darkMode ? "Light" : "Dark") + " Mode' class='btn' style='background:#757575;'></form></div></body></html>";
    server.send(200, "text/html", h);
}

void handleSettingsSave() {
    if (server.hasArg("ssid")) strncpy(wifiSSID, server.arg("ssid").c_str(), 31);
    if (server.hasArg("pass")) strncpy(wifiPassword, server.arg("pass").c_str(), 31);
    if (server.hasArg("mqtt")) strncpy(mqttBroker, server.arg("mqtt").c_str(), 63);
    if (server.hasArg("port")) mqttPort = server.arg("port").toInt();
    if (server.hasArg("topic")) strncpy(mqttTopic, server.arg("topic").c_str(), 63);
    if (server.hasArg("ntp")) strncpy(ntpServer, server.arg("ntp").c_str(), 63);
    if (server.hasArg("tz")) timezoneOffsetHours = server.arg("tz").toInt();
    if (server.hasArg("sleepDur")) sleepDurationMin = server.arg("sleepDur").toInt();
    if (server.hasArg("sleepMode")) sleepMode = server.arg("sleepMode").toInt();
    if (server.hasArg("darkMode")) {
        bool newDarkMode = server.arg("darkMode").toInt() == 1;
        if (newDarkMode != darkMode) {
            darkMode = newDarkMode;
            refreshDisplay();
        }
    }
    saveConfig();
    server.send(200, "text/html", "<html><body><h1>Saved!</h1><p><a href='/settings'>Back</a></p></body></html>");
}

void handleDownloadICS() {
    String ics = "BEGIN:VCALENDAR\nVERSION:2.0\nPRODID:-XIAO To-Do\n";
    for (int i = 0; i < todoCount; i++) {
        if (strlen(todos[i].date) >= 10) {
            String ds = todos[i].date;
            ds.replace("-", "");
            ics += "BEGIN:VEVENT\nSUMMARY:" + String(todos[i].title) + "\nDTSTART:" + ds + "T" + String(todos[i].time) + "00\nEND:VEVENT\n";
        }
    }
    ics += "END:VCALENDAR\n";
    server.send(200, "text/calendar", ics);
}

void handleDownloadTXT() {
    String txt = "XIAO To-Do Export\n================\n\n";
    for (int i = 0; i < todoCount; i++) {
        txt += String(i + 1) + ". " + String(todos[i].title);
        if (strlen(todos[i].date) >= 10) {
            txt += " [" + String(todos[i].date);
            if (strlen(todos[i].time) > 0) txt += " " + String(todos[i].time);
            txt += "]";
        }
        if (todos[i].completed) txt += " [DONE]";
        txt += "\n";
        }
        server.send(200, "text/plain", txt);
        }

        void handleSetMode() {
        if (server.hasArg("mode")) {
        currentMode = server.arg("mode").toInt();
        preferences.begin("xiao-todo", false);
        preferences.putInt("mode", currentMode);
        preferences.end();
        Serial.printf("Mode set via Web: %d\n", currentMode);
        if (currentMode == MODE_CALENDAR) {
            requestCalendar();
        }
        refreshDisplay();
        }
        server.sendHeader("Location", "/");
        server.send(303);
        }