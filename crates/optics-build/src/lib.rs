//! Shared build-script helpers for the Optics Rust workspace.
//!
//! Centralizes the Meson uninstalled-tree discovery, `pkg-config` probing,
//! shared-or-static Optics linking, rpath relay, Windows DLL staging,
//! and `bindgen` defaults so each `optics-*-sys` and wrapper `build.rs` stays
//! declarative and free of duplicated plumbing.

#![deny(rust_2018_idioms)]

use std::env;
use std::ffi::OsStr;
use std::fs::{self, OpenOptions};
use std::io::Write;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::thread;
use std::time::{Duration, Instant};

mod wasi;

pub use bindgen;
pub use pkg_config;
pub use wasi::wasi_gfx_bindgen;

const OPTICS_LIBS: &[&str] = &[
    "optics_app",
    "optics_window",
    "optics_ui",
    "optics_text",
    "optics_gfx",
];

fn pkg_to_lib_stem(pkg_name: &str) -> String {
    pkg_name.replace('-', "_")
}

fn pkg_to_dir_name(pkg_name: &str) -> &str {
    pkg_name.strip_prefix("optics-").unwrap_or(pkg_name)
}

/// Declarative configuration for probing and generating bindings for one
/// Optics C library.
pub struct SysLibConfig<'a> {
    /// `pkg-config` package and library stem (e.g. `"optics-gfx"`, `"optics-ui"`).
    pub pkg_name: &'a str,
    /// Uppercase env-var prefix (e.g. `"OPTICS_GFX"`, `"OPTICS_UI"`).
    pub env_prefix: &'a str,
    /// Upstream `<PREFIX>_BUILD_DIR` env prefixes whose `meson-uninstalled/`
    /// directories should also be prepended to `PKG_CONFIG_PATH` in dev mode.
    pub dep_env_prefixes: &'a [&'a str],
    /// Optics library names whose `libs/<name>/include` directories should be
    /// prepended to `bindgen`'s include search path when building against a
    /// source checkout, in priority order.
    pub include_libs: &'a [&'a str],
    /// Additional `pkg-config` packages whose include paths should be passed
    /// to `bindgen` (e.g. `&["vulkan"]` for `optics-gfx-sys`).
    pub extra_pkg_config_includes: &'a [&'a str],
    /// Public header filenames under `libs/<pkg_name>/include/<pkg_name>/`
    /// tracked via `cargo:rerun-if-changed`.
    pub headers: &'a [&'a str],
}

/// Output of [`probe_and_link`], ready to configure and run `bindgen`.
pub struct ProbedLib {
    /// Probed `pkg-config` metadata for the target library.
    pub lib: pkg_config::Library,
    /// `-I...` arguments ordered with source-checkout headers first.
    pub clang_args: Vec<String>,
    /// Discovered Optics monorepo root, if building inside or pointed at one.
    pub checkout_root: Option<PathBuf>,
}

impl ProbedLib {
    /// Create a [`bindgen::Builder`] pre-configured with Optics C23 / Rust 2024
    /// conventions, `wrapper.h`, include paths, derives, and Cargo callbacks.
    #[must_use]
    pub fn bindgen_builder(&self) -> bindgen::Builder {
        bindings_builder().clang_args(&self.clang_args)
    }
}

fn bindings_builder() -> bindgen::Builder {
    bindgen::Builder::default()
        .rust_edition(bindgen::RustEdition::Edition2024)
        .header("wrapper.h")
        .clang_arg("-std=c23")
        .default_enum_style(bindgen::EnumVariation::Rust {
            non_exhaustive: false,
        })
        .derive_default(true)
        .derive_debug(true)
        .parse_callbacks(Box::new(bindgen::CargoCallbacks::new()))
}

/// Write generated `bindgen` output to `$OUT_DIR/bindings.rs`.
pub fn write_bindings(bindings: &bindgen::Bindings) {
    let out = PathBuf::from(env::var("OUT_DIR").expect("OUT_DIR not set")).join("bindings.rs");
    bindings
        .write_to_file(&out)
        .expect("failed to write bindings.rs");
}

fn collect_prebuilt_pkg_config_dirs(prebuilt_root: &Path) -> Vec<PathBuf> {
    let mut pc_dirs = Vec::new();
    for sub in ["lib/pkgconfig", "lib64/pkgconfig", "share/pkgconfig"] {
        let candidate = prebuilt_root.join(sub);
        if candidate.is_dir() {
            pc_dirs.push(candidate);
        }
    }
    pc_dirs
}

/// Probe and emit Cargo link directives for an Optics C library, then return
/// include paths and metadata for `bindgen`.
pub fn probe_and_link(cfg: &SysLibConfig<'_>) -> ProbedLib {
    let use_installed_var = format!("{}_USE_INSTALLED", cfg.env_prefix);
    let build_dir_var = format!("{}_BUILD_DIR", cfg.env_prefix);
    let source_dir_var = format!("{}_SOURCE_DIR", cfg.env_prefix);

    println!("cargo:rerun-if-env-changed={use_installed_var}");
    println!("cargo:rerun-if-env-changed={build_dir_var}");
    println!("cargo:rerun-if-env-changed={source_dir_var}");
    for dep in cfg.dep_env_prefixes {
        println!("cargo:rerun-if-env-changed={dep}_BUILD_DIR");
    }
    println!("cargo:rerun-if-env-changed=OPTICS_SOURCE_DIR");
    println!("cargo:rerun-if-env-changed=OPTICS_BUILD_DIR");
    println!("cargo:rerun-if-env-changed=OPTICS_PREBUILT_DIR");
    println!("cargo:rerun-if-env-changed=OPTICS_USE_INSTALLED");
    println!("cargo:rerun-if-env-changed=OPTICS_NO_AUTO_BUILD");
    println!("cargo:rerun-if-env-changed=OPTICS_CACHE_DIR");
    println!("cargo:rerun-if-env-changed=OPTICS_STATIC");
    println!("cargo:rerun-if-env-changed=OPTICS_DYNAMIC");
    println!("cargo:rerun-if-env-changed=PKG_CONFIG_ALL_STATIC");
    println!("cargo:rerun-if-env-changed=PKG_CONFIG_ALL_DYNAMIC");
    println!("cargo:rerun-if-env-changed=PKG_CONFIG_PATH");

    let os = target_os();
    let prebuilt_dir = non_empty_env_path("OPTICS_PREBUILT_DIR");
    if let Some(dir) = &prebuilt_dir {
        let pc_dirs = collect_prebuilt_pkg_config_dirs(dir);
        if !pc_dirs.is_empty() {
            set_pkg_config_path(&pc_dirs);
        }
    }

    let use_installed = prebuilt_dir.is_some()
        || env_flag_set(&use_installed_var)
        || env_flag_set("OPTICS_USE_INSTALLED");
    let no_auto_build = env_flag_set("OPTICS_NO_AUTO_BUILD");
    let dir_name = pkg_to_dir_name(cfg.pkg_name);
    let lib_stem = pkg_to_lib_stem(cfg.pkg_name);
    let checkout_root = discover_optics_checkout(dir_name);

    let explicit_build_dir = non_empty_env_path(&build_dir_var);
    let fallback_build_dir = non_empty_env_path("OPTICS_BUILD_DIR")
        .or_else(|| checkout_root.as_ref().map(|root| root.join("build")));

    let pc_rel = format!("meson-uninstalled/{}-uninstalled.pc", cfg.pkg_name);

    let dev_build_dir = if use_installed {
        None
    } else if let Some(dir) = explicit_build_dir {
        let pc = dir.join(&pc_rel);
        if !pc.exists() {
            panic!(
                "{build_dir_var} is set to {}\n\
                 but its `{pc_rel}` is missing.\n\
                 Reconfigure with:\n    \
                 meson setup {} -Dtests=false && meson compile -C {}\n\
                 or unset {build_dir_var} to link the system-installed {},\n\
                 or set {use_installed_var}=1.",
                dir.display(),
                dir.display(),
                dir.display(),
                cfg.pkg_name,
            );
        }
        verify_build_artifacts(
            &dir,
            cfg.pkg_name,
            &lib_stem,
            dir_name,
            &os,
            &build_dir_var,
            &use_installed_var,
        );
        Some(dir)
    } else if let Some(dir) = fallback_build_dir {
        if dir.join(&pc_rel).exists() {
            verify_build_artifacts(
                &dir,
                cfg.pkg_name,
                &lib_stem,
                dir_name,
                &os,
                &build_dir_var,
                &use_installed_var,
            );
            Some(dir)
        } else {
            None
        }
    } else {
        None
    };

    let dev_build_dir = if let Some(dir) = dev_build_dir {
        Some(dir)
    } else if !use_installed && !no_auto_build && !system_pkg_config_has_exact_version(cfg.pkg_name)
    {
        checkout_root
            .as_deref()
            .filter(|root| root.join("meson.build").is_file())
            .map(|root| ensure_auto_build(root, cfg.pkg_name, &pc_rel, &lib_stem, dir_name, &os))
    } else {
        None
    };

    if let Some(dir) = &dev_build_dir {
        let mut dirs = vec![dir.join("meson-uninstalled")];
        for dep in cfg.dep_env_prefixes {
            let var = format!("{dep}_BUILD_DIR");
            let other = non_empty_env_path(&var)
                .or_else(|| non_empty_env_path("OPTICS_BUILD_DIR"))
                .or_else(|| checkout_root.as_ref().map(|root| root.join("build")));
            if let Some(other) = other {
                let uninstalled = other.join("meson-uninstalled");
                if uninstalled.exists() && !dirs.contains(&uninstalled) {
                    dirs.push(uninstalled);
                }
            }
        }
        set_pkg_config_path(&dirs);
    }

    let lib = probe_and_emit_link(
        cfg.pkg_name,
        &lib_stem,
        &os,
        &use_installed_var,
        cfg.dep_env_prefixes,
    );

    let explicit_source = non_empty_env_path(&source_dir_var);
    let (mut clang_args, header_base) = resolve_header_includes(
        &lib.include_paths,
        prebuilt_dir.as_deref(),
        explicit_source.as_deref(),
        checkout_root.as_deref(),
        use_installed,
        dir_name,
        cfg.include_libs,
    );

    for extra_pkg in cfg.extra_pkg_config_includes {
        if let Ok(extra) = pkg_config::Config::new()
            .print_system_libs(false)
            .probe(extra_pkg)
        {
            for p in &extra.include_paths {
                clang_args.push(format!("-I{}", p.display()));
            }
        }
    }

    let include_paths = include_paths_from_clang_args(&clang_args);
    println!("cargo:include_paths={}", include_paths.join(";"));

    println!("cargo:rerun-if-changed=wrapper.h");
    if let Some(base) = header_base {
        for h in cfg.headers {
            println!("cargo:rerun-if-changed={}", base.join(h).display());
        }
    }

    ProbedLib {
        lib,
        clang_args,
        checkout_root,
    }
}

