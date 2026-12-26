//! Shared build-script helpers for the Optics Rust workspace.
//!
//! Centralizes the Meson uninstalled-tree discovery, `pkg-config` probing,
//! shared-or-static Optics linking, rpath relay, Windows DLL staging,
//! and `bindgen` defaults so each `optics-*-sys` and wrapper `build.rs` stays
//! declarative and free of duplicated plumbing.

#![deny(rust_2018_idioms)]

use std::env;
use std::path::{Path, PathBuf};

mod auto_build;
mod link;
mod wasi;

use auto_build::ensure_auto_build;
pub use link::relay_rpaths;
use link::{probe_and_emit_link, verify_build_artifacts};

pub use bindgen;
pub use pkg_config;
pub use wasi::wasi_gfx_bindgen;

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
}

/// Output of [`probe_and_link`], ready to configure and run `bindgen`.
pub struct ProbedLib {
    /// Probed `pkg-config` metadata for the target library.
    pub lib: pkg_config::Library,
    /// `-I...` arguments from the selected package and explicit overrides.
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

fn prebuilt_pkg_config_dir(root: &Path, package: &str) -> PathBuf {
    let pc = format!("{package}.pc");
    for sub in ["lib/pkgconfig", "lib64/pkgconfig", "share/pkgconfig"] {
        let dir = root.join(sub);
        if dir.join(&pc).is_file() {
            return dir;
        }
    }
    // A multiarch prefix may contain the same package for several targets.
    // Directory iteration order must never select the target architecture.
    if let Ok(entries) = root.join("lib").read_dir() {
        let mut matches = entries
            .flatten()
            .map(|entry| entry.path().join("pkgconfig"))
            .filter(|path| path.join(&pc).is_file());
        if let Some(dir) = matches.next() {
            assert!(
                matches.next().is_none(),
                "OPTICS_PREBUILT_DIR={} has multiple targets for {pc}. Unset it and select the target with PKG_CONFIG_PATH and OPTICS_USE_INSTALLED=1.",
                root.display()
            );
            return dir;
        }
    }
    panic!("OPTICS_PREBUILT_DIR={} is missing {pc}", root.display())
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
        let pc_dir = prebuilt_pkg_config_dir(dir, cfg.pkg_name);
        let pc = pc_dir.join(format!("{}.pc", cfg.pkg_name));
        println!("cargo:rerun-if-changed={}", pc.display());
        set_pkg_config_path(&[pc_dir]);
    }

    let use_installed = prebuilt_dir.is_some()
        || env_flag_set(&use_installed_var)
        || env_flag_set("OPTICS_USE_INSTALLED");
    let no_auto_build = env_flag_set("OPTICS_NO_AUTO_BUILD");
    let dir_name = pkg_to_dir_name(cfg.pkg_name);
    let lib_stem = pkg_to_lib_stem(cfg.pkg_name);
    let checkout_root = discover_optics_checkout(dir_name);

    let pc_rel = format!("meson-uninstalled/{}-uninstalled.pc", cfg.pkg_name);
    let dev_build_dir = if use_installed {
        None
    } else {
        let selected = [build_dir_var.as_str(), "OPTICS_BUILD_DIR"]
            .into_iter()
            .find_map(|var| non_empty_env_path(var).map(|dir| (var, dir)));
        let local = checkout_root.as_ref().map(|root| root.join("build"));
        let dir = select_build_dir(selected, local, &pc_rel);
        if let Some(dir) = &dir {
            verify_build_artifacts(
                dir,
                cfg.pkg_name,
                &lib_stem,
                dir_name,
                &os,
                &build_dir_var,
                &use_installed_var,
            );
        }
        dir.or_else(|| {
            if no_auto_build || system_pkg_config_has_exact_version(cfg.pkg_name) {
                return None;
            }
            checkout_root
                .as_deref()
                .filter(|root| root.join("meson.build").is_file())
                .map(|root| {
                    ensure_auto_build(root, cfg.pkg_name, &pc_rel, &lib_stem, dir_name, &os)
                })
        })
    };

