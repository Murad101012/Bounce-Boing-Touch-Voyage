#include "nga_assets.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

namespace nga {
namespace assets {

const char *root() {
    static std::string dir;
    if (dir.empty()) {
        const char *env = std::getenv("NGA_ASSETS");
        dir = env ? env : "assets";
        if (!dir.empty() && dir.back() == '/') {
            dir.pop_back();
        }
    }
    return dir.c_str();
}

bool read(const char *name, void **data, int *length) {
    if (!name || !data || !length) {
        return false;
    }

    /* Only the last path component matters. */
    std::string leaf(name);
    const size_t sep = leaf.find_last_of("\\/");
    if (sep != std::string::npos) {
        leaf = leaf.substr(sep + 1);
    }
    if (leaf.empty()) {
        return false;
    }

    std::string path = std::string(root()) + "/" + leaf;
    FILE *fh = std::fopen(path.c_str(), "rb");
    if (!fh) {
        /* Texture names in the scripts still carry their authoring
         * extension; the shipped mobile assets are NTX files. */
        const size_t dot = leaf.find_last_of('.');
        if (dot != std::string::npos &&
            (leaf.compare(dot, std::string::npos, ".tga") == 0 ||
             leaf.compare(dot, std::string::npos, ".TGA") == 0)) {
            const std::string alt = leaf.substr(0, dot) + ".ntx";
            path = std::string(root()) + "/" + alt;
            fh = std::fopen(path.c_str(), "rb");
        }
    }
    if (!fh) {
        return false;
    }
    if (std::fseek(fh, 0, SEEK_END) != 0) {
        std::fclose(fh);
        return false;
    }
    const long size = std::ftell(fh);
    if (size < 0) {
        std::fclose(fh);
        return false;
    }
    std::rewind(fh);

    void *buffer = std::malloc((size_t)size ? (size_t)size : 1);
    if (!buffer) {
        std::fclose(fh);
        return false;
    }
    const size_t got = std::fread(buffer, 1, (size_t)size, fh);
    std::fclose(fh);
    if (got != (size_t)size) {
        std::free(buffer);
        return false;
    }

    *data = buffer;
    *length = (int)size;
    return true;
}

} // namespace assets
} // namespace nga
