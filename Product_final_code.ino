#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <Adafruit_Fingerprint.h>
#include <Keypad.h>
#include <EEPROM.h>
#include <WiFi.h>
#include <Firebase_ESP_Client.h>
//#include "addons/TokenHelper.h" // helps with debugging
//#include "addons/RTDBHelper.h"

// ---------------- LCD Setup ----------------
LiquidCrystal_I2C lcd(0x27, 16, 2);

// ---------------- EEPROM ----------------
#define EEPROM_SIZE 4096   // allocate 4KB (enough for 128 tenants)

// ---------------- GSM Setup ----------------
#define GSM_RX_PIN 34  // ESP32 RX1 <- GSM TX
#define GSM_TX_PIN 15  // ESP32 TX1 -> GSM RX
HardwareSerial gsmSerial(1); // UART1

// ---------------- Fingerprint Sensor Setup ----------------
#define RX_PIN 16
#define TX_PIN 17
HardwareSerial mySerial(2); // UART2
Adafruit_Fingerprint finger = Adafruit_Fingerprint(&mySerial);

// ---------------- Relay and LEDs ----------------
#define RELAY_PIN  19
#define LED_OK     18
#define LED_ERR    23

// Your WiFi credentials
#define WIFI_SSID "DayV"
#define WIFI_PASSWORD "vidad415"

// ---------------- Keypad Setup ----------------
#define ROW_NUM     4
#define COLUMN_NUM  4
char keys[ROW_NUM][COLUMN_NUM] = {
  {'1','2','3','A'},
  {'4','5','6','B'},
  {'7','8','9','C'},
  {'*','0','#','+'}
};
byte pin_rows[ROW_NUM]      = {4, 13, 14, 27};
byte pin_column[COLUMN_NUM] = {26, 25, 33, 32};
Keypad keypad = Keypad(makeKeymap(keys), pin_rows, pin_column, ROW_NUM, COLUMN_NUM);

// ---------------- Passwords ----------------
String adminPass   = "1234"; 
String deletePass  = "4567"; 
String input = "";

// Firebase project credentials
#define API_KEY "AIzaSyBhTNWEKjot7kwQlYKQ0bwRCyHim60_ZOI"
#define DATABASE_URL "https://smartlock1308-default-rtdb.firebaseio.com/"

// Firebase objects
FirebaseData fbdo;
FirebaseAuth auth;
FirebaseConfig config;

String getInputFromKeypad() {
  String input = "";
  while (true) {
    char key = keypad.getKey();
    if (key) {
      if (key == '#') { // finish input
        return input;
      } else if (key == '*') { // clear input
        input = "";
        lcd.clear();
        lcd.print("Cleared");
        delay(500);
        lcd.clear();
      } else {
        input += key;
        lcd.setCursor(0, 1);
        lcd.print(input);
      }
    }
  }
}

String enrollSource = "local";  // default

// ---------------- Tenant Data ----------------
struct Tenant {
  String houseNumber;
  String phoneNumber;
  bool enrolled;  // flag to check if slot is in use
  bool frozen; 
};

Tenant tenants[128]; // index matches fingerprint ID

// ---------- EEPROM Save ----------------
void saveTenantsToEEPROM() {
  int addr = 0;
  for (int i = 0; i < 128; i++) {
    EEPROM.writeBool(addr, tenants[i].enrolled); addr += 1;

    String fields[2] = {tenants[i].houseNumber, tenants[i].phoneNumber};
    for (int f = 0; f < 2; f++) {
      byte len = fields[f].length();
      EEPROM.writeByte(addr, len); addr += 1;
      for (int j = 0; j < len; j++) {
        EEPROM.writeByte(addr, fields[f][j]); addr += 1;
      }
    }
  }
  EEPROM.commit();
  Serial.println("Tenants saved to EEPROM.");
}

// ---------- EEPROM Load ----------------
void loadTenantsFromEEPROM() {
  int addr = 0;
  for (int i = 0; i < 128; i++) {
    tenants[i].enrolled = EEPROM.readBool(addr); addr += 1;

    tenants[i].houseNumber = "";
    tenants[i].phoneNumber = "";

    String fields[2];
    for (int f = 0; f < 2; f++) {
      byte len = EEPROM.readByte(addr); addr += 1;
      String s = "";
      for (int j = 0; j < len; j++) {
        s += char(EEPROM.readByte(addr)); addr += 1;
      }
      fields[f] = s;
    }
    tenants[i].houseNumber = fields[0];
    tenants[i].phoneNumber = fields[1];
  }
  Serial.println("Tenants loaded from EEPROM.");
}

