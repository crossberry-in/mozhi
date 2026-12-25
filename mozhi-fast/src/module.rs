// Module / package resolution for `import alias from "pkg"`.
//
// Resolution order:
//   1. Direct file path (`/path/to/file.mz`, `./file.mz`)
//   2. Project-local installs:   `./.mozhi/libs/<pkg>/...`
//   3. Global installs:          `$HOME/.mozhi/libs/<pkg>/...`
//   4. Package layout:           `<pkg>/src/mod.mz`
//   5. Env override:             `$MZ_LIB`
//   6. Auto-install from the mozhi-doc registry if not found (see add()).
//
// `mz add` installs libraries:
//   mz add @user/repo[:subpath]    -> git clone https://github.com/user/repo
//   mz add /path/to/file.mz        -> copy a local .mz file
//   mz add <pkgname>               -> fetch from the mozhi-doc package registry
use std::cell::RefCell;
use std::path::{Path, PathBuf};

// Virtual module registry.
//
// The WebAssembly runtime has no filesystem, so the host registers modules
// through mozhi-wasm's loadPackage() bridge and resolve() checks this
// registry first. Native behavior is unchanged (the registry starts empty).
thread_local! {
    static VIRTUAL_MODULES: RefCell<Vec<(String, String)>> = RefCell::new(Vec::new());
}

/// Register (or replace) a virtual module source under `name`.
pub fn register_virtual_module(name: &str, source: &str) {
    let name = name.to_string();
    let source = source.to_string();
    VIRTUAL_MODULES.with(|m| {
        let mut mods = m.borrow_mut();
        if let Some(slot) = mods.iter_mut().find(|(n, _)| *n == name) {
            slot.1 = source;
        } else {
            mods.push((name, source));
        }
    });
}

/// Drop every registered virtual module.
pub fn clear_virtual_modules() {
    VIRTUAL_MODULES.with(|m| m.borrow_mut().clear());
}

/// Number of registered virtual modules.
pub fn virtual_module_count() -> usize {
    VIRTUAL_MODULES.with(|m| m.borrow().len())
}

/// Look a package up in the virtual registry (exact name or basename).
fn virtual_lookup(pkg: &str) -> Option<String> {
    let base = basename(pkg);
    VIRTUAL_MODULES.with(|m| {
        m.borrow()
            .iter()
            .rev()
            .find(|(n, _)| n == pkg || n == &base)
            .map(|(_, s)| s.clone())
    })
}

const DOC_REPO_RAW: &str = "https://raw.githubusercontent.com/crossberry-in/mozhi-doc/main";
const PKGS_CLOUD_API: &str = "https://pkgs-mz.vercel.app/api";

fn home_dir() -> Option<PathBuf> {
    std::env::var_os("HOME").map(PathBuf::from)
}

fn lib_dirs(pkg: &str) -> Vec<PathBuf> {
    let mut dirs = Vec::new();
    // activated environment first
    if let Ok(mz) = std::env::var("MZ_LIB") {
        if !mz.is_empty() { dirs.push(PathBuf::from(mz)); }
    }
    dirs.push(PathBuf::from(".mozhi/libs"));
    if let Some(h) = home_dir() {
        dirs.push(h.join(".mozhi/libs"));
    }
    dirs.push(PathBuf::from("."));
    dirs.push(PathBuf::from(pkg));
    dirs
}

fn basename(pkg: &str) -> String {
    pkg.split(['/', '\\']).last().unwrap_or(pkg)
        .trim_end_matches(".mz").to_string()
}

