#include "SevSeg.h"
#include <BleKeyboard.h>
BleKeyboard bleKeyboard("Smart Glove", "Anakom978", 100);

TaskHandle_t DashboardTaskHandle;
TaskHandle_t DisplayTaskHandle; // <-- ADD THIS

int currentMode = 1;
const int TOTAL_MODES = 4;

int latestPattern = 0;          // Tracks raw, flickering state
int stablePattern = 0;          // The confirmed, settled state
unsigned long patternTimer = 0; // Stopwatch for settling
const int SETTLE_TIME = 300;

bool fingerState[4] = {false, false, false, false};

int history[4] = {0, 0, 0, 0};
unsigned long lastGestureTime = 0;

// --- DASHBOARD VARIABLES ---
String lastAction = "Waiting..."; 
int currentRaw[4] = {0, 0, 0, 0}; // To hold raw values for the dashboard

// Helper function to slide new gestures into our history
void pushGesture(int pattern) {
  // if (pattern == 0b0000) return; // Ignore open hand so it doesn't clutter history!
  
  history[0] = history[1];
  history[1] = history[2];
  history[2] = history[3];
  history[3] = pattern;          // Put the newest gesture at the end
  
  lastGestureTime = millis();    // Reset the timeout clock
}

// Helper function to wipe the history after a successful combo
void clearHistory() {
  history[0] = 0; history[1] = 0; history[2] = 0; history[3] = 0;
}

float pcVals[4] = {0, 0, 0, 0};

float smoothedADC[4] = {0, 0, 0, 0};
const float SMOOTHING = 0.2;

SevSeg sevseg; // Create the display object

// --- PIN DEFINITIONS ---
const int PIN_SW_OPEN = 33;   // Toggle switch side 1 (Open Hand)
const int PIN_SW_CLOSE = 22;  // Toggle switch side 2 (Closed Hand)

const int PIN_LED_OPEN = 4;  // LED for Open Hand 
const int PIN_LED_CLOSE = 5; // LED for Closed Hand 

const int FINGERS[4] = {35, 34, 39, 36}; // Your analog pins

// --- CALIBRATION VARIABLES ---
int minVals[4] = {0, 0, 0, 0}; 
int maxVals[4] = {4095, 4095, 4095, 4095};

const int BUFFER = 150; 
bool calibrationLock = false; 

// --- UNIVERSAL BLINKER VARIABLES ---
unsigned long blinkTimer = 0;
int blinkState = 0; 
int longsRemaining = 0;
int shortsRemaining = 0;
int currentBlinkTarget = -1; // Tracks what number we are currently blinking

const int BLINK_SHORT = 150;  // 150ms for a value of 1
const int BLINK_LONG = 600;   // 600ms for a value of 5
const int BLINK_GAP = 200;    // Time between blinks
const int BLINK_PAUSE = 2000; // 2-second pause before repeating

String pressKeys(int mode, int pattern) {
  String actionName = "-"; // Default to "-" if nothing is pressed

  if (mode == 1) { 
    switch (pattern) {
      case 0b0001: bleKeyboard.press(KEY_LEFT_ARROW);  actionName = "Left Arrow"; break;
      case 0b0010: bleKeyboard.press(KEY_DOWN_ARROW);  actionName = "Down Arrow"; break;
      case 0b0100: bleKeyboard.press(KEY_UP_ARROW);    actionName = "Up Arrow"; break;
      case 0b1000: bleKeyboard.press(KEY_RIGHT_ARROW); actionName = "Right Arrow"; break;
    }
  } 
  else if (mode == 2) { 
    switch (pattern) {
      case 0b0001: bleKeyboard.press(KEY_MEDIA_PREVIOUS_TRACK); actionName = "Previous Track"; break;
      case 0b0010: bleKeyboard.press(KEY_MEDIA_PLAY_PAUSE);     actionName = "Play/Pause"; break;
      case 0b0100: bleKeyboard.press(KEY_MEDIA_NEXT_TRACK);     actionName = "Next Track"; break;
      case 0b1000: bleKeyboard.press(KEY_MEDIA_MUTE);           actionName = "Mute"; break;
    }
  }
  else if (mode == 3) { 
    switch (pattern) {
      case 0b0001: bleKeyboard.press(KEY_MEDIA_VOLUME_DOWN); actionName = "Volume Down"; break;
      case 0b0100: bleKeyboard.press(KEY_MEDIA_VOLUME_UP);   actionName = "Volume Up"; break;
    }
  }
  
  return actionName; // Send the name back to the main loop!
}

