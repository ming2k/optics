//! Serialize Meson builds of a checkout and reuse complete artifacts for the same target.

use crate::{SysLibConfig, link, non_empty_env_path};
use std::env;
use std::fs::{self, OpenOptions};
use std::io::Write;
use std::path::{Path, PathBuf};
use std::process::{Command, Stdio};
use std::thread;
use std::time::{Duration, Instant};

fn fnv1a_64(bytes: &[u8]) -> u64 {
    let mut hash = 0xcbf2_9ce4_8422_2325_u64;
    for &b in bytes {
        hash ^= u64::from(b);
        hash = hash.wrapping_mul(0x0000_0100_0000_01b3);
    }
    hash
}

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

// Meson captures these settings during setup. A changed compiler, SDK
// search path or set of flags must never pick up another build's objects.
const SETUP_ENV: &[&str] = &[
    "CC",
    "CC_LD",
    "CFLAGS",
    "CPPFLAGS",
    "LDFLAGS",
    "AR",
    "OBJC",
    "OBJCFLAGS",
    "PKG_CONFIG",
    "PKG_CONFIG_PATH",
    "PKG_CONFIG_LIBDIR",
    "PKG_CONFIG_SYSROOT_DIR",
    "SDKROOT",
    "MACOSX_DEPLOYMENT_TARGET",
];

fn setup_key(get: impl Fn(&str) -> Option<std::ffi::OsString>) -> u64 {
    let mut bytes = Vec::new();
    for name in SETUP_ENV {
        if let Some(value) = get(name) {
            bytes.extend(name.as_bytes());
            bytes.push(b'=');
            bytes.extend(value.as_encoded_bytes());
            bytes.push(0);
        }
    }
    fnv1a_64(&bytes)
}

