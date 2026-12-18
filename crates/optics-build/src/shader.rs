//! Shader compilation through `optics-sc` (ADR-0197 / ADR-0199).
//!
//! A Cargo build script calls [`compile_shader`] instead of spelling `slangc`
//! flags or embedding a `.spv` produced by some other rule. The tool, the
//! contract header and the shared Slang snippets are discovered through
//! `pkg-config optics-gfx-shaders`, so an installed tree and a Meson build tree
//! are consumed the same way.
//!
//! ```no_run
//! use optics_build::{ShaderCompile, ShaderStage, compile_shader};
//!
//! compile_shader(&ShaderCompile {
//!     source: std::path::Path::new("shaders/probe.comp.slang"),
//!     stage: ShaderStage::Compute,
//!     name: "probe.comp",
//!     out_dir: std::path::Path::new(&std::env::var("OUT_DIR").unwrap()),
//!     ..ShaderCompile::default()
//! })
//! .expect("shader compilation failed");
//! ```
//!
//! The generated C header and, when [`ShaderCompile::emit_rust`] is set, the
//! generated Rust module are ordinary build artifacts; include/`include!` them
//! from the source that hands the module to `optics_gfx_shader_module_create`.

use std::env;
use std::ffi::OsString;
use std::fmt;
use std::fs;
use std::path::{Path, PathBuf};
use std::process::Command;

/// Shader stage names as `optics-sc build --stage` spells them.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ShaderStage {
    Vertex,
    Fragment,
    Compute,
}

impl ShaderStage {
    #[must_use]
    pub fn as_str(self) -> &'static str {
        match self {
            Self::Vertex => "vertex",
            Self::Fragment => "fragment",
            Self::Compute => "compute",
        }
    }
}

impl fmt::Display for ShaderStage {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(self.as_str())
    }
}

/// Everything one artifact needs. `Default` supplies the parts a caller almost
/// never changes: `main`, no extra defines/includes, no Rust emission, no debug
/// symbols.
#[derive(Clone, Debug)]
pub struct ShaderCompile<'a> {
    pub source: &'a Path,
    pub stage: ShaderStage,
    /// Output stem, e.g. `probe.comp`. The tool appends `.spv`, `.shader.h`,
    /// `.shader.json` and (with `emit_rust`) `.shader.rs`.
    pub name: &'a str,
    pub out_dir: &'a Path,
    pub entry: &'a str,
    pub includes: &'a [PathBuf],
    pub defines: &'a [&'a str],
    pub emit_rust: bool,
    pub debug: bool,
}

impl Default for ShaderCompile<'_> {
    fn default() -> Self {
        Self {
            source: Path::new(""),
            stage: ShaderStage::Compute,
            name: "",
            out_dir: Path::new(""),
            entry: "main",
            includes: &[],
            defines: &[],
            emit_rust: false,
            debug: false,
        }
    }
}

/// The files `optics-sc build` wrote.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct ShaderOutputs {
    pub spv: PathBuf,
    pub header: PathBuf,
    pub json: PathBuf,
    pub rust: Option<PathBuf>,
}