/// Relay `rpath` link arguments published by upstream `-sys` or wrapper crates
/// so this crate's binaries (tests and examples) find locally built shared
/// libraries without `LD_LIBRARY_PATH`.
///
/// When `republish` is `true`, emits `cargo:rpaths=...` so downstream crates
/// depending on this crate (via its `links` key) can relay the same set.
pub fn relay_rpaths(dep_vars: &[&str], republish: bool) {
    // Declare an explicit rerun input so callers whose build.rs only invokes
    // `relay_rpaths` do not fall back to Cargo's default full-crate directory
    // scan. Upstream `DEP_*` metadata changes are tracked by Cargo itself.
    println!("cargo:rerun-if-changed=build.rs");
    let os = target_os();
    if os == "windows" {
        if republish {
            println!("cargo:rpaths=");
        }
        return;
    }

    let values: Vec<String> = dep_vars
        .iter()
        .filter_map(|var| env::var(var).ok())
        .collect();
    let dirs = dedup_rpaths(&values);

    if !dirs.is_empty() {
        // Old-style DT_RPATH (not DT_RUNPATH) covers transitive shared-library
        // dependencies. GNU-style ELF linkers only; macOS ld64 rejects this flag.
        if os != "macos" {
            println!("cargo:rustc-link-arg=-Wl,--disable-new-dtags");
        }
        for dir in &dirs {
            println!("cargo:rustc-link-arg=-Wl,-rpath,{dir}");
        }
    }

    if republish {
        println!("cargo:rpaths={}", dirs.join(";"));
    }
}

fn verify_build_artifacts(
    dir: &Path,
    pkg_name: &str,
    lib_stem: &str,
    dir_name: &str,
    os: &str,
    build_dir_var: &str,
    use_installed_var: &str,
) {
    let static_name = static_lib_file_name(lib_stem, os);
    let shared_name = shared_link_file_names(lib_stem, os).join(" or ");
    let sub = format!("libs/{dir_name}");
    let dirs = [dir.to_path_buf(), dir.join(sub)];
    let found = has_shared_link_artifact(&dirs, lib_stem, os)
        || find_static_archive(&dirs, lib_stem, os).is_some();
    if !found {
        panic!(
            "stale or incomplete meson build dir at {}\n\
             Its `{pkg_name}-uninstalled.pc` exists but neither `{static_name}` nor `{shared_name}` is \
             present — either `meson compile` has not run yet, or the \
             build tree no longer matches the source checkout.\n\
             Reconfigure with:\n    \
             meson setup {} -Dtests=false && meson compile -C {}\n\
             or set {build_dir_var} to a fresh build directory,\n\
             or set {use_installed_var}=1 to link the system-installed {pkg_name}.",
            dir.display(),
            dir.display(),
            dir.display(),
        );
    }
}

fn env_flag_set(var: &str) -> bool {
    match env::var(var) {
        Ok(val) => {
            let trimmed = val.trim();
            !trimmed.is_empty() && trimmed != "0" && !trimmed.eq_ignore_ascii_case("false")
        }
        Err(_) => false,
    }
}

fn system_pkg_config_has_exact_version(pkg_name: &str) -> bool {
    let Ok(pkg_version) = env::var("CARGO_PKG_VERSION") else {
        return false;
    };
    pkg_config::Config::new()
        .cargo_metadata(false)
        .statik(false)
        .print_system_libs(false)
        .exactly_version(&pkg_version)
        .probe(pkg_name)
        .is_ok()
}

fn fnv1a_64(bytes: &[u8]) -> u64 {
    let mut hash = 0xcbf2_9ce4_8422_2325_u64;
    for &b in bytes {
        hash ^= u64::from(b);
        hash = hash.wrapping_mul(0x0000_0100_0000_01b3);
    }
    hash
}

const AUTO_BUILD_SENTINEL: &str = ".optics-auto-build-ok";

fn platform_cache_dir() -> Option<PathBuf> {
    #[cfg(windows)]
    {
        env::var_os("LOCALAPPDATA")
            .filter(|v| !v.is_empty())
            .map(|p| PathBuf::from(p).join("optics-build"))
    }
    #[cfg(not(windows))]
    {
        env::var_os("HOME").filter(|v| !v.is_empty()).map(|p| {
            #[cfg(target_os = "macos")]
            {
                PathBuf::from(p)
                    .join("Library")
                    .join("Caches")
                    .join("optics-build")
            }
            #[cfg(not(target_os = "macos"))]
            {
                PathBuf::from(p).join(".cache").join("optics-build")
            }
        })
    }
}

fn auto_build_cache_dir(checkout_root: &Path, pkg_version: &str, target: &str) -> PathBuf {
    let base = non_empty_env_path("OPTICS_CACHE_DIR")
        .or_else(|| non_empty_env_path("XDG_CACHE_HOME").map(|p| p.join("optics-build")))
        .or_else(platform_cache_dir)
        .or_else(|| non_empty_env_path("OUT_DIR").map(|p| p.join("optics-build")))
        .unwrap_or_else(|| env::temp_dir().join("optics-build"));
    let canonical = fs::canonicalize(checkout_root).unwrap_or_else(|_| checkout_root.to_path_buf());
    let key = format!(
        "{pkg_version}-{:016x}",
        fnv1a_64(canonical.to_string_lossy().as_bytes())
    );
    base.join(key).join(target)
}

