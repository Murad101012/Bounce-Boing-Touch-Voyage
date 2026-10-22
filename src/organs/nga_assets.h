/*
 * Where the port finds the game's assets.
 *
 * The game asks for its files by name, and the names it builds are
 * Symbian paths such as "\private\2000AFC0\data\bounce.hgr".  The port
 * maps them onto a directory of its own: the NGA_ASSETS environment
 * variable, or "assets" next to the working directory.
 */
#ifndef NGA_ASSETS_H
#define NGA_ASSETS_H

namespace nga {
namespace assets {

/* The directory the assets live in. */
const char *root();

/* Read a file.  The name may be a full Symbian path; only the last
 * component is used.  Returns false when the file is not there. */
bool read(const char *name, void **data, int *length);

} // namespace assets
} // namespace nga

#endif /* NGA_ASSETS_H */
