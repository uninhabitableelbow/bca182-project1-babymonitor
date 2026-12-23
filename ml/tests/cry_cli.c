/* PC test program: cry_cli raw_int16_file ... -> per window "file window p level state". Links the exported C code. */
#include "../export/cry_detect.h"
#include <stdio.h>
#include <stdlib.h>
static cry_state_t s;
int main(int argc, char **argv)
{
    int a;
    printf("sizeof cry_state_t %u cry_confirm_t %u\n", (unsigned)sizeof s, (unsigned)sizeof(cry_confirm_t));
    for (a = 1; a < argc; a++) {
        FILE *f = fopen(argv[a], "rb");
        int16_t buf[700]; size_t n; unsigned k = 0; cry_result_t r; cry_confirm_t c;
        if (!f) return 2;
        cry_init(&s); cry_confirm_init(&c);
        /* odd chunk sizes on purpose */
        while ((n = fread(buf, 2, 1 + (k++ * 97u) % 700u, f)) > 0)
            if (cry_push(&s, buf, n, &r)) printf("%d %u %.7f %.4f %d\n", a - 1, (unsigned)r.window, r.p_cry, r.level_dbfs, cry_confirm_update(&c, r.p_cry));
        fclose(f);
    }
    return 0;
}