// ---------------- System State ----------------
enum Mode { NORMAL, ENROLL, DELETE };
Mode systemMode = NORMAL;
uint8_t targetID = 0;

// ---------------- Setup ----------------
void setup() {
  Serial.begin(9600);
  lcd.init();
  lcd.backlight();

  pinMode(RELAY_PIN, OUTPUT);
  pinMode(LED_OK, OUTPUT);
  pinMode(LED_ERR, OUTPUT);

  digitalWrite(RELAY_PIN, HIGH); 
  digitalWrite(LED_OK, LOW);
  digitalWrite(LED_ERR, LOW);

  // Connect WiFi
WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
Serial.print("Connecting to WiFi");
while (WiFi.status() != WL_CONNECTED) {
  delay(300);
  Serial.print(".");
}
Serial.println(" Connected!");

// Firebase setup
config.api_key = API_KEY;
config.database_url = DATABASE_URL;

auth.user.email = "ngaridavid15@gmail.com";
auth.user.password = "firebase15";

Firebase.begin(&config, &auth);
Firebase.reconnectWiFi(true);

  // EEPROM init
  if (!EEPROM.begin(EEPROM_SIZE)) {
    Serial.println("Failed to init EEPROM!");
    while (1);
  }
  loadTenantsFromEEPROM();

  // Fingerprint
  mySerial.begin(57600, SERIAL_8N1, RX_PIN, TX_PIN);
  finger.begin(57600);
  if (finger.verifyPassword()) {
    lcd.setCursor(0,0); lcd.print("FP Sensor Ready");
  } else {
    lcd.setCursor(0,0); lcd.print("FP Sensor Error!");
    while (1) delay(1);
  }
  delay(2000);
  lcd.clear();
  lcd.print("Place Finger");

  // GSM
  gsmSerial.begin(9600, SERIAL_8N1, GSM_RX_PIN, GSM_TX_PIN);
  delay(500);
  sendGsmCmd("AT");
  sendGsmCmd("ATE0");
  sendGsmCmd("AT+CMGF=1");       // text mode
  sendGsmCmd("AT+CNMI=2,2,0,0,0"); // direct SMS forwarding
  Serial.println("GSM Ready.");

  if (Firebase.RTDB.setString(&fbdo, "/test", "Hello from ESP32")) {
  Serial.println("Write success!");
} else {
  Serial.print("Write FAILED: ");
  Serial.println(fbdo.errorReason());
}

  // Force enroll mode to reset on boot
  Firebase.RTDB.setBool(&fbdo, "/system/enroll/active", false);
  Firebase.RTDB.setString(&fbdo, "/system/enroll/status", "idle");

  systemMode = NORMAL;   // start in normal mode
}

unsigned long lastEnrollCheck = 0;
const unsigned long ENROLL_CHECK_INTERVAL = 2000; // check every 2 seconds

// ---------------- Loop ----------------
void loop() {

  // Periodically check Firebase for enroll and delete requests
  if (millis() - lastEnrollCheck > ENROLL_CHECK_INTERVAL) {
    lastEnrollCheck = millis();
    checkEnrollRequest();
    checkDeleteRequest(); 
  }

  if (systemMode == ENROLL) {
    handleEnrollment();
    systemMode = NORMAL;  // reset after enrollment
  } 
  else if (systemMode == DELETE) {
    handleDelete(targetID);
    systemMode = NORMAL;  // reset after delete
  } 
  else {
    handleNormalMode();
  }

  pollGsm(); // check for SMS
}


