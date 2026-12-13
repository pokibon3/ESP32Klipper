#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <M5Unified.h>
#include <WiFi.h>

#include "secrets.h"

namespace {

// Pochitron2: ESP32Klipper on the AtomS3R, its own access point kept
// open (PLOTTER_AP_NAME, PLOTTER_AP_KEEP_OPEN); Moonraker on port 80
constexpr char kWifiSsid[] = "pochitron2";
constexpr char kMoonrakerBase[] = "http://192.168.4.1";
constexpr char kTitle[] = "Pochitron2 Remote";
constexpr char kDefaultFilename[] = "card_opt.gcode";
constexpr uint32_t kWifiTimeoutMs = 15000;
constexpr uint32_t kRequestTimeoutMs = 3500;
constexpr uint32_t kPollIntervalMs = 250;
constexpr uint32_t kReconnectIntervalMs = 5000;
constexpr uint32_t kErrorDisplayMs = 2500;
constexpr uint32_t kPrintLongPressMs = 1200;
constexpr uint32_t kCancelLongPressMs = 2000;

enum class ScreenMode {
    Connecting,
    Status,
    Error,
    StartingPrint,
    SendingCommand,
};

struct PrinterStatus {
    String state = "unknown";
    String filename = "-";
    float progress = 0.0F;
    float x = 0.0F;
    float y = 0.0F;
    float speed = 0.0F;
    bool valid = false;
};

PrinterStatus printer;
M5Canvas ui(&M5.Display);
ScreenMode screenMode = ScreenMode::Connecting;
String errorMessage;
uint32_t lastPollAt = 0;
uint32_t lastReconnectAt = 0;
uint32_t errorShownAt = 0;
uint32_t printButtonPressedAt = 0;
bool printButtonWasPressed = false;
bool printLongPressTriggered = false;
uint32_t controlButtonPressedAt = 0;
bool controlButtonWasPressed = false;
bool controlLongPressTriggered = false;
String moonrakerBase;

bool resolveMoonraker(String &message) {
    // The board's access point always has this address
    moonrakerBase = kMoonrakerBase;
    return true;
}

uint16_t stateColor(const String &state) {
    if (state == "printing") return TFT_GREEN;
    if (state == "paused") return TFT_ORANGE;
    if (state == "complete") return TFT_CYAN;
    if (state == "error" || state == "cancelled") return TFT_RED;
    return TFT_LIGHTGREY;
}

String compactFilename(const String &filename) {
    constexpr size_t kMaxChars = 19;
    if (filename.length() <= kMaxChars) return filename;
    return "..." + filename.substring(filename.length() - (kMaxChars - 3));
}

void drawHeader(const char *title, uint16_t color) {
    ui.fillScreen(TFT_BLACK);
    ui.fillRect(0, 0, ui.width(), 23, TFT_NAVY);
    ui.drawFastHLine(0, 22, ui.width(), color);
    ui.setTextColor(TFT_WHITE, TFT_NAVY);
    ui.setTextDatum(middle_center);
    ui.setTextSize(1);
    ui.setTextFont(2);  // 16 px, proportional: fits left of the battery
    ui.drawString(title, 98, 12);
    ui.setTextFont(1);

    const int32_t batteryLevel = M5.Power.getBatteryLevel();
    uint16_t batteryColor = TFT_GREEN;
    if (batteryLevel >= 0 && batteryLevel <= 20) {
        batteryColor = TFT_RED;
    } else if (batteryLevel >= 0 && batteryLevel <= 50) {
        batteryColor = TFT_YELLOW;
    }
    constexpr int batteryX = 199;
    constexpr int batteryY = 4;
    constexpr int batteryW = 36;
    constexpr int batteryH = 14;
    ui.drawRoundRect(batteryX, batteryY, batteryW, batteryH, 2, batteryColor);
    ui.fillRect(batteryX + batteryW, batteryY + 4, 3, 6, batteryColor);
    ui.setTextDatum(middle_center);
    ui.setTextSize(1);
    ui.setTextColor(batteryColor, TFT_NAVY);
    ui.drawString(batteryLevel >= 0 ? String(batteryLevel) + "%" : "--%",
                  batteryX + batteryW / 2, batteryY + batteryH / 2);

    ui.setTextSize(1);
    ui.setTextDatum(top_left);
}

void drawConnecting() {
    drawHeader(kTitle, TFT_YELLOW);
    ui.setTextColor(TFT_WHITE, TFT_BLACK);
    ui.setTextSize(2);
    ui.drawString("CONNECTING", 10, 38);
    ui.setTextSize(1);
    ui.setTextColor(TFT_CYAN, TFT_BLACK);
    ui.drawString(kWifiSsid, 11, 70);
    ui.fillRoundRect(11, 94, 218, 18, 4, TFT_DARKGREY);
    ui.setTextColor(TFT_WHITE, TFT_DARKGREY);
    ui.setTextDatum(middle_center);
    ui.drawString("Wi-Fi / Moonraker", 120, 103);
    ui.setTextDatum(top_left);
    ui.pushSprite(0, 0);
}

void drawError(const String &message) {
    errorShownAt = millis();
    drawHeader(kTitle, TFT_RED);
    ui.fillRoundRect(8, 32, 224, 31, 5, TFT_MAROON);
    ui.setTextColor(TFT_WHITE, TFT_BLACK);
    ui.setTextDatum(middle_center);
    ui.setTextSize(2);
    ui.setTextColor(TFT_WHITE, TFT_MAROON);
    ui.drawString("CONNECTION ERROR", 120, 47);
    ui.setTextSize(1);
    ui.setTextColor(TFT_WHITE, TFT_BLACK);
    ui.drawString(message, 120, 78);
    ui.fillRoundRect(54, 98, 132, 22, 5, TFT_RED);
    ui.setTextColor(TFT_WHITE, TFT_RED);
    ui.drawString("B: RETRY", 120, 109);
    ui.setTextDatum(top_left);
    ui.pushSprite(0, 0);
}

void drawProgressBar(float progress) {
    progress = constrain(progress, 0.0F, 1.0F);
    constexpr int x = 7;
    constexpr int y = 68;
    constexpr int h = 25;
    const int w = ui.width() - 14;
    ui.fillRoundRect(x, y, w, h, 5, TFT_DARKGREY);
    ui.fillRoundRect(x + 2, y + 2, w - 4, h - 4, 3, TFT_BLACK);
    const int fillWidth = static_cast<int>((w - 4) * progress);
    if (fillWidth > 0) {
        ui.fillRoundRect(x + 2, y + 2, fillWidth, h - 4, 3, TFT_GREEN);
    }
    ui.setTextDatum(middle_center);
    ui.setTextSize(2);
    ui.setTextColor(TFT_WHITE);
    ui.drawString(String(progress * 100.0F, 1) + "%", ui.width() / 2, y + h / 2);
    ui.setTextSize(1);
    ui.setTextDatum(top_left);
}

void drawStatus() {
    const uint16_t color = stateColor(printer.state);
    drawHeader(kTitle, color);

    ui.setTextSize(2);
    ui.setTextColor(color, TFT_BLACK);
    ui.drawString(printer.state, 7, 28);

    ui.fillRoundRect(162, 27, 71, 20, 5, TFT_DARKGREEN);
    ui.setTextDatum(middle_center);
    ui.setTextSize(1);
    ui.setTextColor(TFT_WHITE, TFT_DARKGREEN);
    ui.drawString("WIFI " + String(WiFi.RSSI()), 197, 37);
    ui.setTextDatum(top_left);

    ui.setTextColor(TFT_WHITE, TFT_BLACK);
    ui.setTextSize(2);
    ui.drawString(compactFilename(printer.filename), 7, 48);
    ui.setTextSize(1);
    drawProgressBar(printer.progress);

    constexpr int cardY = 98;
    constexpr int cardH = 34;
    ui.fillRoundRect(4, cardY, 66, cardH, 5, TFT_DARKGREY);
    ui.fillRoundRect(73, cardY, 66, cardH, 5, TFT_DARKGREY);
    ui.fillRoundRect(142, cardY, 94, cardH, 5, TFT_DARKGREY);

    ui.setTextColor(TFT_CYAN, TFT_DARKGREY);
    ui.drawString("X", 9, cardY + 3);
    ui.drawString("Y", 78, cardY + 3);
    ui.drawString("SPEED", 147, cardY + 3);
    ui.setTextColor(TFT_WHITE, TFT_DARKGREY);
    ui.setTextSize(2);
    ui.drawString(String(printer.x, 1), 9, cardY + 14);
    ui.drawString(String(printer.y, 1), 78, cardY + 14);
    ui.drawString(String(printer.speed, 1), 147, cardY + 14);
    ui.setTextSize(1);
    ui.setTextColor(TFT_LIGHTGREY, TFT_DARKGREY);
    ui.drawString("mm/s", 207, cardY + 21);
    ui.pushSprite(0, 0);
}

void drawHoldProgress(uint32_t heldMs) {
    const float ratio = constrain(static_cast<float>(heldMs) / kPrintLongPressMs, 0.0F, 1.0F);
    const int w = ui.width() - 8;
    ui.fillRect(4, 130, w, 5, TFT_DARKGREY);
    ui.fillRect(4, 130, static_cast<int>(w * ratio), 5, TFT_ORANGE);
    ui.pushSprite(0, 0);
}

void drawCancelHoldProgress(uint32_t heldMs) {
    const float ratio = constrain(static_cast<float>(heldMs) / kCancelLongPressMs, 0.0F, 1.0F);
    constexpr int x = 4;
    constexpr int y = 116;
    const int w = ui.width() - 8;
    ui.fillRoundRect(x, y, w, 16, 4, TFT_DARKGREY);
    ui.fillRoundRect(x, y, static_cast<int>(w * ratio), 16, 4, TFT_RED);
    ui.setTextDatum(middle_center);
    ui.setTextSize(1);
    ui.setTextColor(TFT_WHITE);
    ui.drawString("HOLD B TO CANCEL", ui.width() / 2, y + 8);
    ui.setTextDatum(top_left);
    ui.pushSprite(0, 0);
}

void drawStartingPrint() {
    drawHeader(kTitle, TFT_ORANGE);
    ui.setTextDatum(middle_center);
    ui.fillRoundRect(18, 37, 204, 38, 6, TFT_ORANGE);
    ui.setTextSize(2);
    ui.setTextColor(TFT_BLACK, TFT_ORANGE);
    ui.drawString("STARTING PRINT", 120, 56);
    ui.setTextSize(1);
    ui.setTextColor(TFT_WHITE, TFT_BLACK);
    ui.drawString(kDefaultFilename, 120, 91);
    ui.drawString("Sending request...", 120, 111);
    ui.setTextDatum(top_left);
    ui.pushSprite(0, 0);
}

void drawSendingCommand(const char *label, uint16_t color) {
    drawHeader(kTitle, color);
    ui.setTextDatum(middle_center);
    ui.fillRoundRect(18, 42, 204, 42, 6, color);
    ui.setTextSize(2);
    ui.setTextColor(color == TFT_YELLOW ? TFT_BLACK : TFT_WHITE, color);
    ui.drawString(label, 120, 63);
    ui.setTextSize(1);
    ui.setTextColor(TFT_WHITE, TFT_BLACK);
    ui.drawString("Sending request...", 120, 105);
    ui.setTextDatum(top_left);
    ui.pushSprite(0, 0);
}

bool getJson(const String &path, JsonDocument &document, String &message) {
    HTTPClient http;
    http.setConnectTimeout(kRequestTimeoutMs);
    http.setTimeout(kRequestTimeoutMs);
    if (!http.begin(moonrakerBase + path)) {
        message = "HTTP setup failed";
        return false;
    }

    const int status = http.GET();
    if (status != HTTP_CODE_OK) {
        message = status > 0 ? "Moonraker HTTP " + String(status) : "Moonraker offline";
        http.end();
        return false;
    }

    const DeserializationError jsonError = deserializeJson(document, http.getStream());
    http.end();
    if (jsonError) {
        message = "Invalid response";
        return false;
    }
    return true;
}

bool updatePrinterStatus(String &message) {
    JsonDocument document;
    const String path =
        "/printer/objects/query?print_stats&virtual_sdcard&motion_report";
    if (!getJson(path, document, message)) return false;

    JsonObject status = document["result"]["status"];
    if (status.isNull()) {
        message = "Status missing";
        return false;
    }

    printer.state = status["print_stats"]["state"] | "unknown";
    printer.filename = status["print_stats"]["filename"] | "-";
    printer.progress = status["virtual_sdcard"]["progress"] | 0.0F;
    if (printer.state != "printing" && printer.state != "paused") {
        printer.progress = 0.0F;
    }

    JsonArray position = status["motion_report"]["live_position"];
    if (position.size() >= 2) {
        printer.x = position[0] | 0.0F;
        printer.y = position[1] | 0.0F;
    }
    printer.speed = status["motion_report"]["live_velocity"] | 0.0F;
    printer.valid = true;
    return true;
}

bool startDefaultPrint(String &message) {
    if (printer.state == "printing" || printer.state == "paused") {
        message = "Printer is busy";
        return false;
    }

    HTTPClient http;
    http.setConnectTimeout(kRequestTimeoutMs);
    http.setTimeout(kRequestTimeoutMs);
    const String url = moonrakerBase +
        "/printer/print/start?filename=" + kDefaultFilename;
    if (!http.begin(url)) {
        message = "HTTP setup failed";
        return false;
    }

    http.addHeader("Content-Type", "application/json");
    const int status = http.POST("");
    const String response = http.getString();
    http.end();

    if (status < 200 || status >= 300) {
        message = status > 0 ? "Start failed HTTP " + String(status) : "Moonraker offline";
        if (response.indexOf("not found") >= 0) message = "File not found";
        return false;
    }
    return true;
}

bool postPrintCommand(const char *command, String &message) {
    HTTPClient http;
    http.setConnectTimeout(kRequestTimeoutMs);
    http.setTimeout(kRequestTimeoutMs);
    const String url = moonrakerBase + "/printer/print/" + command;
    if (!http.begin(url)) {
        message = "HTTP setup failed";
        return false;
    }

    http.addHeader("Content-Type", "application/json");
    const int status = http.POST("");
    http.end();
    if (status < 200 || status >= 300) {
        message = status > 0 ? String(command) + " failed " + String(status)
                             : "Moonraker offline";
        return false;
    }
    return true;
}

void connectWifi() {
    screenMode = ScreenMode::Connecting;
    drawConnecting();
    // Start over from WiFi off: after the access point went away (the
    // board restarted), a begin() on top of a half-done try (or the
    // library's own reconnect) can leave the station stuck "connecting".
    // This loop does the reconnecting itself.
    WiFi.persistent(false);
    WiFi.setAutoReconnect(false);
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    delay(100);
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);
    WiFi.begin(kWifiSsid, WIFI_PASSWORD);

