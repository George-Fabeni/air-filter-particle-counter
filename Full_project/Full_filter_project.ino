/*
  Purificador de ar — ESP32 (WROOM-32U ou C3 SuperMini) — v2: DHT22 (AM2302) + conversor LM2596

  - PMS5003 (UART)  -> PM1.0 / PM2.5 / PM10 em µg/m³  (USE_PMS em config.h)
  - DHT22 (1 fio)   -> temperatura e umidade (só leitura/histórico)
  - Fan 4 fios      -> PWM 25 kHz (LEDC) + tacômetro (interrupção)
  - LCD 1602        -> OPCIONAL (USE_LCD em config.h; desligado nesta montagem)
  - Histórico       -> 1 registro/min em LittleFS (2 arquivos em rodízio, 15 a 30 dias)
  - Filtro          -> massa de PM2.5 que passou pelo filtro (acumulada, persistente)
  - Wi-Fi           -> dashboard em http://purificador.local (ou pelo IP que o Serial mostra a cada 5 s)

  Bibliotecas (Gerenciador de Bibliotecas): "DHT sensor library" (Adafruit) + "Adafruit Unified Sensor".
  Só se ligar a tela (USE_LCD 1): "LiquidCrystal". O resto já vem com o core ESP32 (v2.x ou v3.x).
  Esquema de ligação e conferência das tensões: ESQUEMA.md e esquema.png desta pasta.
  Placa: ESP32 Dev Module (WROOM) / ESP32C3 Dev Module (SuperMini, "USB CDC On Boot: Enabled").
  Partição: a padrão (Default 4MB with spiffs) serve para o LittleFS.
*/
#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <ESPmDNS.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <DHT.h>
#include <time.h>
#include <sys/time.h>
#include <functional>

#include "config.h"
#include "logic.h"
#include "webpage.h"

#if USE_LCD
#include <LiquidCrystal.h>
#endif

// ============================================================================
// Estado global
// ============================================================================
#if USE_LCD
LiquidCrystal lcd(LCD_RS, LCD_E, LCD_D4, LCD_D5, LCD_D6, LCD_D7);
#endif
DHT dht(DHT_PIN, DHT22);
WebServer server(80);
Preferences prefs;

struct Settings {
  bool  autoMode = true;
  float manual   = 40;
  float lo       = PM_LOW_DEFAULT;
  float hi       = PM_HIGH_DEFAULT;
  float dmin     = DUTY_MIN_DEFAULT;
} cfg;

// --- PMS5003
PmsParser pmsParser;
PmsData   pms = {};
uint32_t  lastPmsMs = 0;
bool      pmsSeen = false;
uint32_t  pmsBytes = 0;      // bytes recebidos do PMS (diagnóstico da fiação)

// --- DHT22
struct Env { float t = 0, rh = 0; bool ok = false; uint32_t ms = 0; } env;
uint32_t dhtFails = 0;

// --- Fan
volatile uint32_t tachPulses = 0;
volatile uint32_t tachLastUs = 0;
uint32_t tachRpm = 0;
FanController ctrl;
float appliedDuty = 0;
bool     fanTestOn = false;          // teste do fan (Serial: "f")
uint32_t fanTestT0 = 0;
static const float FAN_TEST_DUTY[] = {25, 50, 75, 100};

// --- Filtro
FilterModel filt;

// --- Média por minuto (para o histórico)
struct MinAcc {
  double pm1 = 0, pm25 = 0, pm10 = 0; uint32_t n = 0;
  void reset() { pm1 = pm25 = pm10 = 0; n = 0; }
} macc;

// --- Histórico (registro de 20 bytes)
struct __attribute__((packed)) Rec {
  uint32_t ts;                 // epoch (s)
  uint16_t pm1, pm25, pm10;    // µg/m³
  int16_t  t100;               // °C * 100
  uint16_t rh100;              // % * 100
  uint16_t p10;                // reservado (era a pressão do BME680; fica 0, mantém o formato do arquivo)
  uint16_t gas10;              // reservado (era o gás do BME680; fica 0)
  uint8_t  duty;               // %
  uint8_t  flags;              // bit0 = PMS ok, bit1 = DHT ok
};
static_assert(sizeof(Rec) == 20, "Rec deve ter 20 bytes");

