// config.h — tudo que você pode querer ajustar fica aqui.
#pragma once
#include "logic.h"

// ============================ Opcoes do projeto ==============================
// USE_PMS 1 = usa o PMS5003 e controla o fan pelo PM2.5. USE_PMS 0 = sem PMS (ex.: sensor em reparo).
#define USE_PMS         1
// Fan em velocidade fixa (ignora o PM2.5 e a pagina web). Para usar, tire as barras da linha abaixo.
// #define FAN_FIXED_DUTY  20.0f

// ============================ Wi-Fi ==========================================
// Rede da sua casa (para o celular acessar pelo roteador e para o relógio via NTP).
// Se ficar vazio, ou se não conectar em 15 s, o ESP32 cria o próprio Wi-Fi (AP).
#define WIFI_SSID  ""
#define WIFI_PASS  ""
#define AP_SSID    "Purificador"
#define AP_PASS    "purificador123"   // mínimo 8 caracteres
#define HOSTNAME   "purificador"      // acesso: http://purificador.local
#define TZ_OFFSET_S (-3 * 3600)       // Brasília (sem horário de verão desde 2019)

// ============================ Pinos ==========================================
#if defined(CONFIG_IDF_TARGET_ESP32C3)
  // ESP32-C3 SuperMini, montagem SEM tela e SEM botão.
  // Lado do 5V/G/3.3 : GPIO4 (DATA do DHT22), GPIO1 (RX do PMS5003).
  // Fan: GPIO2 (TACH do fan), GPIO3 (PWM do fan).
  // Ative "USB CDC On Boot: Enabled" na IDE (assim o Serial vai pelo USB-C e a UART0 fica livre).
  #define USE_LCD       0
  #define PMS_RX_PIN    1    // ESP32 RX  <- TX do PMS5003 (fio azul)
  #define PMS_TX_PIN   -1    // ESP32 TX  -> RX do PMS5003: NÃO ligado (o PMS5003 transmite sozinho)
  #define DHT_PIN       4    // DHT22 / AM2302: fio DATA (módulo alimentado com 3,3 V)
  #define FAN_PWM_PIN   3    // fio azul do fan (PWM, 25 kHz)
  #define TACH_PIN      2    // fio verde do fan (tacômetro); usa o pull-up interno
  #define BTN_PIN      -1    // sem botão (o filtro é zerado pela página web)
  // Muitas SuperMini enxergam a rede mas não conectam com a potência padrão do Wi-Fi (layout da antena).
  // Reduzir a potência costuma resolver. Se o Wi-Fi já estiver estável e o sinal ficar fraco, apague esta linha.
  #define WIFI_TX_POWER  WIFI_POWER_8_5dBm
#else
  // ESP32-WROOM-32U (DevKit 30/38 pinos). Mude USE_LCD para 1 se montar a tela 1602 + botão.
  #define USE_LCD       0
  #define PMS_RX_PIN   16   // UART2 RX <- TX do PMS5003
  #define PMS_TX_PIN   17   // UART2 TX -> RX do PMS5003
  #define DHT_PIN      21
  #define FAN_PWM_PIN  25
  #define TACH_PIN     27
  #define BTN_PIN      33
  #define LCD_RS       19
  #define LCD_E        18
  #define LCD_D4       23
  #define LCD_D5       32
  #define LCD_D6       13
  #define LCD_D7       14
  #define LCD_BL_PIN   26   // base do transistor NPN do backlight (ou -1 se não usar)
#endif

// ============================ Fan ============================================
#define FAN_PWM_FREQ   25000   // 25 kHz (padrão Intel 4 fios)
#define FAN_PWM_BITS   10
#define TACH_PULSES_PER_REV 4   // este fan: 164 Hz a 100 % = 2460 rpm
#define TACH_VALID_DUTY 0.0f   // % : rpm so e mostrado acima deste duty. 0 = sempre (use COM o capacitor 104 no TACH). SEM filtro, use 98.
#define TACH_MIN_US    2000    // ignora bordas mais proximas que 2 ms (passa ate 500 Hz). Com 8000, pulsos acima de 125 Hz eram perdidos

// ============================ Controle PM2.5 -> fan ==========================
// Janela (µg/m³ de PM2.5, valor "atmosférico" do PMS5003). Justificativa no README.
#define PM_LOW_DEFAULT    10.0f   // abaixo disso: velocidade mínima
#define PM_HIGH_DEFAULT   50.0f   // a partir disso: velocidade máxima
#define DUTY_MIN_DEFAULT  25.0f   // % (o fan para abaixo de ~5%)
#define DUTY_MAX          100.0f
#define PM_TAU_S          30.0f   // suavização do PM (constante de tempo)
#define SLEW_UP_PCT_S     2.0f    // sobe rápido: 25% -> 100% em ~40 s
#define SLEW_DOWN_PCT_S   0.2f    // desce devagar: 100% -> 25% em ~6 min (evita "pumping")
#define FAILSAFE_DUTY     50.0f   // se o PMS parar de responder
#define PMS_WARMUP_S      30      // o PMS5003 estabiliza ~30 s após ligar
#define PMS_STALE_MS      10000   // sem frame há mais que isso = sensor inválido

// ============================ Vazão x duty (para a estimativa do filtro) =====
// Vazão REAL através do filtro (m³/h) em cada duty. É o ponto onde a curva P-Q do
// fan cruza a curva de resistência do seu filtro — por isso é diferente do
// "186 m³/h" de ar livre. Valores padrão abaixo: 100 m³/h em 100% e proporcional
// à rotação (lei dos ventiladores: Q ∝ RPM), rotação ~ linear de 400 a 2480 rpm.
// >>> SUBSTITUA pelos pontos da sua curva P-Q / medição com anemômetro. <<<
static const FlowPoint FLOW_TABLE[] = {
  {   0.0f,   0.0f},
  {   5.0f,  16.1f},
  {  10.0f,  20.5f},
  {  20.0f,  29.4f},
  {  30.0f,  38.2f},
  {  40.0f,  47.0f},
  {  50.0f,  55.9f},
  {  60.0f,  64.7f},
  {  70.0f,  73.5f},
  {  80.0f,  82.3f},
  {  90.0f,  91.2f},
  { 100.0f, 100.0f},
};
#define FLOW_TABLE_N (sizeof(FLOW_TABLE) / sizeof(FLOW_TABLE[0]))

// ============================ Filtro =========================================
// Capacidade (g de PM2.5) até considerar o filtro cheio. Ponto de partida de
// ordem de grandeza (certificação CCM, GB/T 18801: ~10 g). CALIBRE com o uso real.
#define FILTER_CAPACITY_G   12.0f
#define FILTER_CAPTURE_EFF  1.0f   // fração da massa que o filtro retém

// ============================ Histórico ======================================
#define HIST_FLUSH_EVERY   5       // grava na flash a cada 5 registros (5 min)
#define HIST_MAX_RECORDS   21600   // por arquivo (15 dias); 2 arquivos = 15 a 30 dias
#define HIST_API_MAX_POINTS 500    // pontos por gráfico (o resto é média por bloco)

// ============================ Sensores =======================================
#define TEMP_OFFSET_C  0.0f        // ajuste fino da temperatura (°C), se comparar com um termômetro de confiança
#define DHT_PERIOD_MS  5000         // o DHT22 não aceita menos de 2 s entre leituras
#define LOG_PERIOD_MS  60000
#define SAVE_PERIOD_MS 600000      // persiste o acumulador do filtro a cada 10 min

// ============================ Display ========================================
#define LCD_SHOW_MS    5000
