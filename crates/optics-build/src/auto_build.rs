//! Serialize Meson builds of a checkout and reuse complete artifacts for the same target.

use crate::{link::static_lib_file_name, non_empty_env_path};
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
pub(super) fn ensure_auto_build(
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

#[cfg(test)]
mod tests {
    use super::*;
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
}