const char* HIST_A = "/hist_a.bin";   // arquivo atual
const char* HIST_B = "/hist_b.bin";   // arquivo anterior
#define RAMBUF_MAX 16
Rec     ramBuf[RAMBUF_MAX];
uint8_t ramN = 0;

// --- Display / botão (só com USE_LCD)
#if USE_LCD
bool     lcdOn = false;
uint8_t  lcdPage = 0;
uint32_t lcdUntil = 0;
char     flashMsg[2][17] = {"", ""};
uint32_t flashUntil = 0;
uint32_t btnPressMs = 0;
bool     btnStable = false, btnRaw = false, btnResetDone = false;
uint32_t btnChangeMs = 0;
int      holdSecsLeft = -1;
#endif

uint32_t bootMs = 0;

// ============================================================================
// Utilidades
// ============================================================================
bool timeValid() { return time(nullptr) > 1735689600; }   // > 01/01/2025
uint32_t nowEpoch() { time_t t = time(nullptr); return t > 1735689600 ? (uint32_t)t : 0; }

CtrlParams ctrlParams() {
  CtrlParams p;
  p.lo = cfg.lo; p.hi = cfg.hi; p.dmin = cfg.dmin; p.dmax = DUTY_MAX;
  p.tauS = PM_TAU_S; p.slewUp = SLEW_UP_PCT_S; p.slewDown = SLEW_DOWN_PCT_S;
  p.failsafe = FAILSAFE_DUTY;
  return p;
}

bool pmsFresh() { return USE_PMS && pmsSeen && (millis() - lastPmsMs) < PMS_STALE_MS; }
bool pmsUsable() { return pmsFresh() && (millis() - bootMs) > PMS_WARMUP_S * 1000UL; }

// ============================================================================
// Persistência (Preferences/NVS)
// ============================================================================
void loadPrefs() {
  prefs.begin("purif", false);
  cfg.autoMode = prefs.getBool("auto", true);
  cfg.manual   = prefs.getFloat("man", 40);
  cfg.lo       = prefs.getFloat("lo", PM_LOW_DEFAULT);
  cfg.hi       = prefs.getFloat("hi", PM_HIGH_DEFAULT);
  cfg.dmin     = prefs.getFloat("dmin", DUTY_MIN_DEFAULT);
  filt.massUg  = prefs.getDouble("mass", 0.0);
  filt.secOn   = prefs.getDouble("secon", 0.0);
}
void saveCfg() {
  prefs.putBool("auto", cfg.autoMode);
  prefs.putFloat("man", cfg.manual);
  prefs.putFloat("lo", cfg.lo);
  prefs.putFloat("hi", cfg.hi);
  prefs.putFloat("dmin", cfg.dmin);
}
void saveFilter() {
  prefs.putDouble("mass", filt.massUg);
  prefs.putDouble("secon", filt.secOn);
}
void resetFilter() {
  filt.massUg = 0;
  filt.secOn = 0;
  saveFilter();
}

// ============================================================================
// Fan: PWM 25 kHz + tacômetro
// ============================================================================
void fanBegin() {
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcAttach(FAN_PWM_PIN, FAN_PWM_FREQ, FAN_PWM_BITS);
#else
  ledcSetup(0, FAN_PWM_FREQ, FAN_PWM_BITS);
  ledcAttachPin(FAN_PWM_PIN, 0);
#endif
}

void fanWrite(float pct) {
  if (pct < 0) pct = 0;
  if (pct > 100) pct = 100;
  uint32_t v = (uint32_t)lroundf(pct / 100.0f * ((1u << FAN_PWM_BITS) - 1));
#if ESP_ARDUINO_VERSION_MAJOR >= 3
  ledcWrite(FAN_PWM_PIN, v);
#else
  ledcWrite(0, v);
#endif
}

void IRAM_ATTR tachIsr() {
  uint32_t now = micros();
  if (now - tachLastUs >= TACH_MIN_US) {   // descarta pulsos espúrios do ruído de 25 kHz
    tachPulses = tachPulses + 1;   // (único escritor: a ISR)
    tachLastUs = now;
  }
}

// ============================================================================
// PMS5003
// ============================================================================
void pmsPoll() {
  while (Serial1.available()) {
    PmsData d;
    pmsBytes++;
    if (pmsParser.feed((uint8_t)Serial1.read(), d)) {
      pms = d;
      pmsSeen = true;
      lastPmsMs = millis();
      macc.pm1 += d.pm1; macc.pm25 += d.pm25; macc.pm10 += d.pm10; macc.n++;
    }
  }
}

