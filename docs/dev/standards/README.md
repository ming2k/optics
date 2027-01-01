# Engineering standards

Apply these standards within [accepted decisions](../../adr/index.md).
Follow [project governance](../../governance.md) for changes to policy.

- [Architecture](architecture.md) defines component boundaries and runtime guarantees.
- [API design](api-design.md) defines interfaces, ownership and lifetimes.
- [Coding style](coding-style.md) defines language and source conventions.
- [Documentation](documentation.md) defines placement, navigation and record formats.
- [Performance](performance.md) defines measurement and regression criteria.

## Verification

Run formatting, unit, integration, public-API end-to-end, tooling and lint
checks. Verify memory safety with sanitizers. Check Rust lint, shared and
static builds, and the minimum supported compiler. The [Linux workflow](../../../.github/workflows/linux.yml)
defines the build matrix. See [testing](../guides/testing.md) for local
procedures and [release](../guides/release.md) for hardware qualification,
manual smoke tests and publication checks.
