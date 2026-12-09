// the timing is set for demo not for real life //**
#define BLYNK_TEMPLATE_ID    "YOUR_TEMPLATEID"
#define BLYNK_TEMPLATE_NAME  "Medi mind"
#define BLYNK_AUTH_TOKEN     "YOUR_TOKEN"

#define BLYNK_PRINT Serial
#include <ESP8266WiFi.h>
#include <ESP8266HTTPClient.h>
#include <BlynkSimpleEsp8266.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

char ssid[] = "YOUR_WIFI_NAME";
char pass[] = "YOUR_WIFI_PASS";

#define BUZZER_PIN  D5
#define LED_PIN     D6
#define BUTTON_PIN  D7

#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 64
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1);

// ======== TIMING ========
// Alarm waits 30s before starting next dose timer
// Each dose interval = 90s
// Missed timeout = 30s (caregiver alert)
#define DOSE_INTERVAL   90   // seconds between doses
#define ALARM_WAIT      30   // seconds alarm rings before caregiver alert
#define POST_ALARM_WAIT 30   // seconds to wait after alarm before starting next timer

String doseName[3] = {"Dose 1", "Dose 2", "Dose 3"};
String doseTime[3] = {"8:00 AM", "2:00 PM", "9:00 PM"};

// ======== SHEETS URL ========
String sheetsURL = "https://script.google.com/macros/s/AKfycbzXLS5aniFsYv8zJkZ-hrI7F8Xmy3zxQTIbqW8fMu7lShVwbANQQez738JTxoWUX6rgVw/exec";

int currentDose = 0;
bool alarmActive       = false;
bool waitingAfterMiss  = false;   // ← NEW: waiting 30s after missed before next timer
bool doseCompleted[3]  = {false, false, false};
bool doseMissed[3]     = {false, false, false};
unsigned long startTime      = 0;
unsigned long alarmStartTime = 0;
unsigned long missStartTime  = 0;   // ← NEW: tracks when missed alert started
bool notifiedCaregiver = false;

BlynkTimer timer;

// ─── Google Sheets Logger ─────────────────────────────────────────
void logToSheets(String dose, String status, String note) {
  if (WiFi.status() == WL_CONNECTED) {
    WiFiClient client;
    HTTPClient http;

    // URL encode spaces as %20
    dose.replace(" ", "%20");
    note.replace(" ", "%20");

    String url = sheetsURL +
                 "?dose="   + dose +
                 "&status=" + status +
                 "&note="   + note;

    http.begin(client, url);
    http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
    int code = http.GET();
    http.end();
    Serial.println("Sheet log [" + String(code) + "]: " + dose + " | " + status + " | " + note);
  } else {
    Serial.println("Sheet log FAILED — no WiFi");
  }
}

// ─── Progress Bar ─────────────────────────────────────────────────
void drawProgressBar(int percent) {
  int barWidth = 100;
  int filled = (barWidth * percent) / 100;
  display.drawRect(14, 55, barWidth + 2, 7, WHITE);
  display.fillRect(15, 56, filled, 5, WHITE);
}

// ─── Display Helper ───────────────────────────────────────────────
void showMessage(String line1, String line2 = "", String line3 = "", int progress = -1) {
  display.clearDisplay();
  display.setTextColor(WHITE);
  display.setTextSize(2);
  display.setCursor(0, 0);
  display.println(line1);
  display.setTextSize(1);
  display.setCursor(0, 26);
  display.println(line2);
  display.setCursor(0, 40);
  display.println(line3);
  if (progress >= 0) drawProgressBar(progress);
  display.display();
}

// ─── Dose Report ──────────────────────────────────────────────────
void showDoseReport() {
  display.clearDisplay();
  display.setTextSize(1);
  display.setTextColor(WHITE);
  display.setCursor(22, 0);
  display.println("== DOSE REPORT ==");
  display.drawLine(0, 10, 128, 10, WHITE);
  for (int i = 0; i < 3; i++) {
    display.setCursor(0, 14 + (i * 14));
    display.print(doseName[i] + ": ");
    if (doseCompleted[i])   display.println("TAKEN   OK");
    else if (doseMissed[i]) display.println("MISSED  !");
    else                    display.println("PENDING");
  }
  display.drawLine(0, 54, 128, 54, WHITE);
  display.setCursor(10, 56);
  int takenCount = 0;
  for (int i = 0; i < 3; i++) if (doseCompleted[i]) takenCount++;
  display.print("Taken: ");
  display.print(takenCount);
  display.print("/3   Missed: ");
  display.print(3 - takenCount);
  display.display();
}

// ─── Final Report + Notification + Sheet ──────────────────────────
void sendFinalReport() {
  showDoseReport();
  int takenCount = 0;
  for (int i = 0; i < 3; i++) if (doseCompleted[i]) takenCount++;

  String report = "MediMind Report: ";
  for (int i = 0; i < 3; i++) {
    report += doseName[i] + (doseCompleted[i] ? ":TAKEN " : ":MISSED ");
  }
  report += "| Total: " + String(takenCount) + "/3 taken";

  Blynk.logEvent("pill_alert", report);
  Blynk.virtualWrite(V1, report);
  logToSheets("System", "REPORT", String(takenCount) + "/3 doses taken today");
}

// ─── Buzzer: 10 beeps ─────────────────────────────────────────────
void beepTenTimes() {
  for (int i = 0; i < 10; i++) {
    digitalWrite(BUZZER_PIN, HIGH);
    delay(300);
    digitalWrite(BUZZER_PIN, LOW);
    delay(200);
  }
}