void releaseKeys(int mode, int pattern) {
  if (mode == 1) { 
    switch (pattern) {
      case 0b0001: bleKeyboard.release(KEY_LEFT_ARROW);  break;
      case 0b0010: bleKeyboard.release(KEY_DOWN_ARROW);  break;
      case 0b0100: bleKeyboard.release(KEY_UP_ARROW);    break;
      case 0b1000: bleKeyboard.release(KEY_RIGHT_ARROW); break;
    }
  } 
  else if (mode == 2) {
    switch (pattern) {
      case 0b0001: bleKeyboard.release(KEY_MEDIA_PREVIOUS_TRACK); break;
      case 0b0010: bleKeyboard.release(KEY_MEDIA_PLAY_PAUSE);     break;
      case 0b0100: bleKeyboard.release(KEY_MEDIA_NEXT_TRACK);     break;
      case 0b1000: bleKeyboard.release(KEY_MEDIA_MUTE);           break;
    }
  }
  else if (mode == 3) { 
    switch (pattern) {
      case 0b0001: bleKeyboard.release(KEY_MEDIA_VOLUME_DOWN); break;
      case 0b0100: bleKeyboard.release(KEY_MEDIA_VOLUME_UP);   break;
    }
  }
}

void bleKeyboard_print_with_delay(char *inputString) {
  for (int i = 0; i < strlen(inputString); i++) {
    char c = inputString[i]; // Access the character at the current index
    bleKeyboard.print(c);
    delay(20);
  }
}

// HELPER 1: Flicker-free binary printer (Sends directly to USB without locking memory)
void printBin4(int val) {
  Serial.print(bitRead(val, 3)); // Thumb (F1)
  Serial.print(bitRead(val, 2)); // Index (F2)
  Serial.print(bitRead(val, 1)); // Middle (F3)
  Serial.print(bitRead(val, 0)); // Ring (F4)
}

// HELPER 2: String builder for the Action Log (e.g., creates "[1010] ")
String patternToString(int pattern) {
  String s = "[";
  s += bitRead(pattern, 3);
  s += bitRead(pattern, 2);
  s += bitRead(pattern, 1);
  s += bitRead(pattern, 0);
  s += "] ";
  return s;
}

void dashboardTask(void * parameter) {
  for(;;) {
    // Stream directly to the hardware Serial buffer. 
    // This requires ZERO dynamic memory allocation and will not lock the RAM!
    Serial.print("{\"Mode\": "); Serial.print(currentMode);
    Serial.print(", \"F1_Raw\": "); Serial.print(currentRaw[0]);
    Serial.print(", \"F1_PC\": "); Serial.print(pcVals[0], 1);
    Serial.print(", \"F2_Raw\": "); Serial.print(currentRaw[1]);
    Serial.print(", \"F2_PC\": "); Serial.print(pcVals[1], 1);
    Serial.print(", \"F3_Raw\": "); Serial.print(currentRaw[2]);
    Serial.print(", \"F3_PC\": "); Serial.print(pcVals[2], 1);
    Serial.print(", \"F4_Raw\": "); Serial.print(currentRaw[3]);
    Serial.print(", \"F4_PC\": "); Serial.print(pcVals[3], 1);
    
    Serial.print(", \"History\": \"");
    printBin4(history[0]); Serial.print(":");
    printBin4(history[1]); Serial.print(":");
    printBin4(history[2]); Serial.print(":");
    printBin4(history[3]); Serial.print("\"");
    
    Serial.print(", \"Action\": \"");
    Serial.print(lastAction);
    Serial.println("\"}"); // The println finishes the JSON block and sends it

    // Tell Core 0 to pause for 250ms before looping again.
    vTaskDelay(100 / portTICK_PERIOD_MS);
  }
}

void displayRefreshTask(void * parameter) {
  for(;;) {
    // Refresh the LEDs
    sevseg.refreshDisplay();
    
    // Yield for exactly 1 millisecond (1000Hz) so the ESP32 watchdog doesn't crash
    vTaskDelay(1 / portTICK_PERIOD_MS); 
  }
}

