# Third-party code

## 3dsrecomp

- Upstream: <https://github.com/fearkov/3dsrecomp>
- Revision: `cec1270db38411f9c02d3f356fc3ed6c3f007424`
- Licence: MIT, copyright 2026 fearkov and contributors
- Vendored at: `tools/armlift/vendor/3dsrecomp`

The vendored copy is reduced to the reusable ARM/Thumb lifter and ABI. Changes
from upstream:

- package renamed to `recomp-arm`; workspace reduced to the `abi` member;
- dependency loading, embedded-frontend support and unrelated 3DS code removed;
- `image.rs` reduced to the `Segment` type; title/ROM loading removed;
- `lib.rs` reduced to the modules and re-exports used by `armlift`;
- optional `Program::scan_thumb` discovery of Thumb prologues in unknown gaps,
  validated through the existing guess path; disabled by default;
- MIT licence file added from upstream.

The generated game code is not part of this licence and is never committed.