// ---------------- Normal Operation ----------------
void handleNormalMode() {
  char key = keypad.getKey();

  if (key) {
    if (key == '#') {
      if (input == adminPass) {
        lcd.clear();
        lcd.print("Enroll Mode ON");
        askForID();
        systemMode = ENROLL;
      } 
      else if (input == deletePass) {
        lcd.clear();
        lcd.print("Delete Mode ON");
        askForID();
        systemMode = DELETE;
      }
      else {
        lcd.clear(); lcd.print("Wrong Passcode");
        delay(2000);
        lcd.clear(); 
        lcd.print("Place Finger");
      }
      input = "";
    }
    else if (key == '*') {
      input = "";
      lcd.clear(); 
      lcd.print("Cleared Input");
      delay(1000);
      lcd.clear();
      lcd.print("Place Finger");
    }
    else {
      input += key;
      lcd.setCursor(0,1); 
      lcd.print(input);
    }
  }
  int id = getFingerprintID();

  if (id > 0 && tenants[id].enrolled) {
    if(isTenantActive(id)){
       unlockRoutine("Fingerprint");
    }else{
      lcd.clear();
      lcd.print("Tenant Frozen!!!");
      digitalWrite(LED_ERR, HIGH);
      delay(2000);
      digitalWrite(LED_ERR, LOW);
      lcd.clear(); 
      lcd.print("Place Finger");
    }
  }
}

// ---------------- Enrollment ----------------
void handleEnrollment() {
  String house = "";
  String phone = "";

  // LOCAL mode → collect details via keypad
  if (enrollSource == "local") {
    lcd.clear(); lcd.print("Enter House No:");
    house = getInputFromKeypad();

    lcd.clear(); lcd.print("Enter Phone No:");
    phone = getInputFromKeypad();
  }

  // ---- Fingerprint Enrollment ----
  lcd.clear(); lcd.print("Place finger...");
  while (finger.getImage() != FINGERPRINT_OK);
  if (finger.image2Tz(1) != FINGERPRINT_OK) {
    Firebase.RTDB.setString(&fbdo, "/system/enroll/status", "error");
    systemMode = NORMAL;
    return;
  }

  lcd.clear(); lcd.print("Remove finger");
  delay(2000);
  while (finger.getImage() != FINGERPRINT_NOFINGER);

  lcd.clear(); lcd.print("Place again...");
  while (finger.getImage() != FINGERPRINT_OK);
  if (finger.image2Tz(2) != FINGERPRINT_OK) {
    Firebase.RTDB.setString(&fbdo, "/system/enroll/status", "error");
    systemMode = NORMAL;
    return;
  }

  if (finger.createModel() == FINGERPRINT_OK) {
    if (finger.storeModel(targetID) == FINGERPRINT_OK) {

      // ---- Update local record ----
      tenants[targetID].enrolled = true;
      tenants[targetID].houseNumber = house;
      tenants[targetID].phoneNumber = phone;
      saveTenantsToEEPROM();

      // ---- Firebase updates ----
      if (enrollSource == "local") {
        // ESP saves everything
        Firebase.RTDB.setString(&fbdo, "/tenants/" + String(targetID) + "/house", house);
        Firebase.RTDB.setString(&fbdo, "/tenants/" + String(targetID) + "/phone", phone);
        Firebase.RTDB.setBool(&fbdo, "/tenants/" + String(targetID) + "/enrolled", true);
        Firebase.RTDB.setString(&fbdo, "/tenants/" + String(targetID) + "/status", "active");
      } else {
        // Remote mode → web will update house & phone, but we still create base tenant entry
        Firebase.RTDB.setBool(&fbdo, "/tenants/" + String(targetID) + "/enrolled", true);
        Firebase.RTDB.setString(&fbdo, "/tenants/" + String(targetID) + "/status", "active");

        // Notify system state
        Firebase.RTDB.setString(&fbdo, "/system/enroll/status", "fingerprint_success");
        Firebase.RTDB.setBool(&fbdo, "/system/enroll/active", false);
      }


      lcd.clear(); lcd.print("Enroll Success!");
    } else {
      lcd.clear(); lcd.print("Store Failed");
      Firebase.RTDB.setString(&fbdo, "/system/enroll/status", "error");
    }
  } else {
    lcd.clear(); lcd.print("Enroll Failed");
    Firebase.RTDB.setString(&fbdo, "/system/enroll/status", "error");
  }

  delay(2000);
  lcd.clear(); lcd.print("Place Finger");
  systemMode = NORMAL;
}