// ============================================================================
// DHT22 (AM2302): 1 fio, uma leitura a cada DHT_PERIOD_MS (mínimo 2 s)
// ============================================================================
void dhtBegin() {
  dht.begin();
}

void dhtRead() {
  float h = dht.readHumidity();
  float t = dht.readTemperature();
  if (isnan(h) || isnan(t) || h < 0 || h > 100 || t < -40 || t > 80) {
    dhtFails++;
    if (millis() - env.ms > 30000UL) env.ok = false;   // sem leitura há 30 s: marca como inválido
    return;
  }
  env.t  = t + TEMP_OFFSET_C;
  env.rh = h;
  env.ok = true;
  env.ms = millis();
}

// ============================================================================
// Histórico em LittleFS
// ============================================================================
void histFlush() {
  if (!ramN) return;
  File f = LittleFS.open(HIST_A, "a");
  if (!f) return;
  f.write((const uint8_t*)ramBuf, ramN * sizeof(Rec));
  size_t sz = f.size();
  f.close();
  ramN = 0;
  if (sz >= (size_t)HIST_MAX_RECORDS * sizeof(Rec)) {   // rodízio: A vira B, B é apagado
    LittleFS.remove(HIST_B);
    LittleFS.rename(HIST_A, HIST_B);
  }
}

void histPush(const Rec& r) {
  if (ramN >= RAMBUF_MAX) {                 // flash indisponível: descarta o mais antigo
    memmove(&ramBuf[0], &ramBuf[1], (RAMBUF_MAX - 1) * sizeof(Rec));
    ramN = RAMBUF_MAX - 1;
  }
  ramBuf[ramN++] = r;
  if (ramN >= HIST_FLUSH_EVERY) histFlush();
}

void histForEach(const std::function<void(const Rec&)>& fn) {
  const char* files[2] = {HIST_B, HIST_A};
  static Rec blk[40];
  for (int k = 0; k < 2; k++) {
    File f = LittleFS.open(files[k], "r");
    if (!f) continue;
    while (true) {
      size_t got = f.read((uint8_t*)blk, sizeof(blk));
      size_t n = got / sizeof(Rec);
      if (!n) break;
      for (size_t i = 0; i < n; i++) fn(blk[i]);
      if (got < sizeof(blk)) break;
    }
    f.close();
  }
  for (uint8_t i = 0; i < ramN; i++) fn(ramBuf[i]);
}

void logMinute() {
  Rec r;
  memset(&r, 0, sizeof(r));
  r.ts = nowEpoch();
  if (macc.n) {
    r.pm1  = (uint16_t)lround(macc.pm1  / macc.n);
    r.pm25 = (uint16_t)lround(macc.pm25 / macc.n);
    r.pm10 = (uint16_t)lround(macc.pm10 / macc.n);
    r.flags |= 1;
  }
  if (env.ok && millis() - env.ms < 60000) {
    r.t100  = (int16_t)lround(env.t * 100);
    r.rh100 = (uint16_t)lround(env.rh * 100);
    r.flags |= 2;
  }
  r.duty = (uint8_t)lroundf(appliedDuty);
  macc.reset();
  if (r.ts == 0) return;                    // sem relógio ainda: não grava
  histPush(r);
}

#if USE_LCD
// ============================================================================
// Display LCD 1602
// ============================================================================
void lcdLine(uint8_t row, const char* s) {
  char b[17];
  snprintf(b, sizeof(b), "%-16s", s);
  lcd.setCursor(0, row);
  lcd.print(b);
}

void lcdSet(bool on) {
  if (on) {
    lcd.display();
    if (LCD_BL_PIN >= 0) digitalWrite(LCD_BL_PIN, HIGH);
  } else {
    lcd.clear();
    lcd.noDisplay();
    if (LCD_BL_PIN >= 0) digitalWrite(LCD_BL_PIN, LOW);
  }
  lcdOn = on;
}