    const uint32_t startedAt = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - startedAt < kWifiTimeoutMs) {
        M5.update();
        delay(50);
    }

    if (WiFi.status() != WL_CONNECTED) {
        // Why: is the access point there, on which channel, how strong
        Serial.printf("wifi: %s not joined (status %d)\n", kWifiSsid,
                      (int)WiFi.status());
        const int n = WiFi.scanNetworks();
        for (int i = 0; i < n; i++) {
            Serial.printf("  %-32s ch %2d %4d dBm\n", WiFi.SSID(i).c_str(),
                          WiFi.channel(i), WiFi.RSSI(i));
        }
        WiFi.scanDelete();
        screenMode = ScreenMode::Error;
        errorMessage = "Wi-Fi unavailable";
        drawError(errorMessage);
        return;
    }

    Serial.printf("wifi: joined %s, %s\n", kWifiSsid,
                  WiFi.localIP().toString().c_str());
    moonrakerBase = "";
    String message;
    if (!resolveMoonraker(message)) {
        screenMode = ScreenMode::Error;
        errorMessage = message;
        drawError(errorMessage);
        return;
    }

    if (!updatePrinterStatus(message)) {
        screenMode = ScreenMode::Error;
        errorMessage = message;
        Serial.printf("moonraker: %s\n", message.c_str());
        drawError(errorMessage);
        return;
    }

    screenMode = ScreenMode::Status;
    drawStatus();
}

