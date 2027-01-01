#include <stdio.h>
#include <string.h>

static int copy(const char *from, const char *to) {
    char bytes[4096];
    size_t n;
    FILE *in = fopen(from, "rb");
    FILE *out = fopen(to, "wb");
    if (!in || !out) return 1;
    while ((n = fread(bytes, 1, sizeof(bytes), in)) > 0) fwrite(bytes, 1, n, out);
    fclose(in);
    return fclose(out) == 0 ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc == 4 && strcmp(argv[1], "prepare") == 0) return copy(argv[2], argv[3]);
    if (argc != 5 || strcmp(argv[1], "unlock") != 0 || strcmp(argv[3], "locked") != 0) return 2;
    printf("open/%s\nquick-%s\n", argv[3], argv[4]);
    return 0;
}