void lcdRender() {
  if (!lcdOn) return;
  char a[24], b[24];
  uint32_t now = millis();

  if (now < flashUntil) { lcdLine(0, flashMsg[0]); lcdLine(1, flashMsg[1]); return; }

  if (holdSecsLeft >= 0) {                   // botão segurado: contagem para zerar o filtro
    lcdLine(0, "Zerar filtro?");
    snprintf(b, sizeof(b), "Segure %ds", holdSecsLeft);
    lcdLine(1, b);
    return;
  }

  switch (lcdPage) {
    case 0: {   // temperatura, umidade, PM2.5
      if (env.ok) {
        snprintf(a, sizeof(a), "%4.1fC  UR %2d%%", env.t, (int)lroundf(min(env.rh, 99.0f)));
        snprintf(b, sizeof(b), "PM2.5 %3d ug/m3", (int)pms.pm25);
      } else {
        snprintf(a, sizeof(a), "DHT22 sem leit.");
        snprintf(b, sizeof(b), "PM2.5 %3d ug/m3", (int)pms.pm25);
      }
      break;
    }
    case 1:     // partículas
      snprintf(a, sizeof(a), "PM2.5 %3d ug/m3", (int)pms.pm25);
      snprintf(b, sizeof(b), "PM1 %3d PM10 %3d", (int)pms.pm1, (int)pms.pm10);
      break;
    case 2:     // fan e filtro
      snprintf(a, sizeof(a), "Fan %3d%% %4drpm", (int)lroundf(appliedDuty), (int)tachRpm);
      snprintf(b, sizeof(b), "Filtro %3d%% %3dd",
               (int)min(filt.percent(FILTER_CAPACITY_G), 999.0f), (int)min(filt.days(), 999.0f));
      break;
    default: {  // rede
      bool sta = WiFi.status() == WL_CONNECTED;
      String ip = sta ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
      snprintf(a, sizeof(a), "%s", ip.c_str());
      snprintf(b, sizeof(b), "%s", sta ? "Wi-Fi: conectado" : "AP Purificador");
      break;
    }
  }
  lcdLine(0, a);
  lcdLine(1, b);
}

void showFlash(const char* l0, const char* l1, uint32_t ms) {
  snprintf(flashMsg[0], 17, "%s", l0);
  snprintf(flashMsg[1], 17, "%s", l1);
  flashUntil = millis() + ms;
  lcdUntil = max(lcdUntil, flashUntil);
  if (!lcdOn) lcdSet(true);
  lcdRender();
}

void buttonTick() {
  uint32_t now = millis();
  bool raw = digitalRead(BTN_PIN) == LOW;
  if (raw != btnRaw) { btnRaw = raw; btnChangeMs = now; }
  if (now - btnChangeMs > 30 && btnStable != btnRaw) {       // debounce 30 ms
    btnStable = btnRaw;
    if (btnStable) {
      btnPressMs = now;
      btnResetDone = false;
    } else {                                                  // soltou
      uint32_t held = now - btnPressMs;
      holdSecsLeft = -1;
      if (held < 3000) {                                      // clique curto
        if (!lcdOn) { lcdPage = 0; lcdSet(true); }
        else lcdPage = (lcdPage + 1) % 4;
        lcdUntil = now + LCD_SHOW_MS;
        lcdRender();
      } else if (lcdOn) {
        lcdUntil = now + LCD_SHOW_MS;
      }
    }
  }
  if (btnStable && !btnResetDone) {                           // clique longo: zera o filtro (10 s)
    uint32_t held = now - btnPressMs;
    if (held >= 3000) {
      if (!lcdOn) lcdSet(true);
      lcdUntil = now + LCD_SHOW_MS;
      int left = (int)((10000 - min(held, (uint32_t)10000) + 999) / 1000);
      if (left != holdSecsLeft) { holdSecsLeft = left; lcdRender(); }
      if (held >= 10000) {
        resetFilter();
        btnResetDone = true;
        holdSecsLeft = -1;
        showFlash("Filtro zerado!", "Sujeira = 0%", 2500);
      }
    }
  }
}
#endif  // USE_LCD

