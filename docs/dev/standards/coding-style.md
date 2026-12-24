# Coding style

## C23

- Use `nullptr` for null pointers and `{}` for zero initialization.
  Use the published initializer when a descriptor requires specific defaults.
- Give each enum an explicit underlying type. Model state with named
  types and express design values as named constants.
- Use `[[nodiscard]]` for results that callers must handle. Apply
  `[[reproducible]]` and `[[unsequenced]]` only when their guarantees hold.
- Use `static_assert` for compile-time checks. Explain non-obvious
  constraints close to the code they govern.

Follow the [library namespace](architecture.md#architectural-rules)
and [public interface conventions](api-design.md).

## Formatting and lint

[Clang-format configuration](../../../.clang-format) defines C layout.
Run `./tools/format.sh --check` from the repository root. For Rust, use
`cargo fmt --all --check` and the [workspace checks](../guides/testing.md#rust-workspace).
