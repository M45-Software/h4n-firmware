/* SPDX-License-Identifier: MIT */
/* Convert vertical PBM strips to LCD columns on the build host. */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *source;
static FILE *header, *code;

static void fail(const char *reason)
{
    fprintf(stderr, "%s: %s\n", source, reason);
    exit(1);
}

/* Both PBM encodings allow comments between header fields. */
static int next(FILE *in)
{
    int c;
    do {
        c = fgetc(in);
        if (c == '#')
            while (c != EOF && c != '\n')
                c = fgetc(in);
    } while (isspace(c));
    return c;
}

static unsigned dimension(FILE *in)
{
    unsigned n = 0;
    int c = next(in);
    while (isdigit(c)) {
        if (n > 1000)
            fail("oversize dimension");
        n = n * 10 + c - '0';
        c = fgetc(in);
    }
    if (!n || !isspace(c))
        fail("invalid PBM dimensions");
    return n;
}

static void cell(FILE *in, int binary, unsigned w, unsigned h, unsigned advance, unsigned key, int pairs)
{
    unsigned pixels[128] = {0};
    unsigned x, y;
    int byte = 0;
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            if (binary) {
                if (x % 8 == 0 && (byte = fgetc(in)) == EOF)
                    fail("short binary PBM");
                pixels[x] |= ((byte >> (7 - x % 8)) & 1u) << y;
            } else {
                int c = next(in);
                if (c != '0' && c != '1')
                    fail("missing or invalid PBM pixel");
                pixels[x] |= (unsigned)(c - '0') << y;
            }
        }
    }
    if (key) {
        if (h > 8) {
            while (advance > 1 && !pixels[advance - 1])
                --advance;
            fprintf(code, "    {%u, %u, ", key, advance);
        } else {
            fprintf(code, "    {0x%04X, ", (key << 8) | advance);
        }
    }
    fputc('{', code);
    /* The C55x has 16-bit chars. Store left/right columns in the high/low
     * octets of one word. Zero-pad odd glyph widths on the right. */
    if (pairs) {
        for (x = 0; x < advance; x += 2)
            fprintf(code, "%s0x%04X", x ? ", " : "", (pixels[x] << 8) | pixels[x + 1]);
    } else {
        for (x = 0; x < advance; x++)
            fprintf(code, "%s0x%02X", x ? ", " : "", pixels[x]);
    }
    for (x = advance; x < w; x++)
        if (pixels[x])
            fail("pixel outside glyph width");
    fputc('}', code);
}

static void asset(const char *line)
{
    char kind[16], name[64], keys[128] = "", widths[128] = "", extra, path[96], decl[160];
    unsigned w, h, i, count = 1;
    int n = sscanf(line, "%15s %63s %u %u %127s %127s %c", kind, name, &w, &h, keys, widths, &extra);
    int font, strip, pairs, format;
    FILE *in;
    if (n < 4 || !w || w > 128 || !h || h > 16 || (h > 8 && strcmp(kind, "font")) ||
        name[strspn(name, "abcdefghijklmnopqrstuvwxyz0123456789_")])
        fail("invalid artwork entry");
    font = !strcmp(kind, "font");
    pairs = !strcmp(kind, "pairs");
    strip = pairs || !strcmp(kind, "strip");
    if (font) {
        count = (unsigned)strlen(keys);
        if ((n != 5 && n != 6) || w > (h > 8 ? 12u : 6u) ||
            (n == 6 && (h > 8 || strlen(widths) != count)))
            fail("invalid font layout");
        snprintf(decl, sizeof decl, "const %s h4n_%s[%u]", h > 8 ? "H4nTallGlyph" : "H4nGlyph", name, count);
    } else if (strip) {
        if (n != 5 || sscanf(keys, "%u%c", &count, &extra) != 1 || !count || count > 128)
            fail("invalid strip layout");
        if (pairs && w % 2)
            fail("packed strips require even width");
        snprintf(decl, sizeof decl, "const unsigned %s h4n_%s[%u][%u]",
                 pairs ? "short" : "char", name, count, pairs ? w / 2 : w);
    } else {
        if (strcmp(kind, "icon") || n != 4)
            fail("expected icon, font, strip or pairs");
        snprintf(decl, sizeof decl, "const unsigned char h4n_%s[%u]", name, w);
    }

    snprintf(path, sizeof path, "%s.pbm", name);
    source = path;
    in = fopen(path, "rb");
    if (!in)
        fail("cannot open artwork");
    if (fgetc(in) != 'P' || ((format = fgetc(in)) != '1' && format != '4'))
        fail("expected P1 or P4 PBM");
    if (dimension(in) != w || dimension(in) != h * count)
        fail("bitmap size does not match layout.txt");
    fprintf(header, "extern %s;\n", decl);
    fprintf(code, "%s = %s", decl, font || strip ? "{\n" : "");
    for (i = 0; i < count; i++) {
        unsigned advance = w, key = 0;
        if (font) {
            if (strchr(keys + i + 1, keys[i]))
                fail("duplicate glyph");
            if (widths[0])
                advance = (unsigned)(widths[i] - '0');
            if (advance == 0 || advance > w)
                fail("invalid glyph width");
            key = keys[i] == '_' ? 32u : (unsigned char)keys[i];
        }
        cell(in, format == '4', w, h, advance, key, pairs || (font && h <= 8));
        if (font || strip)
            fputs(font ? "},\n" : ",\n", code);
    }
    fputs(font || strip ? "};\n" : ";\n", code);
    if ((format == '4' ? fgetc(in) : next(in)) != EOF || ferror(in))
        fail("unexpected data after bitmap or read error");
    fclose(in);
}

int main(int argc, char **argv)
{
    char line[512];
    source = "layout.txt";
    if (argc != 3 || !(header = fopen(argv[1], "w")) || !(code = fopen(argv[2], "w")))
        fail("expected writable header and source output paths");
    fputs("/* Generated by tools/artwork.c */\n"
          "#ifndef H4N_ARTWORK_H\n#define H4N_ARTWORK_H\n"
          "typedef struct { unsigned short key_width, columns[3]; } H4nGlyph;\n"
          "static inline char glyph_key(const H4nGlyph *g) { return (char)(g->key_width >> 8); }\n"
          "static inline unsigned short glyph_width(const H4nGlyph *g) { return g->key_width & 255; }\n"
          "static inline unsigned short packed_column(const unsigned short *p, unsigned i) {\n"
          "    unsigned short v = p[i >> 1];\n"
          "    return (i & 1) ? (v & 255) : (v >> 8);\n"
          "}\n"
          "typedef struct { char character; unsigned char width; unsigned short columns[12]; } H4nTallGlyph;\n", header);
    fputs("#include \"artwork.h\"\n", code);
    while (fgets(line, sizeof line, stdin)) {
        char *start = line + strspn(line, " \t\r\n");
        if (*start && *start != '#') {
            asset(start);
            source = "layout.txt";
        }
    }
    fputs("#endif\n", header);
    if (ferror(stdin) || fclose(header) || fclose(code))
        fail("artwork I/O failed");
    return 0;
}