// ============================================================================
// Rotina de 1 s: controle do fan, tacômetro, filtro
// ============================================================================
void tick1s(float dtS) {
  // RPM
  noInterrupts();
  uint32_t pulses = tachPulses;
  tachPulses = 0;
  interrupts();
  tachRpm = (uint32_t)lroundf(pulses * 60.0f / TACH_PULSES_PER_REV / dtS);
  // Neste fan o TACH sai picotado pelo PWM quando o duty < 100 %: a contagem satura e nao e rpm real.
  if (appliedDuty < TACH_VALID_DUTY) tachRpm = 0;

  // Controle
  bool pmOk = pmsUsable();
  float pm = (float)pms.pm25;
  float duty;
  if (cfg.autoMode) {
    duty = ctrl.step(pm, pmOk, dtS, ctrlParams());
  } else {
    duty = cfg.manual;
    ctrl.duty = duty; ctrl.dutyInit = true;
  }
#ifdef FAN_FIXED_DUTY
  duty = FAN_FIXED_DUTY;                     // fan fixo (ignora modo auto/manual da página)
#endif
  if (fanTestOn) {                           // teste manual: 25/50/75/100 % por 6 s cada
    uint32_t el = millis() - fanTestT0;
    uint8_t idx = el / 6000;
    if (idx >= 4) {
      fanTestOn = false;
      Serial.println(F("[teste do fan] terminado, voltando ao controle normal"));
    } else {
      duty = FAN_TEST_DUTY[idx];
      if (duty >= TACH_VALID_DUTY) Serial.printf("[teste do fan] PWM %3.0f%% -> %lu rpm\n", duty, (unsigned long)tachRpm);
      else Serial.printf("[teste do fan] PWM %3.0f%% -> rpm n/d (o TACH so e confiavel com o fan em 100%%)\n", duty);
    }
  }
  appliedDuty = duty;
  fanWrite(duty);

  // Sujeira do filtro: Q(duty) * PM2.5 * dt
  float q = flowFromDuty(FLOW_TABLE, FLOW_TABLE_N, duty);
  filt.accumulate(q, pm, dtS, pmOk, FILTER_CAPTURE_EFF);
}

// ============================================================================
// Autoteste (roda 25 s após ligar e quando você digita "d" no Serial Monitor)
// "f" no Serial Monitor roda o teste do fan (25/50/75/100 %).
// ============================================================================
void printDiag() {
  Serial.println(F("\n=========== AUTOTESTE ==========="));

  // PMS5003
#if !USE_PMS
  Serial.println(F("PMS5003 : DESATIVADO (USE_PMS 0 em config.h)"));
#else
  if (pmsParser.okFrames > 0)
    Serial.printf("PMS5003 : OK (%lu leituras validas, PM2.5 = %u ug/m3)\n", (unsigned long)pmsParser.okFrames, pms.pm25);
  else if (pmsBytes > 0)
    Serial.printf("PMS5003 : chegam bytes (%lu) mas nenhum pacote valido -> confira GND comum e o fio TX do PMS no GPIO%d\n",
                  (unsigned long)pmsBytes, PMS_RX_PIN);
  else
    Serial.printf("PMS5003 : NENHUM dado -> confira 5V/GND do PMS (a ventoinha interna deve girar) e o fio TX do PMS no GPIO%d\n",
                  PMS_RX_PIN);
#endif

  // DHT22
  if (env.ok)
    Serial.printf("DHT22   : OK (%.1f C, %.0f %%, falhas ate agora: %lu)\n", env.t, env.rh, (unsigned long)dhtFails);
  else
    Serial.printf("DHT22   : SEM leitura (falhas: %lu) -> confira + (3,3 V), - e o fio DATA no GPIO%d; rode o teste 01_teste_dht22\n",
                  (unsigned long)dhtFails, DHT_PIN);

  // Fan
  if (appliedDuty >= TACH_VALID_DUTY) Serial.printf("Fan     : PWM %.0f%% -> %lu rpm", appliedDuty, (unsigned long)tachRpm);
  else Serial.printf("Fan     : PWM %.0f%% -> rpm n/d (o TACH so e confiavel com o fan em 100%%; use o comando f)", appliedDuty);
  if (appliedDuty >= TACH_VALID_DUTY && tachRpm == 0)
    Serial.printf("  <- SEM pulsos de TACH: confira o fio do TACH no GPIO%d, o GND do fan e os 12 V", TACH_PIN);
  Serial.println();

  // Rede / hora
  bool sta = WiFi.status() == WL_CONNECTED;
  Serial.printf("Wi-Fi   : %s, IP %s\n", sta ? "conectado a rede de casa" : "modo AP (rede Purificador)",
                (sta ? WiFi.localIP() : WiFi.softAPIP()).toString().c_str());
  Serial.printf("Hora    : %s\n", timeValid() ? "sincronizada" : "ainda sem relogio (o historico so grava com hora)");
  Serial.printf("Filtro  : %.1f %% da capacidade\n", filt.percent(FILTER_CAPACITY_G));
  Serial.println(F("Comandos: d = autoteste, f = teste do fan"));
  Serial.println(F("=================================\n"));
}