fn auto_build_is_ready(
    build_dir: &Path,
    pc_rel: &str,
    lib_stem: &str,
    dir_name: &str,
    os: &str,
) -> bool {
    if !build_dir.join(AUTO_BUILD_SENTINEL).is_file() || !build_dir.join(pc_rel).is_file() {
        return false;
    }
    let archive = build_dir
        .join("libs")
        .join(dir_name)
        .join(static_lib_file_name(lib_stem, os));
    fs::metadata(&archive).is_ok_and(|meta| meta.is_file() && meta.len() > 0)
}

fn lock_holder_is_dead(lock_path: &Path, age: Duration) -> bool {
    // Allow a brief grace period so a freshly created lock file has time to
    // flush its PID before another process inspects it.
    if age < Duration::from_secs(1) {
        return false;
    }
    #[cfg(target_os = "linux")]
    {
        if let Ok(contents) = fs::read_to_string(lock_path) {
            if let Ok(pid) = contents.trim().parse::<u32>() {
                if pid > 0 && !Path::new("/proc").join(pid.to_string()).exists() {
                    return true;
                }
            }
        }
    }
    #[cfg(not(target_os = "linux"))]
    let _ = lock_path;
    false
}

struct LockGuard(PathBuf);

impl LockGuard {
    fn acquire(path: PathBuf) -> Self {
        const STALE_AFTER: Duration = Duration::from_secs(30 * 60);
        const WARN_AFTER: Duration = Duration::from_secs(2);
        let started = Instant::now();
        let mut warned = false;
        loop {
            match OpenOptions::new().create_new(true).write(true).open(&path) {
                Ok(mut file) => {
                    let _ = writeln!(file, "{}", std::process::id());
                    return Self(path);
                }
                Err(e) if e.kind() == std::io::ErrorKind::AlreadyExists => {
                    if let Ok(meta) = fs::metadata(&path) {
                        if let Ok(modified) = meta.modified() {
                            if let Ok(age) = modified.elapsed() {
                                if age > STALE_AFTER || lock_holder_is_dead(&path, age) {
                                    let _ = fs::remove_file(&path);
                                    continue;
                                }
                            }
                        }
                    }
                    if !warned && started.elapsed() >= WARN_AFTER {
                        eprintln!(
                            "optics-build: waiting for concurrent build lock {}",
                            path.display()
                        );
                        warned = true;
                    }
                    thread::sleep(Duration::from_millis(100));
                }
                Err(e) => panic!(
                    "optics-build: failed to acquire lock file {}: {e}",
                    path.display()
                ),
            }
        }
    }
}

impl Drop for LockGuard {
    fn drop(&mut self) {
        let _ = fs::remove_file(&self.0);
    }
}

/// Builds the Optics C libraries from the Cargo-fetched checkout into a
/// version-isolated cache directory, serialized with a cross-process lock file
/// so parallel `optics-*-sys` build scripts share one build cleanly.
fn ensure_auto_build(
    checkout_root: &Path,
    pkg_name: &str,
    pc_rel: &str,
    lib_stem: &str,
    dir_name: &str,
    os: &str,
) -> PathBuf {
    let pkg_version = env::var("CARGO_PKG_VERSION").unwrap_or_else(|_| "0.0.0".to_string());
    let target = env::var("TARGET").unwrap_or_else(|_| "host".to_string());
    let build_dir = auto_build_cache_dir(checkout_root, &pkg_version, &target);

    let parent = build_dir.parent().unwrap_or(&build_dir);
    fs::create_dir_all(parent).unwrap_or_else(|e| {
        panic!(
            "optics-build: failed to create cache directory {}: {e}",
            parent.display()
        )
    });

    let _lock = LockGuard::acquire(parent.join(format!("{target}.lock")));

    if !auto_build_is_ready(&build_dir, pc_rel, lib_stem, dir_name, os) {
        let _ = fs::remove_file(build_dir.join(AUTO_BUILD_SENTINEL));

        if !build_dir.join("build.ninja").exists() {
            let output = Command::new("meson")
                .arg("setup")
                .arg(&build_dir)
                .arg(checkout_root)
                .arg("--buildtype=release")
                .arg("-Ddefault_library=both")
                .arg("-Dtests=false")
                .arg("-Dexamples=false")
                .stdin(Stdio::null())
                .output()
                .unwrap_or_else(|e| {
                    panic!(
                        "optics-build: failed to run `meson setup` to auto-build {pkg_name} \
                         from {}: {e}\n\
                         Install Meson/Ninja, or install {pkg_name} {pkg_version} on \
                         PKG_CONFIG_PATH, or set OPTICS_NO_AUTO_BUILD=1.",
                        checkout_root.display()
                    )
                });
            if !output.status.success() {
                let _ = fs::remove_dir_all(&build_dir);
                panic!(
                    "optics-build: `meson setup` failed with {} while auto-building \
                     {pkg_name} {pkg_version} from {}:\n{}\n{}",
                    output.status,
                    checkout_root.display(),
                    String::from_utf8_lossy(&output.stdout),
                    String::from_utf8_lossy(&output.stderr),
                );
            }
        }

        let output = Command::new("meson")
            .arg("compile")
            .arg("-C")
            .arg(&build_dir)
            .stdin(Stdio::null())
            .output()
            .unwrap_or_else(|e| {
                panic!(
                    "optics-build: failed to run `meson compile` in {}: {e}",
                    build_dir.display()
                )
            });
        if !output.status.success() {
            panic!(
                "optics-build: `meson compile` failed with {} in {}:\n{}\n{}",
                output.status,
                build_dir.display(),
                String::from_utf8_lossy(&output.stdout),
                String::from_utf8_lossy(&output.stderr),
            );
        }

        let sentinel = build_dir.join(AUTO_BUILD_SENTINEL);
        fs::write(&sentinel, format!("{pkg_version}\n")).unwrap_or_else(|e| {
            panic!(
                "optics-build: failed to write completion marker {}: {e}",
                sentinel.display()
            )
        });
    }

    if !auto_build_is_ready(&build_dir, pc_rel, lib_stem, dir_name, os) {
        panic!(
            "optics-build: auto-build in {} completed but expected artifacts (`{pc_rel}` and `{}`) are still missing",
            build_dir.display(),
            static_lib_file_name(lib_stem, os),
        );
    }

    build_dir
}

fn non_empty_env_path(var: &str) -> Option<PathBuf> {
    env::var_os(var)
        .filter(|v| !v.is_empty())
        .map(PathBuf::from)
}

fn discover_optics_checkout(component: &str) -> Option<PathBuf> {
    let marker = format!("libs/{component}/include/optics");
    if let Some(root) = non_empty_env_path("OPTICS_SOURCE_DIR") {
        if root.join(&marker).exists() {
            return Some(root);
        }
    }
    let manifest_dir = PathBuf::from(env::var("CARGO_MANIFEST_DIR").ok()?);
    for ancestor in manifest_dir.ancestors() {
        if ancestor.join(&marker).exists() {
            return Some(ancestor.to_path_buf());
        }
    }
    None
}

fn target_os() -> String {
    env::var("CARGO_CFG_TARGET_OS").unwrap_or_else(|_| "linux".to_string())
}

fn shared_lib_file_name(stem: &str, os: &str) -> String {
    match os {
        "windows" => format!("{stem}.dll"),
        "macos" => format!("lib{stem}.dylib"),
        _ => format!("lib{stem}.so"),
    }
}

/// Static archive name. Meson uses `lib<stem>.a` on every platform, Windows
/// included, because `<stem>.lib` is already the DLL's import library.
fn static_lib_file_name(stem: &str, _os: &str) -> String {
    format!("lib{stem}.a")
}

/// Files that let the linker resolve `-l<stem>` against the shared library:
/// the shared object itself on Unix, the import library on Windows (installed
/// DLLs live in `bin/`, not in the pkg-config `libdir`).
fn shared_link_file_names(stem: &str, os: &str) -> Vec<String> {
    match os {
        "windows" => vec![format!("{stem}.lib"), format!("lib{stem}.dll.a")],
        _ => vec![shared_lib_file_name(stem, os)],
    }
}

fn has_shared_link_artifact(search_dirs: &[PathBuf], stem: &str, os: &str) -> bool {
    let names = shared_link_file_names(stem, os);
    search_dirs
        .iter()
        .any(|dir| names.iter().any(|name| dir.join(name).is_file()))
}