void handlePrintButton() {
    const bool pressed = M5.BtnA.isPressed();
    if (screenMode != ScreenMode::Status) {
        printButtonWasPressed = pressed;
        return;
    }
    if (pressed && !printButtonWasPressed) {
        printButtonPressedAt = millis();
        printLongPressTriggered = false;
    }

    if (pressed && !printLongPressTriggered) {
        const uint32_t heldMs = millis() - printButtonPressedAt;
        if (screenMode == ScreenMode::Status) drawHoldProgress(heldMs);
        if (heldMs >= kPrintLongPressMs) {
            printLongPressTriggered = true;
            screenMode = ScreenMode::StartingPrint;
            drawStartingPrint();

            String message;
            if (startDefaultPrint(message)) {
                delay(500);
                updatePrinterStatus(message);
                screenMode = ScreenMode::Status;
                drawStatus();
            } else {
                screenMode = ScreenMode::Error;
                errorMessage = message;
                drawError(errorMessage);
            }
        }
    }

    if (!pressed && printButtonWasPressed && screenMode == ScreenMode::Status) {
        drawStatus();
    }
    printButtonWasPressed = pressed;
}

void reconnect() {
    WiFi.disconnect();
    connectWifi();
    lastReconnectAt = millis();
}

void finishPrintCommand(const char *command, const char *label, uint16_t color) {
    screenMode = ScreenMode::SendingCommand;
    drawSendingCommand(label, color);

    String message;
    if (postPrintCommand(command, message)) {
        delay(250);
        if (updatePrinterStatus(message)) {
            screenMode = ScreenMode::Status;
            drawStatus();
            return;
        }
    }
    screenMode = ScreenMode::Error;
    errorMessage = message;
    drawError(errorMessage);
}

