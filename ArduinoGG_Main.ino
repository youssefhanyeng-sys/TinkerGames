// =====================================================================
// ARDUINO B — MAIN CONTROLLER  |  NUCLEAR BALL SORTING GAME
// =====================================================================

#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include <Servo.h>

LiquidCrystal_I2C lcd(0x27, 16, 2);

// ── Pin Definitions ───────────────────────────────────────────────────
#define IR_PIN            2     
#define TARGET1_PIN      A0    
#define TARGET2_PIN      A6    
#define TARGET3_PIN      A7    
#define POT_DC_SPEED_PIN A1    
#define POT_AIM_PIN      A2    
#define DC_MOTOR_PWM_PIN  5    
#define REACTOR_PWM_PIN   6    
#define AIM_SERVO_PIN    10    
#define LIFT_SERVO_PIN    9    
#define RESET_SERVO_PIN   3    

Servo aimServo, liftServo, resetServo;

// ── Constants ────────────────────────────────────────────────────────
const int LIFT_STOP      = 90;
const int LIFT_FORWARD   = 180;
const int LIFT_DELAY_MS  = 1000;
const int LIFT_RUN_MS    = 1700;

const int RESET_SERVO_REST   = 0;
const int RESET_SERVO_ACTIVE = 120;
const int RESET_HOLD_MS      = 600;

const int THRESHOLD1 = 35;
const int THRESHOLD2 = 450;
const int THRESHOLD3 = 100;
const int PIEZO_COOLDOWN_MS = 400; // Hard lockout to prevent piezo ringing false hits

// ── Variables ────────────────────────────────────────────────────────
int score = 0, totalHits = 0, hitsAtLastIR = 0;
int prev1 = 0, prev2 = 0, prev3 = 0;
unsigned long lastHitTime1 = 0, lastHitTime2 = 0, lastHitTime3 = 0;
bool lastIR = HIGH;

String colorCommand = "NONE";
int reactorLevel = 0;
float filteredAim = 90.0;
int lastAimAngle = 90;

unsigned long lastLCDUpdate = 0;
bool resetActive = false;
unsigned long resetStartTime = 0;
int irTriggerCount = 0; // Tracks how many balls have been shot

// ── IR State Machine ─────────────────────────────────────────────────
#define IR_STATE_IDLE     0
#define IR_STATE_WAITING  1
#define IR_STATE_LIFTING  2

int irState = IR_STATE_IDLE;
unsigned long irStateTimer = 0;
String serialBuffer = "";

// =====================================================================
// SETUP
// =====================================================================
void setup() {
  Serial.begin(9600); 

  lcd.init();
  lcd.backlight();
  lcd.setCursor(0, 0);
  lcd.print("NUCLEAR PROJECT");

  aimServo.attach(AIM_SERVO_PIN);
  liftServo.attach(LIFT_SERVO_PIN);
  resetServo.attach(RESET_SERVO_PIN);

  aimServo.write(90);
  liftServo.write(LIFT_STOP);   
  resetServo.write(RESET_SERVO_REST);

  pinMode(DC_MOTOR_PWM_PIN, OUTPUT);
  analogWrite(DC_MOTOR_PWM_PIN, 0);

  pinMode(REACTOR_PWM_PIN, OUTPUT);
  setReactorLevel(0);

  pinMode(IR_PIN, INPUT_PULLUP);

  prev1 = analogRead(TARGET1_PIN);
  prev2 = analogRead(TARGET2_PIN);
  prev3 = analogRead(TARGET3_PIN);

  delay(1500);
  lcd.clear();
}

void setReactorLevel(int newLevel) {
  reactorLevel = constrain(newLevel, 0, 5);
  analogWrite(REACTOR_PWM_PIN, reactorLevel * 51);
}

// =====================================================================
// ZERO-DELAY SERIAL READ
// =====================================================================
void processHardwareSerial() {
  while (Serial.available() > 0) {
    char c = Serial.read();
    if (c == '\n' || c == '\r') {
      if (serialBuffer.length() > 0) {
        int colonIndex = serialBuffer.indexOf(':');
        String cmd = (colonIndex != -1) ? serialBuffer.substring(0, colonIndex) : serialBuffer;
        cmd.trim();
        
        if (cmd == "RED" || cmd == "GREEN" || cmd == "UNKN") {
          colorCommand = cmd;
        }
      }
      serialBuffer = "";
    } else {
      serialBuffer += c;
    }
  }
}