fn find_static_archive(search_dirs: &[PathBuf], stem: &str, os: &str) -> Option<PathBuf> {
    let name = static_lib_file_name(stem, os);
    search_dirs
        .iter()
        .map(|dir| dir.join(&name))
        .find(|path| path.is_file())
}

fn archive_search_dirs(pkg_name: &str, link_paths: &[PathBuf]) -> Vec<PathBuf> {
    let mut dirs = link_paths.to_vec();
    if let Ok(libdir) = pkg_config::get_variable(pkg_name, "libdir") {
        let dir = PathBuf::from(libdir);
        if !dirs.contains(&dir) {
            dirs.push(dir);
        }
    }
    dirs
}

/// True for loader-default library directories (`/lib`, `/lib64`, `/usr/lib`,
/// `/usr/lib64`, `/usr/lib/<triplet>`, etc.) that never need an rpath.
/// Homebrew's `/usr/local/lib` is deliberately NOT filtered.
fn is_system_libdir(path: &Path, os: &str) -> bool {
    if os == "windows" {
        return false;
    }
    let resolved = path.canonicalize().unwrap_or_else(|_| path.to_path_buf());
    let text = resolved.to_string_lossy();
    let parts: Vec<&str> = text.split('/').filter(|s| !s.is_empty()).collect();
    if parts.len() >= 2
        && (parts[0] == "usr" || parts[0] == "lib")
        && (parts[1] == "lib" || parts[1] == "lib64" || parts[1] == "lib32")
    {
        return true;
    }
    if parts.len() == 1 && parts[0].starts_with("lib") {
        return true;
    }
    false
}

fn resolve_header_includes(
    pkg_config_includes: &[PathBuf],
    prebuilt_dir: Option<&Path>,
    explicit_source: Option<&Path>,
    checkout_root: Option<&Path>,
    use_installed: bool,
    dir_name: &str,
    include_libs: &[&str],
) -> (Vec<String>, Option<PathBuf>) {
    let mut clang_args: Vec<String> = pkg_config_includes
        .iter()
        .map(|p| format!("-I{}", p.display()))
        .collect();
    if let Some(dir) = prebuilt_dir {
        let inc = dir.join("include");
        if inc.is_dir() {
            clang_args.insert(0, format!("-I{}", inc.display()));
        }
    }

    let mut header_base: Option<PathBuf> = None;

    if let Some(src) = explicit_source {
        if src.join("include").is_dir() {
            // Points directly at libs/<dir_name>
            let mut prepend = vec![format!("-I{}", src.join("include").display())];
            if let Some(root) = checkout_root {
                for &dep_lib in include_libs {
                    if dep_lib != dir_name {
                        prepend.push(format!(
                            "-I{}",
                            root.join(format!("libs/{dep_lib}/include")).display()
                        ));
                    }
                }
            }
            prepend.extend(clang_args);
            clang_args = prepend;
            header_base = Some(src.join("include").join("optics"));
        } else {
            // Points at the Optics repository root
            let mut prepend = Vec::with_capacity(include_libs.len());
            for &inc_lib in include_libs {
                prepend.push(format!(
                    "-I{}",
                    src.join(format!("libs/{inc_lib}/include")).display()
                ));
            }
            prepend.extend(clang_args);
            clang_args = prepend;
            header_base = Some(src.join(format!("libs/{dir_name}/include/optics")));
        }
    } else if let Some(dir) = prebuilt_dir {
        let optics_inc = dir.join("include").join("optics");
        if optics_inc.is_dir() {
            header_base = Some(optics_inc);
        }
    } else if let Some(root) = checkout_root.filter(|_| !use_installed) {
        let mut prepend = Vec::with_capacity(include_libs.len());
        for &inc_lib in include_libs {
            prepend.push(format!(
                "-I{}",
                root.join(format!("libs/{inc_lib}/include")).display()
            ));
        }
        prepend.extend(clang_args);
        clang_args = prepend;
        header_base = Some(root.join(format!("libs/{dir_name}/include/optics")));
    }

    (clang_args, header_base)
}

fn include_paths_from_clang_args(clang_args: &[String]) -> Vec<String> {
    let mut out = Vec::new();
    for arg in clang_args {
        let Some(dir) = arg.strip_prefix("-I") else {
            continue;
        };
        if !dir.is_empty() && !out.iter().any(|existing| existing == dir) {
            out.push(dir.to_owned());
        }
    }
    out
}

fn dedup_rpaths(raw_lists: &[String]) -> Vec<String> {
    let mut out = Vec::new();
    for raw in raw_lists {
        for dir in raw.split(';').filter(|s| !s.is_empty()) {
            let dir = dir.to_owned();
            if !out.contains(&dir) {
                out.push(dir);
            }
        }
    }
    out
}

/// How the caller wants Optics linked.
///
/// The default follows the usual `-sys` convention: link the shared objects
/// the host provides, and embed the archives only on request. Only
/// `DynamicPreferred` looks at the filesystem before deciding.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum LinkMode {
    /// Use the shared objects when they exist; use the archives only on a
    /// static-only tree.
    DynamicPreferred,
    /// Require the archives; fail when the host cannot provide a static link.
    Static,
    /// Require the shared objects; fail when the host has none.
    Dynamic,
}

/// The link a `-sys` crate actually emitted, published to dependents as
/// `cargo:link_mode=` and read back as `DEP_<LINKS>_LINK_MODE`.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Linkage {
    Static,
    Dynamic,
}

impl Linkage {
    fn as_str(self) -> &'static str {
        match self {
            Self::Static => "static",
            Self::Dynamic => "dynamic",
        }
    }

    fn parse(value: &str) -> Option<Self> {
        match value {
            "static" => Some(Self::Static),
            "dynamic" => Some(Self::Dynamic),
            _ => None,
        }
    }
}

/// A link-mode request together with the switch that made it, so diagnostics
/// can name what to change.
#[derive(Clone, Debug, PartialEq, Eq)]
struct LinkRequest {
    mode: LinkMode,
    origin: Option<String>,
}

/// Read the link-mode switches.
///
/// The environment variables come first: they are the decision of whoever runs
/// the build (a packager, CI) and can force either mode. Below them sits the
/// single additive `static` Cargo feature. There is deliberately no `dynamic`
/// feature: Cargo unifies features across the graph, so a pair of mutually
/// exclusive features would let two unrelated dependents break each other's
/// build. Shared linking is the default, so it needs no feature.
///
/// `PKG_CONFIG_ALL_STATIC` / `PKG_CONFIG_ALL_DYNAMIC` are honoured as aliases:
/// the `pkg-config` crate infers the mode from them, so ignoring them here
/// would let a caller believe it controlled the link while the emitted
/// directives came from somewhere else. Same-direction duplicates are harmless
/// and the `OPTICS_*` spelling is the one named in diagnostics; one variable of
/// each direction (including a mixed pair such as `OPTICS_STATIC` +
/// `PKG_CONFIG_ALL_DYNAMIC`) is a hard error instead of an arbitrary winner.
/// Whether an environment switch is enabled.
///
/// Unset, empty, `"0"`, and ASCII case-insensitive `"false"` disable the
/// switch so a caller can cancel a `[env]` entry from `.cargo/config.toml`
/// (for example `OPTICS_DYNAMIC=0 cargo build` in a local dev worktree).
fn is_env_enabled(value: Option<&OsStr>) -> bool {
    let Some(value) = value else {
        return false;
    };
    if value.is_empty() || value == "0" {
        return false;
    }
    !value
        .to_str()
        .is_some_and(|text| text.eq_ignore_ascii_case("false"))
}

fn requested_link_mode() -> LinkRequest {
    fn first_set<'a>(vars: &[&'a str]) -> Option<&'a str> {
        vars.iter()
            .find(|var| is_env_enabled(env::var_os(var).as_deref()))
            .copied()
    }
    select_link_mode(
        first_set(&["OPTICS_STATIC", "PKG_CONFIG_ALL_STATIC"]),
        first_set(&["OPTICS_DYNAMIC", "PKG_CONFIG_ALL_DYNAMIC"]),
        env::var_os("CARGO_FEATURE_STATIC").is_some(),
    )
}

