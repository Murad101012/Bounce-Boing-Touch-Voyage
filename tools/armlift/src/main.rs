mod e32;

use std::collections::BTreeSet;
use std::fs;
use std::path::PathBuf;
use std::process::exit;

use recomp_arm::codegen::{self, Unit};
use recomp_arm::discover::{self, Byte, Program, Source};
use recomp_arm::image::Segment;

const USAGE: &str = "\
usage: armlift <image.e32> [options]

options:
  --out <dir>       where to write generated C (default build/recomp/game)
  --seed <address>  also start discovery at an address, hex or decimal
  --no-entry        do not use the E32 entry point as a seed
  --no-pointers     do not seed from words in the data segment
  --only <address>  generate only this function (repeatable)
  --quiet           print only errors
";

#[derive(Default)]
struct Options {
    out: Option<PathBuf>,
    seeds: Vec<u32>,
    seed_files: Vec<PathBuf>,
    scan_thumb: bool,
    entry: bool,
    pointers: bool,
    only: BTreeSet<u32>,
    quiet: bool,
}

fn number(text: &str) -> u32 {
    let text = text.trim();
    if let Some(hex) = text.strip_prefix("0x").or_else(|| text.strip_prefix("0X")) {
        u32::from_str_radix(hex, 16).unwrap_or_else(|_| {
            eprintln!("bad address {text}");
            exit(2);
        })
    } else {
        text.parse().unwrap_or_else(|_| {
            eprintln!("bad address {text}");
            exit(2);
        })
    }
}

fn arguments() -> (PathBuf, Options) {
    let mut args = std::env::args().skip(1);
    let Some(image) = args.next() else {
        eprintln!("{USAGE}");
        exit(2);
    };
    if image == "-h" || image == "--help" {
        println!("{USAGE}");
        exit(0);
    }
    let mut options = Options { entry: true, pointers: true, ..Options::default() };
    while let Some(arg) = args.next() {
        let mut value = || {
            args.next().unwrap_or_else(|| {
                eprintln!("{arg} needs a value");
                exit(2);
            })
        };
        match arg.as_str() {
            "--out" => options.out = Some(value().into()),
            "--seed" => options.seeds.push(number(&value())),
            "--seed-file" => options.seed_files.push(value().into()),
            "--scan-thumb" => options.scan_thumb = true,
            "--only" => {
                options.only.insert(number(&value()) & !1);
            }
            "--no-entry" => options.entry = false,
            "--no-pointers" => options.pointers = false,
            "--quiet" => options.quiet = true,
            other => {
                eprintln!("unknown option {other}\n{USAGE}");
                exit(2);
            }
        }
    }
    (image.into(), options)
}

fn source_name(source: Source) -> &'static str {
    match source {
        Source::Entry => "entry",
        Source::Call => "call",
        Source::Pointer => "pointer",
        Source::Export => "export",
        Source::Relocation => "relocation",
        Source::Import => "import",
        Source::Scan => "scan",
        Source::Override => "override",
        Source::Hint => "hint",
    }
}

fn json_escape(text: &str) -> String {
    text.replace('\\', "\\\\").replace('"', "\\\"").replace('\n', "\\n")
}