void setup() {
  Serial.begin(115200);

  for (int i = 0; i < 4; i++) {
    smoothedADC[i] = analogRead(FINGERS[i]);
  }

  bleKeyboard.begin();
  
  pinMode(PIN_LED_OPEN, OUTPUT);
  pinMode(PIN_LED_CLOSE, OUTPUT);
  
  pinMode(PIN_SW_OPEN, INPUT_PULLUP);
  pinMode(PIN_SW_CLOSE, INPUT_PULLUP);

  byte numDigits = 4;
  byte digitPins[] = {25, 26, 27, 32}; 
  byte segmentPins[] = {13, 14, 16, 17, 18, 19, 21}; 
  
  byte hardwareConfig = COMMON_CATHODE; 
  bool resistorsOnSegments = true;      
  bool updateWithDelays = false;        
  bool leadingZeros = true;            
  bool disableDecPoint = true;          

  sevseg.begin(hardwareConfig, numDigits, digitPins, segmentPins, resistorsOnSegments,
  updateWithDelays, leadingZeros, disableDecPoint);
  sevseg.setBrightness(90); 

  // Pin the Dashboard task to Core 0
  xTaskCreatePinnedToCore(
    dashboardTask,          /* The function we just made */
    "DashboardTask",        /* A name for the task */
    10000,                  /* Stack size (memory reserved for the string building) */
    NULL,                   /* Task parameters (none needed) */
    1,                      /* Priority (1 is standard) */
    &DashboardTaskHandle,   /* The handle we created at the top */
    0                       /* Pin it to Core 0 */
  );

  // Pin the high-priority Display task to Core 1
  xTaskCreatePinnedToCore(
    displayRefreshTask,     /* The VIP function we just made */
    "DisplayTask",          /* Name */
    2048,                   /* Smaller stack size is fine here */
    NULL,                   /* No parameters */
    5,                      /* PRIORITY 5: HIGHEST PRIORITY! */
    &DisplayTaskHandle,     /* The handle */
    1                       /* Pin it to Core 1 */
  );
}

void loop() {
  bool isCalibratingOpen = (digitalRead(PIN_SW_OPEN) == LOW);
  // bool isCalibratingOpen = false; // has problems, so just not using it for now
  bool isCalibratingClose = (digitalRead(PIN_SW_CLOSE) == LOW);

  // --- STATE 1: CALIBRATE OPEN ---
  if (isCalibratingOpen && !calibrationLock) {
    lastAction = "Calibrating Open";
    runCalibration(0, PIN_LED_OPEN); 
    calibrationLock = true; 
    lastAction = "Calibration Done";
  } 
  
  // --- STATE 2: CALIBRATE CLOSE ---
  else if (isCalibratingClose && !calibrationLock) {
    lastAction = "Calibrating Close";
    runCalibration(1, PIN_LED_CLOSE); 
    calibrationLock = true; 
    lastAction = "Calibration Done";
  } 
  
  // --- STATE 3: NORMAL OPERATION ---
  else if (!isCalibratingOpen && !isCalibratingClose) {
    static unsigned long timer = millis();
    static unsigned long print_timer = millis();

    calibrationLock = false; 

    if (millis() - timer >= 50) {
      timer = millis();
      int seven_segment = 0;
      for (int i = 0; i < 4; i++) {
        int rawADC = analogRead(FINGERS[i]);
        currentRaw[i] = rawADC; 

        smoothedADC[i] = (SMOOTHING * rawADC) + ((1.0 - SMOOTHING) * smoothedADC[i]);
        int constrainedADC = constrain((int)smoothedADC[i], minVals[i], maxVals[i]);
        float pcVal = map(constrainedADC, minVals[i], maxVals[i], 0, 1000) / 10.0;

        int displayVal = map(constrainedADC, minVals[i], maxVals[i], 0, 9);
        seven_segment += displayVal * pow(10, 3-i);

        pcVals[i] = pcVal;
      }

      sevseg.setNumber(seven_segment); 
    }

    // Tell the function what number to blink, and which LED to use
    blink(currentMode, PIN_LED_OPEN);

    // Check if Bluetooth is connected
    if (bleKeyboard.isConnected()) {
      int currentPattern = 0;

      for (int i = 0; i < 4; i++) {
        if (pcVals[i] < 30.0) fingerState[i] = true;
        else if (pcVals[i] > 50.0) fingerState[i] = false;
        
        if (fingerState[i]) currentPattern |= (1 << i);
      }

      if (currentPattern != latestPattern) {
        latestPattern = currentPattern;
        patternTimer = millis(); 
      }

      if (millis() - patternTimer > SETTLE_TIME) {
        
        if (latestPattern != stablePattern) {

          pushGesture(latestPattern); 

          if (history[1] == 0b1110 && history[2] == 0b1111 && history[3] == 0b1101) {
            lastAction = "OPEN GITHUB!";

            bleKeyboard.press(KEY_LEFT_GUI); 
            bleKeyboard.press('r');
            delay(100); 
            bleKeyboard.releaseAll(); 

            delay(400); 

            bleKeyboard_print_with_delay("https://github.com/anakom-suvonvorn/SmartGlove-Project");
            delay(1000); 
            bleKeyboard.write(KEY_RETURN);

            clearHistory();
          }

          else if (history[1] == 0b1110 && history[2] == 0b1111 && history[3] == 0b1110) {
            lastAction = "Bread";

            bleKeyboard.press(KEY_LEFT_GUI); 
            bleKeyboard.press('r');
            delay(100); 
            bleKeyboard.releaseAll(); 

            delay(400); 

            bleKeyboard_print_with_delay("D:\\All files\\Me\\university\\circuit\\glove final project\\dashboard.html");
            delay(1000); 
            bleKeyboard.write(KEY_RETURN);

            clearHistory(); 
          }

          // COMBO: The Rickroll
          else if (history[2] == 0b1011 && history[3] == 0b1111) {
            lastAction = "RICKROLL INITIATED!";

            bleKeyboard.press(KEY_LEFT_GUI); 
            bleKeyboard.press('r');
            delay(100); 
            bleKeyboard.releaseAll(); 

            delay(400); 

            bleKeyboard_print_with_delay("https://www.youtube.com/watch?v=dQw4w9WgXcQ");
            delay(1000); 
            bleKeyboard.write(KEY_RETURN);

            clearHistory(); 
          }
          
          // THE MODE SWITCHER
          else if (latestPattern == 0b0011) {
            releaseKeys(currentMode, stablePattern); 
            
            currentMode++;
            if (currentMode >= TOTAL_MODES) {
              currentMode = 1;
            }
            
            lastAction = "Mode Switched";
            
            int modeDisplay = currentMode * 1111;
            sevseg.setNumber(modeDisplay); 
            sevseg.refreshDisplay(); 

            stablePattern = latestPattern; 
            delay(500); 
            return;
          }

          // NORMAL PRESS / RELEASE
          else {
            releaseKeys(currentMode, stablePattern);
            
            // Grab the name of the keystroke (e.g., "Play/Pause" or "-")
            String actionName = pressKeys(currentMode, latestPattern); 
            
            // If it's a real action (not "-"), stick the pattern string on the front!
            if (actionName != "-") {
              lastAction = patternToString(latestPattern) + actionName; 
            } else {
              lastAction = "-"; // Keep it silent if nothing is pressed
            }
          }

          stablePattern = latestPattern;
        }
      }

      if (millis() - lastGestureTime > 3000) {
        clearHistory();
        if (lastAction != "Waiting...") {
            lastAction = "Waiting..."; // Reset action text after combo expires
        }
      }
    } else {
        lastAction = "Bluetooth Disconnected";
    }
  }
}