void handleControlButton() {
    const bool pressed = M5.BtnB.isPressed();
    if (pressed && !controlButtonWasPressed) {
        controlButtonPressedAt = millis();
        controlLongPressTriggered = false;
    }

    const bool cancellable = screenMode == ScreenMode::Status &&
        (printer.state == "printing" || printer.state == "paused");
    if (pressed && !controlLongPressTriggered && cancellable) {
        const uint32_t heldMs = millis() - controlButtonPressedAt;
        drawCancelHoldProgress(heldMs);
        if (heldMs >= kCancelLongPressMs) {
            controlLongPressTriggered = true;
            finishPrintCommand("cancel", "CANCELLING", TFT_RED);
        }
    }

    if (!pressed && controlButtonWasPressed && !controlLongPressTriggered) {
        if (screenMode == ScreenMode::Status && printer.state == "printing") {
            finishPrintCommand("pause", "PAUSING", TFT_YELLOW);
        } else if (screenMode == ScreenMode::Status && printer.state == "paused") {
            finishPrintCommand("resume", "RESUMING", TFT_GREEN);
        } else {
            reconnect();
        }
    }
    controlButtonWasPressed = pressed;
}

}  // namespace

void setup() {
    auto config = M5.config();
    M5.begin(config);
    M5.Display.setRotation(1);
    M5.Display.setBrightness(128);
    ui.setColorDepth(16);
    ui.createSprite(M5.Display.width(), M5.Display.height());
    ui.setTextFont(1);
    ui.setTextSize(1);
    Serial.begin(115200);
    connectWifi();
}