fn write_reports(
    out: &std::path::Path,
    path: &std::path::Path,
    image: &e32::E32,
    analysis: &discover::Analysis,
    discovered: usize,
    seeds: &[(u32, Source)],
    files: &[(String, String)],
) {
    let mut functions = String::from("address\tmode\tinstructions\tsource\n");
    for (address, function) in &analysis.functions {
        functions.push_str(&format!(
            "0x{address:08X}\t{}\t{}\t{}\n",
            match function.mode {
                discover::Mode::Arm => "arm",
                discover::Mode::Thumb => "thumb",
            },
            function.instructions.len(),
            source_name(function.source)
        ));
    }
    fs::write(out.join("functions.tsv"), functions).ok();

    let gaps: Vec<String> = analysis
        .largest_gaps(image.code_base, 16)
        .into_iter()
        .map(|(start, length)| format!("{{\"start\":{start},\"length\":{length}}}"))
        .collect();
    let coverage = format!(
        "{{\n  \"code_base\": {},\n  \"text_bytes\": {},\n  \"discovered_functions\": {},\n  \"generated_functions\": {},\n  \"code_bytes\": {},\n  \"literal_bytes\": {},\n  \"unknown_bytes\": {},\n  \"indirect_sites\": {},\n  \"svc_sites\": {},\n  \"dead_ends\": {},\n  \"gaps\": [{}]\n}}\n",
        image.code_base,
        image.code.len(),
        discovered,
        analysis.functions.len(),
        analysis.count(Byte::Code),
        analysis.count(Byte::Literal),
        analysis.count(Byte::Unknown),
        analysis.indirect_sites,
        analysis.svc_sites,
        analysis.dead_ends,
        gaps.join(",")
    );
    fs::write(out.join("coverage.json"), coverage).ok();

    let import_json: Vec<String> = image
        .imports
        .iter()
        .map(|import| {
            format!(
                "{{\"iat\":{},\"dll\":\"{}\",\"ordinal\":{}}}",
                import.address,
                json_escape(&import.dll),
                import.ordinal
            )
        })
        .collect();
    let seed_json: Vec<String> = seeds
        .iter()
        .map(|&(address, source)| format!("{{\"address\":{},\"source\":\"{}\"}}", address, source_name(source)))
        .collect();
    let image_json = format!(
        "{{\n  \"path\": \"{}\",\n  \"code_base\": {},\n  \"code_size\": {},\n  \"data_base\": {},\n  \"data_size\": {},\n  \"bss_size\": {},\n  \"entry\": {},\n  \"imports\": [{}],\n  \"seeds\": [{}]\n}}\n",
        json_escape(&path.display().to_string()),
        image.code_base,
        image.code.len(),
        image.data_base,
        image.data.len(),
        image.bss_size,
        image.entry,
        import_json.join(","),
        seed_json.join(",")
    );
    fs::write(out.join("image.json"), image_json).ok();

    let file_json: Vec<String> = files
        .iter()
        .map(|(name, contents)| format!("{{\"name\":\"{}\",\"bytes\":{}}}", json_escape(name), contents.len()))
        .collect();
    let manifest = format!(
        "{{\n  \"generator\": \"armlift\",\n  \"image\": \"image.json\",\n  \"files\": [{}]\n}}\n",
        file_json.join(",")
    );
    fs::write(out.join("manifest.json"), manifest).ok();
}

fn switch8_veneers(text: &Segment, imports: &[e32::Import]) -> BTreeSet<u32> {
    let slots: BTreeSet<u32> = imports
        .iter()
        .filter(|import| import.dll.eq_ignore_ascii_case("drtrvct2_2") && import.ordinal == 28)
        .map(|import| import.address)
        .collect();
    let mut veneers = BTreeSet::new();
    if slots.is_empty() {
        return veneers;
    }
    for (address, word) in text.words() {
        if word == 0xE51F_F004 && slots.contains(&(address + 4)) {
            veneers.insert(address);
        }
    }
    veneers
}