/// Try to resolve a package to its source text.
pub fn resolve(pkg: &str) -> Result<String, String> {
    // 0. virtual modules registered by the host (WebAssembly / SDK loadPackage)
    if let Some(source) = virtual_lookup(pkg) {
        return Ok(source);
    }

    // 1. direct file path
    let p = Path::new(pkg);
    if p.extension().map(|e| e == "mz").unwrap_or(false) && p.exists() {
        return std::fs::read_to_string(p).map_err(|e| e.to_string());
    }
    let base = basename(pkg);

    // 2-5. search lib dirs (multiple layouts)
    for dir in lib_dirs(pkg) {
        let candidates = [
            dir.join(pkg).join(format!("{}.mz", base)),
            dir.join(pkg).join("src").join("mod.mz"),
            dir.join(pkg).join(format!("{}.mz", base)),
            dir.join(format!("{}.mz", base)),
            dir.join(pkg).join(format!("mod.mz")),
        ];
        for c in candidates {
            if c.exists() {
                return std::fs::read_to_string(&c).map_err(|e| e.to_string());
            }
        }
    }

    // 6. auto-install from the mozhi-doc registry, then re-resolve
    #[cfg(not(target_arch = "wasm32"))]
    {
        match add(pkg) {
            Ok(msg) => {
                // re-search now that it's installed
                for dir in lib_dirs(pkg) {
                    let candidates = [
                        dir.join(pkg).join(format!("{}.mz", base)),
                        dir.join(pkg).join("src").join("mod.mz"),
                        dir.join(pkg).join("mod.mz"),
                        dir.join(format!("{}.mz", base)),
                        dir.join(format!("mod.mz", )),
                    ];
                    for c in candidates {
                        if c.exists() {
                            return std::fs::read_to_string(&c).map_err(|e| e.to_string());
                        }
                    }
                }
                return Err(format!("auto-installed ({}) but file not found", msg));
            }
            Err(e) => return Err(format!(
                "module '{}' not found and auto-install failed: {}. Try: mz add @user/repo  |  mz add /path/{}.mz  |  mz add {}",
                pkg, e, base, base
            )),
        }
    }

    #[cfg(target_arch = "wasm32")]
    Err(format!(
        "module '{}' is not loaded in this runtime. Pass it with SDK loadPackage() before importing.",
        pkg
    ))
}

fn read(p: &Path) -> Result<String, String> {
    std::fs::read_to_string(p).map_err(|e| e.to_string())
}

fn install_dir() -> PathBuf {
    // when an environment is activated, install into the env's lib dir
    if let Ok(env) = std::env::var("MZ_LIB") {
        if !env.is_empty() {
            return PathBuf::from(env);
        }
    }
    let local = PathBuf::from(".mozhi/libs");
    if local.exists() { return local; }
    if let Some(h) = home_dir() {
        let g = h.join(".mozhi/libs");
        if g.exists() { return g; }
        return g;
    }
    local
}

/// Environment (ens) management — like a Python virtualenv for Mozhi packages.
pub fn ens_dir() -> PathBuf {
    if let Ok(e) = std::env::var("MZ_ENVS_DIR") { if !e.is_empty() { return PathBuf::from(e); } }
    if let Some(h) = home_dir() { return h.join(".mozhi/ens"); }
    PathBuf::from(".mozhi/ens")
}

/// Create an environment space (ens).
pub fn ens_create(name: &str) -> Result<String, String> {
    let dir = ens_dir().join(name);
    std::fs::create_dir_all(dir.join("libs")).map_err(|e| e.to_string())?;
    std::fs::create_dir_all(dir.join("bin")).map_err(|e| e.to_string())?;
    Ok(format!(
        "created environment '{}' at {} (activate with: source {}/activate)",
        name, dir.display(), dir.display()
    ))
}

/// List environment spaces.
pub fn ens_list() -> Result<String, String> {
    let dir = ens_dir();
    let mut out = String::from("mz-ens environments:");
    if let Ok(entries) = std::fs::read_dir(&dir) {
        for e in entries.flatten() {
            if e.path().is_dir() {
                out.push_str(&format!("\n  {}", e.file_name().to_string_lossy()));
            }
        }
    }
    Ok(out)
}

/// `mz add` — install a library.
///
/// Sources:
///   @user/repo[:subpath]    -> git clone https://github.com/user/repo
///   user/repo[:subpath]     -> git clone
///   https://.../repo        -> git clone
///   /path/to/file.mz        -> copy a local .mz file
///   <pkgname>               -> fetch from the mozhi-doc package registry
pub fn add(spec: &str) -> Result<String, String> {
    let s = spec.trim();
    if s.is_empty() {
        return Err("mz add: empty spec".into());
    }
    // local file path
    if s.starts_with('/') || s.starts_with("./") || s.ends_with(".mz") {
        return add_local(s);
    }
    // git reference (contains @ or / or url)
    if s.starts_with('@') || s.contains('/') || s.contains("://") {
        return add_git(s);
    }
    // bare package name -> fetch from mozhi-doc registry
    add_registry(s)
}

