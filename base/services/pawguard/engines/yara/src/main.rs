// PROJECT:     Paw Guard's YARA-X engine
// LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
// PURPOSE:     Looks at the bytes that pawguard.exe puts in front of it and names what it finds
//
// It never opens the file itself, so it can run with almost no rights. The conversation is
// described in ../engine.h.
//
//   pawyara <handle of the shared memory> <its size> <folder with rules>
//   pawyara --try <folder with rules> <file>...      for tests, reads the files itself

use std::io::{self, Read, Write};
use std::path::Path;
use std::time::Duration;

use yara_x::{Compiler, MetaValue, Rules, Scanner, SourceCode};

const VERDICT_CLEAN: u32 = 0;
const VERDICT_BAD: u32 = 1;
const VERDICT_FAILED: u32 = 2;
const VERDICT_READY: u32 = 3;
const NAME_SIZE: usize = 64;
const TIMEOUT: Duration = Duration::from_secs(8);

struct Finding {
    verdict: u32,
    /// The threat level, or the number of rules when the engine is ready
    level: u32,
    name: String,
}

fn load_rules(folder: &Path) -> (Rules, u32) {
    let mut compiler = Compiler::new();
    let mut files: Vec<_> = std::fs::read_dir(folder)
        .map(|d| d.flatten().map(|e| e.path()).collect())
        .unwrap_or_default();
    files.sort();
    for path in files {
        let known = path.extension().and_then(|e| e.to_str()).map(str::to_ascii_lowercase);
        if !matches!(known.as_deref(), Some("yar") | Some("yara")) {
            continue;
        }
        // A rule that doesn't compile is left out, the rest of the file still counts
        if let Ok(text) = std::fs::read(&path) {
            let name = path.file_stem().unwrap_or_default().to_string_lossy().into_owned();
            compiler.new_namespace(&name);
            if let Err(error) = compiler.add_source(SourceCode::from(text.as_slice())) {
                eprintln!("{}: {}", path.display(), error);
            }
        }
    }
    let rules = compiler.build();
    let count = rules.iter().count() as u32;
    (rules, count)
}

fn scan(scanner: &mut Scanner, data: &[u8]) -> Finding {
    let results = match scanner.scan(data) {
        Ok(results) => results,
        Err(_) => return Finding { verdict: VERDICT_FAILED, level: 0, name: String::new() },
    };
    let mut worst: Option<Finding> = None;
    for rule in results.matching_rules() {
        // 0 test, 1 low, 2 medium, 3 severe. Rules that say nothing count as medium.
        let mut level = 2;
        for (key, value) in rule.metadata() {
            if let ("paw_level", MetaValue::Integer(n)) = (key, value) {
                level = n.clamp(0, 3) as u32;
            }
        }
        if worst.as_ref().map_or(true, |w| level > w.level) {
            worst = Some(Finding { verdict: VERDICT_BAD, level, name: rule.identifier().to_string() });
        }
    }
    worst.unwrap_or(Finding { verdict: VERDICT_CLEAN, level: 0, name: String::new() })
}

fn send(finding: &Finding) -> io::Result<()> {
    let mut out = Vec::with_capacity(8 + NAME_SIZE);
    out.extend_from_slice(&finding.verdict.to_le_bytes());
    out.extend_from_slice(&finding.level.to_le_bytes());
    let mut name = [0u8; NAME_SIZE];
    for (to, from) in name[..NAME_SIZE - 1].iter_mut().zip(finding.name.bytes()) {
        *to = from;
    }
    out.extend_from_slice(&name);
    let mut stdout = io::stdout().lock();
    stdout.write_all(&out)?;
    stdout.flush()
}

#[cfg(windows)]
fn map(handle: usize, size: usize) -> Option<&'static [u8]> {
    use windows_sys::Win32::System::Memory::{MapViewOfFile, FILE_MAP_READ};
    // SAFETY: the handle was inherited from pawguard.exe, which made the section this big.
    // It only writes while we wait for a request.
    unsafe {
        let view = MapViewOfFile(handle as _, FILE_MAP_READ, 0, 0, size);
        if view.Value.is_null() {
            return None;
        }
        Some(std::slice::from_raw_parts(view.Value as *const u8, size))
    }
}

#[cfg(not(windows))]
fn map(_handle: usize, _size: usize) -> Option<&'static [u8]> {
    None
}

fn serve(handle: usize, size: usize, folder: &Path) -> Option<()> {
    let memory = map(handle, size)?;
    let (rules, count) = load_rules(folder);
    let mut scanner = Scanner::new(&rules);
    scanner.set_timeout(TIMEOUT);
    // Everything that is made on first use is made now, not when a program waits
    scan(&mut scanner, b"warm up");
    send(&Finding { verdict: VERDICT_READY, level: count, name: String::from("YARA-X") }).ok()?;

    let mut stdin = io::stdin().lock();
    let mut request = [0u8; 4];
    while stdin.read_exact(&mut request).is_ok() {
        let length = u32::from_le_bytes(request) as usize;
        send(&scan(&mut scanner, memory.get(..length)?)).ok()?;
    }
    Some(())
}

fn main() {
    let args: Vec<String> = std::env::args().collect();
    if args.len() >= 4 && args[1] == "--try" {
        let start = std::time::Instant::now();
        let (rules, count) = load_rules(Path::new(&args[2]));
        println!("{} rules in {} ms", count, start.elapsed().as_millis());
        let mut scanner = Scanner::new(&rules);
        for file in &args[3..] {
            let data = std::fs::read(file).unwrap_or_default();
            let start = std::time::Instant::now();
            let f = scan(&mut scanner, &data);
            println!("{} {} {} {:?} {}", f.verdict, f.level, f.name, start.elapsed(), file);
        }
        return;
    }
    if args.len() == 4 {
        if let (Ok(handle), Ok(size)) = (args[1].parse(), args[2].parse()) {
            serve(handle, size, Path::new(&args[3]));
        }
    }
}
