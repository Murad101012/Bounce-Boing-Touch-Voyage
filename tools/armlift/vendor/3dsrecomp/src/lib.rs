//! Static recompilation of ARM code from Symbian E32 images.
//!
//! This is a reduced fork of 3dsrecomp (MIT), keeping the discovery and C
//! code generation passes and replacing the 3DS ROM frontend with an E32
//! one in the `armlift` binary. The generated code targets the recomp.h ABI
//! in the `recomp-abi` sibling crate.

mod arm;
pub mod codegen;
pub mod discover;
pub mod image;
pub mod overrides;
mod thumb;

pub use recomp_abi as abi;