// ─── Start Next Dose Timer ────────────────────────────────────────
void startNextDoseTimer() {
  startTime = millis();   // ← reset timer for next dose
  waitingAfterMiss = false;
  alarmActive = false;
  Serial.println(">> Timer started for " + doseName[currentDose]);
}

// ─── Confirm Dose (button pressed) ────────────────────────────────
void confirmDose() {
  alarmActive = false;
  waitingAfterMiss = false;
  digitalWrite(LED_PIN, LOW);
  digitalWrite(BUZZER_PIN, LOW);
  doseCompleted[currentDose] = true;

  showMessage("Dose Taken!", doseName[currentDose], "Good job! :)");
  Blynk.virtualWrite(V1, doseName[currentDose] + " taken!");
  logToSheets(doseName[currentDose], "TAKEN", "Patient confirmed");  // ← SHEET FIX
  delay(2000);

  currentDose++;

  if (currentDose >= 3) {
    sendFinalReport();
    return;
  }

  // ← Start next dose timer immediately after button press
  startNextDoseTimer();
}

// ─── Trigger Alarm ────────────────────────────────────────────────
void triggerAlarm() {
  alarmActive = true;
  notifiedCaregiver = false;
  alarmStartTime = millis();

  digitalWrite(LED_PIN, HIGH);
  beepTenTimes();

  showMessage("IT'S PILL", "TIME!", doseName[currentDose]);
  Blynk.logEvent("pill_alert", "Its Pill Time! Take " + doseName[currentDose] + " now!");
  Blynk.virtualWrite(V1, "Time for " + doseName[currentDose] + "!");
}

// ─── Main Timing Logic ─────────────────────────────────
void checkDoseTime() {
  if (currentDose >= 3) return;

  unsigned long elapsed = (millis() - startTime) / 1000;

  // ── STATE 1: Counting down to next dose ──
  if (!alarmActive && !waitingAfterMiss) {
    long remaining = (long)DOSE_INTERVAL - (long)elapsed;

    if (remaining > 0) {
      int mins = remaining / 60;
      int secs = remaining % 60;
      char buf[20];
      sprintf(buf, "%02d:%02d", mins, secs);
      int percent = 100 - (int)((remaining * 100) / DOSE_INTERVAL);
      showMessage("Next Dose:",
                  doseName[currentDose] + " " + doseTime[currentDose],
                  String("In: ") + buf,
                  percent);
    } else {
      triggerAlarm();
    }
  }
  // ── STATE 2: Alarm is ringing — waiting for button
  else if (alarmActive && !notifiedCaregiver) {
    unsigned long alarmElapsed = (millis() - alarmStartTime) / 1000;

    if (alarmElapsed > ALARM_WAIT) {
      // 30s passed — notify caregiver
      notifiedCaregiver = true;
      doseMissed[currentDose] = true;
      alarmActive = false;
      digitalWrite(LED_PIN, LOW);
      digitalWrite(BUZZER_PIN, LOW);

      Blynk.logEvent("caregiver_alert", "URGENT! " + doseName[currentDose] + " NOT taken! Check patient.");
      Blynk.virtualWrite(V1, "ALERT: Caregiver notified for " + doseName[currentDose]);
      logToSheets(doseName[currentDose], "MISSED", "Caregiver notified"); 

      for (int s = 5; s > 0; s--) {
        showMessage("!! ALERT !!", doseName[currentDose] + " MISSED", "Next dose in " + String(s) + "s...");
        delay(1000);
      }
      // ← After 5s alert
      waitingAfterMiss = true;
      missStartTime = millis();
      currentDose++;
      if (currentDose >= 3) {
        sendFinalReport();
        return;
      }
    }
  }
  // ── STATE 3: Waiting 30s after missed dose
  else if (waitingAfterMiss) {
    unsigned long waitElapsed = (millis() - missStartTime) / 1000;
    long waitRemaining = (long)POST_ALARM_WAIT - (long)waitElapsed;

    if (waitRemaining > 0) {
      // waiting screen
      showMessage("Next dose",
                  doseName[currentDose],
                  "Starting in " + String(waitRemaining) + "s");
    } else {
      // 30s wait
      startNextDoseTimer();
    }
  }
}
// ─── Button Check ─────────────────────────────────────────────────
void checkButton() {
  if (digitalRead(BUTTON_PIN) == LOW && alarmActive) {
    delay(50);
    if (digitalRead(BUTTON_PIN) == LOW) {
      confirmDose();
    }
  }
}
// ─── Setup ────────────────────────────────────────────────────────
void setup() {
  Serial.begin(115200);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(LED_PIN, OUTPUT);
  pinMode(BUTTON_PIN, INPUT_PULLUP);
  digitalWrite(BUZZER_PIN, LOW);
  digitalWrite(LED_PIN, LOW);
  if (!display.begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
    Serial.println("OLED failed!");
    while (true);
  }
  display.clearDisplay();
  display.setTextSize(2);
  display.setTextColor(WHITE);
  display.setCursor(10, 10);
  display.println("MediMind");
  display.setTextSize(1);
  display.setCursor(15, 40);
  display.println("Connecting...");
  display.display();
  Blynk.begin(BLYNK_AUTH_TOKEN, ssid, pass);
  showMessage("MediMind", "READY!", "System Online");
  logToSheets("System", "ONLINE", "MediMind booted up");
  delay(2000);
  startTime = millis();
  timer.setInterval(1000L, checkDoseTime);
  timer.setInterval(100L,  checkButton);
}
// ─── Loop ─────────────────────────────────────────────────────────
void loop() {
  Blynk.run();
  timer.run();
}
