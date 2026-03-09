#include "SevSeg.h"
#include <BleKeyboard.h>
BleKeyboard bleKeyboard("Smart Glove", "Anakom978", 100);

int currentMode = 0;
const int TOTAL_MODES = 3;

int latestPattern = 0;          // Tracks raw, flickering state
int stablePattern = 0;          // The confirmed, settled state
unsigned long patternTimer = 0; // Stopwatch for settling
const int SETTLE_TIME = 300;

bool fingerState[4] = {false, false, false, false};

int history[4] = {0, 0, 0, 0};
unsigned long lastGestureTime = 0;

// Helper function to slide new gestures into our history
void pushGesture(int pattern) {
  if (pattern == 0b0000) return; // Ignore open hand so it doesn't clutter history!
  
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

const int PIN_LED_OPEN = 4;  // LED for Open Hand (Maybe use a Green LED?)
const int PIN_LED_CLOSE = 5; // LED for Closed Hand (Maybe use a Red LED?)

const int FINGERS[4] = {35, 34, 39, 36}; // Your analog pins

// --- CALIBRATION VARIABLES ---
int minVals[4] = {0, 0, 0, 0}; 
int maxVals[4] = {4095, 4095, 4095, 4095};

const int BUFFER = 150; 
bool calibrationLock = false; 

void pressKeys(int mode, int pattern) {
  if (mode == 0) { // --- SET 0: ARROW KEYS ---
    switch (pattern) {
      case 0b0001: bleKeyboard.press(KEY_LEFT_ARROW);  break;
      case 0b0010: bleKeyboard.press(KEY_DOWN_ARROW);  break;
      case 0b0100: bleKeyboard.press(KEY_UP_ARROW);    break;
      case 0b1000: bleKeyboard.press(KEY_RIGHT_ARROW); break;
    }
  } 
  else if (mode == 1) { // --- SET 1: MEDIA CONTROLS ---
    switch (pattern) {
      case 0b0001: bleKeyboard.press(KEY_MEDIA_PREVIOUS_TRACK); break;
      case 0b0010: bleKeyboard.press(KEY_MEDIA_PLAY_PAUSE);     break;
      case 0b0100: bleKeyboard.press(KEY_MEDIA_NEXT_TRACK);     break;
      case 0b1000: bleKeyboard.press(KEY_MEDIA_MUTE);           break;
    }
  }
  else if (mode == 2) { // --- SET 2: VOLUME CONTROLS ---
    switch (pattern) {
      case 0b0001: bleKeyboard.press(KEY_MEDIA_VOLUME_DOWN); break;
      case 0b0100: bleKeyboard.press(KEY_MEDIA_VOLUME_UP);   break;
      // Add more if needed!
    }
  }
}

void releaseKeys(int mode, int pattern) {
  if (mode == 0) { // --- SET 0: ARROW KEYS ---
    switch (pattern) {
      case 0b0001: bleKeyboard.release(KEY_LEFT_ARROW);  break;
      case 0b0010: bleKeyboard.release(KEY_DOWN_ARROW);  break;
      case 0b0100: bleKeyboard.release(KEY_UP_ARROW);    break;
      case 0b1000: bleKeyboard.release(KEY_RIGHT_ARROW); break;
    }
  } 
  else if (mode == 1) { // --- SET 1: MEDIA CONTROLS ---
    switch (pattern) {
      case 0b0001: bleKeyboard.release(KEY_MEDIA_PREVIOUS_TRACK); break;
      case 0b0010: bleKeyboard.release(KEY_MEDIA_PLAY_PAUSE);     break;
      case 0b0100: bleKeyboard.release(KEY_MEDIA_NEXT_TRACK);     break;
      case 0b1000: bleKeyboard.release(KEY_MEDIA_MUTE);           break;
    }
  }
  else if (mode == 2) { // --- SET 2: VOLUME CONTROLS ---
    switch (pattern) {
      case 0b0001: bleKeyboard.release(KEY_MEDIA_VOLUME_DOWN); break;
      case 0b0100: bleKeyboard.release(KEY_MEDIA_VOLUME_UP);   break;
    }
  }
}

void setup() {
  Serial.begin(115200);

  for (int i = 0; i < 4; i++) {
    smoothedADC[i] = analogRead(FINGERS[i]);
  }

  bleKeyboard.begin();
  
  // Set both LEDs as outputs
  pinMode(PIN_LED_OPEN, OUTPUT);
  pinMode(PIN_LED_CLOSE, OUTPUT);
  
  // Use INPUT_PULLUP for the switch
  pinMode(PIN_SW_OPEN, INPUT_PULLUP);
  pinMode(PIN_SW_CLOSE, INPUT_PULLUP);

  // 1. Define how many digits your display has
  byte numDigits = 4;
  
  // 2. Define the ESP32 pins connected to D1, D2, D3, D4 (Direct connection)
  byte digitPins[] = {25, 26, 27, 32}; 
  
  // 3. Define the ESP32 pins connected to Segments A, B, C, D, E, F, G (Through 220-ohm resistors)
  // Notice there are only 7 pins here because we dropped the DP!
  byte segmentPins[] = {13, 14, 16, 17, 18, 19, 21}; 
  
  // 4. Crucial Settings for your specific hardware
  byte hardwareConfig = COMMON_CATHODE; // Your display type
  bool resistorsOnSegments = true;      // You have resistors on A-G
  bool updateWithDelays = false;        // Keep false for smooth ESP32 running
  bool leadingZeros = true;            // True = "0012", False = "  12"
  bool disableDecPoint = true;          // Set to TRUE because we dropped the DP wire

  // Initialize the display with all our settings
  sevseg.begin(hardwareConfig, numDigits, digitPins, segmentPins, resistorsOnSegments,
  updateWithDelays, leadingZeros, disableDecPoint);
  
  // Set brightness (0 to 100). 90 is usually a good sweet spot.
  sevseg.setBrightness(90); 
}

void loop() {
  bool isCalibratingOpen = (digitalRead(PIN_SW_OPEN) == LOW);
  bool isCalibratingClose = (digitalRead(PIN_SW_CLOSE) == LOW);

  // --- STATE 1: CALIBRATE OPEN ---
  if (isCalibratingOpen && !calibrationLock) {
    Serial.println("Calibrating OPEN hand in 3 seconds...");
    // Pass '0' for mode, and pass the specific OPEN LED pin
    runCalibration(0, PIN_LED_OPEN); 
    calibrationLock = true; 
  } 
  
  // --- STATE 2: CALIBRATE CLOSE ---
  else if (isCalibratingClose && !calibrationLock) {
    Serial.println("Calibrating CLOSED hand in 3 seconds...");
    // Pass '1' for mode, and pass the specific CLOSE LED pin
    runCalibration(1, PIN_LED_CLOSE); 
    calibrationLock = true; 
  } 
  
  // --- STATE 3: NORMAL OPERATION ---
  else if (!isCalibratingOpen && !isCalibratingClose) {
    static unsigned long timer = millis();

    calibrationLock = false; 

    if (millis() - timer >= 50) {
      timer = millis();
      int seven_segment = 0;
      for (int i = 0; i < 4; i++) {
        int rawADC = analogRead(FINGERS[i]);

        smoothedADC[i] = (SMOOTHING * rawADC) + ((1.0 - SMOOTHING) * smoothedADC[i]);
        int constrainedADC = constrain((int)smoothedADC[i], minVals[i], maxVals[i]);
        float pcVal = map(constrainedADC, minVals[i], maxVals[i], 0, 1000) / 10.0;

        int displayVal = map(constrainedADC, minVals[i], maxVals[i], 0, 9);
        seven_segment += displayVal * pow(10, 3-i);

        // Serial.print("F"); Serial.print(i+1); Serial.print(": ");
        // Serial.print(displayVal); Serial.print(" | ");
        // Serial.print(pcVal); Serial.print("%   ");

        pcVals[i] = pcVal;
      }

      // Serial.println();
      sevseg.setNumber(seven_segment); 
    }
    
    sevseg.refreshDisplay(); 

    // Check if Bluetooth is connected to your laptop/phone
    if (bleKeyboard.isConnected()) {
      int currentPattern = 0;

      // 1. Update true state & build RAW bitmask
      for (int i = 0; i < 4; i++) {
        if (pcVals[i] < 30.0) fingerState[i] = true;
        else if (pcVals[i] > 50.0) fingerState[i] = false;
        
        if (fingerState[i]) currentPattern |= (1 << i);
      }

      // 2. CHECK FOR MOVEMENT
      if (currentPattern != latestPattern) {
        latestPattern = currentPattern;
        patternTimer = millis(); // Hand is moving! Reset stopwatch.
      }

      // 3. THE SETTLE TIMER
      // Has the hand been perfectly still for 150ms?
      if (millis() - patternTimer > SETTLE_TIME) {
        
        // 4. Act ONLY if this settled pattern is a new one
        if (latestPattern != stablePattern) {

          pushGesture(latestPattern); // Push the CONFIRMED gesture to history

          Serial.print(history[0], BIN); Serial.print(":");
          Serial.print(history[1], BIN); Serial.print(":");
          Serial.print(history[2], BIN); Serial.print(":");
          Serial.println(history[3], BIN);

          // ==========================================
          // COMBO: The Rickroll
          // ==========================================
          if (history[2] == 0b1011 && history[3] == 0b1111) {
            Serial.println("RICKROLL INITIATED! May God have mercy on their soul.");

            bleKeyboard.press(KEY_LEFT_GUI); 
            bleKeyboard.press('r');
            delay(100); 
            bleKeyboard.releaseAll(); 

            delay(400); 

            bleKeyboard.print("https://www.youtube.com/watch?v=dQw4w9WgXcQ");
            delay(1000); // 1 second delay to ensure typing finishes before Enter
            bleKeyboard.write(KEY_RETURN);

            clearHistory(); 
          }
          
          // ==========================================
          // THE MODE SWITCHER
          // ==========================================
          else if (latestPattern == 0b0011) {
            releaseKeys(currentMode, stablePattern); // Release old keys before switching
            
            currentMode++;
            if (currentMode >= TOTAL_MODES) {
              currentMode = 0;
            }
            
            Serial.print("Mode Switched to: ");
            Serial.println(currentMode);
            
            int modeDisplay = currentMode * 1111;
            sevseg.setNumber(modeDisplay); 
            sevseg.refreshDisplay(); 

            stablePattern = latestPattern; // Update stable memory
            delay(500); // Optional hard pause to let the user open their hand
            return;
          }

          // ==========================================
          // NORMAL PRESS / RELEASE
          // ==========================================
          else {
            releaseKeys(currentMode, stablePattern);
            pressKeys(currentMode, latestPattern);
          }

          // Update our officially confirmed state
          stablePattern = latestPattern;
        }
      }

      // 5. COMBO TIMEOUT (Happens continuously in the background)
      if (millis() - lastGestureTime > 3000) {
        clearHistory();
      }
    }
  }
}

// --- THE CALIBRATION ROUTINE ---
// Now it takes 'ledPin' so it knows which light to flash!
void runCalibration(int mode, int ledPin) {
  // 1. Blink the SPECIFIC LED 3 times
  for (int i = 0; i < 3; i++) {
    digitalWrite(ledPin, HIGH);
    delay(333);
    digitalWrite(ledPin, LOW);
    delay(333);
  }

  // 2. Turn it on solid for the 5-second recording phase
  digitalWrite(ledPin, HIGH);
  Serial.println("RECORDING... HOLD HAND STILL!");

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

  // 3. The Math Phase
  for (int i = 0; i < 4; i++) {
    int average = sums[i] / readingCount;
    
    if (mode == 0) { // OPEN
      maxVals[i] = average - BUFFER; 
    } else if (mode == 1) { // CLOSE
      minVals[i] = average + BUFFER; 
    }
  }

  // Done! Turn the specific LED off.
  digitalWrite(ledPin, LOW);
  Serial.println("CALIBRATION COMPLETE. RETURN SWITCH TO MIDDLE.");
}