void serialCommands() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == 'd' || c == 'D') printDiag();
    else if (c == 'f' || c == 'F') {
      fanTestOn = true;
      fanTestT0 = millis();
      Serial.println(F("[teste do fan] 25%, 50%, 75% e 100%, 6 s cada"));
    }
  }
}

// ============================================================================
// Web
// ============================================================================
void handleRoot() { server.send_P(200, "text/html; charset=utf-8", INDEX_HTML); }

void handleStatus() {
  char b[700];
  bool envOk = env.ok;
  snprintf(b, sizeof(b),
    "{\"ts\":%lu,\"synced\":%s,\"pm_ok\":%s,\"pm1\":%u,\"pm25\":%u,\"pm10\":%u,"
    "\"t\":%.2f,\"rh\":%.1f,\"env_ok\":%s,"
    "\"duty\":%.0f,\"rpm\":%lu,\"flow\":%.0f,"
    "\"filter_pct\":%.1f,\"filter_g\":%.3f,\"filter_days\":%.1f,\"filter_cap_g\":%.1f,"
    "\"cfg\":{\"auto\":%s,\"manual\":%.0f,\"lo\":%.0f,\"hi\":%.0f,\"min\":%.0f}}",
    (unsigned long)nowEpoch(), timeValid() ? "true" : "false", pmsFresh() ? "true" : "false",
    (unsigned)pms.pm1, (unsigned)pms.pm25, (unsigned)pms.pm10,
    envOk ? env.t : 0.0f, envOk ? env.rh : 0.0f,
    envOk ? "true" : "false",
    appliedDuty, (unsigned long)tachRpm, flowFromDuty(FLOW_TABLE, FLOW_TABLE_N, appliedDuty),
    filt.percent(FILTER_CAPACITY_G), (float)(filt.massUg / 1e6), filt.days(), (float)FILTER_CAPACITY_G,
    cfg.autoMode ? "true" : "false", cfg.manual, cfg.lo, cfg.hi, cfg.dmin);
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", b);
}

void handleSet() {
  Settings n = cfg;
  if (server.hasArg("mode"))   n.autoMode = server.arg("mode") != "0";
  if (server.hasArg("manual")) n.manual   = server.arg("manual").toFloat();
  if (server.hasArg("lo"))     n.lo       = server.arg("lo").toFloat();
  if (server.hasArg("hi"))     n.hi       = server.arg("hi").toFloat();
  if (server.hasArg("min"))    n.dmin     = server.arg("min").toFloat();
  if (n.manual < 0 || n.manual > 100 || n.lo < 0 || n.hi > 500 || n.hi < n.lo + 5 ||
      n.dmin < 10 || n.dmin > 100) {
    server.send(400, "text/plain", "manual 0-100, min 10-100, maximo >= minimo+5 e <= 500");
    return;
  }
  cfg = n;
  saveCfg();
  server.send(200, "application/json", "{\"ok\":true}");
}

void handleTime() {
  if (!timeValid() && server.hasArg("epoch")) {
    struct timeval tv;
    tv.tv_sec = (time_t)server.arg("epoch").toInt();   // epoch UTC enviado pelo navegador
    tv.tv_usec = 0;
    if (tv.tv_sec > 1735689600) settimeofday(&tv, nullptr);
  }
  server.send(200, "application/json", "{\"ok\":true}");
}

void handleFilterReset() {
  resetFilter();
  server.send(200, "application/json", "{\"ok\":true}");
}