// =====================================================================
// ZERO-DELAY MOTOR & SERVO CONTROL
// =====================================================================
void runSubsystems() {
  int potVal = analogRead(POT_DC_SPEED_PIN);
  int potPWM = (potVal < 341) ? 0 : (potVal < 682) ? 170 : 255;
  analogWrite(DC_MOTOR_PWM_PIN, potPWM);

  filteredAim = (filteredAim * 8.0 + (float)analogRead(POT_AIM_PIN) * 2.0) / 10.0;
  int targetAngle = map((int)filteredAim, 0, 1023, 0, 180);
  if (abs(targetAngle - lastAimAngle) > 2) { 
    aimServo.write(targetAngle);
    lastAimAngle = targetAngle;
  }

  // Reset Servo Non-Blocking Timer
  if (resetActive && (millis() - resetStartTime >= RESET_HOLD_MS)) {
    resetServo.write(RESET_SERVO_REST);
    resetActive = false;
  }

  // Piezos (Now with strict hardware cooldowns)
  checkPiezo(TARGET1_PIN, prev1, lastHitTime1, THRESHOLD1);
  checkPiezo(TARGET2_PIN, prev2, lastHitTime2, THRESHOLD2);
  checkPiezo(TARGET3_PIN, prev3, lastHitTime3, THRESHOLD3);
}

void checkPiezo(int pin, int &prev, unsigned long &lastHitTime, int threshold) {
  int current = analogRead(pin);
  
  // Only evaluate if the piezo has cooled down from the last strike
  if (millis() - lastHitTime > PIEZO_COOLDOWN_MS) {
    int diff = abs(current - prev);
    if (diff > threshold) {
      totalHits++;
      lastHitTime = millis(); // Trigger cooldown
    }
  }
  prev = current;
}

// =====================================================================
// ZERO-DELAY LCD REFRESH
// =====================================================================
void updateLCD() {
  if (millis() - lastLCDUpdate < 150) return;
  lastLCDUpdate = millis();

  lcd.setCursor(0, 0);
  if (colorCommand == "GREEN") lcd.print("GRN ");
  else if (colorCommand == "RED") lcd.print("RED ");
  else lcd.print("--- ");
  
  lcd.print("Sc:"); lcd.print(score); 
  lcd.print(" H:"); lcd.print(totalHits); lcd.print("  ");

  lcd.setCursor(0, 1);
  if (colorCommand == "GREEN") lcd.print("DONT SHOOT ");
  else if (colorCommand == "RED") lcd.print("SHOOT!     ");
  else lcd.print("---        ");
  
  lcd.print("Sp:"); lcd.print(reactorLevel); lcd.print(" ");
}

// =====================================================================
// MAIN LOOP
// =====================================================================
void loop() {
  processHardwareSerial();
  runSubsystems();
  updateLCD();

  bool rawIR = digitalRead(IR_PIN);
  if (rawIR != lastIR) {
    delay(10); 
    rawIR = digitalRead(IR_PIN); 
  }
  bool currentIR = rawIR;

  switch (irState) {
    
    case IR_STATE_IDLE:
      if (lastIR == HIGH && currentIR == LOW && (colorCommand == "RED" || colorCommand == "GREEN")) {
        hitsAtLastIR = totalHits;
        irTriggerCount++; // Increment the counter for every ball dropped
        
        // Trigger the reset servo only every 3rd ball
        if (irTriggerCount >= 3) {
          if (!resetActive) {
            resetServo.write(RESET_SERVO_ACTIVE);
            resetActive = true;
            resetStartTime = millis();
          }
          irTriggerCount = 0; // Reset counter after firing
        }

        irStateTimer = millis();
        irState = IR_STATE_WAITING;
      }
      break;

    case IR_STATE_WAITING: 
      if (millis() - irStateTimer >= LIFT_DELAY_MS) {
        liftServo.write(LIFT_FORWARD);
        irStateTimer = millis();
        irState = IR_STATE_LIFTING;
      }
      break;

    case IR_STATE_LIFTING: 
      if (millis() - irStateTimer >= LIFT_RUN_MS) {
        liftServo.write(LIFT_STOP);
        
        bool hitOccurred = (totalHits > hitsAtLastIR);
        if (colorCommand == "RED") {
          if (hitOccurred) { score++; setReactorLevel(reactorLevel - 1); } 
          else { setReactorLevel(reactorLevel + 1); }
        } else if (colorCommand == "GREEN") {
          if (hitOccurred) { setReactorLevel(reactorLevel + 1); } 
          else { score++; setReactorLevel(reactorLevel - 1); }
        }

        colorCommand = "NONE"; 
        irState = IR_STATE_IDLE; 
      }
      break;
  }
  
  lastIR = currentIR;
}