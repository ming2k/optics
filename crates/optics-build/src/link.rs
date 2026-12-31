//! Choose one linkage for the dependency graph, then emit Cargo directives.

use crate::target_os;
use std::{
    env,
    ffi::OsStr,
    path::{Path, PathBuf},
};

// A consumer project may use the same build helpers to link its own
// native libraries on top of Optics. Only those two namespaces use the
// archive and DLL conventions here. System dependencies pass through.
fn is_native_component(package: &str, stem: &str) -> bool {
    let project = package.split_once('-').map(|(prefix, _)| prefix);
    stem.split_once('_')
        .is_some_and(|(prefix, _)| prefix == "optics" || Some(prefix) == project)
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
    if matches!(os.as_str(), "windows" | "android") {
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

pub(super) fn verify_build_artifacts(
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

fn shared_lib_file_name(stem: &str, os: &str) -> String {
    match os {
        "windows" => format!("{stem}.dll"),
        "macos" => format!("lib{stem}.dylib"),
        _ => format!("lib{stem}.so"),
    }
}

/// Static archive name. Meson uses `lib<stem>.a` on every platform, Windows
/// included, because `<stem>.lib` is already the DLL's import library.
pub(super) fn static_lib_file_name(stem: &str, _os: &str) -> String {
    format!("lib{stem}.a")
}

/// Files that let the linker resolve `-l<stem>` against the shared library:
/// the shared object itself on Unix, the import library on Windows (installed
/// DLLs live in `bin/`, not in the pkg-config `libdir`).
pub(super) fn shared_link_file_names(stem: &str, os: &str) -> Vec<String> {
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
    // A Windows host would resolve a target /usr/lib against its current
    // drive. Only follow symlinks when the host also uses Unix paths.
    let resolved = if cfg!(unix) && path.is_absolute() {
        path.canonicalize().ok()
    } else {
        None
    };
    let path = resolved.as_deref().unwrap_or(path);
    [
        "/lib",
        "/lib32",
        "/lib64",
        "/usr/lib",
        "/usr/lib32",
        "/usr/lib64",
    ]
    .iter()
    .any(|base| {
        path == Path::new(base)
            || path.parent() == Some(Path::new(base))
                && path
                    .file_name()
                    .and_then(|s| s.to_str())
                    .is_some_and(|s| s.contains("-linux-"))
    })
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

pub(super) fn requires_dynamic_link() -> bool {
    requested_link_mode().mode == LinkMode::Dynamic
}

/// For an SDK we build ourselves both choices are available. Apply the
/// same precedence and upstream consistency checks as the final probe.
pub(super) fn auto_build_static(pkg_name: &str, deps: &[&str]) -> bool {
    let selected = resolve_linkage(
        pkg_name,
        "Meson auto-build",
        &requested_link_mode(),
        upstream_linkage(deps).as_ref(),
        true,
        || Ok(()),
    )
    .unwrap_or_else(|message| panic!("{message}"));
    selected == Linkage::Static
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
/// `liboptics_gfx.a` next to a shared `liboptics_text.so` (which itself needs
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
                 Enable the `static` feature on every top-level native \
                 dependency (or on a crate that forwards it to all native \
                 dependencies), or set OPTICS_STATIC=1 / OPTICS_DYNAMIC=1 \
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
    for name in lib.libs.iter().filter(|n| is_native_component(pkg_name, n)) {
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
/// for `optics-text`. pkg-config lists a library after everything that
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

pub(super) fn probe_and_emit_link(
    pkg_name: &str,
    lib_stem: &str,
    os: &str,
    use_installed_var: &str,
    dep_env_prefixes: &[&str],
    generated: Option<&Path>,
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
             - set {}_BUILD_DIR to link a Meson build tree, or\n  \
             - set {use_installed_var}=1 to skip the build-tree probe.",
            use_installed_var.trim_end_matches("_USE_INSTALLED"),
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
                crate::watch_external_input(archive, generated);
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
        // Android resolves packaged libraries through its loader namespace.
        // The build machine's library directories are never device paths.
        Linkage::Dynamic if os == "android" => println!("cargo:rpaths="),
        Linkage::Static => println!("cargo:rpaths="),
        Linkage::Dynamic => {
            if os == "windows" {
                let components: Vec<&str> = lib
                    .libs
                    .iter()
                    .map(String::as_str)
                    .filter(|stem| is_native_component(pkg_name, stem))
                    .collect();
                stage_windows_dlls(&lib.link_paths, &components, &pkg_version);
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

fn profile_dir(out_dir: &Path) -> Option<&Path> {
    out_dir
        .ancestors()
        .find(|path| path.ends_with("build"))?
        .parent()
}

fn component_version<'a>(stem: &str, project_version: &'a str) -> &'a str {
    // The build helper and the Optics DLLs share a version. Downstream
    // bindings have an independent manifest and native package version.
    if stem.starts_with("optics_") {
        env!("CARGO_PKG_VERSION")
    } else {
        project_version
    }
}

fn stage_windows_dlls(link_dirs: &[PathBuf], stems: &[&str], project_version: &str) {
    let Ok(out_dir) = env::var("OUT_DIR") else {
        return;
    };
    let Some(profile_dir) = profile_dir(Path::new(&out_dir)) else {
        println!(
            "cargo:warning=cannot derive the cargo profile dir from OUT_DIR={out_dir}; \
             DLLs not staged — add the meson library dir to PATH"
        );
        return;
    };
    let mut destinations = vec![profile_dir.to_path_buf()];
    for sub in ["deps", "examples"] {
        let dir = profile_dir.join(sub);
        if dir.is_dir() || std::fs::create_dir_all(&dir).is_ok() {
            destinations.push(dir);
        }
    }
    for link_dir in link_dirs {
        let search_dirs = [link_dir.clone(), link_dir.join("../bin")];
        for stem in stems {
            let version = component_version(stem, project_version);
            let mut dll = search_dirs.iter().flat_map(|dir| {
                [
                    dir.join(format!("lib{stem}-{version}.dll")),
                    dir.join(format!("{stem}-{version}.dll")),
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
mod tests;