void handleHistory() {
  long hrs = server.arg("hours").toInt();
  if (hrs <= 0) hrs = 24;
  if (hrs > 720) hrs = 720;
  bool csv = server.arg("fmt") == "csv";
  uint32_t now = nowEpoch();
  uint32_t from = now > (uint32_t)hrs * 3600UL ? now - (uint32_t)hrs * 3600UL : 0;

  // Passo 1: quantos registros no período
  uint32_t n = 0;
  histForEach([&](const Rec& r) { if (r.ts && r.ts >= from) n++; });
  uint32_t stride = 1;
  if (!csv && n > HIST_API_MAX_POINTS) stride = (n + HIST_API_MAX_POINTS - 1) / HIST_API_MAX_POINTS;

  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.sendHeader("Cache-Control", "no-store");
  if (csv) {
    server.sendHeader("Content-Disposition", "attachment; filename=purificador.csv");
    server.send(200, "text/csv", "");
    server.sendContent("epoch_utc,pm1,pm25,pm10,temp_c,umidade_pct,fan_pct\n");
  } else {
    server.send(200, "application/json", "");
    server.sendContent("{\"rows\":[");
  }

  struct Acc { double pm1 = 0, pm25 = 0, pm10 = 0, t = 0, rh = 0, d = 0; uint32_t ts = 0, c = 0; } a;
  String out;
  out.reserve(1100);
  bool first = true;
  auto emit = [&]() {
    if (!a.c) return;
    char line[120];
    double k = 1.0 / a.c;
    if (csv)
      snprintf(line, sizeof(line), "%lu,%.0f,%.0f,%.0f,%.2f,%.1f,%.0f\n", (unsigned long)a.ts,
               a.pm1 * k, a.pm25 * k, a.pm10 * k, a.t * k, a.rh * k, a.d * k);
    else
      snprintf(line, sizeof(line), "%s[%lu,%.0f,%.0f,%.0f,%.2f,%.1f,%.0f]", first ? "" : ",",
               (unsigned long)a.ts, a.pm1 * k, a.pm25 * k, a.pm10 * k, a.t * k, a.rh * k, a.d * k);
    first = false;
    out += line;
    if (out.length() > 1000) { server.sendContent(out); out = ""; }
    a = Acc();
  };

  histForEach([&](const Rec& r) {
    if (!r.ts || r.ts < from) return;
    a.pm1 += r.pm1; a.pm25 += r.pm25; a.pm10 += r.pm10;
    a.t += r.t100 / 100.0; a.rh += r.rh100 / 100.0;
    a.d += r.duty; a.ts = r.ts; a.c++;
    if (a.c >= stride) emit();
  });
  emit();
  if (!csv) out += "]}";
  if (out.length()) server.sendContent(out);
  server.sendContent("");   // fecha a resposta "chunked"
}

void wifiBegin() {
  WiFi.setHostname(HOSTNAME);
  WiFi.setAutoReconnect(true);
  bool sta = false;
  if (strlen(WIFI_SSID)) {
    WiFi.mode(WIFI_STA);
#ifdef WIFI_TX_POWER
    WiFi.setTxPower(WIFI_TX_POWER);
#endif
    WiFi.begin(WIFI_SSID, WIFI_PASS);
    uint32_t t0 = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - t0 < 15000) delay(250);
    sta = WiFi.status() == WL_CONNECTED;
  }
  if (!sta) {                      // fallback: cria a própria rede (e segue tentando a de casa, se houver)
    WiFi.mode(strlen(WIFI_SSID) ? WIFI_AP_STA : WIFI_AP);
#ifdef WIFI_TX_POWER
    WiFi.setTxPower(WIFI_TX_POWER);
#endif
    WiFi.softAP(AP_SSID, AP_PASS);
  }
  configTime(TZ_OFFSET_S, 0, "a.st1.ntp.br", "pool.ntp.org");
  if (MDNS.begin(HOSTNAME)) MDNS.addService("http", "tcp", 80);
  Serial.printf("Wi-Fi: %s  IP: %s\n", sta ? "STA" : "AP",
                (sta ? WiFi.localIP() : WiFi.softAPIP()).toString().c_str());
}