fn main() {
    let (path, options) = arguments();
    let image = e32::E32::parse(&path).unwrap_or_else(|error| {
        eprintln!("{}: {error}", path.display());
        exit(1);
    });
    if !options.quiet {
        eprintln!(
            "image: code 0x{:08X}+0x{:X}, data 0x{:08X}+0x{:X}, bss 0x{:X}, entry 0x{:08X}, {} imports",
            image.code_base,
            image.code.len(),
            image.data_base,
            image.data.len(),
            image.bss_size,
            image.entry,
            image.imports.len()
        );
        if !image.exports.is_empty() {
            eprintln!("exports: {}", image.exports.len());
        }
    }

    let text = Segment { base: image.code_base, bytes: image.code.clone() };
    let mut seeds: Vec<(u32, Source)> = Vec::new();
    if options.entry {
        seeds.push((image.entry, Source::Entry));
    }
    seeds.extend(options.seeds.iter().map(|&address| (address, Source::Entry)));
    seeds.extend(image.exports.iter().map(|&address| (address, Source::Export)));
    for path in &options.seed_files {
        let text = fs::read_to_string(path).unwrap_or_else(|error| {
            eprintln!("could not read {}: {error}", path.display());
            exit(1);
        });
        for line in text.lines() {
            let line = line.split('#').next().unwrap_or("").trim();
            if line.is_empty() {
                continue;
            }
            let mut fields = line.split_whitespace();
            let mut address = number(fields.next().unwrap());
            match fields.next() {
                Some("thumb") => address |= 1,
                Some("arm") => address &= !1,
                Some(mode) => {
                    eprintln!("bad seed mode {mode:?} in {}", path.display());
                    exit(1);
                }
                None => {}
            }
            seeds.push((address, Source::Hint));
        }
    }
    if options.pointers {
        let data = Segment { base: image.data_base, bytes: image.data.clone() };
        seeds.extend(
            data.words()
                .filter(|&(_, value)| text.contains(value & !1))
                .map(|(_, value)| (value, Source::Pointer)),
        );
    }
    seeds.sort_unstable();
    seeds.dedup();
    let switch8 = switch8_veneers(&text, &image.imports);
    if !options.quiet && !switch8.is_empty() {
        eprintln!("switch8 veneers: {}", switch8.len());
    }
    let program = Program { text, seeds, slots: None, switch8, scan_thumb: options.scan_thumb };
    let mut analysis = discover::analyze(&program);
    let discovered = analysis.functions.len();
    if !options.only.is_empty() {
        analysis.functions.retain(|address, _| options.only.contains(address));
    }

    let code_bytes = analysis.count(Byte::Code);
    if !options.quiet {
        eprintln!(
            "discovery: {} functions ({} generated), {} code bytes ({:.1}% of text), {} literal bytes, {} indirect, {} svc, {} gaps",
            discovered,
            analysis.functions.len(),
            code_bytes,
            code_bytes as f64 * 100.0 / program.text.bytes.len().max(1) as f64,
            analysis.count(Byte::Literal),
            analysis.indirect_sites,
            analysis.svc_sites,
            analysis.dead_ends
        );
        for (start, length) in analysis.largest_gaps(program.text.base, 5) {
            eprintln!("  gap 0x{start:08X} 0x{length:X}");
        }
    }

    let units = [Unit { module: None, program: &program, analysis: &analysis }];
    let files = codegen::generate(&units, &[]);
    let out = options.out.unwrap_or_else(|| PathBuf::from("build/recomp/game"));
    fs::create_dir_all(&out).unwrap_or_else(|error| {
        eprintln!("could not create {}: {error}", out.display());
        exit(1);
    });
    for (name, contents) in &files {
        fs::write(out.join(name), contents).unwrap_or_else(|error| {
            eprintln!("could not write {name}: {error}");
            exit(1);
        });
    }

    let mut imports = String::new();
    for import in &image.imports {
        imports.push_str(&format!(
            "0x{:08X}\t{}\t{}\n",
            import.address, import.dll, import.ordinal
        ));
    }
    fs::write(out.join("text.bin"), &image.code).unwrap_or_else(|error| {
        eprintln!("could not write text.bin: {error}");
        exit(1);
    });
    fs::write(out.join("data.bin"), &image.data).unwrap_or_else(|error| {
        eprintln!("could not write data.bin: {error}");
        exit(1);
    });
    fs::write(out.join("imports.tsv"), imports).unwrap_or_else(|error| {
        eprintln!("could not write imports.tsv: {error}");
        exit(1);
    });
    fs::write(
        out.join("image.txt"),
        format!(
            "path={}\ncode_base=0x{:08X}\ncode_size=0x{:X}\ndata_base=0x{:08X}\ndata_size=0x{:X}\nbss_size=0x{:X}\nentry=0x{:08X}\n",
            path.display(),
            image.code_base,
            image.code.len(),
            image.data_base,
            image.data.len(),
            image.bss_size,
            image.entry
        ),
    )
    .ok();

    write_reports(&out, &path, &image, &analysis, discovered, &program.seeds, &files);
    if !options.quiet {
        eprintln!("wrote {} files to {}", files.len() + 7, out.display());
    }
}
