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
