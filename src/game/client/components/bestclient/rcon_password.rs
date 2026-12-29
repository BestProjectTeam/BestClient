use ring::pbkdf2;
use std::num::NonZeroU32;

const ITERATIONS: NonZeroU32 = NonZeroU32::new(600_000).unwrap();

#[no_mangle]
unsafe extern "C" fn bc_hash_rcon_password(
    password: *const std::ffi::c_char,
    salt: &[u8; 16],
    digest: &mut [u8; 32],
) {
    let password = unsafe { std::ffi::CStr::from_ptr(password) };
    pbkdf2::derive(
        pbkdf2::PBKDF2_HMAC_SHA256,
        ITERATIONS,
        salt,
        password.to_bytes(),
        digest,
    );
}

#[no_mangle]
unsafe extern "C" fn bc_verify_rcon_password(
    password: *const std::ffi::c_char,
    salt: &[u8; 16],
    digest: &[u8; 32],
) -> bool {
    let password = unsafe { std::ffi::CStr::from_ptr(password) };
    pbkdf2::verify(
        pbkdf2::PBKDF2_HMAC_SHA256,
        ITERATIONS,
        salt,
        password.to_bytes(),
        digest,
    )
    .is_ok()
}
