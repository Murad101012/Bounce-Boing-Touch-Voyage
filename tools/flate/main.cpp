#include <common/flate.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <string>

int main(int argc, char **argv) {
    if (argc < 5) {
        fprintf(stderr, "usage: %s <in> <payload-off> <out-len> <out>\n", argv[0]);
        return 1;
    }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror("open"); return 1; }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    std::vector<uint8_t> data((size_t)n);
    if (fread(data.data(), 1, (size_t)n, f) != (size_t)n) { fprintf(stderr, "short read\n"); return 1; }
    fclose(f);

    long off = atol(argv[2]);
    size_t outlen = (size_t)atol(argv[3]);
    const char *outpath = argv[4];

    eka2l1::flate::bit_input input(data.data() + off, (int)((data.size() - (size_t)off) * 8));
    eka2l1::flate::inflater inf(input);
    inf.init();
    std::vector<uint8_t> out(outlen ? outlen : 1);
    int got = inf.read(out.data(), outlen);
    fprintf(stderr, "inflated %d bytes (wanted %zu)\n", got, outlen);
    FILE *g = fopen(outpath, "wb");
    fwrite(out.data(), 1, (size_t)(got > 0 ? got : 0), g);
    fclose(g);
    return 0;
}