// ---------------- Delete Tenant ----------------
void handleDelete(uint8_t id) {
  if (finger.deleteModel(id) == FINGERPRINT_OK) {
    // Clear local tenant record
    tenants[id].houseNumber = "";
    tenants[id].phoneNumber = "";
    tenants[id].enrolled = false;
    tenants[id].frozen = false;
    saveTenantsToEEPROM();

    // --- Clear Firebase tenant entry ---
    String path = "/tenants/" + String(id);
    if (Firebase.RTDB.deleteNode(&fbdo, path)) {
      Serial.println("Tenant deleted from Firebase: " + path);
    } else {
      Serial.println("Firebase delete failed: " + fbdo.errorReason());
    }

    lcd.clear();
    lcd.print("Delete Success");
    Serial.println("Tenant " + String(id) + " fully deleted.");
    // Report delete status back to Firebase
    Firebase.RTDB.setString(&fbdo, "/system/delete/status", "success");

  } else {
    lcd.clear();
    lcd.print("Delete Failed");
    Serial.println("Fingerprint delete failed for ID " + String(id));
    Firebase.RTDB.setString(&fbdo, "/system/delete/status", "failed");
  }
    delay(2000);
  lcd.clear(); lcd.print("Place Finger");
  systemMode = NORMAL;
}

// ---------------- Ask for ID ----------------
void askForID() {
  lcd.clear();
   lcd.print("Enter ID #");
  input = "";

  while (true) {
    char key = keypad.getKey();
    if (key) {
      if (key == '#') {
        targetID = input.toInt();
        lcd.clear();
        lcd.print("ID: "); 
        lcd.print(targetID);
        delay(1000);
        return;
      } else if (key == '*') {
        input = "";
        lcd.clear(); lcd.print("Cleared");
        delay(1000);
        lcd.clear(); lcd.print("Enter ID #");
      } else {
        input += key;
        lcd.setCursor(0,1); lcd.print(input);
      }
    }
  }
}



// ---------------- Fingerprint Match ----------------
int getFingerprintID() {
  if (finger.getImage() != FINGERPRINT_OK) return -1;
  if (finger.image2Tz() != FINGERPRINT_OK) return -1;
  if (finger.fingerSearch() != FINGERPRINT_OK) {
    digitalWrite(LED_ERR, HIGH);
    lcd.clear(); lcd.print("Access Denied!");
    delay(2000);
    digitalWrite(LED_ERR, LOW);
    lcd.clear(); lcd.print("Place Finger");
    return -1;
  }
  return finger.fingerID;
}

// ---------------- Unlock ----------------
void unlockRoutine(String source) {
  lcd.clear();
  lcd.print("Access Granted");
  Serial.print("Unlocked via "); Serial.println(source);

  digitalWrite(RELAY_PIN, LOW);  
  digitalWrite(LED_OK, HIGH);
  delay(5000);
  digitalWrite(RELAY_PIN, HIGH); 
  digitalWrite(LED_OK, LOW);

  lcd.clear(); lcd.print("Place Finger");
}

// ---------------- GSM Helpers ----------------
void sendGsmCmd(const char *cmd) {
  gsmSerial.println(cmd);
  delay(200);
  while (gsmSerial.available()) {
    String r = gsmSerial.readStringUntil('\n');
    r.trim();
    if (r.length()) Serial.println("GSM: " + r);
  }
}

String sender = "";   
bool expectingSmsBody = false; 

String normalizeNumber(String num) {
    if (num.startsWith("+254")) return "0" + num.substring(4);
    return num;
}

//  Sms funtion
void pollGsm() {
  static String buffer = "";
  while (gsmSerial.available()) {
    char c = gsmSerial.read();
    buffer += c;

    if (c == '\n') {
      buffer.trim();
      if (buffer.length() > 0) {
        Serial.println("GSM: " + buffer);

        if (buffer.startsWith("+CMT:")) {
          int firstQuote = buffer.indexOf('"');
          int secondQuote = buffer.indexOf('"', firstQuote + 1);
          if (firstQuote >= 0 && secondQuote > firstQuote) {
            sender = buffer.substring(firstQuote + 1, secondQuote);
            Serial.println("Sender: " + sender);
            expectingSmsBody = true;
          }
        }
        else if (expectingSmsBody) {
          String lower = buffer;
          lower.toLowerCase();
 
          int id = getTenantIdByNumber(normalizeNumber(sender));

          if (id >= 0 && tenants[id].enrolled && lower.indexOf("open door") >= 0) {
            if (isTenantActive(id)) {
               unlockRoutine("SMS");
            } else {
              Serial.println("Tenant is frozen, SMS blocked: " + sender);
            }
          }else { 
            Serial.println("Unauthorized number or wrong command: " + sender);
          }

          expectingSmsBody = false;
        }
      }
      buffer = "";
    }
  }
}