fn auto_build_is_ready(
    build_dir: &Path,
    pc_rel: &str,
    lib_stem: &str,
    dir_name: &str,
    os: &str,
    static_link: bool,
) -> bool {
    if !build_dir.join(pc_rel).is_file() {
        return false;
    }
    let dir = build_dir.join("libs").join(dir_name);
    let complete = |name: &str| {
        fs::metadata(dir.join(name)).is_ok_and(|meta| meta.is_file() && meta.len() > 0)
    };
    if static_link {
        complete(&link::static_lib_file_name(lib_stem, os))
    } else {
        link::shared_link_file_names(lib_stem, os)
            .iter()
            .any(|name| complete(name))
    }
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

/// Cargo watches directories recursively. Include new sources without watching
/// each library's tests or treating absent shader bundles as missing inputs.
pub(super) fn watch_meson_inputs(root: &Path, libraries: &[&str], extra: &str) {
    let watch = |path: PathBuf| println!("cargo:rerun-if-changed={}", path.display());
    for input in [
        "meson.build",
        "meson_options.txt",
        "libs/version.h",
        "libs/meson.build",
        "libs/context_alloc.h",
        extra,
    ] {
        let path = root.join(input);
        if path.exists() {
            watch(path);
        }
    }
    for library in libraries {
        let dir = root.join("libs").join(library);
        for input in [
            "meson.build",
            "include",
            "src",
            "protocol",
            "shaders.py",
            "generated",
        ] {
            let path = dir.join(input);
            if path.exists() {
                watch(path);
            }
        }
    }
}

/// Builds each native project from the Cargo-fetched checkout into a
/// version-isolated cache directory, serialized with a cross-process lock file
/// so parallel `-sys` build scripts share one build cleanly.
pub(super) fn ensure_auto_build(
    checkout_root: &Path,
    cfg: &SysLibConfig<'_>,
    pc_rel: &str,
    lib_stem: &str,
    dir_name: &str,
    os: &str,
) -> PathBuf {
    let pkg_name = cfg.pkg_name;
    let pkg_version = env::var("CARGO_PKG_VERSION").unwrap_or_else(|_| "0.0.0".to_string());
    let target = env::var("TARGET").unwrap_or_else(|_| "host".to_string());
    // A dependent project must discover the same native Optics build as
    // its upstream gfx bindings. Within Optics, the project builds as one.
    let upstream =
        non_empty_env_path("DEP_OPTICS_GFX_PKG_DIR").filter(|_| !pkg_name.starts_with("optics-"));
    crate::set_pkg_config_path(upstream.as_slice());
    assert_eq!(
        env::var_os("HOST"),
        env::var_os("TARGET"),
        "cross compiling {pkg_name} requires a target SDK or Meson build directory"
    );
    let static_link = link::auto_build_static(pkg_name, cfg.dep_env_prefixes);
    let kind = if static_link { "static" } else { "shared" };
    let gfx_only = pkg_name == "optics-gfx" && env::var_os("CARGO_FEATURE_NATIVE_TEXT").is_none();
    let components = if gfx_only { "gfx" } else { "sdk" };
    for name in SETUP_ENV {
        println!("cargo:rerun-if-env-changed={name}");
    }
    let key = setup_key(|name| env::var_os(name));
    let variant = format!("{target}-{kind}-{components}-{key:016x}");
    let build_dir = auto_build_cache_dir(checkout_root, &pkg_version, &variant);

    let parent = build_dir.parent().unwrap_or(&build_dir);
    fs::create_dir_all(parent).unwrap_or_else(|e| {
        panic!(
            "optics-build: failed to create cache directory {}: {e}",
            parent.display()
        )
    });

    let _lock = LockGuard::acquire(parent.join(format!("{variant}.lock")));

    let libraries: Vec<_> = fs::read_dir(checkout_root.join("libs"))
        .expect("missing native library directory")
        .flatten()
        .filter(|entry| !gfx_only || entry.file_name() == "gfx")
        .filter(|entry| entry.path().join("meson.build").is_file())
        .map(|entry| entry.file_name().to_string_lossy().into_owned())
        .collect();
    let names: Vec<_> = libraries.iter().map(String::as_str).collect();
    watch_meson_inputs(checkout_root, &names, "include");

    if !build_dir.join("build.ninja").exists() {
        let output = Command::new("meson")
            .arg("setup")
            .arg(&build_dir)
            .arg(checkout_root)
            .arg("--buildtype=release")
            .arg("--wrap-mode=nodownload")
            .arg(format!("-Ddefault_library={kind}"))
            .args(gfx_only.then_some("-Dtext=false"))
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
        .arg("-j")
        .arg(env::var("NUM_JOBS").unwrap_or_else(|_| "1".into()))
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

    if !auto_build_is_ready(&build_dir, pc_rel, lib_stem, dir_name, os, static_link) {
        panic!(
            "optics-build: auto-build in {} completed but expected `{pc_rel}` and a {kind} {lib_stem} library",
            build_dir.display(),
        );
    }

    build_dir
}

#[cfg(test)]
mod tests {
    use super::*;
    #[test]
    fn setup_key_distinguishes_compilers_flags_and_library_paths() {
        let key = |name: &str, value: &str| setup_key(|var| (name == var).then(|| value.into()));
        assert_ne!(key("CC", "clang"), key("CC", "gcc"));
        assert_ne!(key("CFLAGS", "-g"), key("LDFLAGS", "-g"));
        assert_ne!(key("PKG_CONFIG_PATH", "one"), key("PKG_CONFIG_PATH", "two"));
        assert_ne!(key("CC", ""), setup_key(|_| None));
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

        // Setup alone produces the package metadata without the archive.
        fs::write(dir.join(pc_rel), "Name: optics-gfx\n").unwrap();
        assert!(!auto_build_is_ready(
            &dir,
            pc_rel,
            "optics_gfx",
            "gfx",
            "linux",
            true
        ));

        // An empty archive is incomplete.
        fs::write(dir.join("libs/gfx/liboptics_gfx.a"), b"").unwrap();
        assert!(!auto_build_is_ready(
            &dir,
            pc_rel,
            "optics_gfx",
            "gfx",
            "linux",
            true
        ));

        // Non-empty archive and package metadata.
        fs::write(dir.join("libs/gfx/liboptics_gfx.a"), b"!<arch>\n").unwrap();
        assert!(auto_build_is_ready(
            &dir,
            pc_rel,
            "optics_gfx",
            "gfx",
            "linux",
            true
        ));

        assert!(!auto_build_is_ready(
            &dir,
            pc_rel,
            "optics_gfx",
            "gfx",
            "linux",
            false
        ));
        fs::write(dir.join("libs/gfx/liboptics_gfx.so"), b"shared").unwrap();
        assert!(auto_build_is_ready(
            &dir,
            pc_rel,
            "optics_gfx",
            "gfx",
            "linux",
            false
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
}