/// Resolve the link mode from the switches that were set.
///
/// Split from [`requested_link_mode`] so the decision is testable without
/// mutating the process environment.
fn select_link_mode(
    env_static: Option<&str>,
    env_dynamic: Option<&str>,
    static_feature: bool,
) -> LinkRequest {
    let (mode, origin) = match (env_static, env_dynamic) {
        (Some(statik), Some(dynamic)) => panic!(
            "{statik} and {dynamic} request opposite Optics link modes.\n\
             Unset one of them: `{statik}` embeds the liboptics_*.a archives, \
             `{dynamic}` links the liboptics_*.so objects."
        ),
        (Some(origin), None) => (LinkMode::Static, Some(origin)),
        (None, Some(origin)) => (LinkMode::Dynamic, Some(origin)),
        (None, None) if static_feature => (LinkMode::Static, Some("the `static` Cargo feature")),
        (None, None) => (LinkMode::DynamicPreferred, None),
    };
    LinkRequest {
        mode,
        origin: origin.map(str::to_owned),
    }
}

/// Read the linkage the upstream Optics `-sys` crates already emitted.
///
/// Every Optics `-sys` crate in one build must link the same way. A static
/// `liboptics_gfx.a` next to a shared `liboptics_ui.so` (which itself needs
/// `liboptics_gfx.so`) puts two copies of gfx — two sets of globals — into one
/// process. The upstream decision is therefore binding on dependents.
fn upstream_linkage(dep_env_prefixes: &[&str]) -> Option<(String, Linkage)> {
    let mut found: Option<(String, Linkage)> = None;
    for dep in dep_env_prefixes {
        let var = format!("DEP_{dep}_LINK_MODE");
        let Ok(value) = env::var(&var) else {
            continue;
        };
        let linkage = Linkage::parse(&value)
            .unwrap_or_else(|| panic!("{var}={value} is neither `static` nor `dynamic`"));
        let krate = format!("{}-sys", dep.to_lowercase().replace('_', "-"));
        match &found {
            Some((other, prior)) if *prior != linkage => panic!(
                "{other} linked Optics {} but {krate} linked it {}; one build must \
                 link every Optics module the same way. Set OPTICS_STATIC=1 or \
                 OPTICS_DYNAMIC=1 for the whole build.",
                prior.as_str(),
                linkage.as_str(),
            ),
            Some(_) => {}
            None => found = Some((krate, linkage)),
        }
    }
    found
}

/// Decide the linkage for `pkg_name`; the pure core of [`probe_and_emit_link`].
///
/// `static_ready` is only called when the decision depends on it, so a
/// shared link never runs the `pkg-config --static` probe (whose private
/// dependencies may legitimately be absent). Returns the linkage, or the
/// panic message.
fn resolve_linkage(
    pkg_name: &str,
    search_dirs: &str,
    request: &LinkRequest,
    upstream: Option<&(String, Linkage)>,
    has_shared: bool,
    static_ready: impl FnOnce() -> Result<(), String>,
) -> Result<Linkage, String> {
    let (mode, why) = match (request.mode, upstream) {
        (LinkMode::DynamicPreferred, Some((dep, linkage))) => (
            match linkage {
                Linkage::Static => LinkMode::Static,
                Linkage::Dynamic => LinkMode::Dynamic,
            },
            format!("to match {dep}, which linked Optics {}", linkage.as_str()),
        ),
        (LinkMode::Static, Some((dep, Linkage::Dynamic)))
        | (LinkMode::Dynamic, Some((dep, Linkage::Static))) => {
            let origin = request.origin.as_deref().unwrap_or("the request");
            let (wanted, got) = if request.mode == LinkMode::Static {
                ("static", "dynamic")
            } else {
                ("dynamic", "static")
            };
            return Err(format!(
                "{origin} asks for a {wanted} link of `{pkg_name}`, but {dep} \
                 already linked Optics {got}; one build must link every Optics \
                 module the same way.\n\
                 Enable the `static` feature on every top-level `optics-*` \
                 dependency (or on `optics-app`, which forwards it to `window`, \
                 `ui`, and `gfx`), or set OPTICS_STATIC=1 / OPTICS_DYNAMIC=1 \
                 for the whole build."
            ));
        }
        (mode, _) => (mode, request.origin.clone().unwrap_or_default()),
    };
    // Whether `mode` is the caller's own request (which they can drop) or was
    // adopted from upstream (which only a whole-build override changes).
    let requested = request.mode == mode;

    let no_shared = || {
        let alternative = if requested {
            "or drop the dynamic request to link the archives"
        } else {
            "or set OPTICS_STATIC=1 to link every Optics module statically"
        };
        format!(
            "Optics was asked to link `{pkg_name}` dynamically ({why}), but no \
             shared library was found in {search_dirs}.\n\
             `-l` would silently resolve to the archive, so this is refused. \
             Rebuild Optics with the shared objects (`meson setup build \
             -Ddefault_library=both` or `=shared`), {alternative}."
        )
    };

    match mode {
        LinkMode::Static => static_ready().map(|()| Linkage::Static).map_err(|detail| {
            let alternative = if requested {
                "Or drop the static request (the `static` feature or OPTICS_STATIC) \
                 to link the shared objects."
            } else {
                "Or set OPTICS_DYNAMIC=1 to link every Optics module shared."
            };
            format!(
                "Optics was asked to link `{pkg_name}` statically ({why}), but {detail}\n\
                 {alternative}"
            )
        }),
        LinkMode::Dynamic if has_shared => Ok(Linkage::Dynamic),
        LinkMode::Dynamic => Err(no_shared()),
        LinkMode::DynamicPreferred if has_shared => Ok(Linkage::Dynamic),
        // A static-only tree: the archives are the only thing to link.
        LinkMode::DynamicPreferred => static_ready().map(|()| Linkage::Static).map_err(|detail| {
            format!(
                "`{pkg_name}` can be linked neither dynamically nor statically: \
                 no shared library was found in {search_dirs}, and {detail}"
            )
        }),
    }
}

/// Locate the archive of every Optics module in `lib`'s static closure.
///
/// A static link has to embed the whole closure; a tree that has archives for
/// some modules but not others cannot produce one.
fn closure_archives(
    pkg_name: &str,
    lib: &pkg_config::Library,
    os: &str,
) -> Result<Vec<(String, PathBuf)>, String> {
    let mut dirs = archive_search_dirs(pkg_name, &lib.link_paths);
    let mut archives = Vec::new();
    for name in lib
        .libs
        .iter()
        .filter(|n| OPTICS_LIBS.contains(&n.as_str()))
    {
        if let Ok(libdir) = pkg_config::get_variable(&name.replace('_', "-"), "libdir") {
            let dir = PathBuf::from(libdir);
            if !dirs.contains(&dir) {
                dirs.push(dir);
            }
        }
        let archive = find_static_archive(&dirs, name, os).ok_or_else(|| {
            format!(
                "the static closure also needs `{}`, which is missing from {dirs:?}. \
                 Rebuild Optics so every module has its archive \
                 (`meson setup build -Ddefault_library=both`).",
                static_lib_file_name(name, os),
            )
        })?;
        archives.push((name.clone(), archive));
    }
    Ok(archives)
}

/// `cargo:rustc-link-lib` values for a static closure, in link order.
///
/// Each Optics archive is emitted once, at its *last* occurrence in `libs`.
/// rustc rejects a library named twice on its command line when either
/// occurrence carries link modifiers ("overriding linking modifiers from
/// command line is not supported"), and some `pkg-config` implementations
/// (pkgconf 1.8 on Ubuntu 24.04) repeat a module's closure, e.g. `optics_gfx`
/// for `optics-window`. pkg-config lists a library after everything that
/// needs it, so the last occurrence preserves static link order. Libraries
/// without an Optics archive are passed through unchanged: unmodified repeats
/// are accepted, and their position can matter to a static link.
fn static_link_lib_directives(
    libs: &[String],
    archives: &[(String, PathBuf)],
    os: &str,
) -> Vec<String> {
    let mut directives = Vec::with_capacity(libs.len());
    for (index, name) in libs.iter().enumerate() {
        match archives.iter().find(|(stem, _)| stem == name) {
            Some(_) if libs[index + 1..].contains(name) => {}
            Some((_, archive)) if os == "windows" => {
                // Meson names Windows archives `lib<stem>.a`; a plain
                // `-l<stem>` would resolve `<stem>.lib`, which is the
                // DLL's import library.
                let file = archive.file_name().unwrap().to_string_lossy();
                directives.push(format!("static:-bundle,+verbatim={file}"));
            }
            Some(_) => directives.push(format!("static:-bundle={name}")),
            None => directives.push(name.clone()),
        }
    }
    directives
}

