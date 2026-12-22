// Host-test van de beeldverwerking: decodeert een JPEG en schrijft een preview (PPM, in
// kijkrichting) en het ruwe frame. Bouwen: test/host/build.sh
//   imaging_test in.jpg uit.ppm uit.bin [acep|spectra] [rotatie] [fill|contain]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <vector>

#include "imaging.h"

int main(int argc, char **argv) {
  if (argc < 4) {
    fprintf(stderr, "gebruik: %s in.jpg uit.ppm uit.bin [acep|spectra] [rotatie] [fill|contain]\n", argv[0]);
    return 2;
  }
  bool spectra = argc > 4 && !strcmp(argv[4], "spectra");
  int rotation = argc > 5 ? atoi(argv[5]) : 0;
  img::Fit fit = argc > 6 && !strcmp(argv[6], "contain") ? img::Fit::Contain : img::Fit::Fill;
  img::Target t = spectra ? img::Target{1200, 1600, rotation, PALETTE_SPECTRA6, 6}
                          : img::Target{600, 448, rotation, PALETTE_ACEP7, 7};

  FILE *f = fopen(argv[1], "rb");
  if (!f) return 1;
  std::vector<uint8_t> data;
  uint8_t tmp[65536];
  size_t n;
  while ((n = fread(tmp, 1, sizeof tmp, f)) > 0) data.insert(data.end(), tmp, tmp + n);
  fclose(f);

  int vw, vh, w, h;
  img::viewSize(t, vw, vh);
  if (!img::jpegSize(data.data(), data.size(), w, h)) { fprintf(stderr, "geen bruikbare JPEG\n"); return 1; }
  int minW, minH;
  img::neededSize(t, fit, w, h, minW, minH);
  img::Image im;
  if (!img::decodeJpeg(data.data(), data.size(), minW, minH, im)) {
    fprintf(stderr, "decoderen mislukt\n");
    return 1;
  }
  printf("jpeg %dx%d -> gedecodeerd %dx%d, kijkbeeld %dx%d\n", w, h, im.w, im.h, vw, vh);
  std::vector<uint8_t> frame((size_t)t.panelW * t.panelH / 2), prev((size_t)vw * vh * 3);
  img::Params p;
  if (!img::render(im, t, fit, 0.5f, 0.35f, p, frame.data(), prev.data())) return 1;
  f = fopen(argv[2], "wb"); fprintf(f, "P6\n%d %d\n255\n", vw, vh); fwrite(prev.data(), 1, prev.size(), f); fclose(f);
  f = fopen(argv[3], "wb"); fwrite(frame.data(), 1, frame.size(), f); fclose(f);
  img::freeImage(im);
  return 0;
}
