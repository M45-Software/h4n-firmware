/* SPDX-License-Identifier: MIT */
/* Convert the five packed big-endian V27 arrays into C55x assembler. */
#include <stdio.h>

int main(void)
{
    static const struct { const char *name; unsigned words; } arrays[] = {
        { "voice_model", 27244 }, { "acoustic_model", 11443 },
        { "letter_model", 1095 }, { "pair_model", 296 }, { "contrast_model", 814 }
    };
    unsigned i, j;
    for (i = 0; i < sizeof arrays / sizeof arrays[0]; ++i) {
        printf("    .sect \".voice\"\n    .def _%s\n_%s:\n", arrays[i].name, arrays[i].name);
        for (j = 0; j < arrays[i].words; ++j) {
            int hi = getchar(), lo = getchar();
            if (hi == EOF || lo == EOF)
                return 1;
            printf("%s%d", j % 8 ? "," : "    .word ", hi * 256 + lo);
            if (j % 8 == 7 || j + 1 == arrays[i].words)
                putchar('\n');
        }
    }
    return getchar() != EOF || ferror(stdin) || fflush(stdout) == EOF;
}