fn probe_and_emit_link(
    pkg_name: &str,
    lib_stem: &str,
    os: &str,
    use_installed_var: &str,
    dep_env_prefixes: &[&str],
) -> pkg_config::Library {
    let request = requested_link_mode();
    let upstream = upstream_linkage(dep_env_prefixes);
    let pkg_version = env::var("CARGO_PKG_VERSION").expect("CARGO_PKG_VERSION not set");

    // The mode is always explicit: relying on `pkg-config`'s env inference made
    // the emitted directives depend on variables this function never read.
    let probe = |statik: bool| {
        pkg_config::Config::new()
            .cargo_metadata(false)
            .statik(statik)
            .print_system_libs(false)
            .exactly_version(&pkg_version)
            .probe(pkg_name)
    };

    let base = probe(false).unwrap_or_else(|e| {
        panic!(
            "pkg-config failed for {pkg_name}: {e}\n\
             Either:\n  \
             - build Optics (`meson setup build -Dtests=false && meson compile -C build`),\n  \
             - install {pkg_name} (`meson install` into a prefix on PKG_CONFIG_PATH),\n  \
             - set OPTICS_BUILD_DIR=<optics>/build to link a meson build tree, or\n  \
             - set {use_installed_var}=1 to skip the build-tree probe.",
        )
    });

    let search_dirs = archive_search_dirs(pkg_name, &base.link_paths);
    let has_shared = has_shared_link_artifact(&search_dirs, lib_stem, os);

    // The `--static` probe is the only source of `Requires.private` (vulkan,
    // wayland-client, fontconfig, ...); without it the link fails with
    // undefined symbols. It runs only when the decision needs it.
    let mut static_link: Option<(pkg_config::Library, Vec<(String, PathBuf)>)> = None;
    let decision = resolve_linkage(
        pkg_name,
        &format!("{search_dirs:?}"),
        &request,
        upstream.as_ref(),
        has_shared,
        || {
            if find_static_archive(&search_dirs, lib_stem, os).is_none() {
                return Err(format!(
                    "no `{}` was found in {search_dirs:?}.\n\
                     Rebuild Optics so the archives exist: `meson setup build \
                     -Ddefault_library=both` (the upstream default; `=static` also works).",
                    static_lib_file_name(lib_stem, os),
                ));
            }
            let lib = probe(true).map_err(|e| {
                format!(
                    "the `pkg-config --static` probe, which supplies the module's \
                     `Requires.private` dependencies, failed: {e}\n\
                     Install the development packages of those dependencies \
                     (vulkan, wayland-client, xkbcommon, fontconfig, freetype2, \
                     harfbuzz, ...).",
                )
            })?;
            let archives = closure_archives(pkg_name, &lib, os)?;
            static_link = Some((lib, archives));
            Ok(())
        },
    );
    let linkage = decision.unwrap_or_else(|message| panic!("{message}"));
    println!("cargo:link_mode={}", linkage.as_str());

    let lib = match linkage {
        Linkage::Static => {
            let (lib, archives) = static_link.expect("static linkage implies a static probe");
            emit_search_paths(&lib);
            for (_, archive) in &archives {
                println!("cargo:rerun-if-changed={}", archive.display());
            }
            for directive in static_link_lib_directives(&lib.libs, &archives, os) {
                println!("cargo:rustc-link-lib={directive}");
            }
            lib
        }
        Linkage::Dynamic => {
            emit_search_paths(&base);
            for name in &base.libs {
                println!("cargo:rustc-link-lib={name}");
            }
            base
        }
    };

    for fw in &lib.frameworks {
        println!("cargo:rustc-link-lib=framework={fw}");
    }

    let non_system_dirs: Vec<String> = lib
        .link_paths
        .iter()
        .filter(|p| !is_system_libdir(p, os))
        .map(|p| p.display().to_string())
        .collect();
    println!("cargo:link_paths={}", non_system_dirs.join(";"));

    match linkage {
        // Nothing has to be found at runtime.
        Linkage::Static => println!("cargo:rpaths="),
        Linkage::Dynamic => {
            if os == "windows" {
                let optics_present: Vec<&str> = lib
                    .libs
                    .iter()
                    .filter_map(|l| OPTICS_LIBS.iter().copied().find(|&o| o == l.as_str()))
                    .collect();
                stage_windows_dlls(&lib.link_paths, &optics_present);
            } else {
                for dir in &non_system_dirs {
                    println!("cargo:rustc-link-arg=-Wl,-rpath,{dir}");
                }
            }
            println!("cargo:rpaths={}", non_system_dirs.join(";"));
        }
    }

    lib
}

fn emit_search_paths(lib: &pkg_config::Library) {
    for dir in &lib.link_paths {
        println!("cargo:rustc-link-search=native={}", dir.display());
    }
    for dir in &lib.framework_paths {
        println!("cargo:rustc-link-search=framework={}", dir.display());
    }
}

fn set_pkg_config_path(dirs: &[PathBuf]) {
    // pkg-config executes on the build host even for a foreign target.
    let mut paths = dirs.to_vec();
    if let Some(existing) = env::var_os("PKG_CONFIG_PATH") {
        paths.extend(env::split_paths(&existing));
    }
    let search = env::join_paths(paths).expect("invalid pkg-config search directory");
    // SAFETY: build scripts run single-threaded before invoking pkg-config or
    // bindgen.
    unsafe { env::set_var("PKG_CONFIG_PATH", search) };
}

