// Namaz vakitleri hesabı (Diyanet yöntemi): İmsak 18°, Yatsı 17°, İkindi gölge boyu 1,
// üzerine Diyanet temkin süreleri. Güneş konumu her gün o günün tarihinden yeniden hesaplanır;
// yıllar içinde hata birikmez.
//
// Hem kartta (ESP8266) hem bilgisayardaki testte (g++) aynı dosya derlenir.
#pragma once
#include <math.h>

namespace prayer {

enum { IMSAK = 0, GUNES, OGLE, IKINDI, AKSAM, YATSI, COUNT };

// Diyanet'in "ANKARA" takvimi (Etimesgut dahil merkez ilçeler) ile eşleşecek şekilde ayarlandı.
static const double LAT = 39.9334, LON = 32.8597, TZ_HOURS = 3.0;
static const double FAJR_ANGLE = 18.0, ISHA_ANGLE = 17.0;
// Diyanet düzeltmesi (dakika): temkin + mevsime bağlı küçük fark.
//   düzeltme = a0 + a1·cos(w) + b1·sin(w) + a2·cos(2w) + b2·sin(2w),  w = 2π·(yılın günü − 1) / 365,25
// Diyanet'in 2026 Ankara takvimine (365 gün) en küçük kareler ile oturtuldu. Güneşin yıl içindeki
// konumu her yıl tekrarlandığı için düzeltme sonraki yıllarda da geçerlidir.
static const double CORR[COUNT][5] = {
  { 0.0987, 0.0393, 0.0511, -0.0499, -0.0183 },
  { -6.9320, 0.0235, 0.1666, -0.0469, 0.0415 },
  { 5.0262, -0.0613, 0.0319, -0.1220, 0.0832 },
  { 4.0821, -0.2050, -0.4597, -0.2144, -0.0519 },
  { 7.0474, -0.2384, -0.9763, -0.1878, 0.1138 },
  { 0.0764, -0.3473, -1.1564, -0.0957, 0.2921 },
};

static inline double dtr(double d) { return d * M_PI / 180.0; }
static inline double rtd(double r) { return r * 180.0 / M_PI; }
static inline double fixAngle(double a) { a = fmod(a, 360.0); return a < 0 ? a + 360.0 : a; }
static inline double fixHour(double a) { a = fmod(a, 24.0); return a < 0 ? a + 24.0 : a; }

static double julian(int y, int m, int d) {
  if (m <= 2) { y -= 1; m += 12; }
  double A = floor(y / 100.0), B = 2 - A + floor(A / 4.0);
  return floor(365.25 * (y + 4716)) + floor(30.6001 * (m + 1)) + d + B - 1524.5;
}

// Güneşin sapma açısı (derece) ve zaman denklemi (saat)
static void sunPosition(double jd, double &decl, double &eqt) {
  double D = jd - 2451545.0;
  double g = fixAngle(357.529 + 0.98560028 * D);
  double q = fixAngle(280.459 + 0.98564736 * D);
  double L = fixAngle(q + 1.915 * sin(dtr(g)) + 0.020 * sin(dtr(2 * g)));
  double e = 23.439 - 0.00000036 * D;
  double RA = rtd(atan2(cos(dtr(e)) * sin(dtr(L)), cos(dtr(L)))) / 15.0;
  eqt = q / 15.0 - fixHour(RA);
  if (eqt > 12) eqt -= 24;
  if (eqt < -12) eqt += 24;
  decl = rtd(asin(sin(dtr(e)) * sin(dtr(L))));
}

// Güneş belirtilen açıya (ufkun altında, derece) geldiği an: öğleden önce (dir=-1) / sonra (+1)
static double timeForAngle(double lat, double angle, double noon, double decl, int dir) {
  double c = (-sin(dtr(angle)) - sin(dtr(decl)) * sin(dtr(lat))) /
             (cos(dtr(decl)) * cos(dtr(lat)));
  if (c > 1) c = 1;
  if (c < -1) c = -1;
  return noon + dir * rtd(acos(c)) / 15.0;
}

// İkindi: gölge boyu = nesne boyu * factor + öğle gölgesi
static double asrTime(double lat, double factor, double noon, double decl) {
  double a = -rtd(atan(1.0 / (factor + tan(dtr(fabs(lat - decl))))));
  return timeForAngle(lat, a, noon, decl, +1);
}

// Temkinsiz, kesirli vakitler (yerel saat, saat cinsinden)
static void computeExact(int y, int m, int d, double t[COUNT], double lat = LAT, double lon = LON) {
  double jd = julian(y, m, d);
  double decl, eqt;
  // Her vakti kendi yaklaşık anındaki güneş konumuyla hesapla (iki tur yeter).
  double approx[COUNT] = { 5, 6, 12, 13, 18, 18 };
  for (int iter = 0; iter < 2; iter++) {
    for (int i = 0; i < COUNT; i++) {
      sunPosition(jd + (approx[i] - TZ_HOURS) / 24.0, decl, eqt);
      double noon = 12.0 - eqt + TZ_HOURS - lon / 15.0;
      switch (i) {
        case IMSAK:  t[i] = timeForAngle(lat, FAJR_ANGLE, noon, decl, -1); break;
        case GUNES:  t[i] = timeForAngle(lat, 0.833, noon, decl, -1); break;
        case OGLE:   t[i] = noon; break;
        case IKINDI: t[i] = asrTime(lat, 1, noon, decl); break;
        case AKSAM:  t[i] = timeForAngle(lat, 0.833, noon, decl, +1); break;
        default:     t[i] = timeForAngle(lat, ISHA_ANGLE, noon, decl, +1); break;
      }
    }
    for (int i = 0; i < COUNT; i++) approx[i] = t[i];
  }
}

static int dayOfYear(int y, int m, int d) {
  static const int cum[12] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
  bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
  return cum[m - 1] + d + ((leap && m > 2) ? 1 : 0);
}

// Verilen gün için vakitler: günün başından itibaren dakika (yerel saat, 0..1439)
static void compute(int y, int m, int d, int out[COUNT]) {
  double t[COUNT];
  computeExact(y, m, d, t);
  double w = 2.0 * M_PI * (dayOfYear(y, m, d) - 1) / 365.25;
  for (int i = 0; i < COUNT; i++) {
    const double *c = CORR[i];
    double corr = c[0] + c[1] * cos(w) + c[2] * sin(w) + c[3] * cos(2 * w) + c[4] * sin(2 * w);
    int mins = (int)floor(t[i] * 60.0 + corr + 0.5);
    out[i] = ((mins % 1440) + 1440) % 1440;
  }
}

}  // namespace prayer
