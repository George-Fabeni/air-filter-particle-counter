// logic.h — lógica pura (sem Arduino): parser do PMS5003, mapeamento PM→PWM,
// vazão por duty e acúmulo de sujeira do filtro. Separada para poder ser testada no PC.
#pragma once
#include <stdint.h>
#include <math.h>

// ---------------------------------------------------------------------------
// PMS5003 — frame de 32 bytes (big-endian):
//  0x42 0x4D | len(=28) | 12 palavras de dados | 1 palavra reservada | checksum
//  Massa em µg/m³ (CF=1 e "atmosférico"); contagens em partículas por 0,1 L de ar.
// ---------------------------------------------------------------------------
struct PmsData {
  uint16_t pm1_cf1, pm25_cf1, pm10_cf1;   // µg/m³, calibração de laboratório (CF=1)
  uint16_t pm1, pm25, pm10;               // µg/m³, "ambiente" (usar estes)
  uint16_t n03, n05, n10, n25, n50, n100; // partículas > 0,3/0,5/1/2,5/5/10 µm por 0,1 L
};

class PmsParser {
 public:
  uint32_t okFrames = 0, badFrames = 0;

  // Alimenta um byte. Devolve true quando completa um frame válido (preenche out).
  bool feed(uint8_t b, PmsData& out) {
    if (n_ == 0) {
      if (b == 0x42) buf_[n_++] = b;
      return false;
    }
    if (n_ == 1) {
      if (b == 0x4D) buf_[n_++] = b;
      else n_ = (b == 0x42) ? 1 : 0;
      return false;
    }
    buf_[n_++] = b;
    if (n_ == 4) {
      uint16_t len = (uint16_t)((buf_[2] << 8) | buf_[3]);
      if (len != 28) { n_ = 0; badFrames++; return false; }
    }
    if (n_ < 32) return false;
    n_ = 0;
    uint16_t sum = 0;
    for (int i = 0; i < 30; i++) sum += buf_[i];
    uint16_t chk = (uint16_t)((buf_[30] << 8) | buf_[31]);
    if (sum != chk) { badFrames++; return false; }
    out.pm1_cf1 = w(0);  out.pm25_cf1 = w(1); out.pm10_cf1 = w(2);
    out.pm1 = w(3);      out.pm25 = w(4);     out.pm10 = w(5);
    out.n03 = w(6); out.n05 = w(7); out.n10 = w(8);
    out.n25 = w(9); out.n50 = w(10); out.n100 = w(11);
    okFrames++;
    return true;
  }

 private:
  uint8_t buf_[32];
  uint8_t n_ = 0;
  uint16_t w(int i) const { return (uint16_t)((buf_[4 + 2 * i] << 8) | buf_[5 + 2 * i]); }
};

// ---------------------------------------------------------------------------
// Vazão efetiva (m³/h) em função do duty (%), por interpolação linear numa tabela.
// ---------------------------------------------------------------------------
struct FlowPoint { float duty; float q; };

inline float flowFromDuty(const FlowPoint* t, int n, float duty) {
  if (n <= 0) return 0;
  if (duty <= t[0].duty) return t[0].q;
  for (int i = 1; i < n; i++) {
    if (duty <= t[i].duty) {
      float span = t[i].duty - t[i - 1].duty;
      float f = span > 0 ? (duty - t[i - 1].duty) / span : 1.0f;
      return t[i - 1].q + f * (t[i].q - t[i - 1].q);
    }
  }
  return t[n - 1].q;
}

// ---------------------------------------------------------------------------
// PM2.5 (µg/m³) → duty (%). Linear entre [lo, hi]; abaixo de lo = dmin; acima de hi = dmax.
// ---------------------------------------------------------------------------
inline float dutyFromPm(float pm, float lo, float hi, float dmin, float dmax) {
  if (hi <= lo) return dmax;
  float f = (pm - lo) / (hi - lo);
  if (f < 0) f = 0;
  if (f > 1) f = 1;
  return dmin + f * (dmax - dmin);
}

struct CtrlParams {
  float lo, hi, dmin, dmax;
  float tauS;       // constante de tempo da média móvel exponencial do PM (s)
  float slewUp;     // máx. subida do duty (%/s)
  float slewDown;   // máx. descida do duty (%/s)
  float failsafe;   // duty quando não há leitura válida do PMS (%)
};

// Controlador: suaviza o PM (EMA), mapeia para duty e limita a taxa de variação.
struct FanController {
  float ema = 0;
  bool emaInit = false;
  float duty = 0;
  bool dutyInit = false;

  float step(float pm, bool pmOk, float dt, const CtrlParams& p) {
    float target;
    if (pmOk) {
      if (!emaInit) { ema = pm; emaInit = true; }
      else {
        float a = 1.0f - expf(-dt / p.tauS);
        ema += a * (pm - ema);
      }
      target = dutyFromPm(ema, p.lo, p.hi, p.dmin, p.dmax);
    } else {
      target = p.failsafe;
    }
    if (!dutyInit) { duty = target; dutyInit = true; return duty; }
    float up = p.slewUp * dt, down = p.slewDown * dt;
    if (target > duty) duty = (target - duty > up) ? duty + up : target;
    else               duty = (duty - target > down) ? duty - down : target;
    return duty;
  }
};

// ---------------------------------------------------------------------------
// Sujeira do filtro: massa de partículas que atravessou o filtro.
//   dm [µg] = Q [m³/h] / 3600 * C [µg/m³] * dt [s] * eficiência
// ---------------------------------------------------------------------------
struct FilterModel {
  double massUg = 0;   // µg acumulados (double: incrementos de ~0,1 µg somem em float)
  double secOn = 0;    // segundos com o fan ligado

  void accumulate(float flowM3h, float pm25, float dtS, bool pmValid, float eff = 1.0f) {
    if (flowM3h > 0) secOn += dtS;
    if (pmValid && flowM3h > 0)
      massUg += (double)flowM3h / 3600.0 * (double)pm25 * (double)dtS * (double)eff;
  }
  float percent(float capacityG) const {
    return capacityG > 0 ? (float)(massUg / (capacityG * 1e6) * 100.0) : 0.0f;
  }
  float days() const { return (float)(secOn / 86400.0); }
};
