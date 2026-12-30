# Choose a Static or Shared Optics Link

Use shared libraries during native development when you want to replace
the C build without relinking an application. Choose static archives when
you want to distribute a binary without separately installing Optics.
For the complete setup, see [Use Optics from a Rust Project](use-optics-from-rust.md).

## The configurations

| Selection | Result |
| --- | --- |
| Default | Prefer shared libraries and fall back to archives on static-only builds. |
| Cargo feature `static` | Require static archives and their private dependencies. |
| `OPTICS_STATIC=1` | Require static archives across all native dependencies using `optics-build`. |
| `OPTICS_DYNAMIC=1` | Require shared libraries across those dependencies, even with `static` enabled. |

```toml
[dependencies]
optics-text = { path = "../optics/crates/optics-text", features = ["static"] }
```

The text wrapper forwards its `static` feature to graphics. System libraries
can still be shared. Vulkan drivers, for example, load at runtime.

### Why there is no `dynamic` feature

Cargo combines feature requests from multiple dependencies. Two mutually
exclusive features could make independent libraries impossible to use in the
same application. A single additive feature requests static archives.

### Environment overrides

The environment takes precedence over Cargo features.
`PKG_CONFIG_ALL_STATIC` and `PKG_CONFIG_ALL_DYNAMIC` are accepted as aliases.
An empty value, `0` or `false` disables a switch. Opposite requests from
environment variables fail the build and the diagnostic names both.

### One mode per build

A process embedding `liboptics_gfx.a` and loading `liboptics_gfx.so` through
`liboptics_text.so` would have two copies of graphics state. Each `-sys`
crate publishes its chosen link mode to direct dependents through
`DEP_OPTICS_<MOD>_LINK_MODE`. Dependents adopt the upstream mode by default
and reject conflicting explicit requests.

## What the static branch does

The helper first checks that the archive exists. It then probes
`pkg-config --static` for private dependencies, verifies every native
archive, and emits the static archives in dependency order. Other
libraries use normal linker resolution. On Windows, the helper uses the
exact archive name `liboptics_<mod>.a` to avoid selecting an import library.

Shared linking requires the shared object or its import library and skips
the static dependency probe. See
[Make the shared libraries loadable](use-optics-from-rust.md#5-make-the-shared-libraries-loadable)
for runtime setup.

## Preparing the Optics build

The default `-Ddefault_library=both` supports both choices. Select
`-Ddefault_library=static` or `-Ddefault_library=shared` for a single
flavour. From the checkout, verify the default build with these commands.

```sh
meson setup build
meson compile -C build
export PKG_CONFIG_PATH="$PWD/build/meson-uninstalled"
pkg-config --modversion optics-text
pkg-config --static --libs optics-text
```

## Troubleshooting

| Symptom | Remedy |
| --- | --- |
| Missing `liboptics_*.a` | Rebuild with `-Ddefault_library=both` or drop the static request. |
| Missing shared library during linking | Build shared libraries or remove the dynamic request. |
| Opposite link modes | Remove conflicting environment switches and check forwarded Cargo features. |
| Undefined symbols from a system library | Install the relevant development package and check `pkg-config --static --libs optics-text`. |
| Missing shared library at startup | Check loader search paths and the exact patch version on the pre-1.0 SONAME. |