fn add_local(path: &str) -> Result<String, String> {
    let src = Path::new(path);
    if !src.exists() {
        return Err(format!("file not found: {}", path));
    }
    let name = basename(src.file_name().unwrap_or_default().to_str().unwrap_or("lib"));
    let dir = install_dir().join(&name);
    std::fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
    let dest = dir.join(format!("{}.mz", name));
    std::fs::copy(src, &dest).map_err(|e| e.to_string())?;
    Ok(format!("installed {} -> {}", path, dest.display()))
}

fn add_git(spec: &str) -> Result<String, String> {
    let spec2 = spec.trim_start_matches('@');
    let (repo_part, subpath) = match spec2.find(':') {
        Some(i) => (spec2[..i].to_string(), Some(spec2[i + 1..].to_string())),
        None => (spec2.to_string(), None),
    };
    let url = if repo_part.contains("://") {
        repo_part.clone()
    } else {
        format!("https://github.com/{}", repo_part)
    };
    let name = if let Some(sp) = &subpath {
        sp.split('/').last().unwrap_or(&repo_part).to_string()
    } else {
        repo_part.split('/').last().unwrap_or(&repo_part).to_string()
    };
    let dir = install_dir().join(&name);
    let _ = std::fs::remove_dir_all(&dir);
    std::fs::create_dir_all(&dir).map_err(|e| e.to_string())?;
    let tmp = std::env::temp_dir().join(format!("mz_install_{}", name));
    let _ = std::fs::remove_dir_all(&tmp);
    let status = std::process::Command::new("git")
        .args(["clone", "--depth", "1", &url]).arg(&tmp).status();
    match status {
        Ok(s) if s.success() => {}
        Ok(_) => return Err(format!("git clone failed for {}", url)),
        Err(e) => return Err(format!("git not available: {}", e)),
    }
    let src_root = if let Some(sp) = &subpath { tmp.join(sp) } else { tmp.clone() };
    let mut copied = 0;
    if let Ok(entries) = std::fs::read_dir(&src_root) {
        for e in entries.flatten() {
            let p = e.path();
            if p.extension().map(|x| x == "mz").unwrap_or(false) {
                let fname = p.file_name().unwrap_or_default().to_string_lossy().to_string();
                std::fs::copy(&p, dir.join(&fname)).map_err(|err| err.to_string())?;
                copied += 1;
            }
        }
    }
    // also copy src/mod.mz if present (package layout)
    let modmz = src_root.join("src").join("mod.mz");
    if modmz.exists() {
        std::fs::copy(&modmz, dir.join("mod.mz")).map_err(|err| err.to_string())?;
        copied += 1;
    }
    let _ = std::fs::remove_dir_all(&tmp);
    if copied == 0 {
        return Err(format!("no .mz files found in {}", url));
    }
    Ok(format!("installed {} ({} .mz) -> {}", spec, copied, dir.display()))
}

