// QR code SVG for tools/card (4-module quiet zone, error correction M):
//   cc -O2 -DLV_CONF_INCLUDE_SIMPLE -Icomponents/lvgl/include \
//      -Ithird_party/lvgl -Ithird_party/lvgl/src/extra/libs/qrcode \
//      tools/card/mkqr.c third_party/lvgl/src/extra/libs/qrcode/qrcodegen.c \
//      -o build/mkqr
//   build/mkqr https://discord.com/invite/bqVJS2S > tools/card/qr_discord.svg
#include <stdio.h>
#include <stdbool.h>
#include "qrcodegen.h"
int main(int argc, char **argv) {
    uint8_t qr[qrcodegen_BUFFER_LEN_MAX], tmp[qrcodegen_BUFFER_LEN_MAX];
    if (!qrcodegen_encodeText(argv[1], tmp, qr, qrcodegen_Ecc_MEDIUM,
                              qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX,
                              qrcodegen_Mask_AUTO, true)) return 1;
    int n = qrcodegen_getSize(qr), b = 4;
    printf("<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 %d %d\" shape-rendering=\"crispEdges\">"
           "<rect width=\"%d\" height=\"%d\" fill=\"#ffffff\"/><path fill=\"#1a1a1a\" d=\"", n + 2*b, n + 2*b, n + 2*b, n + 2*b);
    for (int y = 0; y < n; y++) for (int x = 0; x < n; x++)
        if (qrcodegen_getModule(qr, x, y)) printf("M%d %dh1v1h-1z", x + b, y + b);
    printf("\"/></svg>\n");
    fprintf(stderr, "size %d modules\n", n);
    return 0;
}
