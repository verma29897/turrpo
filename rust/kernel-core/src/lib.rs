#![no_std]

/// Initial Rust/C ABI probe. This crate is intentionally not linked into M1;
/// Rust integration follows once the kernel runtime and panic policy are set.
#[no_mangle]
pub extern "C" fn turrpo_rust_abi_version() -> u32 {
    1
}