// --- THE CALIBRATION ROUTINE ---
void runCalibration(int mode, int ledPin) {
  for (int i = 0; i < 3; i++) {
    digitalWrite(ledPin, HIGH);
    delay(333);
    digitalWrite(ledPin, LOW);
    delay(333);
  }

  digitalWrite(ledPin, HIGH);

  long sums[4] = {0, 0, 0, 0};
  int readingCount = 0;
  
  long startTime = millis();
  while (millis() - startTime < 5000) {
    for (int i = 0; i < 4; i++) {
      sums[i] += analogRead(FINGERS[i]);
    }
    readingCount++;
    delay(10); 
  }

  for (int i = 0; i < 4; i++) {
    int average = sums[i] / readingCount;
    
    if (mode == 0) { // OPEN
      maxVals[i] = average - BUFFER; 
    } else if (mode == 1) { // CLOSE
      minVals[i] = average + BUFFER; 
    }
  }

  digitalWrite(ledPin, LOW);
}

void blink(int num, int pin) {
  // If the number is 0, just turn off and do nothing
  if (num <= 0) {
    digitalWrite(pin, LOW);
    return;
  }

  // If you switch modes, reset the blinker sequence instantly
  if (currentBlinkTarget != num) {
    currentBlinkTarget = num;
    blinkState = 0; 
    digitalWrite(pin, LOW);
  }

  // The dynamic state machine
  if (blinkState == 0) { // LONG PAUSE (2 seconds)
    if (millis() - blinkTimer > 2000) {
      longsRemaining = num / 5; // Math handles infinity for you!
      shortsRemaining = num % 5;
      
      if (longsRemaining > 0) blinkState = 1;
      else if (shortsRemaining > 0) blinkState = 2;
      
      if (blinkState != 0) {
         digitalWrite(pin, HIGH);
         blinkTimer = millis();
      }
    }
  } 
  else if (blinkState == 1) { // LONG BLINK (600ms)
    if (millis() - blinkTimer > 600) {
      digitalWrite(pin, LOW);
      longsRemaining--;
      blinkState = 3;
      blinkTimer = millis();
    }
  }
  else if (blinkState == 2) { // SHORT BLINK (150ms)
    if (millis() - blinkTimer > 150) {
      digitalWrite(pin, LOW);
      shortsRemaining--;
      blinkState = 3; 
      blinkTimer = millis();
    }
  }
  else if (blinkState == 3) { // GAP OFF (200ms)
    if (millis() - blinkTimer > 200) {
      if (longsRemaining > 0) {
        blinkState = 1;
        digitalWrite(pin, HIGH);
      } else if (shortsRemaining > 0) {
        blinkState = 2;
        digitalWrite(pin, HIGH);
      } else {
        blinkState = 0;
      }
      blinkTimer = millis();
    }
  }
}