    if let Some(dir) = &dev_build_dir {
        println!("cargo:rerun-if-changed={}", dir.join(&pc_rel).display());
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

    // Meson's .pc files name the headers that produced the linked library.
    // Only an explicit source override can take priority over those headers.
    let source = non_empty_env_path(&source_dir_var).or_else(|| {
        if use_installed {
            None
        } else {
            non_empty_env_path("OPTICS_SOURCE_DIR")
        }
    });
    let mut clang_args = resolve_header_includes(
        &lib.include_paths,
        source.as_deref(),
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

    // CargoCallbacks tracks wrapper.h and its actual transitive includes.
    ProbedLib {
        lib,
        clang_args,
        checkout_root,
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

fn select_build_dir(
    selected: Option<(&str, PathBuf)>,
    local: Option<PathBuf>,
    pc_rel: &str,
) -> Option<PathBuf> {
    if let Some((var, dir)) = selected {
        assert!(
            dir.join(pc_rel).is_file(),
            "{var}={} is missing {pc_rel}. Configure and compile the required components or unset {var}.",
            dir.display()
        );
        return Some(dir);
    }
    local.filter(|dir| dir.join(pc_rel).is_file())
}

fn resolve_header_includes(
    pkg_includes: &[PathBuf],
    source: Option<&Path>,
    component: &str,
    include_libs: &[&str],
) -> Vec<String> {
    let mut includes = Vec::new();
    if let Some(src) = source {
        // Both the repository and each component have an include/ directory.
        if src
            .join(format!("libs/{component}/include/optics"))
            .is_dir()
        {
            for name in include_libs {
                includes.push(src.join(format!("libs/{name}/include")));
            }
        } else {
            let include = src.join("include");
            assert!(
                include.join(format!("optics/{component}.h")).is_file(),
                "missing {component} headers under {}",
                include.display()
            );
            includes.push(include);
        }
    }
    includes
        .iter()
        .chain(pkg_includes)
        .map(|p| format!("-I{}", p.display()))
        .collect()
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

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;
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
    fn default_headers_come_from_the_selected_package() {
        let pkg = [PathBuf::from("/selected/include")];
        assert_eq!(
            resolve_header_includes(&pkg, None, "gfx", &["gfx"]),
            ["-I/selected/include"]
        );
    }

    #[test]
    fn explicit_source_distinguishes_umbrella_and_component_directories() {
        let root = Path::new(env!("CARGO_MANIFEST_DIR")).join("../..");
        let ui = root.join("libs/ui");
        let pkg = [PathBuf::from("/selected/include")];
        let args = |src: &Path| resolve_header_includes(&pkg, Some(src), "ui", &["ui", "gfx"]);
        assert_eq!(
            args(&root),
            vec![
                format!("-I{}", ui.join("include").display()),
                format!("-I{}", root.join("libs/gfx/include").display()),
                "-I/selected/include".into(),
            ]
        );
        assert_eq!(
            args(&ui),
            vec![
                format!("-I{}", ui.join("include").display()),
                "-I/selected/include".into()
            ]
        );
    }

    #[test]
    #[should_panic(expected = "OPTICS_BUILD_DIR=")]
    fn explicit_build_cannot_fall_back_to_another_tree() {
        let local = PathBuf::from(env!("CARGO_MANIFEST_DIR"));
        select_build_dir(
            Some(("OPTICS_BUILD_DIR", local.join("missing"))),
            Some(local),
            "Cargo.toml",
        );
    }

    #[test]
    fn prebuilt_dir_requires_an_unambiguous_package() {
        let root = env::temp_dir().join(format!("optics-build-prebuilt-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        let find = || prebuilt_pkg_config_dir(&root, "optics-gfx");
        let install = |dir: &str| {
            let path = root.join(dir).join("pkgconfig");
            fs::create_dir_all(&path).unwrap();
            fs::write(path.join("optics-gfx.pc"), "").unwrap();
            path
        };
        assert!(std::panic::catch_unwind(find).is_err());
        let first = install("lib/x86_64-linux-gnu");
        assert_eq!(find(), first);
        install("lib/aarch64-linux-gnu");
        assert!(std::panic::catch_unwind(find).is_err());
        let default = install("lib");
        assert_eq!(find(), default);
        fs::remove_dir_all(root).unwrap();
    }
}
