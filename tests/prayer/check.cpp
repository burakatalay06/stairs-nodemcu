// Vakit hesabını Diyanet takvimiyle karşılaştırır.
//   g++ -O2 -I stair_led tests/prayer/check.cpp -o /tmp/prayer_check && /tmp/prayer_check tests/prayer/diyanet_ankara.txt
// Takvim satırı: yıl ay gün İmsak Güneş Öğle İkindi Akşam Yatsı  (Diyanet "ANKARA", ilçe 9206)
#include <cstdio>
#include <cstdlib>
#include "prayer_times.h"

int main(int argc, char **argv) {
  if (argc < 2) { fprintf(stderr, "kullanım: %s takvim.txt\n", argv[0]); return 2; }
  FILE *f = fopen(argv[1], "r");
  if (!f) { perror(argv[1]); return 2; }
  const char *nm[6] = {"İmsak", "Güneş", "Öğle", "İkindi", "Akşam", "Yatsı"};
  int y, m, d, h[6], mi[6], n = 0, bad[6] = {0}, worst = 0;
  while (fscanf(f, "%d %d %d %d:%d %d:%d %d:%d %d:%d %d:%d %d:%d", &y, &m, &d, &h[0], &mi[0], &h[1],
                &mi[1], &h[2], &mi[2], &h[3], &mi[3], &h[4], &mi[4], &h[5], &mi[5]) == 15) {
    int o[6];
    prayer::compute(y, m, d, o);
    n++;
    for (int i = 0; i < 6; i++) {
      int e = o[i] - (h[i] * 60 + mi[i]);
      if (e) {
        bad[i]++;
        if (abs(e) > worst) worst = abs(e);
        if (abs(e) > 1) printf("%04d-%02d-%02d %s: %+d dk\n", y, m, d, nm[i], e);
      }
    }
  }
  printf("%d gün; dakikası farklı olan:", n);
  for (int i = 0; i < 6; i++) printf(" %s %d", nm[i], bad[i]);
  printf("; en büyük fark %d dk\n", worst);
  return worst <= 1 ? 0 : 1;
}