/// Fetch a package from the mozhi-doc registry by name.
fn add_registry(name: &str) -> Result<String, String> {
    let base = basename(name);
    let dir = install_dir().join(&base);
    std::fs::create_dir_all(&dir).map_err(|e| e.to_string())?;

    // 0. Try pkgs-mz cloud API first (user + official packages)
    let cloud_url = format!("{}/file?user=&pkg={}", PKGS_CLOUD_API, base);
    // Search for the package in the cloud registry
    if let Ok(reg_content) = fetch(&format!("{}/registry-json", PKGS_CLOUD_API)) {
        if let Some((author, _)) = find_cloud_package(&reg_content, &base) {
            let download_url = format!("{}/file?user={}&pkg={}", PKGS_CLOUD_API, author, base);
            if let Ok(content) = fetch(&download_url) {
                if !content.trim().is_empty() {
                    let dest = dir.join("mod.mz");
                    std::fs::write(&dest, &content).map_err(|e| e.to_string())?;
                    return Ok(format!("installed {}/{} from pkgs-mz cloud -> {}", author, name, dest.display()));
                }
            }
        }
    }

    // 1. consult the mozhi-doc registry JSON
    //    (like the C interpreter does)
    let reg_urls = [
        format!("{}/mozhi-pkg/registry/mz-registry.json", DOC_REPO_RAW),
        format!("{}/mozhi-registry.json", DOC_REPO_RAW),
    ];
    for reg in &reg_urls {
        if let Ok(reg_content) = fetch(reg) {
            if let Some(install) = find_install(&reg_content, &base) {
                let url = format!("{}/{}", DOC_REPO_RAW, install);
                if let Ok(content) = fetch(&url) {
                    if !content.trim().is_empty() {
                        let dest = dir.join(format!("{}.mz", base));
                        std::fs::write(&dest, &content).map_err(|e| e.to_string())?;
                        return Ok(format!("installed {} from mozhi-doc registry -> {}", name, dest.display()));
                    }
                }
            }
        }
    }

    // 1. try libs/<name>/<name>.mz
    let url1 = format!("{}/libs/{}/{}.mz", DOC_REPO_RAW, base, base);
    if let Ok(content) = fetch(&url1) {
        if !content.trim().is_empty() {
            let dest = dir.join(format!("{}.mz", base));
            std::fs::write(&dest, &content).map_err(|e| e.to_string())?;
            return Ok(format!("installed {} from mozhi-doc libs -> {}", name, dest.display()));
        }
    }
    // 2. try mozhi-pkg/pkg/<name>/src/mod.mz (package layout)
    let url2 = format!("{}/mozhi-pkg/pkg/{}/src/mod.mz", DOC_REPO_RAW, base);
    if let Ok(content) = fetch(&url2) {
        if !content.trim().is_empty() {
            let dest = dir.join("mod.mz");
            std::fs::write(&dest, &content).map_err(|e| e.to_string())?;
            return Ok(format!("installed {} from mozhi-doc registry -> {}", name, dest.display()));
        }
    }
    // 3. try mozhi-pkg/pkg/<name>/<name>.mz
    let url3 = format!("{}/mozhi-pkg/pkg/{}/{}.mz", DOC_REPO_RAW, base, base);
    if let Ok(content) = fetch(&url3) {
        if !content.trim().is_empty() {
            let dest = dir.join(format!("{}.mz", base));
            std::fs::write(&dest, &content).map_err(|e| e.to_string())?;
            return Ok(format!("installed {} from mozhi-doc registry -> {}", name, dest.display()));
        }
    }
    Err(format!(
        "package '{}' not found in the mozhi-doc registry. Try: mz add @user/repo  or  mz add /path/to/file.mz",
        name
    ))
}

/// Find a package in the pkgs-mz cloud registry JSON.
/// Returns (author, mainUrl) if found.
fn find_cloud_package(reg: &str, pkg: &str) -> Option<(String, String)> {
    let base = basename(pkg);
    // Look for "name":"<pkg>" in the JSON
    let needle = format!("\"name\":\"{}\"", base);
    let idx = reg.find(&needle)?;
    let rest = &reg[idx..];

    // Find the author
    let author_marker = "\"author\":\"";
    let author_idx = rest.find(author_marker)?;
    let author_start = author_idx + author_marker.len();
    let author_end = rest[author_start..].find('"')?;
    let author = rest[author_start..author_start + author_end].to_string();

    // Find mainUrl
    let url_marker = "\"mainUrl\":\"";
    if let Some(url_idx) = rest.find(url_marker) {
        let url_start = url_idx + url_marker.len();
        if let Some(url_end) = rest[url_start..].find('"') {
            let url = rest[url_start..url_start + url_end].to_string();
            if !url.is_empty() {
                return Some((author, url));
            }
        }
    }

    Some((author, String::new()))
}

/// Find the `install` path for a package in the registry JSON.
fn find_install(reg: &str, pkg: &str) -> Option<String> {
    // crude but robust scan: find `"name":"<pkg>"` then the following "install"
    let base = basename(pkg);
    let needle = format!("\"name\":\"{}\"", base);
    let idx = reg.find(&needle)?;
    let rest = &reg[idx..];
    let inst_marker = "\"install\":\"";
    let i2 = rest.find(inst_marker)?;
    let start = i2 + inst_marker.len();
    let end = rest[start..].find('"')?;
    Some(rest[start..start + end].to_string())
}

fn fetch(url: &str) -> Result<String, String> {
    // prefer curl; fall back to a minimal HTTP GET if curl missing
    if let Ok(out) = std::process::Command::new("curl")
        .args(["-fsSL", "--max-time", "15", url]).output()
    {
        if out.status.success() {
            return Ok(String::from_utf8_lossy(&out.stdout).to_string());
        }
    }
    Err(format!("download failed: {}", url))
}
