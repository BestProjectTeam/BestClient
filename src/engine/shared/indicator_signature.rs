// bestclient
#[cfg(not(target_os = "emscripten"))]
#[path = "../../game/client/components/bestclient/clientindicator/installation.rs"]
mod installation;
#[cfg(not(target_os = "emscripten"))]
use installation::RustSignIndicatorInstallation;

// Web builds have no registered native executable to attest. Return failure,
// rather than creating a key with an unsupported random number generator.
#[cfg(target_os = "emscripten")]
#[allow(non_snake_case)]
fn RustSignIndicatorInstallation(_path: &[u8], _answer: &mut [u8]) -> bool {
    false
}
// bestclient

#[cxx::bridge]
mod ffi {
    extern "Rust" {
        // bestclient
        fn RustSignIndicatorInstallation(path: &[u8], answer: &mut [u8]) -> bool;
        // bestclient
        fn RustVerifyClientIndicatorSignature(message: &[u8], signature: &[u8]) -> bool;
    }
}

const CLIENT_INDICATOR_PUBLIC_KEY: [u8; 32] = [
    0x1f, 0x8c, 0xbf, 0x13, 0x45, 0x3e, 0x51, 0xd1, 0x7a, 0xc9, 0x9b, 0xd0, 0x43, 0xb4, 0x8d, 0x15,
    0xaf, 0x94, 0xee, 0xf6, 0x8d, 0x20, 0xb1, 0xf6, 0xaf, 0x3d, 0xc7, 0x36, 0xad, 0x38, 0x7d, 0xa1,
];

#[allow(non_snake_case)]
#[allow(missing_docs)]
#[must_use]
pub fn RustVerifyClientIndicatorSignature(message: &[u8], signature: &[u8]) -> bool {
    ring::signature::UnparsedPublicKey::new(&ring::signature::ED25519, &CLIENT_INDICATOR_PUBLIC_KEY)
        .verify(message, signature)
        .is_ok()
}