// Saves tenant data to firebase
void saveTenantToFirebase(uint8_t id) {
  String path = "/tenants/" + String(id);
   //1.Save house number
  if (Firebase.RTDB.setString(&fbdo, path + "/houseNumber", tenants[id].houseNumber)) {
    Serial.println("House saved");
  } else {
    Serial.print("FAILED to save house: ");
    Serial.println(fbdo.errorReason());
  }
  //2.Save phone number
  if (Firebase.RTDB.setString(&fbdo, path + "/phoneNumber", tenants[id].phoneNumber)) {
    Serial.println("Phone saved");
  } else {
    Serial.print("FAILED to save phone: ");
    Serial.println(fbdo.errorReason());
  }
  //3.Save whether enrolled
  if (Firebase.RTDB.setBool(&fbdo, path + "/enrolled", tenants[id].enrolled)) {
    Serial.println("Bool saved");
  } else {
    Serial.print("FAILED to save bool: ");
    Serial.println(fbdo.errorReason());
  }
  //4.Save tenant status
  if (Firebase.RTDB.setString(&fbdo,path + "/status","active")){
    Serial.println("Status set to active");
  }else{
    Serial.print("Failed to save status: ");
    Serial.println(fbdo.errorReason());
  }
}

// Helper function to check whether Tenant is enrolled
bool isEnrolledNumber(String num) {
  for (int i = 0; i < 128; i++) {
    if (tenants[i].enrolled && tenants[i].phoneNumber == num) {
      return true;
    }
  }
  return false;
}

//  Helper function to check status of tenant
bool isTenantActive(uint8_t id) {
  String path = "/tenants/" + String(id) + "/status";

  if (Firebase.RTDB.getString(&fbdo, path)) {
    String status = fbdo.stringData();
    return (status == "active");
  } else {
    Serial.print("Failed to read status: ");
    Serial.println(fbdo.errorReason());
    return !tenants[id].frozen;  // fallback to local memory
  }
}


//Gets the tenant ID
int getTenantIdByNumber(String num) {
  for (int i = 0; i < 128; i++) {
    if (tenants[i].enrolled && tenants[i].phoneNumber == num) {
      return i;
    }
  }
  return -1;
}

void checkEnrollRequest() {
  if (Firebase.RTDB.getJSON(&fbdo, "/system/enroll")) {
    FirebaseJson &json = fbdo.to<FirebaseJson>();
    FirebaseJsonData data;

    if (json.get(data, "/active") && data.boolValue) {
      if (json.get(data, "/tenantId")) {
        targetID = data.stringValue.toInt();
      }
      if (json.get(data, "/source")) {
        enrollSource = data.stringValue;
      } else {
        enrollSource = "remote"; // default if not provided
      }
      systemMode = ENROLL;
    }
  }
}

void checkDeleteRequest() {
  if (Firebase.RTDB.getJSON(&fbdo, "/system/delete")) {
    FirebaseJson &json = fbdo.to<FirebaseJson>();
    FirebaseJsonData data;

    bool active = false;
    String tenantId = "";

    if (json.get(data, "/active")) {
      active = data.boolValue;
    }
    if (json.get(data, "/tenantId")) {
      tenantId = data.stringValue;
    }

    if (active && tenantId.length() > 0) {
      uint8_t deleteID = tenantId.toInt();
      Serial.printf("🔥 Delete request for tenant %d\n", deleteID);

      handleDelete(deleteID); // will set /system/delete/status

      // ✅ Clear the request completely
      Firebase.RTDB.deleteNode(&fbdo, "/system/delete");
    }
  }
}