/// Compile one shader and emit the language artifacts next to it.
///
/// Failure returns the tool's diagnostics verbatim, because the process that
/// knows what went wrong is `optics-sc` / `slangc`, not this wrapper.
pub fn compile_shader(spec: &ShaderCompile<'_>) -> Result<ShaderOutputs, String> {
    if spec.source.as_os_str().is_empty()
        || spec.name.is_empty()
        || spec.out_dir.as_os_str().is_empty()
    {
        return Err("shader compilation needs a source, a name and an out_dir".to_owned());
    }
    if !spec.source.is_file() {
        return Err(format!(
            "shader source does not exist: {}",
            spec.source.display()
        ));
    }
    fs::create_dir_all(spec.out_dir).map_err(|e| {
        format!(
            "cannot create shader output directory {}: {e}",
            spec.out_dir.display()
        )
    })?;

    for variable in [
        "OPTICS_SC",
        "OPTICS_SHADER_DIR",
        "OPTICS_SLANGC",
        "OPTICS_SPIRV_VAL",
        "OPTICS_BUILD_DIR",
        "PKG_CONFIG_PATH",
    ] {
        println!("cargo:rerun-if-env-changed={variable}");
    }

    let tool = shader_tool();
    let contract = shader_contract();
    let shader_dir = shader_dir();
    let slangc = required_tool("OPTICS_SLANGC", "slangc", "the Slang compiler");
    let spirv_val = required_tool("OPTICS_SPIRV_VAL", "spirv-val", "SPIR-V validation");

    let spv = spec.out_dir.join(format!("{}.spv", spec.name));
    let header = spec.out_dir.join(format!("{}.shader.h", spec.name));
    let json = spec.out_dir.join(format!("{}.shader.json", spec.name));
    let rust = spec
        .emit_rust
        .then(|| spec.out_dir.join(format!("{}.shader.rs", spec.name)));

    println!("cargo:rerun-if-changed={}", spec.source.display());
    println!("cargo:rerun-if-changed={}", contract.display());
    println!("cargo:rerun-if-changed={}", shader_dir.display());
    for include in spec.includes {
        println!("cargo:rerun-if-changed={}", include.display());
    }

    let mut command = Command::new(&tool);
    command
        .arg("build")
        .arg("--slangc")
        .arg(&slangc)
        .arg("--spirv-val")
        .arg(&spirv_val)
        .arg("--source")
        .arg(spec.source)
        .arg("--stage")
        .arg(spec.stage.as_str())
        .arg("--entry")
        .arg(spec.entry)
        .arg("--contract")
        .arg(&contract)
        .arg("--name")
        .arg(spec.name)
        .arg("--out-spv")
        .arg(&spv)
        .arg("--out-c")
        .arg(&header)
        .arg("--out-json")
        .arg(&json)
        .arg("--include")
        .arg(&shader_dir);
    if let Some(rust) = &rust {
        command.arg("--out-rs").arg(rust);
    }
    for include in spec.includes {
        command.arg("--include").arg(include);
    }
    for define in spec.defines {
        command.arg("--define").arg(define);
    }
    if spec.debug {
        command.arg("--debug");
    }

    let output = command
        .output()
        .map_err(|e| format!("cannot run {}: {e}", tool.display()))?;
    if !output.status.success() {
        let stderr = String::from_utf8_lossy(&output.stderr);
        let stdout = String::from_utf8_lossy(&output.stdout);
        return Err(format!(
            "optics-sc failed for {} ({}):\n{}{}",
            spec.source.display(),
            output.status,
            stdout,
            stderr
        ));
    }

    Ok(ShaderOutputs {
        spv,
        header,
        json,
        rust,
    })
}

/// The installed contract header (`optics_gfx_abi.h`).
///
/// `OPTICS_SHADER_DIR` overrides the `pkg-config` lookup for a hand-managed
/// tree; otherwise the `optics-gfx-shaders` module is the authority.
#[must_use]
pub fn shader_contract() -> PathBuf {
    shader_dir().join("optics_gfx_abi.h")
}

/// The directory holding the published Slang snippets and `optics_gfx_abi.h`.
#[must_use]
pub fn shader_dir() -> PathBuf {
    if let Some(dir) = env::var_os("OPTICS_SHADER_DIR") {
        return PathBuf::from(dir);
    }
    if let Some(dir) = env::var_os("OPTICS_PREBUILT_DIR")
        .filter(|v| !v.is_empty())
        .map(PathBuf::from)
    {
        let bin = dir.join("bin").join("optics-sc");
        if bin.is_file() {
            return bin;
        }
        #[cfg(windows)]
        {
            let bin_exe = dir.join("bin").join("optics-sc.exe");
            if bin_exe.is_file() {
                return bin_exe;
            }
        }
    }
    ensure_shader_pkg_config();
    pkg_config::get_variable("optics-gfx-shaders", "shaderdir")
        .map(PathBuf::from)
        .unwrap_or_else(|e| {
            panic!(
                "cannot find the optics-gfx-shaders contract: {e}\n\
                 Build Optics (`meson setup build && meson compile -C build`), install it \
                 into a prefix on PKG_CONFIG_PATH, set OPTICS_BUILD_DIR to a Meson build \
                 tree, or set OPTICS_SHADER_DIR to the installed shader directory."
            )
        })
}