fn stage_windows_dlls(link_dirs: &[PathBuf], stems: &[&str]) {
    let Ok(out_dir) = env::var("OUT_DIR") else {
        return;
    };
    let Some(profile_dir) = PathBuf::from(&out_dir)
        .ancestors()
        .nth(3)
        .map(PathBuf::from)
    else {
        println!(
            "cargo:warning=cannot derive the cargo profile dir from OUT_DIR={out_dir}; \
             DLLs not staged — add the meson library dir to PATH"
        );
        return;
    };
    let mut destinations = vec![profile_dir.clone()];
    for sub in ["deps", "examples"] {
        let dir = profile_dir.join(sub);
        if dir.is_dir() || std::fs::create_dir_all(&dir).is_ok() {
            destinations.push(dir);
        }
    }
    for link_dir in link_dirs {
        let search_dirs = [link_dir.clone(), link_dir.join("../bin")];
        for stem in stems {
            let mut dll = search_dirs.iter().flat_map(|dir| {
                [
                    dir.join(format!("lib{stem}-{}.dll", env!("CARGO_PKG_VERSION"))),
                    dir.join(format!("{stem}-{}.dll", env!("CARGO_PKG_VERSION"))),
                    dir.join(format!("{stem}.dll")),
                    dir.join(format!("lib{stem}.dll")),
                ]
            });
            let Some(dll) = dll.find(|p| p.is_file()) else {
                continue;
            };
            for dest in &destinations {
                if let Err(e) = std::fs::copy(&dll, dest.join(dll.file_name().unwrap())) {
                    println!(
                        "cargo:warning=failed to copy {} to {}: {e}; \
                         add {} to PATH so the loader finds it",
                        dll.display(),
                        dest.display(),
                        link_dir.display()
                    );
                }
            }
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn library_file_names_match_target_os() {
        assert_eq!(
            shared_lib_file_name("optics_gfx", "linux"),
            "liboptics_gfx.so"
        );
        assert_eq!(
            shared_lib_file_name("optics_gfx", "macos"),
            "liboptics_gfx.dylib"
        );
        assert_eq!(
            shared_lib_file_name("optics_gfx", "windows"),
            "optics_gfx.dll"
        );

        assert_eq!(
            static_lib_file_name("optics_gfx", "linux"),
            "liboptics_gfx.a"
        );
        assert_eq!(
            static_lib_file_name("optics_gfx", "macos"),
            "liboptics_gfx.a"
        );
        assert_eq!(
            static_lib_file_name("optics_gfx", "windows"),
            "liboptics_gfx.a"
        );
        assert_eq!(
            shared_link_file_names("optics_gfx", "windows"),
            vec!["optics_gfx.lib", "liboptics_gfx.dll.a"]
        );
    }

    fn libs(names: &[&str]) -> Vec<String> {
        names.iter().map(|n| n.to_string()).collect()
    }

    fn archives(names: &[&str]) -> Vec<(String, PathBuf)> {
        names
            .iter()
            .map(|n| (n.to_string(), PathBuf::from(format!("/b/lib{n}.a"))))
            .collect()
    }

    #[test]
    fn static_closure_names_each_archive_once_at_its_last_position() {
        // pkgconf 1.8 (Ubuntu 24.04) repeats optics-gfx's closure ahead of
        // optics-window's own libraries.
        let libs = libs(&[
            "m",
            "vulkan",
            "optics_gfx",
            "m",
            "optics_window",
            "m",
            "optics_gfx",
            "vulkan",
            "xkbcommon",
        ]);
        let archives = archives(&["optics_window", "optics_gfx"]);
        assert_eq!(
            static_link_lib_directives(&libs, &archives, "linux"),
            [
                "m",
                "vulkan",
                "m",
                "static:-bundle=optics_window",
                "m",
                "static:-bundle=optics_gfx",
                "vulkan",
                "xkbcommon",
            ]
        );
    }

    #[test]
    fn static_closure_without_repeats_is_unchanged() {
        let libs = libs(&["optics_window", "m", "optics_gfx", "vulkan"]);
        let archives = archives(&["optics_window", "optics_gfx"]);
        assert_eq!(
            static_link_lib_directives(&libs, &archives, "linux"),
            [
                "static:-bundle=optics_window",
                "m",
                "static:-bundle=optics_gfx",
                "vulkan",
            ]
        );
    }

    #[test]
    fn static_closure_on_windows_names_archives_verbatim_once() {
        let libs = libs(&["optics_gfx", "optics_window", "optics_gfx"]);
        let archives = archives(&["optics_window", "optics_gfx"]);
        assert_eq!(
            static_link_lib_directives(&libs, &archives, "windows"),
            [
                "static:-bundle,+verbatim=liboptics_window.a",
                "static:-bundle,+verbatim=liboptics_gfx.a",
            ]
        );
    }

    #[test]
    fn system_libdir_filters_standard_unix_dirs_only() {
        assert!(is_system_libdir(Path::new("/usr/lib"), "linux"));
        assert!(is_system_libdir(Path::new("/usr/lib64"), "linux"));
        assert!(is_system_libdir(
            Path::new("/usr/lib/x86_64-linux-gnu"),
            "linux"
        ));
        assert!(is_system_libdir(Path::new("/lib"), "linux"));
        assert!(!is_system_libdir(Path::new("/usr/local/lib"), "linux"));
        assert!(!is_system_libdir(Path::new("/opt/optics/lib"), "macos"));
        assert!(!is_system_libdir(Path::new("/usr/lib"), "windows"));
    }

    #[test]
    fn include_paths_from_clang_args_dedups_and_preserves_order() {
        let args = vec![
            "-I/src/libs/gfx/include".to_string(),
            "-I".to_string(),
            "-DFOO=1".to_string(),
            "-I/usr/include".to_string(),
            "-I/src/libs/gfx/include".to_string(),
        ];
        assert_eq!(
            include_paths_from_clang_args(&args),
            vec!["/src/libs/gfx/include", "/usr/include"]
        );
    }

    #[test]
    fn resolve_header_includes_skips_checkout_when_use_installed_is_set() {
        let pkg = vec![PathBuf::from("/usr/include")];
        let checkout = PathBuf::from("/checkout/optics");
        let (args, header_base) =
            resolve_header_includes(&pkg, None, None, Some(&checkout), true, "gfx", &["gfx"]);
        assert_eq!(args, vec!["-I/usr/include"]);
        assert_eq!(header_base, None);
    }

    #[test]
    fn resolve_header_includes_prepends_checkout_when_not_use_installed() {
        let pkg = vec![PathBuf::from("/usr/include")];
        let checkout = PathBuf::from("/checkout/optics");
        let (args, header_base) = resolve_header_includes(
            &pkg,
            None,
            None,
            Some(&checkout),
            false,
            "ui",
            &["ui", "gfx"],
        );
        assert_eq!(
            args,
            vec![
                "-I/checkout/optics/libs/ui/include",
                "-I/checkout/optics/libs/gfx/include",
                "-I/usr/include",
            ]
        );
        assert_eq!(
            header_base,
            Some(PathBuf::from("/checkout/optics/libs/ui/include/optics"))
        );
    }

    #[test]
    fn resolve_header_includes_prefers_explicit_source_over_checkout() {
        let pkg = vec![PathBuf::from("/usr/include")];
        let explicit = PathBuf::from("/override/optics");
        let checkout = PathBuf::from("/checkout/optics");
        let (args, header_base) = resolve_header_includes(
            &pkg,
            None,
            Some(&explicit),
            Some(&checkout),
            true,
            "gfx",
            &["gfx"],
        );
        assert_eq!(
            args,
            vec!["-I/override/optics/libs/gfx/include", "-I/usr/include"]
        );
        assert_eq!(
            header_base,
            Some(PathBuf::from("/override/optics/libs/gfx/include/optics"))
        );
    }

    #[test]
    fn dedup_rpaths_preserves_order_and_drops_empty_segments() {
        let input = vec!["/a;/b;;/a".to_string(), "".to_string(), "/b;/c".to_string()];
        assert_eq!(dedup_rpaths(&input), vec!["/a", "/b", "/c"]);
    }

    fn mode(env_static: Option<&str>, env_dynamic: Option<&str>, feature: bool) -> LinkMode {
        select_link_mode(env_static, env_dynamic, feature).mode
    }

    #[test]
    fn link_mode_defaults_to_dynamic_preferred() {
        assert_eq!(mode(None, None, false), LinkMode::DynamicPreferred);
    }

    #[test]
    fn static_feature_forces_static_and_is_named() {
        let request = select_link_mode(None, None, true);
        assert_eq!(request.mode, LinkMode::Static);
        assert_eq!(
            request.origin.as_deref(),
            Some("the `static` Cargo feature")
        );
    }

    #[test]
    fn environment_overrides_the_feature_in_both_directions() {
        assert_eq!(mode(Some("OPTICS_STATIC"), None, false), LinkMode::Static);
        assert_eq!(
            mode(Some("PKG_CONFIG_ALL_STATIC"), None, false),
            LinkMode::Static
        );
        assert_eq!(mode(None, Some("OPTICS_DYNAMIC"), false), LinkMode::Dynamic);
        assert_eq!(
            mode(None, Some("PKG_CONFIG_ALL_DYNAMIC"), false),
            LinkMode::Dynamic
        );
        // A packager can force a shared link over a dependent's `static` feature.
        assert_eq!(mode(None, Some("OPTICS_DYNAMIC"), true), LinkMode::Dynamic);
        assert_eq!(mode(Some("OPTICS_STATIC"), None, true), LinkMode::Static);
    }

    #[test]
    fn env_flag_treats_unset_empty_zero_and_false_as_disabled() {
        assert!(!is_env_enabled(None));
        assert!(!is_env_enabled(Some(OsStr::new(""))));
        assert!(!is_env_enabled(Some(OsStr::new("0"))));
        assert!(!is_env_enabled(Some(OsStr::new("false"))));
        assert!(!is_env_enabled(Some(OsStr::new("FALSE"))));
        assert!(is_env_enabled(Some(OsStr::new("1"))));
        assert!(is_env_enabled(Some(OsStr::new("true"))));
        assert!(is_env_enabled(Some(OsStr::new("yes"))));
    }

    #[test]
    fn contradictory_environment_is_rejected() {
        let conflict = std::panic::catch_unwind(|| {
            select_link_mode(Some("OPTICS_STATIC"), Some("OPTICS_DYNAMIC"), false)
        });
        let message = *conflict
            .expect_err("a contradictory request must not resolve to a mode")
            .downcast::<String>()
            .expect("panic message is a String");
        assert!(message.contains("OPTICS_STATIC"), "{message}");
        assert!(message.contains("OPTICS_DYNAMIC"), "{message}");
    }

    fn request(mode: LinkMode) -> LinkRequest {
        LinkRequest {
            mode,
            origin: (mode != LinkMode::DynamicPreferred).then(|| "TEST_SWITCH".to_owned()),
        }
    }

    fn ready() -> Result<(), String> {
        Ok(())
    }

    fn unavailable() -> Result<(), String> {
        Err("no archive".to_owned())
    }

    fn untouched() -> Result<(), String> {
        panic!("the static probe must not run for a shared link")
    }

    fn resolve(
        mode: LinkMode,
        upstream: Option<Linkage>,
        has_shared: bool,
        static_ready: fn() -> Result<(), String>,
    ) -> Result<Linkage, String> {
        let upstream = upstream.map(|l| ("optics-gfx-sys".to_owned(), l));
        resolve_linkage(
            "optics-ui",
            "[dirs]",
            &request(mode),
            upstream.as_ref(),
            has_shared,
            static_ready,
        )
    }

    #[test]
    fn default_prefers_shared_objects_even_when_archives_exist() {
        assert_eq!(
            resolve(LinkMode::DynamicPreferred, None, true, untouched),
            Ok(Linkage::Dynamic)
        );
    }

    #[test]
    fn default_uses_archives_only_on_a_static_only_tree() {
        assert_eq!(
            resolve(LinkMode::DynamicPreferred, None, false, ready),
            Ok(Linkage::Static)
        );
        let err = resolve(LinkMode::DynamicPreferred, None, false, unavailable).unwrap_err();
        assert!(err.contains("neither dynamically nor statically"), "{err}");
    }

    #[test]
    fn explicit_modes_never_degrade() {
        assert_eq!(
            resolve(LinkMode::Static, None, true, ready),
            Ok(Linkage::Static)
        );
        let err = resolve(LinkMode::Static, None, true, unavailable).unwrap_err();
        assert!(
            err.contains("TEST_SWITCH") && err.contains("no archive"),
            "{err}"
        );

        assert_eq!(
            resolve(LinkMode::Dynamic, None, true, untouched),
            Ok(Linkage::Dynamic)
        );
        let err = resolve(LinkMode::Dynamic, None, false, untouched).unwrap_err();
        assert!(err.contains("dynamically"), "{err}");
    }

    #[test]
    fn upstream_linkage_binds_default_dependents() {
        // gfx went static (a static-only gfx, or a request on gfx alone): a
        // dependent must follow even though it has shared objects.
        assert_eq!(
            resolve(
                LinkMode::DynamicPreferred,
                Some(Linkage::Static),
                true,
                ready
            ),
            Ok(Linkage::Static)
        );
        // ...and a missing archive is then an error, not a second, shared copy
        // of gfx.
        let err = resolve(
            LinkMode::DynamicPreferred,
            Some(Linkage::Static),
            true,
            unavailable,
        )
        .unwrap_err();
        assert!(err.contains("optics-gfx-sys"), "{err}");
        assert!(err.contains("OPTICS_DYNAMIC=1"), "{err}");

        let err = resolve(
            LinkMode::DynamicPreferred,
            Some(Linkage::Dynamic),
            false,
            untouched,
        )
        .unwrap_err();
        assert!(err.contains("OPTICS_STATIC=1"), "{err}");
    }

    #[test]
    fn explicit_mode_contradicting_upstream_is_rejected() {
        let err = resolve(LinkMode::Static, Some(Linkage::Dynamic), true, ready).unwrap_err();
        assert!(
            err.contains("TEST_SWITCH") && err.contains("optics-gfx-sys"),
            "{err}"
        );
        let err = resolve(LinkMode::Dynamic, Some(Linkage::Static), true, ready).unwrap_err();
        assert!(err.contains("already linked Optics static"), "{err}");
    }

    #[test]
    fn auto_build_cache_dir_isolates_version_checkout_and_target() {
        let a = auto_build_cache_dir(Path::new("/tmp/optics-rev-a"), "0.0.108", "x86_64-linux");
        let b = auto_build_cache_dir(Path::new("/tmp/optics-rev-b"), "0.0.108", "x86_64-linux");
        let c = auto_build_cache_dir(Path::new("/tmp/optics-rev-a"), "0.0.109", "x86_64-linux");
        let d = auto_build_cache_dir(Path::new("/tmp/optics-rev-a"), "0.0.108", "aarch64-linux");
        assert_ne!(a, b);
        assert_ne!(a, c);
        assert_ne!(a, d);
        assert_eq!(
            a,
            auto_build_cache_dir(Path::new("/tmp/optics-rev-a"), "0.0.108", "x86_64-linux")
        );
    }

    #[test]
    fn auto_build_is_ready_rejects_partial_setup_only_tree() {
        let dir = env::temp_dir().join(format!("optics-build-ready-test-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        let pc_rel = "meson-uninstalled/optics-gfx-uninstalled.pc";
        fs::create_dir_all(dir.join("meson-uninstalled")).unwrap();
        fs::create_dir_all(dir.join("libs/gfx")).unwrap();

        // Setup-only state: .pc exists, no sentinel, no archive -> NOT ready!
        fs::write(dir.join(pc_rel), "Name: optics-gfx\n").unwrap();
        assert!(!auto_build_is_ready(
            &dir,
            pc_rel,
            "optics_gfx",
            "gfx",
            "linux"
        ));

        // Sentinel exists, archive still missing -> NOT ready!
        fs::write(dir.join(AUTO_BUILD_SENTINEL), "0.0.108\n").unwrap();
        assert!(!auto_build_is_ready(
            &dir,
            pc_rel,
            "optics_gfx",
            "gfx",
            "linux"
        ));

        // Empty archive -> NOT ready!
        fs::write(dir.join("libs/gfx/liboptics_gfx.a"), b"").unwrap();
        assert!(!auto_build_is_ready(
            &dir,
            pc_rel,
            "optics_gfx",
            "gfx",
            "linux"
        ));

        // Non-empty archive + sentinel + .pc -> ready!
        fs::write(dir.join("libs/gfx/liboptics_gfx.a"), b"!<arch>\n").unwrap();
        assert!(auto_build_is_ready(
            &dir,
            pc_rel,
            "optics_gfx",
            "gfx",
            "linux"
        ));

        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn lock_guard_acquires_releases_and_reclaims_dead_pid_lock() {
        let dir = env::temp_dir().join(format!("optics-build-lock-test-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(&dir).unwrap();
        let lock_path = dir.join("test.lock");

        {
            let _guard = LockGuard::acquire(lock_path.clone());
            assert!(lock_path.is_file());
            let pid_text = fs::read_to_string(&lock_path).unwrap();
            assert_eq!(pid_text.trim(), std::process::id().to_string());
        }
        assert!(!lock_path.exists(), "Drop must remove lock file");

        // Dead-PID stale lock detection (Linux /proc check)
        fs::write(&lock_path, "999999999\n").unwrap();
        assert!(!lock_holder_is_dead(&lock_path, Duration::from_millis(100)));
        #[cfg(target_os = "linux")]
        assert!(lock_holder_is_dead(&lock_path, Duration::from_secs(2)));

        let _ = fs::remove_dir_all(&dir);
    }

    #[test]
    fn prebuilt_dir_discovers_pkgconfig_dirs_in_priority_order() {
        let dir = env::temp_dir().join(format!("optics-build-prebuilt-{}", std::process::id()));
        let _ = fs::remove_dir_all(&dir);
        fs::create_dir_all(dir.join("lib/pkgconfig")).unwrap();
        fs::create_dir_all(dir.join("share/pkgconfig")).unwrap();

        let found = collect_prebuilt_pkg_config_dirs(&dir);
        assert_eq!(
            found,
            vec![dir.join("lib/pkgconfig"), dir.join("share/pkgconfig")]
        );

        let _ = fs::remove_dir_all(&dir);
    }
}