// ============================================================================
// setup / loop
// ============================================================================
void setup() {
  Serial.begin(115200);
#if ARDUINO_USB_CDC_ON_BOOT
  Serial.setTxTimeoutMs(0);   // sem PC conectado (alimentado pelo buck), o Serial não pode travar o loop
#endif
  bootMs = millis();

  loadPrefs();

  // Fan primeiro (assume duty de segurança enquanto o resto inicia)
  fanBegin();
#ifdef FAN_FIXED_DUTY
  fanWrite(FAN_FIXED_DUTY);
  appliedDuty = FAN_FIXED_DUTY;
#else
  fanWrite(FAILSAFE_DUTY);
  appliedDuty = FAILSAFE_DUTY;
#endif
  pinMode(TACH_PIN, INPUT_PULLUP);   // tacômetro é coletor aberto: pull-up interno (~45 kΩ) basta
  attachInterrupt(digitalPinToInterrupt(TACH_PIN), tachIsr, FALLING);

#if USE_LCD
  pinMode(BTN_PIN, INPUT_PULLUP);
  if (LCD_BL_PIN >= 0) pinMode(LCD_BL_PIN, OUTPUT);
  lcd.begin(16, 2);
  lcdSet(false);
#endif

#if USE_PMS
  Serial1.begin(9600, SERIAL_8N1, PMS_RX_PIN, PMS_TX_PIN);   // só RX ligado quando PMS_TX_PIN = -1
#endif
#if USE_PMS && PMS_TX_PIN >= 0
  const uint8_t pmsActive[] = {0x42, 0x4D, 0xE1, 0x00, 0x01, 0x70};   // modo ativo (padrão)
  Serial1.write(pmsActive, sizeof(pmsActive));
#endif

  dhtBegin();

  if (!LittleFS.begin(true)) Serial.println(F("LittleFS falhou: historico indisponivel"));

  wifiBegin();
  server.on("/", HTTP_GET, handleRoot);
  server.on("/api/status", HTTP_GET, handleStatus);
  server.on("/api/history", HTTP_GET, handleHistory);
  server.on("/api/set", HTTP_ANY, handleSet);
  server.on("/api/time", HTTP_ANY, handleTime);
  server.on("/api/filter_reset", HTTP_POST, handleFilterReset);
  server.begin();
}

void loop() {
  static uint32_t tSec = 0, tDht = 0, tLog = 0, tSave = 0, tDbg = 0;
#if USE_LCD
  static uint32_t tLcd = 0;
#endif
  static bool diagDone = false;
  uint32_t now = millis();

  server.handleClient();
  serialCommands();
#if USE_PMS
  pmsPoll();
#endif
#if USE_LCD
  buttonTick();
#endif

  if (now - tSec >= 1000) {
    float dt = (now - tSec) / 1000.0f;
    if (tSec == 0) dt = 1.0f;
    tSec = now;
    tick1s(dt);
  }
  if (now - tDht >= DHT_PERIOD_MS) { tDht = now; dhtRead(); }
  if (now - tLog >= LOG_PERIOD_MS) { tLog = now; logMinute(); }
  if (now - tSave >= SAVE_PERIOD_MS) { tSave = now; saveFilter(); histFlush(); }

#if USE_LCD
  if (now - tLcd >= 250) {
    tLcd = now;
    if (lcdOn && (int32_t)(now - lcdUntil) >= 0 && holdSecsLeft < 0 && !btnStable) lcdSet(false);
    else lcdRender();
  }
#endif

  if (!diagDone && now - bootMs > 25000) { diagDone = true; printDiag(); }

  if (now - tDbg >= 5000) {
    tDbg = now;
    bool sta = WiFi.status() == WL_CONNECTED;
    char pmTxt[40];
    if (pmsFresh()) snprintf(pmTxt, sizeof(pmTxt), "PM1=%u PM2.5=%u PM10=%u", pms.pm1, pms.pm25, pms.pm10);
    else snprintf(pmTxt, sizeof(pmTxt), "PMS=sem sinal");
    char rpmTxt[16];
    if (appliedDuty >= TACH_VALID_DUTY) snprintf(rpmTxt, sizeof(rpmTxt), "%lurpm", (unsigned long)tachRpm);
    else snprintf(rpmTxt, sizeof(rpmTxt), "rpm n/d");
    Serial.printf("%s | T=%.1f C UR=%.0f%%%s | fan=%.0f%% %s | filtro=%.1f%% | hora=%s | http://%s\n",
                  pmTxt, env.t, env.rh, env.ok ? "" : " (DHT sem leitura)", appliedDuty,
                  rpmTxt, filt.percent(FILTER_CAPACITY_G), timeValid() ? "ok" : "sem",
                  (sta ? WiFi.localIP() : WiFi.softAPIP()).toString().c_str());
  }
}