/// The `optics-sc` executable that owns the compiler flags.
///
/// `OPTICS_SC` overrides the lookup, which is useful when a project pins the
/// tool independently of the library it links.
#[must_use]
pub fn shader_tool() -> PathBuf {
    if let Some(path) = env::var_os("OPTICS_SC") {
        return PathBuf::from(path);
    }
    if let Some(dir) = env::var_os("OPTICS_PREBUILT_DIR")
        .filter(|v| !v.is_empty())
        .map(PathBuf::from)
    {
        let bin = dir.join("bin").join("optics-sc");
        if bin.is_file() {
            return bin;
        }
        #[cfg(windows)]
        {
            let bin_exe = dir.join("bin").join("optics-sc.exe");
            if bin_exe.is_file() {
                return bin_exe;
            }
        }
    }
    ensure_shader_pkg_config();
    if let Ok(path) = pkg_config::get_variable("optics-gfx-shaders", "optics_sc") {
        let path = PathBuf::from(path);
        if path.is_file() {
            return path;
        }
    }
    find_on_path("optics-sc").unwrap_or_else(|| {
        panic!(
            "cannot find optics-sc\n\
             Build Optics (`meson compile -C build`) so the tool exists in the build tree, \
             install it, or set OPTICS_SC to its path."
        )
    })
}

fn required_tool(variable: &str, program: &str, what: &str) -> PathBuf {
    if let Some(path) = env::var_os(variable) {
        return PathBuf::from(path);
    }
    find_on_path(program).unwrap_or_else(|| {
        panic!(
            "cannot find {program} ({what}); it is a build-machine dependency and must be on \
             PATH, or named by {variable}"
        )
    })
}

fn find_on_path(program: &str) -> Option<PathBuf> {
    let path = env::var_os("PATH")?;
    for dir in env::split_paths(&path) {
        let candidate = dir.join(program);
        if candidate.is_file() {
            return Some(candidate);
        }
        #[cfg(windows)]
        {
            let candidate = dir.join(format!("{program}.exe"));
            if candidate.is_file() {
                return Some(candidate);
            }
        }
    }
    None
}

/// Make a Meson build tree's `optics-gfx-shaders-uninstalled.pc` visible to the
/// `pkg-config` crate. Installed trees need no help.
fn ensure_shader_pkg_config() {
    if let Some(dir) = env::var_os("OPTICS_PREBUILT_DIR")
        .filter(|v| !v.is_empty())
        .map(PathBuf::from)
    {
        let mut dirs = Vec::new();
        for sub in [
            "lib/pkgconfig",
            "lib64/pkgconfig",
            "share/pkgconfig",
            "meson-uninstalled",
        ] {
            let p = dir.join(sub);
            if p.is_dir() {
                dirs.push(p);
            }
        }
        if !dirs.is_empty() {
            if let Some(existing) = env::var_os("PKG_CONFIG_PATH") {
                dirs.extend(env::split_paths(&existing));
            }
            let joined: OsString =
                env::join_paths(dirs).expect("PKG_CONFIG_PATH contains a separator");
            // SAFETY: Cargo build scripts run single-threaded before invoking pkg-config.
            unsafe { env::set_var("PKG_CONFIG_PATH", joined) };
            return;
        }
    }
    if crate::env_flag_set("OPTICS_USE_INSTALLED") || env::var_os("OPTICS_SHADER_DIR").is_some() {
        return;
    }
    let build_dir = env::var_os("OPTICS_BUILD_DIR")
        .map(PathBuf::from)
        .or_else(|| crate::discover_optics_checkout("gfx").map(|root| root.join("build")));
    let Some(build_dir) = build_dir else {
        return;
    };
    let uninstalled = build_dir.join("meson-uninstalled");
    if !uninstalled
        .join("optics-gfx-shaders-uninstalled.pc")
        .is_file()
    {
        return;
    }
    let mut dirs = vec![uninstalled];
    if let Some(existing) = env::var_os("PKG_CONFIG_PATH") {
        dirs.extend(env::split_paths(&existing));
    }
    let joined: OsString = env::join_paths(dirs).expect("PKG_CONFIG_PATH contains a separator");
    // SAFETY: Cargo build scripts run single-threaded before this crate invokes
    // pkg-config or the compiler.
    unsafe { env::set_var("PKG_CONFIG_PATH", joined) };
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn stage_names_match_the_tool_cli() {
        assert_eq!(ShaderStage::Vertex.as_str(), "vertex");
        assert_eq!(ShaderStage::Fragment.as_str(), "fragment");
        assert_eq!(ShaderStage::Compute.as_str(), "compute");
        assert_eq!(ShaderStage::Vertex.to_string(), "vertex");
    }

    #[test]
    fn default_compile_matches_the_common_case() {
        let spec = ShaderCompile::default();
        assert_eq!(spec.entry, "main");
        assert!(!spec.emit_rust);
        assert!(!spec.debug);
        assert!(spec.includes.is_empty());
        assert!(spec.defines.is_empty());
    }
}