void loop() {
    M5.update();
    handlePrintButton();
    handleControlButton();

    if (WiFi.status() != WL_CONNECTED) {
        moonrakerBase = "";
        if (screenMode != ScreenMode::Error || errorMessage != "Wi-Fi disconnected") {
            Serial.printf("wifi: disconnected (status %d)\n", (int)WiFi.status());
            screenMode = ScreenMode::Error;
            errorMessage = "Wi-Fi disconnected";
            drawError(errorMessage);
        }
        if (millis() - lastReconnectAt >= kReconnectIntervalMs) {
            lastReconnectAt = millis();
            connectWifi();
        }
        delay(10);
        return;
    }

    if (screenMode == ScreenMode::Error &&
        millis() - errorShownAt >= kErrorDisplayMs &&
        millis() - lastReconnectAt >= kReconnectIntervalMs) {
        lastReconnectAt = millis();
        String message;
        if (resolveMoonraker(message) && updatePrinterStatus(message)) {
            screenMode = ScreenMode::Status;
            drawStatus();
        } else {
            errorMessage = message;
            drawError(errorMessage);
        }
    }

    if (screenMode == ScreenMode::Status && !M5.BtnA.isPressed() && !M5.BtnB.isPressed() &&
        millis() - lastPollAt >= kPollIntervalMs) {
        lastPollAt = millis();
        String message;
        if (updatePrinterStatus(message)) {
            drawStatus();
        } else {
            screenMode = ScreenMode::Error;
            errorMessage = message;
            drawError(errorMessage);
        }
    }

    delay(10);
}
