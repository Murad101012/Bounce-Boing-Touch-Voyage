//! a Symbian E32 image, as the recompiler needs it: code, data, entry and
//! imports. Only uncompressed images are read here; the existing tooling
//! unwraps compressed ones first.

use std::fmt;
use std::fs;
use std::path::Path;

pub const E32_HEADER: usize = 124;
pub const E32_HEADER_V: usize = 156;

#[derive(Debug)]
pub enum Error {
    Io(std::io::Error),
    Bad(&'static str),
    Compressed(u32),
    TooShort,
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        match self {
            Error::Io(e) => write!(f, "{e}"),
            Error::Bad(what) => write!(f, "{what}"),
            Error::Compressed(kind) => write!(
                f,
                "compressed E32 image (type 0x{kind:08X}); run tools/e32_uncompress.py first"
            ),
            Error::TooShort => write!(f, "truncated E32 image"),
        }
    }
}

impl From<std::io::Error> for Error {
    fn from(value: std::io::Error) -> Self {
        Error::Io(value)
    }
}

#[derive(Debug, Clone)]
pub struct Import {
    /// guest address of the eight-byte IAT entry
    pub address: u32,
    pub dll: String,
    pub ordinal: u32,
}

#[derive(Debug)]
pub struct E32 {
    pub code_base: u32,
    pub code: Vec<u8>,
    pub data_base: u32,
    pub data: Vec<u8>,
    pub bss_size: u32,
    pub entry: u32,
    pub exports: Vec<u32>,
    pub imports: Vec<Import>,
}

fn u32_at(bytes: &[u8], at: usize) -> Result<u32, Error> {
    bytes.get(at..at + 4).map(|b| u32::from_le_bytes(b.try_into().unwrap())).ok_or(Error::TooShort)
}

fn name_at(bytes: &[u8], at: usize) -> Option<String> {
    let rest = bytes.get(at..)?;
    let end = rest.iter().position(|&b| b == 0)?;
    let raw = String::from_utf8_lossy(&rest[..end]);
    let name = raw.split('{').next().unwrap_or(&raw).split('[').next().unwrap_or(&raw);
    Some(name.trim_end_matches('\0').to_owned())
}

impl E32 {
    pub fn parse(path: &Path) -> Result<E32, Error> {
        let bytes = fs::read(path)?;
        if bytes.len() < E32_HEADER {
            return Err(Error::TooShort);
        }
        if &bytes[0x10..0x14] != b"EPOC" {
            return Err(Error::Bad("not an E32 image"));
        }
        let compression = u32_at(&bytes, 0x1C)?;
        if compression != 0 {
            return Err(Error::Compressed(compression));
        }
        let flags = u32_at(&bytes, 0x2C)?;
        let header = if flags & 0x0F00_0000 != 0 { E32_HEADER_V } else { E32_HEADER };
        if bytes.len() < header {
            return Err(Error::TooShort);
        }

        let code_size = u32_at(&bytes, 0x30)? as usize;
        let data_size = u32_at(&bytes, 0x34)? as usize;
        let bss_size = u32_at(&bytes, 0x44)?;
        let entry_point = u32_at(&bytes, 0x48)?;
        let code_base = u32_at(&bytes, 0x4C)?;
        let data_base = u32_at(&bytes, 0x50)?;
        let dll_refs = u32_at(&bytes, 0x54)? as usize;
        let export_offset = u32_at(&bytes, 0x58)? as usize;
        let export_count = u32_at(&bytes, 0x5C)? as usize;
        let import_offset = u32_at(&bytes, 0x6C)? as usize;
        let code_offset = u32_at(&bytes, 0x64)? as usize;
        let data_offset = u32_at(&bytes, 0x68)? as usize;

        let code = bytes.get(code_offset..code_offset + code_size).ok_or(Error::TooShort)?.to_vec();
        let data = if data_size == 0 {
            Vec::new()
        } else {
            bytes.get(data_offset..data_offset + data_size).ok_or(Error::TooShort)?.to_vec()
        };

        let mut exports = Vec::new();
        if export_count > 0 && export_offset > 0 {
            for i in 0..export_count {
                exports.push(u32_at(&bytes, export_offset + i * 4)?);
            }
        }

        let mut imports = Vec::new();
        if dll_refs > 0 && import_offset > 0 {
            let mut at = import_offset + 4;
            for _ in 0..dll_refs {
                let name_offset = u32_at(&bytes, at)? as usize;
                let count = u32_at(&bytes, at + 4)? as usize;
                at += 8;
                let dll = name_at(&bytes, import_offset + name_offset)
                    .unwrap_or_else(|| format!("<dll at 0x{name_offset:X}>"));
                for _ in 0..count {
                    let slot = u32_at(&bytes, at)?;
                    at += 4;
                    let ordinal = u32_at(&bytes, code_offset + slot as usize)?;
                    imports.push(Import {
                        address: code_base.wrapping_add(slot),
                        dll: dll.clone(),
                        ordinal,
                    });
                }
            }
        }

        Ok(E32 {
            code_base,
            code,
            data_base,
            data,
            bss_size,
            entry: code_base.wrapping_add(entry_point),
            exports,
            imports,
        })
    }
}
